#ifndef __CR_SOCKETS_H__
#define __CR_SOCKETS_H__

#include "sk-opts.h"

struct socket_desc {
	unsigned int family;
	unsigned int ino;
	struct socket_desc *next;
	int already_dumped;
};

extern int collect_sockets();
extern int get_netns_fd(pid_t pid);
extern int get_mntns_fd(pid_t pid);
extern int switch_netns(int netns_fd);
extern int switch_mntns(int netns_fd);
extern struct socket_desc *lookup_socket_ino(unsigned int ino, int family);
extern int lookup_socket_family(unsigned int ino);
extern int dump_socket_opts(int sk, struct sk_opts_entry *soe);
extern int restore_socket_opts(int sk, struct sk_opts_entry *soe);
extern int do_dump_opt(int sk, int level, int name, void *val, int len);
#define dump_opt(s, l, n, f) do_dump_opt(s, l, n, f, sizeof(*f))
extern int do_restore_opt(int sk, int level, int name, void *val, int len);
#define restore_opt(s, l, n, f) do_restore_opt(s, l, n, f, sizeof(*f))

#endif /* __CR_SOCKETS_H__ */
