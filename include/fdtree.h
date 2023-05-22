#ifndef __FD_TREE_H
#define __FD_TREE_H

#include "common/list.h"

struct shared_fid_head {
	int kid;
	struct hlist_head head;
};

struct fid_node {
	struct hlist_node node;
	pid_t pid;
	int fd;
};
extern struct shared_fid_head shared_fid_cache[];
extern unsigned int shared_fid_used;

extern int fd_tree_join(pid_t pid, int fd, int pid_idx);
struct fid_list *fd_tree_lookup(pid_t pid, int fd);

#endif
