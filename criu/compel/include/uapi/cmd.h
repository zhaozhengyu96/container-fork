#ifndef __CMD_H__
#define __CMD_H__

#include "common/scm.h"
#include "common/lock.h"

#define PARASITE_CMD_DRAIN_FDS		PARASITE_USER_CMDS
#define PARASITE_CMD_FORK		PARASITE_USER_CMDS + 1
#define PARASITE_CMD_REPLACE_FDS	PARASITE_USER_CMDS + 2
#define PARASITE_CMD_FIX_EPOLL		PARASITE_USER_CMDS + 3
#define PARASITE_CMD_DONE		PARASITE_USER_CMDS + 4

/*
 * How many descriptors can be transferred from parasite:
 *
 * 1) struct parasite_drain_fd + all descriptors should fit into one page
 * 2) The value should be a multiple of CR_SCM_MAX_FD, because descriptors
 *    are transferred with help of send_fds and recv_fds.
 * 3) criu should work with a default value of the file limit (1024)
 */
#define PARASITE_MAX_FDS CR_SCM_MAX_FD * 3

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
	int nr_fds;
	int dst_fds[0];
};

/* must keep consitent with struct tfd_entry in files.h */
typedef struct {
	int idx;		/* tfd index, help to calculate toff */
	int off;	  	/* target offset within tfd */
	uint32_t tfd;
	uint32_t events;
	uint64_t data;
	uint64_t pos;
	uint64_t inode;
	uint32_t dev;
} tfd_entry_t;

struct epoll_args {
	common_t common;
	int epoll_fd;
	int nr_tfd;
	tfd_entry_t e[0];
};

static inline int drain_fds_size(struct drain_args *dfds)
{
	int nr_fds = min((int)PARASITE_MAX_FDS, dfds->nr_fds);
	return sizeof(*dfds) + nr_fds * sizeof(dfds->fds[0]);
}

#endif /* __CMD_H__ */
