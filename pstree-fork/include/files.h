/*
 * This file is partially copied from https://github.com/checkpoint-restore/criu
 * SPDX-License-Identifier: GPL-2.0
 *
 * This file may have been modified by Bytedance Ltd. and/or its affiliates
 * ("Bytedance's Modifications"). All Bytedance's Modifications are Copyright
 * (2023-2025) Bytedance Ltd. and/or its affiliates.
 */
#ifndef __CR_FILES_H__
#define __CR_FILES_H__

#include <sys/stat.h>
#include <stdio.h>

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

#define pb_repeated_size(__obj, __member) ((size_t)(sizeof(*(__obj)->__member) * (__obj)->n_##__member))
#define MIN_HANDLES 16

/*
 * Ghost file size we allow to carry by default.
 * On nvme disk, sendfile for 1M takes about 700us,
 * the time grows linearly with size.
 */
#define DEFAULT_GHOST_LIMIT (1 << 20)

/* copy from criu/images/fdinfo.pb-c.h */
enum fd_type {
	FD_TYPES__TTY = 0,
	FD_TYPES__REG = 1,
	FD_TYPES__PIPE = 2,
	FD_TYPES__FIFO = 3,
	FD_TYPES__INETSK = 4,
	FD_TYPES__UNIXSK = 5,
	FD_TYPES__EVENTFD = 6,
	FD_TYPES__EVENTPOLL = 7,
	FD_TYPES__MEMFD = 8,
	FD_TYPES__TIMERFD = 9,
	FD_TYPES__INOTIFY = 10,
	FD_TYPES__SIGNALFD = 11,
	FD_TYPES__PIDFD = 12,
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
	struct fown fown;	/* file owner */
	int eventfd_count;
	struct stat stat;
	struct fd_link *link;	/* file path */
	long fs_type;
	int mnt_id;

	int id;				/* unique id to identify fd in pstree */
	int fd_type;			/* FD_TYPES__XXX */
	struct hlist_node hash;		/* fd hash node */
	struct hlist_node node;		/* link fd node with the same type */
	struct hlist_head shared_list;  /* shared fds, the dupped fd */
	struct fd_desc *peer;		/* connection peer, the other end of connection, e.g. sk-tcp/sk-unix */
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

struct file_remap {
	char *rpath;
	uid_t uid;
	gid_t gid;
	int content_fd;
	/* levels of additional directories created */
	int count;
	int chunks;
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
	/*
	 * file_remap is used to create new file with name of rpath,
	 * and then link original ghost file path to it, this is what remap means.
	 */
	struct file_remap remap;
	struct list_head remap_list;
};

struct timerfd_info {
	struct fd_desc d;
	uint32_t flags;
	uint32_t clockid;
	uint64_t ticks;
	uint32_t settime_flags;
	uint64_t vsec;
	uint64_t vnsec;
	uint64_t isec;
	uint64_t insec;
};

struct pidfd_info {
	struct fd_desc d;
	int pid;
	struct list_head list;
};

struct signalfd_info {
	struct fd_desc d;
	uint64_t sigmask;
	int signum;
};

struct fh_handle {
        uint32_t bytes;
        uint32_t type;
        /*
         * The minimum is fh_n_handle repetitions
         */
        size_t n_handle;
        uint64_t *handle;
        char *path;
        bool has_mnt_id;
        uint32_t mnt_id;
};

struct inotify_wd {
        uint32_t id;
        uint64_t i_ino;
        uint32_t mask;
        uint32_t ignored_mask;
        uint32_t s_dev;
        uint32_t wd;
	struct fh_handle *f_handle;
	char path[PATH_MAX];
};

struct inotify_info {
        struct fd_desc d;
        size_t n_wd;
        struct inotify_wd **wd;
};

struct task_fs {
	bool cwd_deleted;
	bool root_deleted;
	char cwd[PATH_MAX];
	char root[PATH_MAX];
};

struct pipe_data {
	bool dump_data;
	int size;
	int pipe;
};

#define FD_HASH_SIZE 128
extern struct hlist_head fd_desc_hash[FD_TYPES__MAX][FD_HASH_SIZE];

#define for_each_fd_desc(d)					\
	int __i;                                                \
        int __j;						\
        for (__i = 0; __i < FD_TYPES__MAX; __i++)		\
	        for (__j = 0; __j < FD_HASH_SIZE; __j++)	\
		        hlist_for_each_entry(d, &fd_desc_hash[__i][__j], hash)

#define for_each_fd_desc_of_type(d, fd_type)			\
	int __i;                                                \
        for (__i = 0; __i < FD_HASH_SIZE; __i++)		\
		hlist_for_each_entry(d, &fd_desc_hash[fd_type][__i], hash)

extern struct task_fs *fs_array;
extern struct hlist_head epoll_list;

extern const struct fd_ops pipe_fd_ops;
extern const struct fd_ops fifo_fd_ops;
extern const struct fd_ops eventfd_fd_ops;
extern const struct fd_ops unix_fd_ops;
extern const struct fd_ops eventpoll_fd_ops;
extern const struct fd_ops inet_fd_ops;
extern const struct fd_ops memfd_fd_ops;
extern const struct fd_ops reg_fd_ops;
extern const struct fd_ops timer_fd_ops;
extern const struct fd_ops inotify_fd_ops;
extern const struct fd_ops signal_fd_ops;
extern const struct fd_ops pid_fd_ops;

extern void show_special_fds(void);
extern void show_shared_fd(void);
extern void show_memfd_peer(void);
extern void show_pipe_peer(void);
extern void show_fifo_peer(void);
extern void show_tcp_peer(void);
extern void show_unix_peer(void);

extern int read_fd_link(char *fd_path, char *buf, size_t size);
extern int fill_fdlink(const struct fd_desc *d, struct fd_link *link);
extern int dump_fdlink(struct fd_desc *d);
extern int dump_fd_desc(struct fd_desc *d);
extern int dump_one_fdtype(int type);
extern int parse_capability(int pid, capability_t *c);
extern int get_root_fd(int pid);
extern int mkdirs_at(int fd, char *path);
extern struct fd_desc* create_fd_desc(int pid, int fd, int pid_idx);
extern int rebuild_one_fdtype(int type);
extern int rebuild_fds(void);
extern void close_rebuild_fds(void);
extern int get_fd_type(struct stat *stat, char *fd_path, int fs_type, int pid, int fd);
extern int set_fd_flags(int fd, int flags);
extern struct fd_desc *alloc_fd_desc(int type);
extern int open_as_lfd(int pid, int fd);
extern int open_proc(int fd, int flags);
extern int copy_tmpfs(void);
extern bool is_ghost_file(const char *name);
extern bool strip_deleted(char* name, int len);
extern int prepare_remaps(void);
extern int try_clean_remaps(void);
extern struct fd_desc *lookup_fd_desc(int fd_type, int id);

extern struct fd_desc *find_unix_peer(struct fd_desc *fd_desc);
extern int flush_eventpoll_dinfo_queue(int pid_idx);
extern int post_open_inet_sk(void);
extern int apply_memfd_seals(void);
extern int dump_one_pipe_data(int lfd, struct pipe_data *data, struct fd_desc *d);
extern int restore_pipe_data(int pfd, struct pipe_data *data);
extern int dump_one_reg_file(int lfd, struct fd_desc *d);
extern int dump_task_fs(int pid_idx);
extern int prepare_task_fs(int pid_idx, int *cwd_count, int *root_count);
extern int cleanup_task_fs(int pid_idx, int cwd_count, int root_count);
extern int make_parent_dirs_if_need(int mntns_root, char *path);
extern void rm_parent_dirs(int mntns_root, char *path, int count);
extern int fd_has_data(int lfd);
extern int get_pidns_fd(pid_t pid);
extern int get_vpid(int pid_on_host);
extern int rebuild_pidfd(int idx);
extern int rebuild_fown(int idx);
extern int cr_fchperm(int fd, uid_t new_uid, gid_t new_gid, mode_t new_mode);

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

static inline int is_timerfd_link(char *link)
{
	return is_anon_link_type(link, "[timerfd]");
}

static inline int is_signalfd_link(char *link)
{
	return is_anon_link_type(link, "[signalfd]");
}

static inline int is_pidfd_link(char *link)
{
	return is_anon_link_type(link, "[pidfd]");
}

/* Checks if file descriptor @lfd is inotify */
static inline int is_inotify_link(char *link)
{
	return is_anon_link_type(link, "inotify");
}

static inline bool is_supported_chrdev(char *link)
{
	/* skip /dev/ */
	link += 5;
	if (!strcmp(link, "null"))
		return true;
	if (!strcmp(link, "zero"))
		return true;
	if (!strcmp(link, "full"))
		return true;
	if (!strcmp(link, "random"))
		return true;
	if (!strcmp(link, "urandom"))
		return true;

	return false;
}

static inline int is_tty_dev(char *link)
{
	return !strncmp(link, "/dev/pts", 8);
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

static inline bool is_socket_type(enum fd_type type)
{
	return (type == FD_TYPES__INETSK) || (type == FD_TYPES__UNIXSK);
}

/* copy code from linux/include/linux/kdev_t.h */
#define KMINORBITS       20
#define KMINORMASK       ((1U << KMINORBITS) - 1)

#define KMAJOR(dev)      ((unsigned int) ((dev) >> KMINORBITS))
#define KMINOR(dev)      ((unsigned int) ((dev) & KMINORMASK))
#define KMKDEV(ma,mi)    (((ma) << KMINORBITS) | (mi))

static __always_inline u32 new_encode_dev(dev_t dev)
{
	unsigned major = KMAJOR(dev);
	unsigned minor = KMINOR(dev);
	return (minor & 0xff) | (major << 8) | ((minor & ~0xff) << 12);
}

static __always_inline dev_t new_decode_dev(u32 dev)
{
	unsigned major = KMAJOR(dev);
	unsigned minor = KMINOR(dev);
	return KMKDEV(major, minor);
}

/*
 * When storing pipe data and rebuilding fds for the target container, we
 * opens a large number of fds. This makes the kernel spend a lot of time
 * expanding the file descriptor table.
 *
 * Preallocate a large fd table to improve performance.
 */
static inline void expand_fdtable(void)
{
	dup2(0, 2048);
	close(2048);
}

#endif /* __CR_FILES_H__ */
