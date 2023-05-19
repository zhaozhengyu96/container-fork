#ifndef __CR_SOCKETS_H__
#define __CR_SOCKETS_H__

#include "sk-opts.h"

extern struct socket_desc *lookup_socket_ino(unsigned int ino, int family);
extern int lookup_socket_family(unsigned int ino);
extern int dump_socket_opts(int sk, struct sk_opts_entry *soe);
extern int do_dump_opt(int sk, int level, int name, void *val, int len);
#define dump_opt(s, l, n, f) do_dump_opt(s, l, n, f, sizeof(*f))

#endif /* __CR_SOCKETS_H__ */
