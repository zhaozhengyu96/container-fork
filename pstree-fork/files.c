/*
 * This file is partially copied from https://github.com/checkpoint-restore/criu
 * SPDX-License-Identifier: GPL-2.0
 *
 * This file may have been modified by Bytedance Ltd. and/or its affiliates
 * ("Bytedance's Modifications"). All Bytedance's Modifications are Copyright
 * (2023-2025) Bytedance Ltd. and/or its affiliates.
 */
#define _XOPEN_SOURCE 500
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <linux/fs.h>
#include <linux/limits.h>
#include <linux/major.h>
#include <sys/types.h>
#include <sys/prctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/vfs.h>
#include <sys/ioctl.h>
#include <stdlib.h>
#include <ftw.h>
#include <poll.h>
#include <compel/infect-rpc.h>
#include <compel/infect-util.h>
#include <compel/infect.h>

#include "syscall.h"
#include "pstree.h"
#include "files.h"
#include "common/list.h"
#include "common/lock.h"
#include "pr.h"
#include "common/xmalloc.h"
#include "spy.h"
#include "common/bug.h"
#include "sockets.h"
#include "compel/cmd.h"
#include "file-lock.h"

struct hlist_head fd_desc_hash[FD_TYPES__MAX][FD_HASH_SIZE];
struct list_head file_lock_list = LIST_HEAD_INIT(file_lock_list);

struct fd_desc *lookup_fd_desc(int fd_type, int id)
{
	struct fd_desc *d;

	hlist_for_each_entry(d, &fd_desc_hash[fd_type][id % FD_HASH_SIZE], hash) {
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
	char t[PROC_PATH_MAX];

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

	link = xmalloc(sizeof(*link));
	if (!link) {
		return -1;
	}

	if (fill_fdlink(d, link)) {
		xfree(link);
		return -1;
	}

	d->link = link;

	return 0;
}

#define fdinfo_field(str, field) !strncmp(str, field ":", sizeof(field))

int parse_timer_fdinfo(struct timerfd_info *ti, char *buf, int buf_len, FILE *f)
{
	if (sscanf(buf, "clockid: %d", &ti->clockid) != 1)
		goto parse_err;
	if (!fgets(buf, buf_len, f))
		goto parse_err;
	if (sscanf(buf, "ticks: %llu", (unsigned long long *)&ti->ticks) != 1)
		goto parse_err;
	if (!fgets(buf, buf_len, f))
		goto parse_err;
	if (sscanf(buf, "settime flags: 0%o", &ti->settime_flags) != 1)
		goto parse_err;
	if (!fgets(buf, buf_len, f))
		goto parse_err;
	if (sscanf(buf, "it_value: (%llu, %llu)", (unsigned long long *)&ti->vsec,
			(unsigned long long *)&ti->vnsec) != 2)
		goto parse_err;
	if (!fgets(buf, buf_len, f))
		goto parse_err;
	if (sscanf(buf, "it_interval: (%llu, %llu)", (unsigned long long *)&ti->isec,
			(unsigned long long *)&ti->insec) != 2)
		goto parse_err;

	pr_info("Parsed: clockid %d settime_flags %x ticks %llu "
		"it_value(%llu, %llu) it_interval(%llu, %llu)\n",
		ti->clockid, ti->settime_flags, (unsigned long long)ti->ticks,
		(unsigned long long)ti->vsec, (unsigned long long)ti->vnsec, (unsigned long long)ti->isec,
		(unsigned long long)ti->insec);

	return 0;

parse_err:
	pr_perror("Timerfd Format error");
	return -1;
}

static char nybble(const char n)
{
	if (n >= '0' && n <= '9')
		return n - '0';
	else if (n >= 'A' && n <= 'F')
		return n - ('A' - 10);
	else if (n >= 'a' && n <= 'f')
		return n - ('a' - 10);
	return 0;
}

static int parse_fhandle_encoded(char *tok, struct fh_handle *fh)
{
	char *d = (char *)fh->handle;
	char *orig = tok;
	int i = 0;
	int dis = 0;

	memzero(d, pb_repeated_size(fh, handle));

	while (*tok == ' ')
		tok++;

	while (*tok && *tok != ' ') {
		if (i >= pb_repeated_size(fh, handle))
			break;
		d[i++] = (nybble(tok[0]) << 4) | nybble(tok[1]);
		if (tok[1])
			tok += 2;
		else
			break;
	}

	dis = tok - orig;
	return dis;
}

static int parse_fdinfo(pid_t pid, int fd, struct fd_desc *d)
{
	unsigned long long val;
	char buf[PROC_STR_MAX];
	int ret;
	FILE *f;

	sprintf(buf, "/proc/%d/fdinfo/%d", pid, fd);
	f = fopen(buf, "r");
	if (!f) {
		pr_perror("fopen %s failed", buf);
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
			if (!info->capacity || info->nr_tfd == info->capacity) {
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

		if (fdinfo_field(buf, "clockid")) {
			struct timerfd_info *ti;
			ti = container_of(d, struct timerfd_info, d);
			ret = parse_timer_fdinfo(ti, buf, PROC_STR_MAX, f);
			if (ret)
				return ret;
			continue;
		}

		if (fdinfo_field(buf, "sigmask")) {
			struct signalfd_info *si;

			si = container_of(d, struct signalfd_info, d);
			ret = sscanf(buf, "sigmask: %llx", (unsigned long long *)&si->sigmask);
			if (ret != 1)
				return -1;
			continue;
		}

		if (fdinfo_field(buf, "Pid")) {
			struct pidfd_info *pi;
			pi = container_of(d, struct pidfd_info, d);
			ret = sscanf(buf, "Pid:\t%lld", (unsigned long long *)&pi->pid);
			if (ret != 1)
				return -1;
			continue;
		}

		if (fdinfo_field(buf, "lock")) {
			struct file_lock *fl;
			char *flock_status = buf + sizeof("lock:\t") - 1;

			/*
			 * The lock status can be empty when the owner of the
			 * lock is invisible from our PID namespace.
			 * This unfortunate behavior is fixed in kernels v4.19
			 * and up (see commit 1cf8e5de40).
			 */
			if (flock_status[0] == '\0')
				continue;

			fl = alloc_file_lock();
			if (!fl) {
				pr_perror("Alloc file lock failed!");
				return -1;
			}

			if (parse_file_lock_buf(flock_status, fl, 0)) {
				xfree(fl);
				return -1;
			}

			if (fl->flag == FL_UNKNOWN) {
				pr_err("Unknown file lock!\n");
				return -1;
			}
			if (!strncmp(fl->end, "EOF", 3))
				fl->len = 0;
			else
				fl->len = (atoll(fl->end) + 1) - fl->start;

			fl->pid = pid;
			fl->fd = fd;
			fl->d = d;
			list_add_tail(&fl->list, &file_lock_list);
		}

		if (fdinfo_field(buf, "inotify wd")) {
			struct inotify_info *ie;
			struct inotify_wd *ify;
			struct fh_handle *fh;
			int hoff, i, dis;

			ie = container_of(d, struct inotify_info, d);
			ify = xmalloc(sizeof(struct inotify_wd));
			fh  = xmalloc(sizeof(struct fh_handle));

			ify->f_handle = fh;
			fh->n_handle = MIN_HANDLES;
			fh->handle = xmalloc(MIN_HANDLES * sizeof(uint64_t));

			ret = sscanf(buf,
				     "inotify wd:%x ino:%lx sdev:%x "
				     "mask:%x ignored_mask:%x "
				     "fhandle-bytes:%x fhandle-type:%x "
				     "f_handle: %n",
				     &ify->wd, &ify->i_ino, &ify->s_dev, &ify->mask, &ify->ignored_mask,
				     &ify->f_handle->bytes, &ify->f_handle->type, &hoff);
			if (ret != 7)
				return -1;

			dis = parse_fhandle_encoded(buf + hoff, ify->f_handle);
			ret = sscanf(buf + hoff + dis, " path:%s", ify->path);
			if (ret != 1)
				return -1;

			pr_debug("inotify path: %s\n", ify->path);

			i = ie->n_wd++;
			if (xrealloc_safe(&ie->wd, ie->n_wd * sizeof(struct inotify_wd *)))
				return -1;

			ie->wd[i] = ify;

			continue;
		}
	}

	fclose(f);
	return 0;
}

static int fill_fds_fown(struct fd_desc *d)
{
	int ret, lfd;
	struct f_owner_ex owner_ex;
	uint32_t v[2];
	struct fown *fown = &d->fown;

	lfd = open_as_lfd(d->pid, d->fd);
	if (lfd < 0) {
		pr_perror("open_as_lfd failed pid = %d, fd = %d",
			  d->pid, d->fd);
		return -1;
	}

	ret = fcntl(lfd, F_GETFL, 0);
	if (ret < 0) {
		pr_perror("fcntl(%d, F_GETFL)", lfd);
		goto out;
	}

	/*
	 * For O_PATH opened files there is no owner at all.
	 */
	if (ret & O_PATH) {
		ret = 0;
		goto out;
	}

	ret = fcntl(lfd, F_GETSIG, 0);
	if (ret < 0) {
		pr_perror("Can't get owner signum on %d", lfd);
		goto out;
	}
	fown->signum = ret;

	if (fcntl(lfd, F_GETOWN_EX, (long)&owner_ex) < 0) {
		pr_perror("fcntl(%d, F_GETOWN_EX)", lfd);
		goto out;
	}

	/*
	 * Simple case -- nothing is changed.
	 */
	if (!owner_ex.pid) {
		ret = 0;
		goto out;
	}

	if (fcntl(lfd, F_GETOWNER_UIDS, (long)&v) < 0) {
		pr_perror("fcntl(%d, F_GETOWNER_UIDS)", lfd);
		goto out;
	}

	fown->uid = v[0];
	fown->euid = v[1];
	fown->pid_type = owner_ex.type;
	fown->pid = owner_ex.pid;
	ret = 0;
out:
	close(lfd);
	return ret;
}

int dump_fd_desc(struct fd_desc *d)
{
	if (parse_fdinfo(d->pid, d->fd, d)) {
		pr_err("Get pid=%d fd=%d fdinfo failed\n", d->pid, d->fd);
		return -1;
	}

	if (fill_fds_fown(d)) {
		pr_err("fill_fds_fown pid=%d fd=%d failed\n", d->pid, d->fd);
		return -1;
	}

	if (d->ops && d->ops->dump(-1, d)) {
		pr_err("id = %d type = %d dump failed.\n", d->id, d->fd_type);
		return -1;
	}

	return 0;
}

int dump_one_fdtype(int type)
{
	struct fd_desc *d;

	for_each_fd_desc_of_type(d, type) {
		if (dump_fd_desc(d))
			return -1;
	}

	return 0;
}

static int cap_parse(char *str, unsigned int *res)
{
	int i, ret;

	for (i = 0; i < PROC_CAP_SIZE; i++) {
		ret = sscanf(str, "%08x", &res[PROC_CAP_SIZE - 1 - i]);
		if (ret != 1)
			return -1;
		str += 8;
	}

	return 0;
}

int parse_capability(int pid, capability_t *c)
{
	FILE *f;
	int ret = -1;
	char buf[PROC_STR_MAX];

	sprintf(buf, "/proc/%d/status", pid);
	f = fopen(buf, "r");
	if (!f) {
		pr_perror("Unable to open proc status file");
		return -1;
	}

	while (fgets(buf, sizeof(buf), f)) {
		if (!strncmp(buf, "CapInh:", 7)) {
			if (cap_parse(buf + 8, c->cap_inh))
				goto err_parse;
			continue;
		}

		if (!strncmp(buf, "CapEff:", 7)) {
			if (cap_parse(buf + 8, c->cap_eff))
				goto err_parse;
			continue;
		}

		if (!strncmp(buf, "CapPrm:", 7)) {
			if (cap_parse(buf + 8, c->cap_prm))
				goto err_parse;
			continue;
		}

		if (!strncmp(buf, "CapBnd:", 7)) {
			if (cap_parse(buf + 8, c->cap_bnd))
				goto err_parse;
			/* the last one */
			break;
		}
	}

	ret = 0;

 err_parse:
	if (ret)
		pr_err("Error parsing proc status file\n");

	fclose(f);
	return ret;
}

int get_root_fd(int pid)
{
	int fd;
	char t[PROC_PATH_MAX];

	snprintf(t, sizeof(t), "/proc/%d/root", pid);
	fd = open(t, O_DIRECTORY | O_PATH);
	if (fd < 0) {
		pr_perror("Can't open the task root %s", t);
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
	dir = (char *)xmalloc(len + 1);
	BUG_ON(!dir);

	for (i = 2; i <= len; i++) {
		if (path[i] == '/') {
			strncpy(dir, path, i);
			dir[i] = '\0';
			if (mkdirat(fd, dir, S_IRWXUGO) && errno != EEXIST) {
				pr_perror("mkdirat %s failed", dir);
				xfree(dir);
				return -1;
			}
		}
	}

	xfree(dir);
	return 0;
}

/* this fill anything we know except fdtree infomation */
struct fd_desc* create_fd_desc(int pid, int fd, int pid_idx)
{
	char fd_path[PROC_PATH_MAX];
	struct stat s;
	struct statfs fsbuf;
	struct fd_desc *d;
	int fd_type;

	sprintf(fd_path, "/proc/%d/fd/%d", pid, fd);
	if (stat(fd_path, &s)) {
		pr_perror("pid=%d fstat fd=%d failed", pid, fd);
		return NULL;
	}

	/* get fs_type first */
	if (statfs(fd_path, &fsbuf)) {
		pr_perror("pid=%d statfs fd=%d failed", pid, fd);
		return NULL;
	}

	fd_type = get_fd_type(&s, fd_path, fsbuf.f_type, pid, fd);
	d = alloc_fd_desc(fd_type);
	d->pid = pid;
	d->pid_idx = pid_idx;
	d->fd = fd;
	d->stat = s;
	d->fs_type = fsbuf.f_type;
	d->fd_type = fd_type;
	d->flags &= ~O_CLOEXEC;
	d->peer = NULL;
	d->rebuild_fd = -1;

	/* report error lazily allows sanity checker to go further */
	if (fd_type < 0) {
		pr_err("invalid fd type %d: %s\n", fd_type, fd_path);
		return NULL;
	}

	return d;
}

int rebuild_one_fdtype(int type)
{
	struct fd_desc *d;
	int new_fd;
	int ret;

	if (type == FD_TYPES__REG && prepare_remaps()) {
		pr_err("prepare_remaps failed\n");
		return -1;
	}

	for_each_fd_desc_of_type(d, type) {
		/* fd may be rebuilt by peer */
		if (d->rebuild_fd < 0 && d->ops && d->ops->open) {
			ret = d->ops->open(d, &new_fd);
			if (ret < 0) {
				pr_err("rebuild pid %d, fd %d open failed.\n", d->pid, d->fd);
				return -1;
			}
		}
	}

	if (type == FD_TYPES__INETSK && post_open_inet_sk()) {
		pr_err("post open inet_sk failed.\n");
		return -1;
	} else if (type == FD_TYPES__MEMFD && apply_memfd_seals()) {
		pr_err("apply_memfd_seals failed.\n");
		return -1;
	} else if (type == FD_TYPES__REG && try_clean_remaps()) {
		pr_err("try_clean_remaps failed\n");
		return -1;
	}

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

static struct fown *fown_item(struct fown *pitem, struct fown *fown)
{
	int vpid = 0;

	if (fown->pid) {
		vpid = get_vpid(fown->pid);
		if (vpid < 0)
			return NULL;
	}
	memcpy(pitem, fown, sizeof(struct fown));
	pitem->pid = vpid;

	return pitem;
}

int rebuild_fown(int idx)
{
	struct fd_desc *d;
	struct fown_args *args;
	struct fown *pown;
	int nr_fds = 0;
	int pid;

	pid = get_pid_by_idx(idx);
	args = compel_parasite_args(ctl_arr[idx], *args);

	for_each_fd_desc(d) {
		if (idx != d->pid_idx)
			continue;
		pown = &args->fown[nr_fds];
		d->fown.fd = d->fd;
		pown = fown_item(pown, &d->fown);
		if (!pown) {
			pr_err("fown_item failed");
			return -1;
		}

		pr_debug("task: %d nr_fd = %d, fd = %d, uid = %d, euid = %d, vpid = %d, "
			 "pid_type = %d, signum = %d\n", pid, nr_fds, pown->fd, pown->uid,
			 pown->euid, pown->pid, pown->pid_type, pown->signum);

		nr_fds++;
	}

	if (nr_fds) {
		args->nr = nr_fds;
		if (compel_rpc_call_sync(PARASITE_CMD_FOWN, ctl_arr[idx])) {
			pr_err("Can't run parasite command %d\n", PARASITE_CMD_FOWN);
			return -1;
		}
	}

	return 0;
}

static int get_socket_type(int pid, int fd)
{
	int family;
	int lfd;
	int type;

	lfd = open_as_lfd(pid, fd);
	if (lfd < 0) {
		pr_perror("Can't create local fd: pid = %d, fd = %d", pid, fd);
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
		pr_perror("unsupported socket family=%d", family);
		BUG();
	}

	close(lfd);
	return type;
}

int get_fd_type(struct stat *stat, char *fd_path, int fs_type, int pid, int fd)
{
	int type = -1;
	int ret;
	char link[32]; /* only read 32 bytes */

	if (S_ISSOCK(stat->st_mode))
		return get_socket_type(pid, fd);

	ret = readlink(fd_path, link, sizeof(link));
	if (ret < 0) {
		pr_perror("Can't read link of %s", fd_path);
		return -1;
	}
	link[ret] = '\0';

	if (fs_type == ANON_INODE_FS_MAGIC) {
		if (is_eventfd_link(link)) {
			type = FD_TYPES__EVENTFD;
		} else if (is_eventpoll_link(link)) {
			type = FD_TYPES__EVENTPOLL;
		} else if (is_timerfd_link(link)) {
			type = FD_TYPES__TIMERFD;
		} else if (is_inotify_link(link)) {
			type = FD_TYPES__INOTIFY;
		} else if (is_signalfd_link(link)) {
			type = FD_TYPES__SIGNALFD;
		} else if (is_pidfd_link(link)) {
			type = FD_TYPES__PIDFD;
		} else {
			pr_err("Unknow anon fd type, link=%s\n", link);
			return -1;
		}

		return type;
	}

	if (S_ISREG(stat->st_mode) || S_ISDIR(stat->st_mode) || S_ISLNK(stat->st_mode)) {
		/* TODO: fix memfd dev_id */
		if (is_memfd(stat->st_dev)) {
			type = FD_TYPES__MEMFD;
		} else if (link[0] == '/') {
			type = FD_TYPES__REG;
		} else {
			pr_err("Unknow named fd type!\n");
			return -1;
		}

		return type;
	}

	if (S_ISFIFO(stat->st_mode)) {
		if (fs_type == PIPEFS_MAGIC) {
			type = FD_TYPES__PIPE;
		} else {
			type = FD_TYPES__FIFO;
		}

		return type;
	}

	if (S_ISCHR(stat->st_mode)) {
		if (is_supported_chrdev(link)) {
			type = FD_TYPES__REG;
		} else if (is_tty_dev(link)) {
			pr_warn("tty device is not isolated\n");
			type = FD_TYPES__TTY;
		}

		return type;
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
			ops = &reg_fd_ops;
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
		case FD_TYPES__TIMERFD:
			ops = &timer_fd_ops;
			break;
		case FD_TYPES__INOTIFY:
			ops = &inotify_fd_ops;
			break;
		case FD_TYPES__SIGNALFD:
			ops = &signal_fd_ops;
			break;
		case FD_TYPES__PIDFD:
			ops = &pid_fd_ops;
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

static int get_pidfd(int pid, int *new_fd)
{
	struct pid_info *p;
	int pidfd;

	p = get_pid_info(pid);
	if (!p) {
		pidfd = syscall(SYS_pidfd_open, pid, 0);
		if (pidfd >= 0)
			*new_fd = 1;
	} else {
		pidfd = p->pidfd;
	}

	return pidfd;
}

int open_as_lfd(int pid, int fd)
{
	int pidfd, lfd;
	int new_fd = 0;

	pidfd = get_pidfd(pid, &new_fd);
	if (pidfd < 0) {
		pr_err("Can't get pidfd %d\n", pid);
		return -1;
	}
	/*
	 * Don't open fd in other process by path "/proc/<pid>/fd/<fd>",
	 * because we will get a "No such file or device" error if the
	 * path is a socket.
	 */
	lfd = syscall(SYS_pidfd_getfd, pidfd, fd, 0);
	if (new_fd)
		close(pidfd);
	return lfd;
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
	char path[PROC_PATH_MAX];

	sprintf(path, "/proc/self/fd/%d", fd);
	return open(path, flags);
}

static int copyto(const char *fpath, const struct stat *sb, int flag,
		  struct FTW *w)
{
	int rfd, wfd;

	if (flag == FTW_F) {
		rfd = open(fpath, O_RDONLY);
		wfd = openat(udat.ns_root_fd, fpath, O_CREAT | O_WRONLY, sb->st_mode);
		if (wfd < 0) {
			pr_perror("Fail to create file %s in target container", fpath);
			return -1;
		}

		/* tempfs reflink */
		if (ioctl(wfd, FICLONE, rfd) == -1) {
			pr_perror("Fail to copy file %s", fpath);
			return -1;
		}

		close(rfd);
		close(wfd);
	} else if (flag == FTW_D) {
		mkdirat(udat.ns_root_fd, (char *)fpath, sb->st_mode);
	}

	return 0;
}

/*
 * copy tmpfs from template container to target container.
 */
int copy_tmpfs(void)
{
	int prev_cwd_fd;
	int prev_root_fd;
	int ret = -1;

	prev_cwd_fd = open(".", O_RDONLY);
	if (prev_cwd_fd < 0) {
		pr_perror("Can't open current dir");
		return -1;
	}

	prev_root_fd = open("/", O_RDONLY);
	if (prev_root_fd < 0) {
		pr_perror("Can't open current root");
		goto err;
	}

	if (fchdir(udat.tpid_ns_root_fd) || chroot(".")) {
		pr_perror("Unable to change root dir");
		goto err;
	}

	if (nftw("./run", copyto, 500, 0)) {
		pr_perror("Fail to copy tmpfs /run");
		goto err;
	}

	if (nftw("./dev/shm", copyto, 500, 0)) {
		pr_perror("Fail to copy tmpfs /dev/shm");
		goto err;
	}

	if (fchdir(prev_root_fd) || chroot(".")) {
		pr_perror("Unable to revert root dir");
		goto err;
	}

	if (fchdir(prev_cwd_fd)) {
		pr_perror("Can't revert working dir");
		goto err;
	}

	ret = 0;
err:
	close(prev_cwd_fd);
	close(prev_root_fd);
	return ret;
}


bool is_ghost_file(const char *name)
{
	const char *dstr = " (deleted)";
	const size_t dstr_len = 10;
	int len = strlen(name);

	if (len <= dstr_len)
		return false;
	if (!strcmp(&name[len - dstr_len], dstr))
		return true;

	return false;
}

bool strip_deleted(char *name, int len)
{
	const size_t del_len = 10;

	if (is_ghost_file(name)) {
		name[len - del_len] = '\0';
		return 1;
	}
	return 0;
}

/**
 * rm_parent_dirs() - remvoe parent directories relative to a dirfd
 *
 * See make_parent_dirs_if_need().
 */
void rm_parent_dirs(int mntns_root, char *path, int count)
{
	char *p, *prev = NULL;

	if (!count)
		return;

	while (count > 0) {
		count -= 1;
		p = strrchr(path, '/');
		if (p)
			*p = '\0';
		if (prev)
			*prev = '/';

		if (unlinkat(mntns_root, path, AT_REMOVEDIR))
			pr_perror("Can't remove %s AT %d", path, mntns_root);
		else
			pr_debug("Unlinked parent dir: %s AT %d, dst_nspid %d\n", path, mntns_root, udat.dst_nspid);
		prev = p;
	}

	if (prev)
		*prev = '/';
}

/**
 * make_parent_dirs_if_need() - create parent directories relative to a dirfd
 * @mntns_root: a directory file descriptor
 * @path: relative pathname, started with '.'
 *
 * Construct parent dir name and mkdir parent/grandparents if they're not exist.
 * Return the number of created directories for rm_parent_dirs().
 */
int make_parent_dirs_if_need(int mntns_root, char *path)
{
	char *p, *last_delim;
	int err, count = 0;
	struct stat st;

	if (path[0] == '/') {
		pr_err("Can't support absolute path %s\n", path);
		return -1;
	}

	p = last_delim = strrchr(path, '/');
	if (!p)
		return 0;
	*p = '\0';

	if (fstatat(mntns_root, path, &st, AT_EMPTY_PATH) == 0)
		goto out;
	if (errno != ENOENT) {
		pr_perror("Can't stat %s", path);
		count = -1;
		goto out;
	}

	p = path;
	do {
		p = strchr(p, '/');
		if (p)
			*p = '\0';

		err = mkdirat(mntns_root, path, 0777);
		if (err && errno != EEXIST) {
			pr_perror("Can't create dir: %s AT %d", path, mntns_root);
			rm_parent_dirs(mntns_root, path, count);
			count = -1;
			goto out;
		} else if (!err) {
			pr_debug("Created parent dir: %s AT %d, dst_nspid %d\n", path, mntns_root, udat.dst_nspid);
			count++;
		}

		if (p)
			*p++ = '/';
	} while (p);
out:
	*last_delim = '/';
	return count;
}

int fd_has_data(int lfd)
{
	struct pollfd pfd = { lfd, POLLIN, 0 };
	int ret;

	ret = poll(&pfd, 1, 0);
	if (ret < 0) {
		pr_perror("poll() failed");
	}

	return ret;
}

static int cr_fchpermat(int dirfd, const char *path, uid_t new_uid, gid_t new_gid, mode_t new_mode, int flags)
{
	struct stat st;
	int ret;

	/*
	 * Since there is no need to support userns, compared to CRIU,
	 * we have deleted the logic of uid gid rebuild.
	 */
	if (fstatat(dirfd, path, &st, flags) < 0) {
		pr_perror("Unable to stat [%d]/%s", dirfd, path);
		return -1;
	}

	if (new_mode == st.st_mode)
		return 0;

	if (S_ISLNK(st.st_mode)) {
		/*
		 * We have no lchmod() function, and fchmod() will fail on
		 * O_PATH | O_NOFOLLOW fd. Yes, we have fchmodat()
		 * function and flag AT_SYMLINK_NOFOLLOW described in
		 * man 2 fchmodat, but it is not currently implemented. %)
		 */
		return 0;
	}

	if (!*path && flags & AT_EMPTY_PATH)
		ret = fchmod(dirfd, new_mode);
	else
		ret = fchmodat(dirfd, path, new_mode, flags & ~(AT_SYMLINK_NOFOLLOW | AT_EMPTY_PATH));
	if (ret < 0)
		pr_perror("Unable to set perms %o on [%d]/%s", new_mode, dirfd, path);

	return ret;
}

int cr_fchperm(int fd, uid_t new_uid, gid_t new_gid, mode_t new_mode)
{
	return cr_fchpermat(fd, "", new_uid, new_gid, new_mode, AT_EMPTY_PATH);
}

/*
 * This shows useful optimization information for C/R:
 * 1. dup fds, which shows by shared_list, referred as shared fd;
 * 2. same inode fds but not dupped(memfd/fifo/pipe), referred as peer;
 * 3. connection pair fds(inet/unix), referred as peer too;
 *
 * The two cases referred by peer is easy to judge with context.
 */
void show_special_fds(void)
{
	if (!show_debug_info())
		return;

	show_shared_fd();
	show_memfd_peer();
	show_pipe_peer();
	show_fifo_peer();
	show_tcp_peer();
	show_unix_peer();
}
