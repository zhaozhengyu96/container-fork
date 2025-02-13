/*
 * This file is partially copied from https://github.com/checkpoint-restore/criu
 * SPDX-License-Identifier: GPL-2.0
 *
 * This file may have been modified by Bytedance Ltd. and/or its affiliates
 * ("Bytedance's Modifications"). All Bytedance's Modifications are Copyright
 * (2023-2025) Bytedance Ltd. and/or its affiliates.
 */
#ifndef __CR_SOCKETS_H__
#define __CR_SOCKETS_H__

#include <arpa/inet.h>
#include <netdb.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <sys/ioctl.h>

#include "sk-opts.h"
#include "int.h"

#ifndef UNIX_PATH_MAX
#define UNIX_PATH_MAX (sizeof(struct sockaddr_un) - (size_t)((struct sockaddr_un *)0)->sun_path)
#endif

struct nlmsghdr;
struct ns_id;

struct socket_desc {
	unsigned int family;
	unsigned int ino;
	struct socket_desc *next;
};

static inline int sk_decode_shutdown(int val)
{
	static const int hows[] = { -1, SHUT_RD, SHUT_WR, SHUT_RDWR };
	return hows[val];
}

extern int collect_sockets(void *dummy);
extern int get_netns_fd(pid_t pid);
extern int get_mntns_fd(pid_t pid);
extern int switch_netns(int netns_fd);
extern struct socket_desc *lookup_socket_ino(unsigned int ino);
extern int sk_collect_one(unsigned ino, int family, struct socket_desc *d, struct ns_id *ns);
extern int dump_socket_opts(int sk, struct sk_opts_entry *soe);
extern int restore_prepare_socket(int sk);
extern int restore_socket_opts(int sk, struct sk_opts_entry *soe);
extern int do_dump_opt(int sk, int level, int name, void *val, int len);
#define dump_opt(s, l, n, f) do_dump_opt(s, l, n, f, sizeof(*f))
extern int do_restore_opt(int sk, int level, int name, void *val, int len);
#define restore_opt(s, l, n, f) do_restore_opt(s, l, n, f, sizeof(*f))

extern const char *tcp_state_name(unsigned int state, char *nm, size_t size);
extern const char *socket_type_name(unsigned int type, char *nm, size_t size);
extern const char *socket_family_name(unsigned int family, char *nm, size_t size);
extern const char *socket_proto_name(unsigned int proto, char *nm, size_t size);

extern int inet_collect_one(struct nlmsghdr *h, int family, int type, struct ns_id *ns);
extern int unix_receive_one(struct nlmsghdr *h, struct ns_id *ns, void *arg);
extern int get_local_ip(u32 *addr);
extern int find_container_ip();

#endif /* __CR_SOCKETS_H__ */
