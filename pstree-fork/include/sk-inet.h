/*
 * This file is partially copied from https://github.com/checkpoint-restore/criu
 * SPDX-License-Identifier: GPL-2.0
 *
 * This file may have been modified by Bytedance Ltd. and/or its affiliates
 * ("Bytedance's Modifications"). All Bytedance's Modifications are Copyright
 * (2023-2025) Bytedance Ltd. and/or its affiliates.
 */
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

struct ip_opts_entry {
	bool has_freebind;
	bool freebind;
};

struct inet_sk_desc {
	struct socket_desc sd;
	unsigned int type;
	unsigned int proto;
	unsigned int src_port;
	unsigned int dst_port;
	unsigned int state;
	unsigned int rqlen;
	unsigned int wqlen; /* sent + unsent data */
	unsigned int uwqlen; /* unsent data */
	unsigned int backlog;
	unsigned int src_addr[4];
	unsigned int dst_addr[4];
	unsigned short shutdown;
	struct sk_opts_entry opts;
	struct ip_opts_entry ip_opts;
	struct libsoccr_sk_data data;
	bool has_v6only;
	bool v6only;
	bool has_nodelay;
	bool nodelay;
	bool has_cork;
	bool cork;
	/*
	 * for ipv6, we need to send the ifindex to bind(); we keep the ifname
	 * here and convert it on restore
	 */
	char *ifname;
	struct list_head rlist;
	void *priv;
};

struct inet_sk_info {
	struct fd_desc d;
	struct inet_sk_desc *isk;
	struct list_head port_list;
	/*
	 * This is an fd by which the socket is opened.
	 * It will be carried down to restorer code to
	 * repair-off the socket at the very end.
	 */
	int sk_fd;
	struct list_head rlist;
};

extern int restore_reuse_opts(int fd, struct sk_opts_entry *opts);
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

static inline int tcp_connection(struct inet_sk_desc *sk)
{
	return (sk->proto == IPPROTO_TCP && sk->dst_port);
}

extern struct fd_desc *find_tcp_peer(struct inet_sk_desc *sk);
extern int dump_one_tcp(int sk, struct inet_sk_desc *sd, struct sk_opts_entry *soe);
extern int restore_one_tcp(int sk, struct inet_sk_info *si);

union libsoccr_addr;
int restore_sockaddr(union libsoccr_addr *sa, int family, u32 pb_port, u32 *pb_addr, u32 ifindex);

#endif /* __CR_SK_INET_H__ */
