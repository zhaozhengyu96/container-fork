/*
 * This file is partially copied from https://github.com/checkpoint-restore/criu
 * SPDX-License-Identifier: GPL-2.0
 *
 * This file may have been modified by Bytedance Ltd. and/or its affiliates
 * ("Bytedance's Modifications"). All Bytedance's Modifications are Copyright
 * (2023-2025) Bytedance Ltd. and/or its affiliates.
 */
#include <sched.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <linux/netlink.h>
#include <linux/rtnetlink.h>
#include <netinet/tcp.h>
#include <errno.h>
#include <linux/if.h>
#include <linux/filter.h>
#include <string.h>
#include <netinet/in.h>
#include <stdio.h>
#include <fcntl.h>
#include <limits.h>

#include "int.h"
#include "libnetlink.h"
#include "unix_diag.h"
#include "inet_diag.h"
#include "common/compiler.h"
#include "pr.h"    // for pr_info, pr_err, pr_debug
#include "common/bug.h"
#include "sockets.h"
#include "spy.h"
#include "common/xmalloc.h"

#undef LOG_PREFIX
#define LOG_PREFIX "sockets: "

#ifndef SOCK_DIAG_BY_FAMILY
#define SOCK_DIAG_BY_FAMILY 20
#endif

#define SK_HASH_SIZE 32

#ifndef SO_GET_FILTER
#define SO_GET_FILTER SO_ATTACH_FILTER
#endif

static const char *__socket_const_name(char *dst, size_t len, const char **a, size_t n, unsigned int v)
{
	if (v < n) {
		const char *name = a[v];
		if (name)
			return name;
	}
	snprintf(dst, len, "%u", v);
	return dst;
}

const char *socket_proto_name(unsigned int proto, char *nm, size_t size)
{
	static const char *protos[] = {
		[IPPROTO_IP] = __stringify_1(IPPROTO_IP),     [IPPROTO_ICMP] = __stringify_1(IPPROTO_ICMP),
		[IPPROTO_IGMP] = __stringify_1(IPPROTO_IGMP), [IPPROTO_IPIP] = __stringify_1(IPPROTO_IPIP),
		[IPPROTO_TCP] = __stringify_1(IPPROTO_TCP),   [IPPROTO_EGP] = __stringify_1(IPPROTO_EGP),
		[IPPROTO_UDP] = __stringify_1(IPPROTO_UDP),   [IPPROTO_DCCP] = __stringify_1(IPPROTO_DCCP),
		[IPPROTO_IPV6] = __stringify_1(IPPROTO_IPV6), [IPPROTO_RSVP] = __stringify_1(IPPROTO_RSVP),
		[IPPROTO_GRE] = __stringify_1(IPPROTO_GRE),   [IPPROTO_ESP] = __stringify_1(IPPROTO_ESP),
		[IPPROTO_AH] = __stringify_1(IPPROTO_AH),     [IPPROTO_UDPLITE] = __stringify_1(IPPROTO_UDPLITE),
		[IPPROTO_RAW] = __stringify_1(IPPROTO_RAW),
	};
	return __socket_const_name(nm, size, protos, ARRAY_SIZE(protos), proto);
}

const char *socket_family_name(unsigned int family, char *nm, size_t size)
{
	static const char *families[] = {
		[AF_UNIX] = __stringify_1(AF_UNIX),	[AF_INET] = __stringify_1(AF_INET),
		[AF_BRIDGE] = __stringify_1(AF_BRIDGE), [AF_INET6] = __stringify_1(AF_INET6),
		[AF_KEY] = __stringify_1(AF_KEY),	[AF_NETLINK] = __stringify_1(AF_NETLINK),
		[AF_PACKET] = __stringify_1(AF_PACKET),
	};
	return __socket_const_name(nm, size, families, ARRAY_SIZE(families), family);
}

const char *socket_type_name(unsigned int type, char *nm, size_t size)
{
	static const char *types[] = {
		[SOCK_STREAM] = __stringify_1(SOCK_STREAM), [SOCK_DGRAM] = __stringify_1(SOCK_DGRAM),
		[SOCK_RAW] = __stringify_1(SOCK_RAW),	    [SOCK_SEQPACKET] = __stringify_1(SOCK_SEQPACKET),
		[SOCK_PACKET] = __stringify_1(SOCK_PACKET),
	};
	return __socket_const_name(nm, size, types, ARRAY_SIZE(types), type);
}

const char *tcp_state_name(unsigned int state, char *nm, size_t size)
{
	static const char *states[] = {
		[TCP_ESTABLISHED] = __stringify_1(TCP_ESTABLISHED),
		[TCP_SYN_SENT] = __stringify_1(TCP_SYN_SENT),
		[TCP_SYN_RECV] = __stringify_1(TCP_SYN_RECV),
		[TCP_FIN_WAIT1] = __stringify_1(TCP_FIN_WAIT1),
		[TCP_FIN_WAIT2] = __stringify_1(TCP_FIN_WAIT2),
		[TCP_TIME_WAIT] = __stringify_1(TCP_TIME_WAIT),
		[TCP_CLOSE] = __stringify_1(TCP_CLOSE),
		[TCP_CLOSE_WAIT] = __stringify_1(TCP_CLOSE_WAIT),
		[TCP_LAST_ACK] = __stringify_1(TCP_LAST_ACK),
		[TCP_LISTEN] = __stringify_1(TCP_LISTEN),
		[TCP_CLOSING] = __stringify_1(TCP_CLOSING),
	};
	return __socket_const_name(nm, size, states, ARRAY_SIZE(states), state);
}

struct sock_diag_greq {
	u8 family;
	u8 protocol;
};

struct sock_diag_req {
	struct nlmsghdr hdr;
	union {
		struct unix_diag_req u;
		struct inet_diag_req_v2 i;
		//struct packet_diag_req p;
		//struct netlink_diag_req n;
		struct sock_diag_greq g;
	} r;
};

static int dump_bound_dev(int sk, struct sk_opts_entry *soe)
{
	int ret;
	char dev[IFNAMSIZ];
	socklen_t len = sizeof(dev);

	ret = getsockopt(sk, SOL_SOCKET, SO_BINDTODEVICE, &dev, &len);
	if (ret) {
		pr_perror("Can't get bound dev");
		return ret;
	}

	if (len == 0)
		return 0;

	soe->so_bound_dev = xmalloc(len);
	if (!soe->so_bound_dev)
		return -1;
	strcpy(soe->so_bound_dev, dev);
	return 0;
}

static int restore_bound_dev(int sk, struct sk_opts_entry *soe)
{
	char *n = soe->so_bound_dev;

	if (!n)
		return 0;

	return do_restore_opt(sk, SOL_SOCKET, SO_BINDTODEVICE, n, strlen(n));
}

/*
 * Protobuf handles le/be himself, but the sock_filter is not just u64,
 * it's a structure and we have to preserve the fields order to be able
 * to move socket image across architectures.
 */

static void encode_filter(struct sock_filter *f, u64 *img, int n)
{
	int i;

	BUILD_BUG_ON(sizeof(*f) != sizeof(*img));

	for (i = 0; i < n; i++)
		img[i] = ((u64)f[i].code << 48) | ((u64)f[i].jt << 40) | ((u64)f[i].jf << 32) | ((u64)f[i].k << 0);
}

static void decode_filter(u64 *img, struct sock_filter *f, int n)
{
	int i;

	for (i = 0; i < n; i++) {
		f[i].code = img[i] >> 48;
		f[i].jt = img[i] >> 40;
		f[i].jf = img[i] >> 32;
		f[i].k = img[i] >> 0;
	}
}

static int dump_socket_filter(int sk, struct sk_opts_entry *soe)
{
	socklen_t len = 0;
	int ret;
	struct sock_filter *flt;

	ret = getsockopt(sk, SOL_SOCKET, SO_GET_FILTER, NULL, &len);
	if (ret) {
		pr_perror("Can't get socket filter len");
		return ret;
	}

	if (!len)
		return 0;

	flt = xmalloc(len * sizeof(*flt));
	if (!flt)
		return -1;

	ret = getsockopt(sk, SOL_SOCKET, SO_GET_FILTER, flt, &len);
	if (ret) {
		pr_perror("Can't get socket filter");
		xfree(flt);
		return ret;
	}

	soe->so_filter = xmalloc(len * sizeof(*soe->so_filter));
	if (!soe->so_filter) {
		xfree(flt);
		return -1;
	}

	encode_filter(flt, soe->so_filter, len);
	soe->n_so_filter = len;
	xfree(flt);
	return 0;
}

static int restore_socket_filter(int sk, struct sk_opts_entry *soe)
{
	int ret;
	struct sock_fprog sfp;

	if (!soe->n_so_filter)
		return 0;

	sfp.len = soe->n_so_filter;
	sfp.filter = xmalloc(sfp.len * sizeof(struct sock_filter));
	if (!sfp.filter)
		return -1;

	decode_filter(soe->so_filter, sfp.filter, sfp.len);
	ret = restore_opt(sk, SOL_SOCKET, SO_ATTACH_FILTER, &sfp);
	if (ret)
		pr_err("Can't restore filter\n");

	xfree(sfp.filter);

	return ret;
}

static struct socket_desc *sockets[SK_HASH_SIZE];

struct socket_desc *lookup_socket_ino(unsigned int ino)
{
	struct socket_desc *sd;

	for (sd = sockets[ino % SK_HASH_SIZE]; sd; sd = sd->next) {
		if (sd->ino == ino) {
			return sd;
		}
	}

	return NULL;
}

int sk_collect_one(unsigned ino, int family, struct socket_desc *d, struct ns_id *ns)
{
	struct socket_desc **chain;

	d->ino = ino;
	d->family = family;

	chain = &sockets[ino % SK_HASH_SIZE];
	d->next = *chain;
	*chain = d;

	return 0;
}

static int inet_receive_one(struct nlmsghdr *h, struct ns_id *ns, void *arg)
{
	struct inet_diag_req_v2 *i = arg;
	int type;

	switch (i->sdiag_protocol) {
	case IPPROTO_TCP:
		type = SOCK_STREAM;
		break;
	case IPPROTO_UDP:
	case IPPROTO_UDPLITE:
		type = SOCK_DGRAM;
		break;
	case IPPROTO_RAW:
		type = SOCK_RAW;
		break;
	default:
		return -1;
	}

	return inet_collect_one(h, i->sdiag_family, type, ns);
}

static int do_collect_req(int nl, struct sock_diag_req *req, int size,
			  int (*receive_callback)(struct nlmsghdr *h, struct ns_id *ns, void *),
			  int (*error_callback)(int err, struct ns_id *ns, void *), struct ns_id *ns, void *arg)
{
	int tmp = do_rtnl_req(nl, req, size, receive_callback, error_callback, ns, arg);
	return tmp;
}

static int collect_err(int err, struct ns_id *ns, void *arg)
{
	struct sock_diag_greq *gr = arg;
	char family[32], proto[32];
	char msg[256];

	snprintf(msg, sizeof(msg), "Sockects collect procedure family %s proto %s",
		 socket_family_name(gr->family, family, sizeof(family)),
		 socket_proto_name(gr->protocol, proto, sizeof(proto)));

	/*
	 * If module is not compiled or unloaded,
	 * we should simply pass error up to a caller
	 * which then warn a user.
	 */
	if (err == -ENOENT) {
		pr_debug("%s: %d\n", msg, err);
		/*
		 * Unlike other modules RAW sockets are
		 * always optional and not commonly used.
		 * Currently we warn user about lack of
		 * a particular module support in "check"
		 * procedure. Thus don't fail on lack of
		 * RAW diags in a regular dump. If we meet
		 * a raw socket we will simply fail on dump
		 * procedure because it won't be resolved.
		 */
		if (gr->protocol == IPPROTO_RAW)
			return 0;
		return -ENOENT;
	}

	/*
	 * Diag modules such as unix, packet, netlink
	 * may return EINVAL on older kernels.
	 */
	if (err == -EINVAL) {
		if (gr->family == AF_UNIX || gr->family == AF_PACKET || gr->family == AF_NETLINK) {
			pr_debug("%s: %d\n", msg, err);
			return -EINVAL;
		}
	}

	/*
	 * Rest is more serious, just print enough information.
	 * In case if everything is OK -- point as well.
	 */
	if (!err)
		pr_info("%s: OK\n", msg);
	else
		pr_err("%s: %d: %s\n", msg, err, strerror(-err));

	return err;
}

int get_netns_fd(pid_t pid)
{
	char buf[PROC_PATH_MAX];
	int ns;

	sprintf(buf, "/proc/%d/ns/net", pid);
	ns = open(buf, O_RDONLY);
	if (ns < 0) {
		pr_perror("open net ns for %d failed", pid);
		return -1;
	}
	return ns;
}

int switch_netns(int netns_fd)
{
	if (setns(netns_fd, CLONE_NEWNET)) {
		pr_perror("setup net ns failed");
		return -1;
	}
	return 0;
}

int collect_sockets(void *dummy)
{
	int err = 0, tmp;
	int nl;
	struct sock_diag_req req;

	if (switch_netns(udat.tpid_netns_fd)) {
		pr_err("switch to template process netns failed\n");
		return -1;
	}

	nl = socket(PF_NETLINK, SOCK_RAW, NETLINK_SOCK_DIAG);
	if (nl < 0) {
		pr_perror("open socket diag failed");
		return -1;
	}

	if (switch_netns(udat.host_netns_fd)) {
		pr_err("switch to host netns failed\n");
		return -1;
	}

	memset(&req, 0, sizeof(req));
	req.hdr.nlmsg_len = sizeof(req);
	req.hdr.nlmsg_type = SOCK_DIAG_BY_FAMILY;
	req.hdr.nlmsg_flags = NLM_F_DUMP | NLM_F_REQUEST;
	req.hdr.nlmsg_seq = CR_NLMSG_SEQ;

	/* Collect UNIX sockets */
	req.r.u.sdiag_family = AF_UNIX;
	req.r.u.udiag_states = -1; /* All */
	req.r.u.udiag_show = UDIAG_SHOW_NAME | UDIAG_SHOW_VFS | UDIAG_SHOW_PEER | UDIAG_SHOW_RQLEN;
	tmp = do_collect_req(nl, &req, sizeof(req), unix_receive_one, collect_err, NULL, &req.r.u);
	if (tmp)
		err = tmp;

	/* Collect IPv4 TCP sockets */
	req.r.i.sdiag_family = AF_INET;
	req.r.i.sdiag_protocol = IPPROTO_TCP;
	req.r.i.idiag_ext = 0;
	/*
	 * Only listening and established sockets supported by tcp_diag yet. However,
	 * dumping established sockets takes much longer time (~1.7 ms). More details
	 * please refer kernel code inet_diag_dump_icsk() and tcp_hashinfo->ehash_mask.
	 * We only collect listening sockets here, and other sockets will be collected
	 * at sk-inet dump callback. As a result, it's more easier to implement parallel
	 * optimization
	 */
	req.r.i.idiag_states = (1 << TCP_LISTEN);
	tmp = do_collect_req(nl, &req, sizeof(req), inet_receive_one, collect_err, NULL, &req.r.i);
	if (tmp)
		err = tmp;

	/* Collect IPv4 UDP sockets */
	req.r.i.sdiag_family = AF_INET;
	req.r.i.sdiag_protocol = IPPROTO_UDP;
	req.r.i.idiag_ext = 0;
	req.r.i.idiag_states = -1; /* All */
	tmp = do_collect_req(nl, &req, sizeof(req), inet_receive_one, collect_err, NULL, &req.r.i);
	if (tmp)
		err = tmp;

	/* Collect IPv6 TCP sockets */
	req.r.i.sdiag_family = AF_INET6;
	req.r.i.sdiag_protocol = IPPROTO_TCP;
	req.r.i.idiag_ext = 0;
	/* Just like IPv4, only collect listening sockets */
	req.r.i.idiag_states = (1 << TCP_LISTEN);
	tmp = do_collect_req(nl, &req, sizeof(req), inet_receive_one, collect_err, NULL, &req.r.i);
	if (tmp)
		err = tmp;

	/* Collect IPv6 UDP sockets */
	req.r.i.sdiag_family = AF_INET6;
	req.r.i.sdiag_protocol = IPPROTO_UDP;
	req.r.i.idiag_ext = 0;
	req.r.i.idiag_states = -1; /* All */
	tmp = do_collect_req(nl, &req, sizeof(req), inet_receive_one, collect_err, NULL, &req.r.i);
	if (tmp)
		err = tmp;

	/* don't need anymore */
	close(nl);

	return err;
}

int do_restore_opt(int sk, int level, int name, void *val, int len)
{
	if (setsockopt(sk, level, name, val, len) < 0) {
		pr_perror("Can't set %d:%d (len %d)", level, name, len);
		return -1;
	}

	return 0;
}

/*
 * Set sizes of buffers to maximum and prevent blocking
 * Caller of this fn should call other socket restoring
 * routines to drop the non-blocking and set proper send
 * and receive buffers.
 */
int restore_prepare_socket(int sk)
{
	int flags;
	/* In kernel a bufsize has type int and a value is doubled. */
	u32 maxbuf[2] = { INT_MAX / 2, INT_MAX / 2 };

	if (restore_opt(sk, SOL_SOCKET, SO_SNDBUFFORCE, &maxbuf[0]))
		return -1;
	if (restore_opt(sk, SOL_SOCKET, SO_RCVBUFFORCE, &maxbuf[1]))
		return -1;

	/* Prevent blocking on restore */
	flags = fcntl(sk, F_GETFL, 0);
	if (flags == -1) {
		pr_perror("Unable to get flags for %d", sk);
		return -1;
	}
	if (fcntl(sk, F_SETFL, flags | O_NONBLOCK)) {
		pr_perror("Unable to set O_NONBLOCK for %d", sk);
		return -1;
	}

	return 0;
}

int restore_socket_opts(int sk, struct sk_opts_entry *soe)
{
	int ret = 0, val = 1;
	struct timeval tv;
	struct linger so_linger;
	/* In kernel a bufsize value is doubled. */
	u32 bufs[2] = { soe->so_sndbuf / 2, soe->so_rcvbuf / 2 };

	pr_info("%d restore sndbuf %d rcv buf %d\n", sk, soe->so_sndbuf, soe->so_rcvbuf);

	/* setsockopt() multiplies the input values by 2 */
	ret |= restore_opt(sk, SOL_SOCKET, SO_SNDBUF, &soe->so_sndbuf);
	ret |= restore_opt(sk, SOL_SOCKET, SO_RCVBUF, &soe->so_rcvbuf);


	if (soe->has_so_priority) {
		pr_debug("\trestore priority %d for socket\n", soe->so_priority);
		ret |= restore_opt(sk, SOL_SOCKET, SO_PRIORITY, &soe->so_priority);
	}
	if (soe->has_so_rcvlowat) {
		pr_debug("\trestore rcvlowat %d for socket\n", soe->so_rcvlowat);
		ret |= restore_opt(sk, SOL_SOCKET, SO_RCVLOWAT, &soe->so_rcvlowat);
	}
	if (soe->has_so_mark) {
		pr_debug("\trestore mark %d for socket\n", soe->so_mark);
		ret |= restore_opt(sk, SOL_SOCKET, SO_MARK, &soe->so_mark);
	}
	if (soe->has_so_passcred && soe->so_passcred) {
		pr_debug("\tset passcred for socket\n");
		ret |= restore_opt(sk, SOL_SOCKET, SO_PASSCRED, &val);
	}
	if (soe->has_so_passsec && soe->so_passsec) {
		pr_debug("\tset passsec for socket\n");
		ret |= restore_opt(sk, SOL_SOCKET, SO_PASSSEC, &val);
	}
	if (soe->has_so_dontroute && soe->so_dontroute) {
		pr_debug("\tset dontroute for socket\n");
		ret |= restore_opt(sk, SOL_SOCKET, SO_DONTROUTE, &val);
	}
	if (soe->has_so_no_check && soe->so_no_check) {
		pr_debug("\tset no_check for socket\n");
		ret |= restore_opt(sk, SOL_SOCKET, SO_NO_CHECK, &val);
	}
	if (soe->has_so_broadcast && soe->so_broadcast) {
		pr_debug("\tset broadcast for socket\n");
		ret |= restore_opt(sk, SOL_SOCKET, SO_BROADCAST, &val);
	}
	if (soe->has_so_oobinline && soe->so_oobinline) {
		pr_debug("\tset oobinline for socket\n");
		ret |= restore_opt(sk, SOL_SOCKET, SO_OOBINLINE, &val);
	}
	if (soe->has_so_linger) {
		pr_debug("\tset so_linger for socket\n");
		so_linger.l_onoff = true;
		so_linger.l_linger = soe->so_linger;
		ret |= restore_opt(sk, SOL_SOCKET, SO_LINGER, &so_linger);
	}
	if (soe->has_so_keepalive && soe->so_keepalive) {
		pr_debug("\tset keepalive for socket\n");
		ret |= restore_opt(sk, SOL_SOCKET, SO_KEEPALIVE, &val);
	}
	if (soe->has_tcp_keepcnt) {
		pr_debug("\tset keepcnt for socket\n");
		ret |= restore_opt(sk, SOL_TCP, TCP_KEEPCNT, &soe->tcp_keepcnt);
	}
	if (soe->has_tcp_keepidle) {
		pr_debug("\tset keepidle for socket\n");
		ret |= restore_opt(sk, SOL_TCP, TCP_KEEPIDLE, &soe->tcp_keepidle);
	}
	if (soe->has_tcp_keepintvl) {
		pr_debug("\tset keepintvl for socket\n");
		ret |= restore_opt(sk, SOL_TCP, TCP_KEEPINTVL, &soe->tcp_keepintvl);
	}

	tv.tv_sec = soe->so_snd_tmo_sec;
	tv.tv_usec = soe->so_snd_tmo_usec;
	ret |= restore_opt(sk, SOL_SOCKET, SO_SNDTIMEO, &tv);

	tv.tv_sec = soe->so_rcv_tmo_sec;
	tv.tv_usec = soe->so_rcv_tmo_usec;
	ret |= restore_opt(sk, SOL_SOCKET, SO_RCVTIMEO, &tv);

	ret |= restore_bound_dev(sk, soe);
	ret |= restore_socket_filter(sk, soe);

	/* The restore of SO_REUSEADDR depends on type of socket */

	return ret;
}

int do_dump_opt(int sk, int level, int name, void *val, int len)
{
	socklen_t aux = len;

	if (getsockopt(sk, level, name, val, &aux) < 0) {
		pr_perror("Can't get %d:%d opt", level, name);
		return -1;
	}

	if (aux != len) {
		pr_err("Len mismatch on %d:%d : %d, want %d\n", level, name, aux, len);
		return -1;
	}

	return 0;
}

int dump_socket_opts(int sk, struct sk_opts_entry *soe)
{
	int ret = 0, val;
	struct timeval tv;
	struct linger so_linger = { 0, 0 };

	ret |= dump_opt(sk, SOL_SOCKET, SO_SNDBUF, &soe->so_sndbuf);
	ret |= dump_opt(sk, SOL_SOCKET, SO_RCVBUF, &soe->so_rcvbuf);
	soe->has_so_priority = true;
	ret |= dump_opt(sk, SOL_SOCKET, SO_PRIORITY, &soe->so_priority);
	soe->has_so_rcvlowat = true;
	ret |= dump_opt(sk, SOL_SOCKET, SO_RCVLOWAT, &soe->so_rcvlowat);
	soe->has_so_mark = true;
	ret |= dump_opt(sk, SOL_SOCKET, SO_MARK, &soe->so_mark);

	ret |= dump_opt(sk, SOL_SOCKET, SO_SNDTIMEO, &tv);
	soe->so_snd_tmo_sec = tv.tv_sec;
	soe->so_snd_tmo_usec = tv.tv_usec;

	ret |= dump_opt(sk, SOL_SOCKET, SO_RCVTIMEO, &tv);
	soe->so_rcv_tmo_sec = tv.tv_sec;
	soe->so_rcv_tmo_usec = tv.tv_usec;

	ret |= dump_opt(sk, SOL_SOCKET, SO_REUSEADDR, &val);
	soe->reuseaddr = val ? true : false;
	soe->has_reuseaddr = true;

	ret |= dump_opt(sk, SOL_SOCKET, SO_REUSEPORT, &val);
	soe->so_reuseport = val ? true : false;
	soe->has_so_reuseport = true;

	ret |= dump_opt(sk, SOL_SOCKET, SO_PASSCRED, &val);
	soe->has_so_passcred = true;
	soe->so_passcred = val ? true : false;

	ret |= dump_opt(sk, SOL_SOCKET, SO_PASSSEC, &val);
	soe->has_so_passsec = true;
	soe->so_passsec = val ? true : false;

	ret |= dump_opt(sk, SOL_SOCKET, SO_DONTROUTE, &val);
	soe->has_so_dontroute = true;
	soe->so_dontroute = val ? true : false;

	ret |= dump_opt(sk, SOL_SOCKET, SO_NO_CHECK, &val);
	soe->has_so_no_check = true;
	soe->so_no_check = val ? true : false;

	ret |= dump_opt(sk, SOL_SOCKET, SO_BROADCAST, &val);
	soe->has_so_broadcast = true;
	soe->so_broadcast = val ? true : false;

	ret |= dump_opt(sk, SOL_SOCKET, SO_KEEPALIVE, &val);
	soe->has_so_keepalive = true;
	soe->so_keepalive = val ? true : false;

	ret |= dump_opt(sk, SOL_SOCKET, SO_OOBINLINE, &val);
	soe->has_so_oobinline = true;
	soe->so_oobinline = val ? true : false;

	ret |= dump_opt(sk, SOL_SOCKET, SO_LINGER, &so_linger);
	if (so_linger.l_onoff) {
		soe->has_so_linger = true;
		soe->so_linger = so_linger.l_linger;
	}

	ret |= dump_bound_dev(sk, soe);
	ret |= dump_socket_filter(sk, soe);

	return ret;
}

int get_local_ip(u32 *addr)
{
	int sd;
	struct sockaddr_in *sin;
	struct ifconf ifc;
	struct ifreq *ifr;
	char buf[256];
	int count, i;
	int found = 0;

	sd = socket(AF_INET, SOCK_DGRAM, 0);
	if (sd == -1) {
		pr_perror("socket error: %s", strerror(errno));
		return -1;
	}

	ifc.ifc_len = sizeof(buf);
	ifc.ifc_buf = buf;
	if (ioctl(sd, SIOCGIFCONF, &ifc) == -1) {
		pr_perror("failed to get interface list");
		close(sd);
		return -1;
	}

	ifr = ifc.ifc_req;
	count = ifc.ifc_len / sizeof(struct ifreq);
	for (i = 0; i < count; i++) {
		/* Only consider eth0 IP now */
		if (memcmp(ifr[i].ifr_name, "eth0", 4))
			continue;

		if (ioctl(sd, SIOCGIFADDR, &ifr[i]) == -1) {
			pr_perror("failed to get IP address: %s", strerror(errno));
			close(sd);
			return -1;
		}

		sin = (struct sockaddr_in *)&ifr[i].ifr_addr;
		memcpy(addr, &(sin->sin_addr.s_addr), sizeof(addr));
		pr_info("find IP %s\n", inet_ntoa(sin->sin_addr));
		found = 1;
		break;
	}

	/* make addr invalid to avoid false judgement */
	if (!found)
		addr[0] = -1;

	close(sd);

	return 0;
}

int find_container_ip()
{
	int ret = 0;

	/* find template container IP */
        ret |= switch_netns(udat.tpid_netns_fd);
        ret |= get_local_ip((u32 *)&udat.tpid_addr_ip);

	/* find forked container IP */
        ret |= switch_netns(udat.netns_fd);
        ret |= get_local_ip((u32 *)&udat.addr_ip);

	/* switch to host netns */
        ret |= switch_netns(udat.host_netns_fd);

	return ret;
}
