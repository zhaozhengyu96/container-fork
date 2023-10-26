#ifndef __CMD_H__
#define __CMD_H__

#include "common/scm.h"
#include "common/lock.h"
#include <linux/limits.h>
#include <sys/fcntl.h>
#include <sys/un.h>
#include <signal.h>

#define PARASITE_CMD_INIT		PARASITE_USER_CMDS + 1
#define PARASITE_CMD_FORK		PARASITE_USER_CMDS + 2
#define PARASITE_CMD_ATTACH		PARASITE_USER_CMDS + 3
#define PARASITE_CMD_REPLACE_FDS	PARASITE_USER_CMDS + 4
#define PARASITE_CMD_FIX_EPOLL		PARASITE_USER_CMDS + 5
#define PARASITE_CMD_REPLACE_VMAS	PARASITE_USER_CMDS + 6
#define PARASITE_CMD_FILE_LOCK		PARASITE_USER_CMDS + 7
#define PARASITE_CMD_REPARENT		PARASITE_USER_CMDS + 8
#define PARASITE_CMD_PIDFD		PARASITE_USER_CMDS + 9
#define PARASITE_CMD_FOWN		PARASITE_USER_CMDS + 10
#define PARASITE_CMD_DONE		PARASITE_USER_CMDS + 11

#define PROC_CAP_SIZE			2

typedef struct {
	futex_t kick_parent;
	futex_t kick_child;
} common_t;

typedef struct {
	uint32_t cap_inh[PROC_CAP_SIZE];
	uint32_t cap_prm[PROC_CAP_SIZE];
	uint32_t cap_eff[PROC_CAP_SIZE];
	uint32_t cap_bnd[PROC_CAP_SIZE];
} capability_t;

#define MAP_FILE_MAX_LEN 64

#define ADDR_ADD(ptr, offset) (void *)((unsigned long)ptr + (long)offset)

typedef struct {
	char path[MAP_FILE_MAX_LEN];
	int flags;
	int rfd; /* return template fd to spy */
} injectfd_t;

typedef struct {
	uint64_t start;
	uint64_t len;
} dontfork_vma_t;

/*
 * The memory layout of struct init_args is the following:
 * Low address start first.
 * +------------------------------------------------------+ <--- 0
 * |   init_args (sizeof(struct init_args))               |
 * +------------------------------------------------------+ <--- pnd_sigs_off
 * |   (nr_private + nr_shared) * sizeof(siginfo_t)       |
 * +------------------------------------------------------+ <--- injectfd_off
 * |   nr_fds * sizeof(inject_fd_t)                       |
 * +------------------------------------------------------+ <-- dontfork_vmas_off
 * |   nr_dontfork_vmas * sizeof(dontfork_vma_t)          |
 * +------------------------------------------------------+
 * |   empty args area                                    |
 * +------------------------------------------------------+ <--- PARASITE_ARG_SIZE
 */
struct init_args {
	common_t common;
	int fi_strategy;
	int nr_thread;
	char cwd[PATH_MAX];
	char root[PATH_MAX];

	int nr_private;
	int nr_shared;
	unsigned long pnd_sigs_off;

	int nr_fds;
	unsigned long injectfd_off;

	int nr_dontfork_vmas;
	unsigned long dontfork_vmas_off;
};

struct fork_args {
	common_t common;
	futex_t notify;
	int dst_nspid;
	struct sockaddr_un saddr;
	int sk_len;
	int spy_pid;
	int memfd;
	int args_size;
	int child_error;
	int child_pid;
	void *map_addr;
	int text_size;
	int data_size;
	int local_mapfd;
};

struct attach_args {
	common_t common;
	int dst_nspid;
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

typedef struct {
	int epoll_fd;
	int nr_tfd;
	int offset;		/* offset of tfd_entry_t array */
} epoll_info_t;

struct epoll_args {
	common_t common;
	int nr_epoll;
	epoll_info_t epoll[64];
	tfd_entry_t e[0];
};

typedef struct {
	uint64_t start;
	uint64_t end;
	uint64_t pgoff;
	int prot;
	int flags;
	int fd;
	uint32_t status;
	uint32_t fdflags;	/* file status flags */
	bool replace_vma;
	uint64_t madv;		/* madvise flags bitmap */
	char rpath[PATH_MAX];	/* relative path */
} vma_entry_t;

struct vma_args {
	common_t common;
	int nr_vmas;
	int dst_nspid;
	vma_entry_t e[0];
};

struct reparent_args {
	common_t common;
	int dst_ppid;
};

struct done_args {
	common_t common;
	capability_t c;
};

typedef enum {
	FLOCK_LOCK = 1,
	POSIX_LOCK,
	LEASE_LOCK,
	OFD_LOCK,
	LOCK_TYPE_MAX
} LOCK_TYPE;

struct file_lease {
	int type;
	int uid;
	char path[PATH_MAX];
};

typedef struct {
	LOCK_TYPE lock_type;
	int fd;
	union {
		struct flock lock;
		int flock_cmd;
		struct file_lease lease;
	};
} file_lock_t;

struct file_lock_args {
	common_t common;
	int nr_flocks;
	file_lock_t f[0];
};

struct pidfd_item {
	int fd;
	int shared_fd;
	int pid;
};

struct pidfd_args {
	common_t common;
	int nr;
	struct pidfd_item pitem[0];
};

struct fown {
	int fd;
	uint32_t uid;
	uint32_t euid;
	uint32_t pid_type;
	uint32_t pid;
	uint32_t signum;
};

struct fown_args {
	common_t common;
	int nr;
	struct fown fown[0];
};

#endif /* __CMD_H__ */
