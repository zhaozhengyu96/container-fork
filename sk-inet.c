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

//#include "../soccr/soccr.h"

#include "libnetlink.h"
//#include "cr_options.h"
//#include "imgset.h"
#include "inet_diag.h"
#include "files.h"
//#include "image.h"
//#include "log.h"
//#include "lsm.h"
//#include "kerndat.h"
//#include "pstree.h"
//#include "rst-malloc.h"
#include "sockets.h"
//#include "sk-inet.h"
//#include "protobuf.h"
//#include "util.h"
//#include "namespaces.h"
#include "int.h"
#include "pr.h"
#include "common/xmalloc.h"
#include "common/list.h"

#undef LOG_PREFIX
#define LOG_PREFIX "inet: "

#define INET_ADDR_LEN 48 /* max of INET_ADDRSTRLEN and INET6_ADDRSTRLEN */

struct inet_sk_desc {
	struct socket_desc sd;
	unsigned int type;
	unsigned int src_port;
	unsigned int dst_port;
	unsigned int state;
	unsigned int rqlen;
	unsigned int wqlen; /* sent + unsent data */
	unsigned int uwqlen; /* unsent data */
	unsigned int src_addr[4];
	unsigned int dst_addr[4];
	unsigned short shutdown;
	// bool cork;

	int rfd;
	int cpt_reuseaddr;
	struct list_head rlist;

	void *priv;
};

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

extern int sk_collect_one(unsigned ino, int family, struct socket_desc *d, struct ns_id *ns);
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
