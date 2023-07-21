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

static HLIST_HEAD(inet_sk_list);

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

#define IPV4_2_V6_PREFIX "::ffff:"
#define IPV4_2_V6_PREFIX_LEN 7

static bool is_same_inet_addr(unsigned int family1, unsigned int *addr1,
			      unsigned int family2, unsigned int *addr2)
{
	char ip1[INET_ADDR_LEN] = "<unknown>";
	char ip2[INET_ADDR_LEN] = "<unknown>";
	char *ipv4, *ipv6;

	if (family1 == family2)
		return !memcmp(addr1, addr2, sizeof(u32) * 4);

	if (inet_ntop(family1, (void *)addr1, ip1, INET_ADDR_LEN) == NULL) {
		pr_perror("Failed to translate address");
		return false;
	}

	if (inet_ntop(family2, (void *)addr2, ip2, INET_ADDR_LEN) == NULL) {
		pr_perror("Failed to translate address");
		return false;
	}

	if (family1 == AF_INET6) {
		ipv4 = ip2;
		ipv6 = ip1;
	} else {
		ipv4 = ip1;
		ipv6 = ip2;
	}

	if (strncmp(ipv6, IPV4_2_V6_PREFIX, IPV4_2_V6_PREFIX_LEN))
		return false;

	return !strcmp(ipv6 + IPV4_2_V6_PREFIX_LEN, ipv4);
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
				p = (struct inet_sk_desc *)lookup_socket_ino(d->stat.st_ino);
				if (p == NULL)
					continue;

				if (p->state == TCP_ESTABLISHED &&
				    p->src_port == sk->dst_port &&
				    is_same_inet_addr(p->sd.family, p->src_addr,
						      sk->sd.family, sk->dst_addr))
					return d;
			}
		}
	}
	return NULL;
}

struct fd_desc *find_inet_peer(struct fd_desc *d)
{
	struct inet_sk_desc *sk;

	sk = (struct inet_sk_desc *)lookup_socket_ino(d->stat.st_ino);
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

	if (sk->shutdown) {
		pr_err("Don't support shutdown state for inet socket yet\n");
		return 0;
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
		pr_err("Half connected TCP socket.\n");
		return 0;
	case TCP_CLOSE:
		 /* Trivial case (uncon sk), we just need to create a socket on restore */
		break;
	default:
		pr_err("Unknown inet socket %x state %d\n", sk->sd.ino, sk->state);
		return 0;
	}

	return 1;
}

static int dump_sockaddr(union libsoccr_addr *sa, u32 *pb_port, u32 *pb_addr)
{
	if (sa->sa.sa_family == AF_INET) {
		memcpy(pb_addr, &sa->v4.sin_addr, sizeof(sa->v4.sin_addr));
		*pb_port = ntohs(sa->v4.sin_port);
		return 0;
	}
	if (sa->sa.sa_family == AF_INET6) {
		*pb_port = ntohs(sa->v6.sin6_port);
		memcpy(pb_addr, &sa->v6.sin6_addr, sizeof(sa->v6.sin6_addr));
		return 0;
	}
	return -1;
}

/*
 * There is no direct way to get shutdown state for unconnected sockets,
 * but we can get it indirectly from polling events for a socket.
 */
static int dump_tcp_uncon_shutdown(int lfd, struct inet_sk_desc *sk)
{
	struct pollfd pfd = { .fd = lfd, .events = POLLRDHUP | POLLHUP };

	if (poll(&pfd, 1, 0) != 1) {
		pr_perror("Unable to poll the socket");
		return -1;
	}

	sk->shutdown = 0;

	if ((pfd.revents & POLLHUP) == 0)
		return 0;

	if (pfd.revents & POLLRDHUP)
		sk->shutdown |= SK_SHUTDOWN__READ;

	return 0;
}

static struct inet_sk_desc *gen_uncon_sk(int lfd, const struct fd_desc *d, int proto, int type)
{
	struct inet_sk_desc *sk;
	union libsoccr_addr address;
	socklen_t aux;
	int family;
	int ret;

	sk = xzalloc(sizeof(*sk));
	if (!sk)
		goto err;

	if (dump_opt(lfd, SOL_SOCKET, SO_DOMAIN, &family))
		goto err;

	sk->sd.family = family;
	sk->type = type;

	if (sk->sd.family == AF_INET)
		aux = sizeof(struct sockaddr_in);
	else if (sk->sd.family == AF_INET6)
		aux = sizeof(struct sockaddr_in6);
	else {
		pr_err("Unsupported socket family: %d\n", sk->sd.family);
		goto err;
	}

	ret = getsockopt(lfd, SOL_SOCKET, SO_PEERNAME, &address, &aux);
	if (ret < 0) {
		if (errno != ENOTCONN) {
			pr_perror("Unexpected error returned from unconnected socket");
			goto err;
		}
	} else if (dump_sockaddr(&address, &sk->dst_port, sk->dst_addr))
		goto err;

	ret = getsockname(lfd, &address.sa, &aux);
	if (ret < 0) {
		if (errno != ENOTCONN) {
			pr_perror("Unexpected error returned from unconnected socket");
			goto err;
		}
	} else if (dump_sockaddr(&address, &sk->src_port, sk->src_addr))
		goto err;

	sk->sd.ino = d->stat.st_ino;

	if (type != SOCK_RAW && proto == IPPROTO_TCP) {
		struct {
			__u8 tcpi_state;
			__u8 tcpi_ca_state;
			__u8 tcpi_retransmits;
			__u8 tcpi_probes;
			__u8 tcpi_backoff;
			__u8 tcpi_options;
		} info;

		aux = sizeof(info);
		ret = getsockopt(lfd, SOL_TCP, TCP_INFO, &info, &aux);
		if (ret) {
			pr_perror("Failed to obtain TCP_INFO");
			goto err;
		}

		if (info.tcpi_state != TCP_CLOSE) {
			pr_err("Socket state %d obtained but expected %d\n", info.tcpi_state, TCP_CLOSE);
			goto err;
		}

		sk->wqlen = info.tcpi_backoff;

		if (dump_tcp_uncon_shutdown(lfd, sk))
			goto err;
	}

	sk->state = TCP_CLOSE;

	sk_collect_one(sk->sd.ino, sk->sd.family, &sk->sd, NULL);

	return sk;
err:
	xfree(sk);
	return NULL;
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

static int do_dump_one_inet_fd(int lfd, struct fd_desc *d)
{
	struct inet_sk_desc *sk;
	struct inet_sk_info *ii;
	struct ip_opts_entry *ipopts;
	struct sk_opts_entry *skopts;
	int ret = -1, err = -1, proto, aux, type;

	ii = container_of(d, struct inet_sk_info, d);

	lfd = open_as_lfd(d->pid, d->fd);
	if (lfd < 0) {
		pr_perror("Can't create local fd for inet socket");
		return -1;
	}

	ret = do_dump_opt(lfd, SOL_SOCKET, SO_PROTOCOL, &proto, sizeof(proto));
	if (ret)
		goto err;

	if (do_dump_opt(lfd, SOL_SOCKET, SO_TYPE, &type, sizeof(type)))
		goto err;

	if (!can_dump_ipproto(d->stat.st_ino, proto, type))
		goto err;

	sk = (struct inet_sk_desc *)lookup_socket_ino(d->stat.st_ino);
	if (IS_ERR(sk))
		goto err;
	if (!sk) {
		/* sock_diag can't collect unconnected (not listened yet) tcp sockets */
		sk = gen_uncon_sk(lfd, d, proto, type);
		if (!sk)
			goto err;
	}

	ii->isk = sk;
	ipopts = &sk->ip_opts;
	skopts = &sk->opts;

	switch (proto) {
	case IPPROTO_UDP:
	case IPPROTO_UDPLITE:
		if (dump_opt(lfd, SOL_UDP, UDP_CORK, &aux))
			goto err;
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

	sk->proto = proto;
	sk->backlog = sk->wqlen;
	hlist_add_head(&d->node, &inet_sk_list);

	if (sk->sd.family == AF_INET6) {
		int val;
		char device[IFNAMSIZ];
		socklen_t len = sizeof(device);

		ret = dump_opt(lfd, SOL_IPV6, IPV6_V6ONLY, &val);
		if (ret < 0)
			goto err;

		sk->v6only = val ? true : false;
		sk->has_v6only = true;

		/* ifindex only matters on source ports for bind, so let's
		 * find only that ifindex. */
		if (sk->src_port && needs_scope_id(sk->src_addr)) {
			if (getsockopt(lfd, SOL_SOCKET, SO_BINDTODEVICE, device, &len) < 0) {
				pr_perror("can't get ifname");
				goto err;
			}

			if (len > 0) {
				sk->ifname = xstrdup(device);
				if (!sk->ifname)
					goto err;
			} else {
				pr_err("couldn't find ifname for %d, can't bind\n", d->id);
				goto err;
			}
		}
	}

	if (dump_ip_opts(lfd, sk->sd.family, type, proto, ipopts))
		goto err;

	if (dump_socket_opts(lfd, skopts))
		goto err;

	pr_info("Dumping inet socket at %d\n", d->fd);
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

err:
	close(lfd);
	return err;
}

static int dump_one_inet_fd(int lfd, struct fd_desc *d)
{
	struct fd_desc *p;

	p = find_inet_peer(d);
	if (p) {
		p->peer = d;
		d->peer = p;
	}

	return do_dump_one_inet_fd(lfd, d);
}

static inline int tcp_connection(struct inet_sk_desc *sk)
{
	return (sk->proto == IPPROTO_TCP && sk->dst_port);
}

/*
 * Restore SO_REUSEADDR and SO_REUSEPORT
 */
int post_open_inet_sk(void)
{
	struct fd_desc *d;
	struct inet_sk_info *ii;
	struct sk_opts_entry *opts;
	int val;

	hlist_for_each_entry(d, &inet_sk_list, node) {
		ii = container_of(d, struct inet_sk_info, d);
		opts = &ii->isk->opts;

		/*
		 * Kernel disables sk_reuse when exiting tcp repair mode. So,
		 * restore the original val forcely.
		 */
		val = opts->reuseaddr;
		if (restore_opt(d->rebuild_fd, SOL_SOCKET, SO_REUSEADDR, &val))
			return -1;

		val = opts->so_reuseport;
		if (restore_opt(d->rebuild_fd, SOL_SOCKET, SO_REUSEPORT, &val))
			return -1;
	}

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
	struct inet_sk_desc *isk;
	int sk, yes = 1;
	int outgoing, incoming;

	ii = container_of(d, struct inet_sk_info, d);
	isk = ii->isk;
	outgoing = incoming = 0;

	if (!memcmp(isk->src_addr, udat.tpid_addr_ip, sizeof(u32) * 4)) {
		pr_info("Convert %s ", inet_ntoa(*(struct in_addr *)(udat.tpid_addr_ip)));
		pr_info("to %s\n", inet_ntoa(*(struct in_addr *)(udat.addr_ip)));
		memcpy(isk->src_addr, udat.addr_ip, sizeof(u32) * 4);
		outgoing  = 1;
	}

	if (!memcmp(isk->dst_addr, udat.tpid_addr_ip, sizeof(u32) * 4)) {
		pr_info("Convert %s", inet_ntoa(*(struct in_addr *)(udat.tpid_addr_ip)));
		pr_info("to %s\n", inet_ntoa(*(struct in_addr *)(udat.addr_ip)));
		memcpy(isk->dst_addr, udat.addr_ip, sizeof(u32) * 4);
		incoming = 1;
	}

	if (switch_netns(udat.netns_fd))
		return -1;

	sk = socket(isk->sd.family, isk->type, isk->proto);
	if (sk < 0) {
		pr_perror("Can't create inet socket");
		return -1;
	}

	if (isk->v6only) {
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

	if (tcp_connection(isk) && !incoming && !outgoing) {
		if (restore_one_tcp(sk, ii)) {
			goto err;
		}

		BUG_ON(!d->peer);

		/* if both client & server fd are restored, resume them */
		if (d->peer->rebuild_fd >= 0) {
			struct inet_sk_info *peer;

			peer = container_of(d->peer, struct inet_sk_info, d);
			libsoccr_resume(peer->isk->priv);
			libsoccr_resume(isk->priv);
		}

		goto done;
	}

	if (isk->src_port) {
		if (inet_bind(sk, ii))
			goto err;
	}

	/*
	 * Listen sockets are easiest ones -- simply
	 * bind() and listen(), and that's all.
	 */
	if (isk->state == TCP_LISTEN || incoming) {
		if (isk->proto != IPPROTO_TCP) {
			pr_err("Wrong socket in listen state %d\n", isk->proto);
			goto err;
		}

		if (listen(sk, isk->backlog) == -1) {
			pr_perror("Can't listen on a socket");
			goto err;
		}
	}

	if (isk->dst_port) {
		if (outgoing && !udat.external_tcp)
			goto err;
		if (inet_connect(sk, ii))
			goto err;
	}
done:
	if (set_fd_flags(sk, d->flags) < 0)
		goto err;

	if (&isk->ip_opts && restore_ip_opts(sk, isk->sd.family, isk->proto, &isk->ip_opts))
		goto err;

	if (restore_socket_opts(sk, &isk->opts))
		goto err;

	if (switch_netns(udat.host_netns_fd))
		return -1;

	*new_fd = sk;
	d->rebuild_fd = sk;

	return 1;
err:
	switch_netns(udat.host_netns_fd);
	close(sk);
	return -1;
}

int restore_sockaddr(union libsoccr_addr *sa, int family, u32 pb_port, u32 *pb_addr, u32 ifindex)
{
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
	struct inet_sk_desc *isk = ii->isk;
	bool rst_freebind = false;
	union libsoccr_addr addr;
	int addr_size, ifindex = 0;

	if (isk->ifname) {
		ifindex = if_nametoindex(isk->ifname);
		if (!ifindex) {
			pr_err("couldn't find ifindex for %s\n", isk->ifname);
			return -1;
		}
	}

	addr_size = restore_sockaddr(&addr, isk->sd.family, isk->src_port, isk->src_addr, ifindex);

	/*
	 * ipv6 addresses go through a “tentative” phase and
	 * sockets could not be bound to them in this moment
	 * without setting IP_FREEBIND.
	 */
	if (isk->sd.family == AF_INET6 && isk->type != SOCK_RAW) {
		int yes = 1;

		if (restore_opt(sk, SOL_IP, IP_FREEBIND, &yes))
			return -1;

		if (isk->ip_opts.freebind)
			/*
			 * The right value is already set, so
			 * don't need to restore it in restore_ip_opts()
			 */
			isk->ip_opts.has_freebind = false;
		else
			rst_freebind = true;
	}

	if (bind(sk, (struct sockaddr *)&addr, addr_size) == -1) {
		pr_perror("Can't bind inet socket (id %d)", ii->d.id);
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
	struct inet_sk_desc *isk = ii->isk;

	addr_size = restore_sockaddr(&addr, isk->sd.family, isk->dst_port, isk->dst_addr, 0);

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
