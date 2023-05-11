#ifndef __CMD_H__
#define __CMD_H__

#include "common/lock.h"

#define PARASITE_CMD_FORK		PARASITE_USER_CMDS
#define PARASITE_CMD_REPLACE_FD		PARASITE_USER_CMDS + 1
#define PARASITE_CMD_DONE		PARASITE_USER_CMDS + 2

typedef struct {
	futex_t kick_parent;
	futex_t kick_child;
} common_t;

struct fork_args {
	common_t common;
	int dst_ppid;
	int dst_nspid;
	futex_t notify;
	int child_pid;
};

struct replace_args {
	common_t common;
	int dst_fd;
};

#endif /* __CMD_H__ */
