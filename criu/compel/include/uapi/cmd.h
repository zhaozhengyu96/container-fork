#ifndef __CMD_H__
#define __CMD_H__

#include "common/scm.h"
#include "common/lock.h"

#define PARASITE_CMD_DRAIN_FDS		PARASITE_USER_CMDS
#define PARASITE_CMD_FORK		PARASITE_USER_CMDS + 1
#define PARASITE_CMD_REPLACE_FD		PARASITE_USER_CMDS + 2
#define PARASITE_CMD_DONE		PARASITE_USER_CMDS + 3

/*
 * How many descriptors can be transferred from parasite:
 *
 * 1) struct parasite_drain_fd + all descriptors should fit into one page
 * 2) The value should be a multiple of CR_SCM_MAX_FD, because descriptors
 *    are transferred with help of send_fds and recv_fds.
 * 3) criu should work with a default value of the file limit (1024)
 */
#define PARASITE_MAX_FDS CR_SCM_MAX_FD * 3

struct fown {
	uint32_t uid;
	uint32_t euid;
	uint32_t signum;
	uint32_t pid_type;
	uint32_t pid;
};

struct fd_opts {
	char flags;
	struct fown fown;
};

typedef struct {
	futex_t kick_parent;
	futex_t kick_child;
} common_t;

struct drain_args {
	common_t common;
	int nr_fds;
	int fds[0];
};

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

static inline int drain_fds_size(struct drain_args *dfds)
{
	int nr_fds = min((int)PARASITE_MAX_FDS, dfds->nr_fds);
	return sizeof(*dfds) + nr_fds * (sizeof(dfds->fds[0]) + sizeof(struct fd_opts));
}

#endif /* __CMD_H__ */
