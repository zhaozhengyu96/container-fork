#ifndef __CR_FILES_H__
#define __CR_FILES_H__

#include <sys/stat.h>

#include "int.h"
//#include "fcntl.h"
#include "common/scm.h"
#include "common/list.h"
#include "compel/cmd.h"

#define FD_PID_INVALID  (-2U)
#define FD_DESC_INVALID (-3U)


/* copy from criu/images/fdinfo.pb-c.h */
enum fd_type {
	FD_TYPES__UND = 0,
	FD_TYPES__REG = 1,
	FD_TYPES__PIPE = 2,
	FD_TYPES__FIFO = 3,
	FD_TYPES__INETSK = 4,
	FD_TYPES__UNIXSK = 5,
	FD_TYPES__EVENTFD = 6,
	FD_TYPES__EVENTPOLL = 7,
	FD_TYPES__INOTIFY = 8,
	FD_TYPES__SIGNALFD = 9,
	FD_TYPES__PACKETSK = 10,
	FD_TYPES__TTY = 11,
	FD_TYPES__FANOTIFY = 12,
	FD_TYPES__NETLINKSK = 13,
	FD_TYPES__NS = 14,
	FD_TYPES__TUNF = 15,
	FD_TYPES__EXT = 16,
	FD_TYPES__TIMERFD = 17,
	FD_TYPES__MEMFD = 18,
	FD_TYPES__BPFMAP = 19,
	/*
	 * Any number above the real used. Not supported by pstree-fork!
	 */
	FD_TYPES__MAX,
};

struct pstree_item;
struct file_desc;
struct parasite_ctl;

struct fdinfo_common {
	off64_t pos;
	int flags;
	int mnt_id;
	int owner;
};

struct fd_link {
	union {
		/* Link info for generic file (path) */
		struct {
			char name[PATH_MAX];
			size_t len;
		};

		/* Link info for proc-ns file */
		struct {
			struct ns_desc *ns_d;
			unsigned int ns_kid;
		};
	};
};

struct fd_parms {
	int fd;
	off_t pos;
	unsigned int flags;
	char fd_flags;
	struct stat stat;
	pid_t pid;
	struct fown fown;
	struct fd_link *link;
	long fs_type;
	int mnt_id;

	struct parasite_ctl *fd_ctl;
	struct drain_args *dfds;
};

#define FD_PARMS_INIT                                                                        \
	(struct fd_parms)                                                                    \
	{                                                                                    \
		.fd = FD_DESC_INVALID, .fown = {0, 0, 0, 0, 0}, .link = NULL, .mnt_id = -1,  \
	}

extern int fill_fdlink(int lfd, const struct fd_parms *p, struct fd_link *link);
extern uint32_t make_gen_id(uint32_t st_dev, uint32_t st_ino, uint64_t pos);

struct fdinfo_list_entry {
	struct list_head desc_list; /* To chain on  @fd_info_head */
	struct file_desc *desc; /* Associated file descriptor */
	struct list_head ps_list; /* To chain  per-task files */
	struct pstree_item *task;
	// FdinfoEntry *fe;
	int pid;
	u8 received : 1;
	u8 stage : 3;
	u8 fake : 1;
};

struct file_desc_ops {
	/* fd_types from images/fdinfo.proto */
	unsigned int type;
	/*
	 * Opens a file by whatever syscall is required for that.
	 * The returned descriptor may be closed (dup2-ed to another)
	 * so it shouldn't be saved for any post-actions.
	 */
	int (*open)(struct file_desc *d, int *new_fd);
	char *(*name)(struct file_desc *, char *b, size_t s);
};

struct file_desc {
	u32 id; /* File id, unique */
	struct hlist_node hash; /* Descriptor hashing and lookup */
	struct list_head fd_info_head; /* Chain of fdinfo_list_entry-s with same ID and type but different pids */
	struct file_desc_ops *ops; /* Associated operations */
	struct list_head fake_master_list; /* To chain in the list of file_desc, which don't
						    have a fle in a task, that having permissions */
};

struct fdtype_ops {
	unsigned int type;
	int (*dump)(int lfd, u32 id, const struct fd_parms *p);
	int (*pre_dump)(int pid, int lfd);
};

#endif /* __CR_FILES_H__ */
