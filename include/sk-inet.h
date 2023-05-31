#ifndef __CR_SK_INET_H__
#define __CR_SK_INET_H__

#include <netinet/tcp.h>

#include "sk-opts.h"
#include "sockets.h"
#include "files.h"
#include "common/list.h"
#include "pr.h"

#define INET_ADDR_LEN 48 /* max of INET_ADDRSTRLEN and INET6_ADDRSTRLEN */
#ifndef TCP_REPAIR
#define TCP_REPAIR	   19 /* TCP sock is under repair right now */
#define TCP_REPAIR_QUEUE   20
#define TCP_QUEUE_SEQ	   21
#define TCP_REPAIR_OPTIONS 22
#endif

#ifndef IP_HDRINCL
#define IP_HDRINCL 3
#endif

#ifndef IP_NODEFRAG
#define IP_NODEFRAG 22
#endif

#ifndef IPV6_HDRINCL
#define IPV6_HDRINCL 36
#endif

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
	bool cork;

	int rfd;
	struct list_head rlist;

	void *priv;
};

struct ip_opts_entry {
	bool has_freebind;
	bool freebind;
};

struct inet_sk_entry {
	/*
	 * We have two IDs here -- id and ino. The first one
	 * is used when restoring socket behind a file descriprot.
	 * The fdinfo image's id is it. The second one is used
	 * in sk-inet.c internally, in particular we identify
	 * a TCP stream to restore into this socket using the
	 * ino value.
	 */
	uint32_t id;
	uint32_t ino;
	uint32_t family;
	uint32_t type;
	uint32_t proto;
	uint32_t state;
	uint32_t src_port;
	uint32_t dst_port;
	uint32_t flags;
	uint32_t backlog;
	size_t n_src_addr;
	uint32_t src_addr[4];
	size_t n_dst_addr;
	uint32_t dst_addr[4];
	struct sk_opts_entry opts;
	struct ip_opts_entry ip_opts;
	bool has_v6only;
	bool v6only;
	/*
	 * for ipv6, we need to send the ifindex to bind(); we keep the ifname
	 * here and convert it on restore
	 */
	char *ifname;
};

struct inet_sk_info {
	struct fd_desc d;
	struct inet_sk_entry ie;
	struct list_head port_list;
	/*
	 * This is an fd by which the socket is opened.
	 * It will be carried down to restorer code to
	 * repair-off the socket at the very end.
	 */
	int sk_fd;
	struct list_head rlist;
};

extern int inet_bind(int sk, struct inet_sk_info *);
extern int inet_connect(int sk, struct inet_sk_info *);

#ifdef CR_NOGLIBC
#define setsockopt sys_setsockopt
#endif
static inline void tcp_repair_off(int fd)
{
	int aux = 0, ret;

	ret = setsockopt(fd, SOL_TCP, TCP_REPAIR, &aux, sizeof(aux));
	if (ret < 0)
		pr_err("Failed to turn off repair mode on socket: %m\n");
}

extern int dump_one_tcp(int sk, struct inet_sk_desc *sd, struct sk_opts_entry *soe);
extern int restore_one_tcp(int sk, struct inet_sk_info *si);

struct task_restore_args;
int prepare_tcp_socks(struct task_restore_args *);

union libsoccr_addr;
int restore_sockaddr(union libsoccr_addr *sa, int family, u32 pb_port, u32 *pb_addr, u32 ifindex);

#endif /* __CR_SK_INET_H__ */
