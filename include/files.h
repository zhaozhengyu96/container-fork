#ifndef __CR_FILES_H__
#define __CR_FILES_H__

#include <sys/stat.h>
#include <stdio.h>

#ifndef SYS_pidfd_open
#define SYS_pidfd_open 434 /* System call # on most architectures */
#endif

#ifndef SYS_pidfd_getfd
#define SYS_pidfd_getfd 438 /* System call # on most architectures */
#endif

#include "common/scm.h"
#include "common/list.h"
#include "compel/cmd.h"
#include "int.h"
#include "kerndat.h"

#define FD_PID_INVALID  (-2U)
#define FD_DESC_INVALID (-3U)

#ifndef S_IRWXUGO
#define S_IRWXUGO       (S_IRWXU|S_IRWXG|S_IRWXO)
#endif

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

#ifndef DEVPTS_SUPER_MAGIC
#define DEVPTS_SUPER_MAGIC 0x1cd1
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
	//FD_TYPES__PACKETSK = 10,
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

struct parasite_ctl;
struct fd_desc;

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

struct fd_info {
	int pid;
	int pid_idx;
	int fd;
	struct hlist_node node;
};

struct fd_ops {
	int size;					/* e.g. sizeof(struct pipe_info) */
	int (*dump)(int lfd, struct fd_desc *d);  	/* save fd state to fd_desc */
	int (*open)(struct fd_desc *d, int *new_fd);    /* rebuild new fd */
	char *(*name)(struct fd_desc *d, char *b, size_t s);
};

struct fd_desc {
	/* copy from struct fd_parms */
	pid_t pid;		/* origin pid */
	int pid_idx;		/* index of pid */
	int fd;			/* origin fd */
	off_t pos;
	unsigned int flags;	/* file flags */
	int eventfd_count;
	struct stat stat;
	struct fd_link *link;	/* file path */
	long fs_type;
	int mnt_id;

	int id;				/* unique id to identify fd in pstree */
	int fd_type;			/* FD_TYPES__XXX */
	struct hlist_node hash;		/* fd hash node */
	struct hlist_node node;		/* link fd node with the same type */
	struct hlist_head shared_list;  /* shared fds */
	struct fd_desc *peer;		/* fd peer, e.g. pipe(), socketpair() */
	int rebuild_fd;			/* new local fd */
	struct fd_ops const *ops;	/* struct size and fd operations */
};

struct tfd_entry {
	int idx;		/* tfd index, help to calculate toff */
	int off;		/* target offset within tfd */
	uint32_t tfd;
	uint32_t events;
	uint64_t data;
	uint64_t pos;
	uint64_t inode;
	uint32_t dev;
};

struct eventpoll_info {
	struct fd_desc d;
	struct tfd_entry *e;
	int nr_tfd;
	int capacity;
};

struct reg_file_info {
	struct fd_desc d;
	bool size_mode_checked;
	char *path;

	char *name;
	char *symlnk_target;
	bool has_mode;
	bool has_size;
	bool deleted;
};

struct task_fs {
	bool cwd_deleted;
	bool root_deleted;
	char cwd[FS_MAX_LEN];
	char root[FS_MAX_LEN];
};

struct pipe_data {
	bool dump_data;
	int size;
	int pipe;
};

#define FD_HASH_SIZE 512
extern struct hlist_head fd_desc_hash[FD_HASH_SIZE];

#define for_each_fd_desc(d)					\
	int __i;						\
	for (__i = 0; __i < FD_HASH_SIZE; __i++)		\
		hlist_for_each_entry(d, &fd_desc_hash[__i], hash)

extern struct task_fs *fs_array;

extern const struct fd_ops pipe_fd_ops;
extern const struct fd_ops fifo_fd_ops;
extern const struct fd_ops eventfd_fd_ops;
extern const struct fd_ops unix_fd_ops;
extern const struct fd_ops eventpoll_fd_ops;
extern const struct fd_ops inet_fd_ops;
extern const struct fd_ops memfd_fd_ops;
extern const struct fd_ops reg_fd_ops;

extern int read_fd_link(char *fd_path, char *buf, size_t size);
extern int fill_fdlink(const struct fd_desc *d, struct fd_link *link);
extern int dump_fdlink(struct fd_desc *d);
extern int parse_fdinfo(pid_t pid, int fd, struct fd_desc *d);
extern int parse_capability(int pid, capability_t *c);
extern int get_root_fd(int pid);
extern int mkdirs_at(int fd, char *path);
extern int dump_fd(int pid, int fd, int lfd, int id, struct stat *s,
		char *fd_path, int pid_idx);
extern int add_shared_fd(int pid, int fd, int id, int pid_idx);
extern int rebuild_fds(void);
extern void close_rebuild_fds(void);
extern int get_fd_type(struct stat *stat, char *fd_path, int fs_type, int pid, int fd);
extern int set_fd_flags(int fd, int flags);
extern struct fd_desc *alloc_fd_desc(int type);
extern int open_as_lfd(int pid, int fd);
extern int open_proc(int fd, int flags);
extern int copy_tmpfs(void);
extern int strip_deleted(char* name, int len);
extern struct fd_desc *lookup_fd_desc(int id);

extern struct fd_desc *find_unix_peer(struct fd_desc *fd_desc);
extern struct fd_desc *find_inet_peer(struct fd_desc *fd_desc);
extern int flush_eventpoll_dinfo_queue(void);
extern int post_open_inet_sk(void);
extern int apply_memfd_seals(void);
extern struct fd_desc *find_memfd(int pid, int dev, int ino);
extern int dump_one_pipe_data(int lfd, struct pipe_data *data, struct fd_desc *d);
extern int restore_pipe_data(int pfd, struct pipe_data *data);
extern int dump_one_reg_file(int lfd, struct fd_desc *d);
extern int dump_task_fs(int pid, int pid_idx);
extern int prepare_task_fs(int pid, int pid_idx, int *cwd_count, int *root_count);
extern int cleanup_task_fs(int pid, int pid_idx, int cwd_count, int root_count);
extern int make_parent_dirs_if_need(int mntns_root, char *path);
extern void rm_parent_dirs(int mntns_root, char *path, int count);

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
	 * TODO: memfd_create() with MFD_HUGETLB create anonymous
	 * file will in the hugetlbfs, the file device is not shmem_dev.
	 */
        return dev == kdat.shmem_dev;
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

static inline bool is_socket_file(struct fd_desc *d)
{
	return (d->fd_type == FD_TYPES__INETSK) || (d->fd_type == FD_TYPES__UNIXSK);
}

#endif /* __CR_FILES_H__ */
