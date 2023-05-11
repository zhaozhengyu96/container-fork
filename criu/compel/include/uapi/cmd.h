#ifndef __CMD_H__
#define __CMD_H__

#include "common/lock.h"

#define PARASITE_CMD_FORK		PARASITE_USER_CMDS
#define PARASITE_CMD_REPLACE_FD		PARASITE_USER_CMDS + 1

typedef struct {
	mutex_t lock;
} common_t;

struct fork_args {
	common_t common;
	int dst_ppid;
	int dst_nspid;
	int child_pid;
};

struct replace_args {
	common_t common;
	int dst_fd;
};

#endif /* __CMD_H__ */
