#ifndef __CR_FILES_H__
#define __CR_FILES_H__

#include <sys/stat.h>
#include <stdio.h>

#include "int.h"
//#include "fcntl.h"
#include "common/scm.h"
#include "common/list.h"
#include "compel/cmd.h"

#define FD_PID_INVALID  (-2U)
#define FD_DESC_INVALID (-3U)

/*
 * copy from criu/criu/include/fs-magic.h
 *
 *  Most of these MAGIC constants are defined in
 *  /usr/include/linux/magic.h, and some are hardcoded in kernel
 *  sources.
 */
#ifndef PIPEFS_MAGIC
#define PIPEFS_MAGIC 0x50495045
#endif

#ifndef ANON_INODE_FS_MAGIC
#define ANON_INODE_FS_MAGIC 0x09041934
#endif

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
	//FD_TYPES__INOTIFY = 8,
	//FD_TYPES__SIGNALFD = 9,
	FD_TYPES__PACKETSK = 10,
	//FD_TYPES__TTY = 11,
	//FD_TYPES__FANOTIFY = 12,
	//FD_TYPES__NETLINKSK = 13,
	//FD_TYPES__NS = 14,
	//FD_TYPES__TUNF = 15,
	//FD_TYPES__EXT = 16,
	//FD_TYPES__TIMERFD = 17,
	FD_TYPES__MEMFD = 18,
	//FD_TYPES__BPFMAP = 19,
	/*
	 * Any number above the real used. Not supported by pstree-fork!
	 */
	FD_TYPES__MAX,
};

struct pstree_item;
struct file_desc;
struct parasite_ctl;

struct fdinfo_common {
	uint64_t pos;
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

struct fd_info {
	int pid;
	int fd;
	struct hlist_node node;
};

struct fd_desc {
	/* copy from struct fd_parms */
	pid_t pid;		/* prigin pid */
	int fd;			/* origin fd */
	off_t pos;
	unsigned int flags;	/* file flags */
	char fd_flags;		/* fd flags, only O_CLOEXEC */
	struct stat stat;
	struct fown fown;
	struct fd_link *link;
	long fs_type;
	int mnt_id;

	int id;				/* unique id to identify fd in pstree */
	int fd_type;			/* FD_TYPES__XXX */
	struct hlist_node hash;		/* fd hash node */
	struct hlist_head shared_list;  /* shared fds */
	struct fd_desc *peer;		/* fd peer, e.g. pipe(), socketpair() */
	int rebuild_fd;			/* new local fd */
};

#define FD_PARMS_INIT                                                                        \
	(struct fd_parms)                                                                    \
	{                                                                                    \
		.fd = FD_DESC_INVALID, .fown = {0, 0, 0, 0, 0}, .link = NULL, .mnt_id = -1,  \
	}

extern int fill_fdlink(int lfd, const struct fd_parms *p, struct fd_link *link);
int get_fd_type(struct stat *stat, char *fd_path, int fs_type);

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

static inline int is_anon_link_type(char *link, char *type)
{
	char aux[32];

	snprintf(aux, sizeof(aux), "anon_inode:%s", type);
	return !strcmp(link, aux);
}

static inline int is_eventfd_link(char *link)
{
	return is_anon_link_type(link, "[eventfd]");
}

static inline int is_eventpoll_link(char *link)
{
	return is_anon_link_type(link, "[eventpoll]");
}

static inline int is_memfd(dev_t dev)
{
        /*
         * TODO When MAP_HUGETLB is used, the file device is not shmem_dev,
         * Note that other parts of CRIU have similar issues, see
         * is_anon_shmem_map().
         */
        // return dev == kdat.shmem_dev;
	return dev == 5;
}

static inline bool is_fifo_file(struct fd_desc *d)
{
       return S_ISFIFO(d->stat.st_mode);
}

static inline bool is_pipe_file(struct fd_desc *d)
{
       return is_fifo_file(d) &&
              (d->fs_type == PIPEFS_MAGIC);
}

#endif /* __CR_FILES_H__ */
