#include <unistd.h>
#include <fcntl.h>
#include <errno.h>

#include <linux/limits.h>
#include <linux/major.h>

#include <sys/types.h>
#include <sys/prctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <stdlib.h>
#include <sys/vfs.h>

//#include "types.h"
#include "files.h"
//#include "file-ids.h"
//#include "files-reg.h"
//#include "file-lock.h"
#include "common/list.h"
//#include "rst-malloc.h"
//#include "util-pie.h"
#include "common/lock.h"
//#include "sockets.h"
//#include "pstree.h"
//#include "tty.h"
//#include "pipes.h"
//#include "fifo.h"
//#include "eventfd.h"
//#include "eventpoll.h"
//#include "fsnotify.h"
//#include "sk-packet.h"
//#include "mount.h"
//#include "signalfd.h"
//#include "memfd.h"
//#include "namespaces.h"
//#include "tun.h"
//#include "timerfd.h"
//#include "fs-magic.h"
//#include "fdinfo.h"
//#include "parasite.h"
//#include "parasite-syscall.h"
//#include "string.h"
//#include "kerndat.h"
//#include "bpfmap.h"

//#include "util.h"
#include "pr.h"
#include "common/xmalloc.h"
#include "spy.h"
#include "common/bug.h"
#include "sockets.h"

#ifndef S_IRWXUGO
#define S_IRWXUGO       (S_IRWXU|S_IRWXG|S_IRWXO)
#endif

struct hlist_head fd_desc_hash[FD_HASH_SIZE];

static struct fd_desc *lookup_fd_desc(int id)
{
	struct fd_desc *d;

	hlist_for_each_entry(d, &fd_desc_hash[id % FD_HASH_SIZE], hash) {
		if (d->id == id)
			return d;
	}

	return NULL;
}

int read_fd_link(char *fd_path, char *buf, size_t size)
{
	ssize_t ret;

	ret = readlink(fd_path, buf, size);
	if (ret < 0) {
		pr_perror("Can't read link of %s", fd_path);
		return -1;
	} else if ((size_t)ret >= size) {
		pr_err("Buffer for read link of %s is too small\n", fd_path);
		return -1;
	}
	buf[ret] = 0;

	return ret;
}

int fill_fdlink(const struct fd_desc *d, struct fd_link *link)
{
	int len;
	char t[32];

	/* force covert to relative path */
	link->name[0] = '.';

	snprintf(t, sizeof(t), "/proc/%d/fd/%d", d->pid, d->fd);
	len = read_fd_link(t, &link->name[1], sizeof(link->name) - 1);
	if (len < 0) {
		pr_err("Can't read link for pid %d fd %d\n", d->pid, d->fd);
		return -1;
	}

	link->len = len + 1;

	return 0;
}

int dump_fdlink(struct fd_desc *d)
{
	struct fd_link *link;

	link = malloc(sizeof(*link));
	if (!link) {
		return -1;
	}

	if (fill_fdlink(d, link)) {
		free(link);
		return -1;
	}

	d->link = link;

	return 0;
}

#define fdinfo_field(str, field) !strncmp(str, field ":", sizeof(field))
int parse_fdinfo(pid_t pid, int fd, struct fd_desc *d)
{
	unsigned long long val;
	char buf[256];
	int ret;
	FILE *f;

	sprintf(buf, "/proc/%d/fdinfo/%d", pid, fd);
	f = fopen(buf, "r");
	if (!f) {
		pr_err("fopen %s failed\n", buf);
		return -1;
	}

	while (fgets(buf, sizeof(buf), f) != NULL) {
		if (fdinfo_field(buf, "pos")) {
			if (sscanf(buf, "%*s %lli", &val) != 1)
				return -1;
			d->pos = val;
			continue;
		}

		if (fdinfo_field(buf, "flags")) {
			if (sscanf(buf, "%*s %lli", &val) != 1)
				return -1;
			d->flags = val;
			continue;
		}

		if (fdinfo_field(buf, "eventfd-count")) {
			if (sscanf(buf, "%*s %llx", &val) != 1)
				return -1;
			d->eventfd_count = val;
			continue;
		}

		if (fdinfo_field(buf, "tfd")) {
			struct eventpoll_info *info;
			struct tfd_entry *e;

			info = container_of(d, struct eventpoll_info, d);
			if (info->capacity == 0 || info->nr_tfd == info->capacity) {
				info->capacity += 16;
				xrealloc_safe(&info->e, info->capacity * sizeof(struct tfd_entry));
			}

			e = &info->e[info->nr_tfd];
			e->idx = info->nr_tfd;
			e->off = 0;
			info->nr_tfd++;

			ret = sscanf(buf,
					"tfd: %d events: %x data: %llx"
					" pos:%lli ino:%lx sdev:%x",
					&e->tfd, &e->events, (long long *)&e->data, (long long *)&e->pos,
					(long *)&e->inode, &e->dev);
			if (ret != 6)
				return -1;
			continue;
		}
	}

	fclose(f);
	return 0;
}

int get_root_fd(int pid)
{
	int fd;
	char t[32];

	snprintf(t, sizeof(t), "/proc/%d/root", pid);
	fd = open(t, O_DIRECTORY | O_PATH);
	if (fd < 0) {
		pr_perror("Can't open the task root %s\n", t);
		return -1;
	}

	return fd;
}

int mkdirs_at(int fd, char *path)
{
	size_t len, i;
	char *dir;

	len = strlen(path) - 1;
	/*
	 * The path is force covert to relative path by add a '.'.
	 * See details in fill_fdlink().
	 */
	if (len < 2 || path[0] != '.' || path[1] != '/' || path[len] == '/') {
		pr_err("invalid path=%s len=%d\n", path, len);
		return -1;
	}

	if (len == 2)
		return 0;

	/* drop file name */
	for (; (len - 1) && path[len - 1] != '/'; len--);

	/* create dir recursively */
	dir = (char *)malloc(len + 1);
	BUG_ON(dir == NULL);

	for (i = 2; i <= len; i++) {
		if (path[i] == '/') {
			strncpy(dir, path, i);
			dir[i] = '\0';
			if (mkdirat(fd, dir, S_IRWXUGO) && errno != EEXIST) {
				pr_perror("mkdirat %s failed", dir);
				free(dir);
				return -1;
			}
		}
	}

	free(dir);

	return 0;
}

int dump_fd(int pid, int fd, int lfd, int id, struct stat *s, char *fd_path, int pid_idx)
{
	struct fd_desc *d;
	struct statfs fsbuf;
	int fd_type;

	/* get fs_type first */
	if (statfs(fd_path, &fsbuf)) {
		pr_err("pid=%d statfs fd=%d failed\n", pid, fd);
		return -1;
	}

	fd_type = get_fd_type(s, fd_path, fsbuf.f_type, pid, fd);
	if (fd_type < 0) {
		pr_err("invalid fd type %d: %s\n", fd_type, fd_path);
		//return -1;
	}

	/* allocate memory based on fd type */
	d = alloc_fd_desc(fd_type);
	if (parse_fdinfo(pid, fd, d)) {
		pr_err("pid=%d get fd=%d fdinfo failed\n", pid, fd);
		return -1;
	}

	d->pid = pid;
	d->pid_idx = pid_idx;
	d->fd = fd;
	d->id = id;
	d->stat = *s;
	d->fs_type = fsbuf.f_type;
	d->fd_type = fd_type;
	d->flags &= ~O_CLOEXEC;
	d->peer = NULL;
	d->rebuild_fd = -1;

	if (fd_type == FD_TYPES__INETSK) {
		struct fd_desc *p = find_inet_peer(d);
		if (p) {
			p->peer = d;
			d->peer = p;
		}
	}

	if (d->ops)
		d->ops->dump(-1, d);

	hlist_add_head(&d->hash, &fd_desc_hash[id % FD_HASH_SIZE]);

	return 0;
}

/* add to shared list */
int add_shared_fd(int pid, int fd, int id, int pid_idx)
{
	struct fd_info *f = xmalloc(sizeof(*f));
	struct fd_desc *d = lookup_fd_desc(id);

	f->pid = pid;
	f->pid_idx = pid_idx;
	f->fd = fd;
	hlist_add_head(&f->node, &d->shared_list);

	return 0;
}

int rebuild_fds(void)
{
	struct fd_desc *d;
	int new_fd;

	for_each_fd_desc(d) {
		/* fd may be rebuilt by peer */
		if (d->rebuild_fd < 0 && d->ops)
			d->ops->open(d, &new_fd);
	}

	post_open_inet_sk();
	apply_memfd_seals();
	return 0;
}

void close_rebuild_fds(void)
{
	struct fd_desc *d;

	for_each_fd_desc(d) {
		close(d->rebuild_fd);
		d->rebuild_fd = -1;
	}
}

static int dump_one_file(int lfd, struct fd_desc *d)
{
	if (d)
		d->ops->dump(lfd, d);
	return 0;
}

int dump_task_files_seized(struct parasite_ctl *ctl, struct drain_args *dfds)
{
	int *lfds = NULL;
	int i, ret = -1;
	int off, nr_fds = min((int)PARASITE_MAX_FDS, dfds->nr_fds);
	int pid;

	lfds = xmalloc(nr_fds * sizeof(int));
	if (!lfds)
		goto err;

	ret = 0; /* Don't fail if nr_fds == 0 */
	for (off = 0; ret == 0 && off < dfds->nr_fds; off += nr_fds) {
		if (nr_fds + off > dfds->nr_fds)
			nr_fds = dfds->nr_fds - off;

		ret = drain_fds_seized(ctl, dfds, nr_fds, off, lfds);
		if (ret)
			goto err;

		for (i = 0; i < nr_fds; i++) {
			/* FIXME: fill the right fd_desc arg */
			ret = dump_one_file(lfds[i], NULL);
			if (ret)
				break;
		}

		for (i = 0; i < nr_fds; i++)
			close(lfds[i]);
	}

err:
	xfree(lfds);
	return ret;
}

#define SETFL_MASK (O_APPEND | O_ASYNC | O_NONBLOCK | O_NDELAY | O_DIRECT | O_NOATIME)
int set_fd_flags(int fd, int flags)
{
	int ret;

	ret = fcntl(fd, F_GETFL, 0);
	if (ret < 0)
		goto err;

	flags = (SETFL_MASK & flags) | (ret & ~SETFL_MASK);

	ret = fcntl(fd, F_SETFL, flags);
	if (ret < 0)
		goto err;

	/* Let's check, that now actual flags contains those we need */
	ret = fcntl(fd, F_GETFL, 0);
	if (ret < 0)
		goto err;

	if (ret != flags) {
		pr_err("fcntl call on fd %d (flags %#o) succeeded, "
		       "but some flags were dropped: %#o\n",
		       fd, flags, ret);
		return -1;
	}
	return 0;

err:
	pr_perror("fcntl call on fd %d (flags %x) failed", fd, flags);
	return -1;
}

static int get_socket_type(int pid, int fd)
{
	int family;
	int lfd;
	int type;

	lfd = open_as_lfd(pid, fd);
	if (lfd < 0) {
		pr_perror("Can't create local fd: pid = %d, fd = %d\n", pid, fd);
		return -1;
	}

	if (dump_opt(lfd, SOL_SOCKET, SO_DOMAIN, &family))
		  return -1;

	switch (family) {
        case AF_UNIX:
		type = FD_TYPES__UNIXSK;
                break;
        case AF_INET:
        case AF_INET6:
                type = FD_TYPES__INETSK;
                break;
	default:
		pr_perror("unsupported socket family=%d\n", family);
		BUG();
	}

	close(lfd);
	return type;
}

int get_fd_type(struct stat *stat, char *fd_path, int fs_type, int pid, int fd)
{
	int type;
	int ret;
	char link[32];

	if (S_ISSOCK(stat->st_mode))
		return get_socket_type(pid, fd);

	/* only read 32 bytes */
	ret = readlink(fd_path, link, sizeof(link));
	if (ret < 0) {
		pr_perror("Can't read link of %s", fd_path);
		return -1;
	}

	if (fs_type == ANON_INODE_FS_MAGIC) {
		if (is_eventfd_link(link)) {
			type = FD_TYPES__EVENTFD;
		} else if (is_eventpoll_link(link)) {
			type = FD_TYPES__EVENTPOLL;
		} else {
			pr_err("Unknow anon fd type!\n");
			return -1;
		}
	}

	if (S_ISREG(stat->st_mode) || S_ISDIR(stat->st_mode) || S_ISLNK(stat->st_mode)) {
		/* TODO: fix memfd dev_id */
		if (is_memfd(stat->st_dev)) {
			type = FD_TYPES__MEMFD;
		} else if (link[1] == '/') {
			type = FD_TYPES__REG;
		} else {
			pr_err("Unknow named fd type!\n");
			return -1;
		}
	}

	if (S_ISFIFO(stat->st_mode)) {
		if (fs_type == PIPEFS_MAGIC) {
			type = FD_TYPES__PIPE;
		} else {
			type = FD_TYPES__FIFO;
		}
	}

	return type;
}

struct fd_desc *alloc_fd_desc(int type)
{
	struct fd_desc *d;
	int size = sizeof(*d);
	struct fd_ops const *ops = NULL;

	switch(type) {
		case FD_TYPES__REG:
			break;
		case FD_TYPES__PIPE:
			ops = &pipe_fd_ops;
			break;
		case FD_TYPES__FIFO:
			ops = &fifo_fd_ops;
			break;
		case FD_TYPES__INETSK:
			ops = &inet_fd_ops;
			break;
		case FD_TYPES__UNIXSK:
			ops = &unix_fd_ops;
			break;
		case FD_TYPES__EVENTFD:
			ops = &eventfd_fd_ops;
			break;
		case FD_TYPES__EVENTPOLL:
			ops = &eventpoll_fd_ops;
			break;
		case FD_TYPES__MEMFD:
			ops = &memfd_fd_ops;
			break;
		default:
			break;
	}

	if (ops != NULL)
		size = ops->size;

	d = xzalloc(size);
	d->ops = ops;

	return d;
}

int open_as_lfd(int pid, int fd)
{
	int pidfd;

	/*
	 * Don't open fd in other process by path "/proc/<pid>/fd/<fd>",
	 * because we will get a "No such file or device" error if the
	 * path is a socket.
	 */
	pidfd = syscall(SYS_pidfd_open, pid, 0);
	if (pidfd == -1) {
		pr_err("Can't get pidfd %d\n", pid);
		/*
		 * If pidfd_open is not supported then pidfd_getfd
		 * will not be supported as well.
		 */
		return -1;
	}

	return syscall(SYS_pidfd_getfd, pidfd, fd, 0);
}

/**
 * open_proc() - open "/proc/self/fd/<fd>"
 *
 * If template process open multiple fds for the same file,
 * different "struct file" structures will be created within
 * kernel. These structures may contain different settings
 * like flags, offset, etc. So when rebuilding fds for forked
 * process, we need to create a set of corresponding fds with
 * this function.
 *
 * On the contrary, if the fd is created through dup(), its has
 * the same "struct file" within kernel. We rebuild shared fds
 * with the same new fd.
 *
 * This function is used for open files from "/proc/self/fd/".
 * For opening files in other process, we should use open_as_lfd()
 * instead.
 */
int open_proc(int fd, int flags)
{
	char path[32];

	sprintf(path, "/proc/self/fd/%d", fd);
	return open(path, flags);
}
