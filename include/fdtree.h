#ifndef __FD_TREE_H
#define __FD_TREE_H

#include "common/list.h"
struct fid_list {
	struct list_head list;
	pid_t pid;
	int fd;
};
extern int fd_tree_join(pid_t pid, int fd);
struct fid_list *fd_tree_lookup(pid_t pid, int fd);

#endif
