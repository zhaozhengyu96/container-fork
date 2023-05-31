#include <sys/types.h>
#include <sys/socket.h>
#include <linux/netlink.h>
#include <linux/rtnetlink.h>
#include <netinet/udp.h>
#include <libnl3/netlink/msg.h>
#include <net/if.h>
#include <sys/mman.h>
#include <unistd.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <string.h>
#include <stdlib.h>
#include <linux/icmp.h>
#include <linux/icmpv6.h>
#include <poll.h>

#include "pr.h"
#include "common/xmalloc.h"
#include "common/list.h"
#include "common/bug.h"
#include "common/err.h"
#include "../../../soccr/soccr.h"
#include "libnetlink.h"
#include "inet_diag.h"
#include "files.h"
#include "sockets.h"
#include "sk-inet.h"
#include "int.h"
#include "spy.h"

#undef LOG_PREFIX
#define LOG_PREFIX "inet: "

#define INET_ADDR_LEN 48 /* max of INET_ADDRSTRLEN and INET6_ADDRSTRLEN */

#define PB_ALEN_INET  1
#define PB_ALEN_INET6 4
#define pb_repeated_size(__obj, __member) ((size_t)(sizeof(*(__obj)->__member) * (__obj)->n_##__member))

extern const char *tcp_state_name(unsigned int state, char *nm, size_t size);
extern const char *socket_type_name(unsigned int type, char *nm, size_t size);
extern const char *socket_family_name(unsigned int family, char *nm, size_t size);
extern const char *socket_proto_name(unsigned int proto, char *nm, size_t size);

#define __tcp_state_name(state, a)      tcp_state_name(state, a, sizeof(a))
#define __socket_type_name(type, a)     socket_type_name(type, a, sizeof(a))
#define __socket_family_name(family, a) socket_family_name(family, a, sizeof(a))
#define __socket_proto_name(proto, a)   socket_proto_name(proto, a, sizeof(a))

#define __socket_info_helper(__h, __v)                \
	({                                            \
	 char *__nm = alloca(32);              \
	 const char *__r = __h(__v, __nm, 32); \
	 __r;                                  \
	 })

#define ___tcp_state_name(state)      __socket_info_helper(tcp_state_name, state)
#define ___socket_type_name(type)     __socket_info_helper(socket_type_name, type)
#define ___socket_family_name(family) __socket_info_helper(socket_family_name, family)
#define ___socket_proto_name(proto)   __socket_info_helper(socket_proto_name, proto)

static void show_one_inet(const char *act, const struct inet_sk_desc *sk)
{
	char src_addr[INET_ADDR_LEN] = "<unknown>";

	if (inet_ntop(sk->sd.family, (void *)sk->src_addr, src_addr, INET_ADDR_LEN) == NULL) {
		pr_perror("Failed to translate address");
	}

	pr_debug("\t%s: ino %#8x family %-10s type %-14s port %8d "
		 "state %-16s src_addr %s\n",
		 act, sk->sd.ino, ___socket_family_name(sk->sd.family), ___socket_type_name(sk->type), sk->src_port,
		 ___tcp_state_name(sk->state), src_addr);
}

int inet_collect_one(struct nlmsghdr *h, int family, int type, struct ns_id *ns)
{
	struct inet_sk_desc *d;
	struct inet_diag_msg *m = NLMSG_DATA(h);
	struct nlattr *tb[INET_DIAG_MAX + 1];
	int ret;

	nlmsg_parse(h, sizeof(struct inet_diag_msg), tb, INET_DIAG_MAX, NULL);

	d = xzalloc(sizeof(*d));
	if (!d)
		return -1;

	d->type = type;
	d->src_port = ntohs(m->id.idiag_sport);
	d->dst_port = ntohs(m->id.idiag_dport);
	d->state = m->idiag_state;
	d->rqlen = m->idiag_rqueue;
	d->wqlen = m->idiag_wqueue;
	memcpy(d->src_addr, m->id.idiag_src, sizeof(u32) * 4);
	memcpy(d->dst_addr, m->id.idiag_dst, sizeof(u32) * 4);

	if (tb[INET_DIAG_SHUTDOWN])
		d->shutdown = nla_get_u8(tb[INET_DIAG_SHUTDOWN]);
	else
		pr_err_once("Can't check shutdown state of inet socket\n");

	ret = sk_collect_one(m->idiag_inode, family, &d->sd, ns);

	show_one_inet("Collected", d);

	return ret;
}

#define FD_HASH_SIZE 512
extern struct hlist_head fd_desc_hash[];

static struct fd_desc *find_udp_peer(struct inet_sk_desc *sk)
{
	/* TODO support udp peer */
	return NULL;
}

static struct fd_desc *find_tcp_peer(struct inet_sk_desc *sk)
{
	struct inet_sk_desc *p;
	struct fd_desc *d;
	int i;

	/*
	 * FIXME: This codes are inspired by lsof get_tcpudp()
	 * and have not been verified.
	 */
	if (sk->state != TCP_ESTABLISHED)
		return NULL;

	for (i = 0; i < FD_HASH_SIZE; i++) {
		hlist_for_each_entry(d, &fd_desc_hash[i], hash) {
			if (d->fd_type == FD_TYPES__INETSK) {
				p = (struct inet_sk_desc *)lookup_socket_ino(d->stat.st_ino, sk->sd.family);
				if (p == NULL)
					continue;
				if (p->state == TCP_ESTABLISHED &&
				    !memcmp(p->src_addr, sk->dst_addr, sizeof(u32) * 4) &&
				    p->src_port == sk->dst_port)
					return d;
			}
		}
	}
	return NULL;
}

struct fd_desc *find_inet_peer(struct fd_desc *fd_desc)
{
	int family;
	struct inet_sk_desc *sk;

	/*
	 * TODO: Like do_dump_one_inet_fd(), we need a better
	 * way for find inet family.
	 */
	family = lookup_socket_family(fd_desc->stat.st_ino);
	if (family != AF_INET && family != AF_INET6)
		return NULL;
	sk = (struct inet_sk_desc *)lookup_socket_ino(fd_desc->stat.st_ino, family);
	if (sk == NULL)
		return NULL;

	/* SOCK_RAW is not supported */
	if (sk->type == SOCK_RAW)
		return NULL;
	if (sk->type == SOCK_DGRAM)
		return find_udp_peer(sk);
	if (sk->type == SOCK_STREAM)
		return find_tcp_peer(sk);
	return NULL;
}

static int can_dump_ipproto(unsigned int ino, int proto, int type)
{
	/* Don't support to dump SOCK_RAW */
	if (type == SOCK_RAW)
		return 0;

	/* Make sure it's a proto we support */
	switch (proto) {
	case IPPROTO_IP:
	case IPPROTO_TCP:
	case IPPROTO_UDP:
	case IPPROTO_UDPLITE:
		break;
	default:
		pr_err("Unsupported proto %d for socket %x\n", proto, ino);
		return 0;
	}

	return 1;
}

static int can_dump_inet_sk(const struct inet_sk_desc *sk)
{
	BUG_ON((sk->sd.family != AF_INET) && (sk->sd.family != AF_INET6));

	/*
	 * https://manpages.courier-mta.org/htmlman7/sock_diag.7.html
	 *
	 * idiag_rqueue:
	 * For listening sockets: the number of pending connections.
	 * For other sockets: the amount of data in the incoming queue.
	 *
	 * idiag_wqueue:
	 * For listening sockets: the backlog length.
	 * For other sockets: the amount of memory available for sending.
	 */
	if (sk->type == SOCK_DGRAM) {
		if (sk->wqlen || sk->rqlen) {
			pr_warn("Read or write queue of the %x socket isn't empty\n", sk->sd.ino);
			return 0;
		} else {
			return 1;
		}
	}

	if (sk->type != SOCK_STREAM) {
		pr_err("Can't dump %d inet socket %x. "
		       "Only stream, dgram are supported.\n",
		       sk->type, sk->sd.ino);
		return 0;
	}

	switch (sk->state) {
	case TCP_LISTEN:
		if (sk->rqlen != 0) {
			pr_err("In-flight connection (l) for %x\n", sk->sd.ino);
			return 0;
		}
		break;
	case TCP_ESTABLISHED:
		break;
	case TCP_FIN_WAIT2:
	case TCP_FIN_WAIT1:
	case TCP_CLOSE_WAIT:
	case TCP_LAST_ACK:
	case TCP_CLOSING:
	case TCP_SYN_SENT:
	case TCP_CLOSE:
		pr_err("Half connected TCP socket.\n");
		return 0;
	default:
		pr_err("Unknown inet socket %x state %d\n", sk->sd.ino, sk->state);
		return 0;
	}

	return 1;
}

static int dump_ip_opts(int sk, int family, int type, int proto, struct ip_opts_entry *ioe)
{
	int ret = 0;

	/* Due to kernel code we can use SOL_IP instead of SOL_IPV6 */
	ret |= dump_opt(sk, SOL_IP, IP_FREEBIND, &ioe->freebind);
	ioe->has_freebind = ioe->freebind;

	return ret;
}

/* Stolen from the kernel's __ipv6_addr_type/__ipv6_addr_needs_scopeid;
 * link local and (multicast + loopback + linklocal) addrs require a
 * scope id.
 */
#define IPV6_ADDR_SCOPE_NODELOCAL 0x01
#define IPV6_ADDR_SCOPE_LINKLOCAL 0x02
static bool needs_scope_id(uint32_t *src_addr)
{
	if ((src_addr[0] & htonl(0xFF00000)) == htonl(0xFF000000)) {
		if (src_addr[1] & (IPV6_ADDR_SCOPE_LINKLOCAL | IPV6_ADDR_SCOPE_NODELOCAL))
			return true;
	}

	if ((src_addr[0] & htonl(0xFFC00000)) == htonl(0xFE800000))
		return true;

	return false;
}

static int do_dump_one_inet_fd(int lfd, struct fd_desc *p, int family)
{
	struct inet_sk_desc *sk;
	struct inet_sk_info *ii;
	struct inet_sk_entry *ie;
	struct ip_opts_entry *ipopts;
	struct sk_opts_entry *skopts;
	int ret = -1, err = -1, proto, aux, type;

	ii = container_of(p, struct inet_sk_info, d);
	ie = &ii->ie;
	ipopts = &ie->ip_opts;
	skopts = &ie->opts;

	ret = do_dump_opt(lfd, SOL_SOCKET, SO_PROTOCOL, &proto, sizeof(proto));
	if (ret)
		goto err;

	if (do_dump_opt(lfd, SOL_SOCKET, SO_TYPE, &type, sizeof(type)))
		goto err;

	if (!can_dump_ipproto(p->stat.st_ino, proto, type))
		goto err;

	sk = (struct inet_sk_desc *)lookup_socket_ino(p->stat.st_ino, family);
	if (IS_ERR(sk) || !sk)
		goto err;

	switch (proto) {
	case IPPROTO_UDP:
	case IPPROTO_UDPLITE:
		if (dump_opt(lfd, SOL_UDP, UDP_CORK, &aux))
			return -1;
		if (aux) {
			/*
			 * FIXME: it is possible to dump a corked socket with
			 * the empty send queue.
			 */
			pr_err("Can't dump corked dgram socket %x\n", sk->sd.ino);
			goto err;
		}
		break;
	}

	if (!can_dump_inet_sk(sk))
		goto err;

	ie->ino = sk->sd.ino;
	ie->family = family;
	ie->proto = proto;
	ie->type = sk->type;
	ie->src_port = sk->src_port;
	ie->dst_port = sk->dst_port;
	ie->backlog = sk->wqlen;
	ie->flags = p->flags;

	ie->n_src_addr = PB_ALEN_INET;
	ie->n_dst_addr = PB_ALEN_INET;
	if (ie->family == AF_INET6) {
		int val;
		char device[IFNAMSIZ];
		socklen_t len = sizeof(device);

		ie->n_src_addr = PB_ALEN_INET6;
		ie->n_dst_addr = PB_ALEN_INET6;

		ret = dump_opt(lfd, SOL_IPV6, IPV6_V6ONLY, &val);
		if (ret < 0)
			goto err;

		ie->v6only = val ? true : false;
		ie->has_v6only = true;

		/* ifindex only matters on source ports for bind, so let's
		 * find only that ifindex. */
		if (sk->src_port && needs_scope_id(sk->src_addr)) {
			if (getsockopt(lfd, SOL_SOCKET, SO_BINDTODEVICE, device, &len) < 0) {
				pr_perror("can't get ifname");
				goto err;
			}

			if (len > 0) {
				ie->ifname = xstrdup(device);
				if (!ie->ifname)
					goto err;
			} else {
				pr_err("couldn't find ifname for %d, can't bind\n", p->id);
				goto err;
			}
		}
	}

	memcpy(ie->src_addr, sk->src_addr, pb_repeated_size(ie, src_addr));
	memcpy(ie->dst_addr, sk->dst_addr, pb_repeated_size(ie, dst_addr));

	if (dump_ip_opts(lfd, family, type, proto, ipopts))
		goto err;

	if (dump_socket_opts(lfd, skopts))
		goto err;

	pr_info("Dumping inet socket at %d\n", p->fd);
	show_one_inet("Dumping", sk);

	switch (proto) {
	case IPPROTO_TCP:
		err = dump_one_tcp(lfd, sk, skopts);
		break;
	case IPPROTO_UDP:
	case IPPROTO_UDPLITE:
		/* Fallthrough! */
	default:
		err = 0;
		break;
	}

	ie->state = sk->state;
err:
	return err;
}

static int dump_one_inet_fd(int lfd, struct fd_desc *d)
{
	return do_dump_one_inet_fd(lfd, d, PF_INET);
}

static int dump_one_inet6_fd(int lfd, struct fd_desc *d)
{
	return do_dump_one_inet_fd(lfd, d, PF_INET6);
}

static inline int tcp_connection(struct inet_sk_entry *ie)
{
	return (ie->proto == IPPROTO_TCP && ie->dst_port);
}

static int inet_validate_address(struct inet_sk_entry *ie)
{
	if ((ie->family == AF_INET) &&
	    /* v0.1 had 4 in ipv4 addr len */
	    (ie->n_src_addr >= PB_ALEN_INET) && (ie->n_dst_addr >= PB_ALEN_INET))
		return 0;

	if ((ie->family == AF_INET6) && (ie->n_src_addr == PB_ALEN_INET6) && (ie->n_dst_addr == PB_ALEN_INET6))
		return 0;

	pr_err("Addr len mismatch f %d ss %zu ds %zu\n", ie->family, pb_repeated_size(ie, src_addr),
	       pb_repeated_size(ie, dst_addr));

	return -1;
}

static int post_open_inet_sk(struct fd_desc *d, int sk)
{
	struct inet_sk_info *ii;
	struct sk_opts_entry *opts;
	int val;

	ii = container_of(d, struct inet_sk_info, d);
	opts = &ii->ie.opts;

	/*
	 * TCP sockets are handled at the last moment
	 * after unlocking connections.
	 */
	if (tcp_connection(&ii->ie)) {
		pr_debug("Schedule %d socket for repair off\n", sk);
		BUG_ON(ii->sk_fd != -1);
		ii->sk_fd = sk;
		return 0;
	}

	/* SO_REUSEADDR is set for all sockets */
	if (opts->reuseaddr && opts->so_reuseport)
		return 0;

	val = opts->reuseaddr;
	if (!val && restore_opt(sk, SOL_SOCKET, SO_REUSEADDR, &val))
		return -1;

	val = opts->so_reuseport;
	if (!val && restore_opt(sk, SOL_SOCKET, SO_REUSEPORT, &val))
		return -1;

	val = opts->so_broadcast;
	if (!val && restore_opt(sk, SOL_SOCKET, SO_BROADCAST, &val))
		return -1;

	val = opts->so_keepalive;
	if (!val && restore_opt(sk, SOL_SOCKET, SO_KEEPALIVE, &val))
		return -1;

	return 0;
}

int restore_ip_opts(int sk, int family, int proto, struct ip_opts_entry *ioe)
{
	int ret = 0;

	if (ioe->has_freebind)
		ret |= restore_opt(sk, SOL_IP, IP_FREEBIND, &ioe->freebind);

	return ret;
}

static int open_inet_sk(struct fd_desc *d, int *new_fd)
{
	struct inet_sk_info *ii;
	struct inet_sk_entry *ie;
	int sk, yes = 1;

	ii = container_of(d, struct inet_sk_info, d);
	ie = &ii->ie;

	if (ie->family != AF_INET && ie->family != AF_INET6) {
		pr_err("Unsupported socket family: %d\n", ie->family);
		return -1;
	}

	if ((ie->type != SOCK_STREAM) && (ie->type != SOCK_DGRAM)) {
		pr_err("Unsupported socket type: %d\n", ie->type);
		return -1;
	}

	if (inet_validate_address(ie))
		return -1;

	if (switch_netns(udat.tpid_netns_fd))
		return -1;

	sk = socket(ie->family, ie->type, ie->proto);
	if (sk < 0) {
		pr_perror("Can't create inet socket");
		return -1;
	}

	if (switch_netns(udat.host_netns_fd))
		return -1;

	if (ie->v6only) {
		if (restore_opt(sk, SOL_IPV6, IPV6_V6ONLY, &yes) == -1)
			goto err;
	}

	/*
	 * Set SO_REUSEADDR, because some sockets can be bound to one addr.
	 * The origin value of SO_REUSEADDR will be restored in post_open.
	 */
	if (restore_opt(sk, SOL_SOCKET, SO_REUSEADDR, &yes))
		goto err;
	if (restore_opt(sk, SOL_SOCKET, SO_REUSEPORT, &yes))
		goto err;

	if (tcp_connection(ie)) {
		/* FIXME: only restore inner tcp connection */
		if (restore_one_tcp(sk, ii)) {
			goto err;
		}

		goto done;
	}

	if (ie->src_port) {
		if (inet_bind(sk, ii))
			goto err;
	}

	/*
	 * Listen sockets are easiest ones -- simply
	 * bind() and listen(), and that's all.
	 */
	if (ie->state == TCP_LISTEN) {
		if (ie->proto != IPPROTO_TCP) {
			pr_err("Wrong socket in listen state %d\n", ie->proto);
			goto err;
		}

		if (listen(sk, ie->backlog) == -1) {
			pr_perror("Can't listen on a socket");
			goto err;
		}
	}

	if (ie->dst_port && inet_connect(sk, ii))
		goto err;
done:
	if (set_fd_flags(sk, ie->flags) < 0)
		goto err;

	if (&ie->ip_opts && restore_ip_opts(sk, ie->family, ie->proto, &ie->ip_opts))
		goto err;

	if (restore_socket_opts(sk, &ie->opts))
		goto err;

	*new_fd = sk;
	d->rebuild_fd = sk;

	return 1;
err:
	close(sk);
	return -1;
}

int restore_sockaddr(union libsoccr_addr *sa, int family, u32 pb_port, u32 *pb_addr, u32 ifindex)
{
	BUILD_BUG_ON(sizeof(sa->v4.sin_addr.s_addr) > PB_ALEN_INET * sizeof(u32));
	BUILD_BUG_ON(sizeof(sa->v6.sin6_addr.s6_addr) > PB_ALEN_INET6 * sizeof(u32));

	memzero(sa, sizeof(*sa));

	if (family == AF_INET) {
		sa->v4.sin_family = AF_INET;
		sa->v4.sin_port = htons(pb_port);
		memcpy(&sa->v4.sin_addr.s_addr, pb_addr, sizeof(sa->v4.sin_addr.s_addr));
		return sizeof(sa->v4);
	}

	if (family == AF_INET6) {
		sa->v6.sin6_family = AF_INET6;
		sa->v6.sin6_port = htons(pb_port);
		memcpy(sa->v6.sin6_addr.s6_addr, pb_addr, sizeof(sa->v6.sin6_addr.s6_addr));

		/* Here although the struct member is called scope_id, the
		 * kernel really wants ifindex. See
		 * /net/ipv6/af_inet6.c:inet6_bind for details.
		 */
		sa->v6.sin6_scope_id = ifindex;
		return sizeof(sa->v6);
	}

	BUG();
	return -1;
}

int inet_bind(int sk, struct inet_sk_info *ii)
{
	bool rst_freebind = false;
	union libsoccr_addr addr;
	int addr_size, ifindex = 0;
	struct inet_sk_entry *ie = &ii->ie;

	if (ie->ifname) {
		ifindex = if_nametoindex(ie->ifname);
		if (!ifindex) {
			pr_err("couldn't find ifindex for %s\n", ie->ifname);
			return -1;
		}
	}

	addr_size = restore_sockaddr(&addr, ie->family, ie->src_port, ie->src_addr, ifindex);

	/*
	 * ipv6 addresses go through a “tentative” phase and
	 * sockets could not be bound to them in this moment
	 * without setting IP_FREEBIND.
	 */
	if (ie->family == AF_INET6 && ie->type != SOCK_RAW) {
		int yes = 1;

		if (restore_opt(sk, SOL_IP, IP_FREEBIND, &yes))
			return -1;

		if (ie->ip_opts.freebind)
			/*
			 * The right value is already set, so
			 * don't need to restore it in restore_ip_opts()
			 */
			ie->ip_opts.has_freebind = false;
		else
			rst_freebind = true;
	}

	if (bind(sk, (struct sockaddr *)&addr, addr_size) == -1) {
		pr_perror("Can't bind inet socket (id %d)", ie->id);
		return -1;
	}

	if (rst_freebind) {
		int no = 0;

		/*
		 * The "no" value is default, so it will not be
		 * restore in restore_ip_opts()
		 */
		if (restore_opt(sk, SOL_IP, IP_FREEBIND, &no))
			return -1;
	}

	return 0;
}

int inet_connect(int sk, struct inet_sk_info *ii)
{
	union libsoccr_addr addr;
	int addr_size;
	struct inet_sk_entry *ie = &(ii->ie);

	addr_size = restore_sockaddr(&addr, ie->family, ie->dst_port, ie->dst_addr, 0);

	if (connect(sk, (struct sockaddr *)&addr, addr_size) == -1) {
		pr_perror("Can't connect inet socket back");
		return -1;
	}

	return 0;
}

const struct fd_ops inet_fd_ops = {
	.size = sizeof(struct inet_sk_info),
	.dump = dump_one_inet_fd,
	.open = open_inet_sk,
};

const struct fd_ops inet6_fd_ops = {
	.size = sizeof(struct inet_sk_info),
	.dump = dump_one_inet6_fd,
	.open = open_inet_sk,
};
