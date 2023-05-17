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

static int do_dump_gen_file(struct fd_parms *p, int lfd, const struct fdtype_ops *ops)
{
	int ret = -1;
	int id;

	// FIXME: skip duplicated fd
	ret = ops->dump(lfd, id, p);

	return ret;
}

static int read_fd_link(int lfd, char *buf, size_t size)
{
	char t[32];
	ssize_t ret;

	snprintf(t, sizeof(t), "/proc/self/fd/%d", lfd);
	ret = readlink(t, buf, size);
	if (ret < 0) {
		pr_perror("Can't read link of fd %d", lfd);
		return -1;
	} else if ((size_t)ret >= size) {
		pr_err("Buffer for read link of fd %d is too small\n", lfd);
		return -1;
	}
	buf[ret] = 0;

	return ret;
}

int fill_fdlink(int lfd, const struct fd_parms *p, struct fd_link *link)
{
	int len;

	link->name[0] = '.';

	len = read_fd_link(lfd, &link->name[1], sizeof(link->name) - 1);
	if (len < 0) {
		pr_err("Can't read link for pid %d fd %d\n", p->pid, p->fd);
		return -1;
	}

	link->len = len + 1;

	return 0;
}

static int fill_fd_params(int pid, int fd, int lfd, struct fd_opts *opts, struct fd_parms *p)
{
	int ret;
	struct statfs fsbuf;
	struct fdinfo_common fdinfo = { .mnt_id = -1, .owner = pid };

	if (fstat(lfd, &p->stat) < 0) {
		pr_perror("Can't stat fd %d", lfd);
		return -1;
	}

	if (fstatfs(lfd, &fsbuf) < 0) {
		pr_perror("Can't statfs fd %d", lfd);
		return -1;
	}

	// FIXME: copy these code in later
	//if (parse_fdinfo_pid(pid, fd, FD_TYPES__UND, &fdinfo))
	//	return -1;

	p->fs_type = fsbuf.f_type;
	p->fd = fd;
	p->pos = fdinfo.pos;
	/*
	 * The kernel artificially adds the O_CLOEXEC flag on the file pointer
	 * flags by looking at the flags on the file descriptor (see kernel
	 * code fs/proc/fd.c). FD_CLOEXEC is a file descriptor property, which
	 * is saved in fd_flags.
	 */
	p->flags = fdinfo.flags & ~O_CLOEXEC;
	p->mnt_id = fdinfo.mnt_id;
	p->pid = pid;
	p->fd_flags = opts->flags;

	pr_info("%d fdinfo %d: pos: %#16x flags: %16o/%#x\n", pid, fd, p->pos, p->flags,
		(int)p->fd_flags);

	if (p->flags & O_PATH)
		ret = 0;
	else
		ret = fcntl(lfd, F_GETSIG, 0);
	if (ret < 0) {
		pr_perror("Can't get owner signum on %d", lfd);
		return -1;
	}
	p->fown.signum = ret;

	if (opts->fown.pid == 0)
		return 0;

	p->fown.pid = opts->fown.pid;
	p->fown.pid_type = opts->fown.pid_type;
	p->fown.uid = opts->fown.uid;
	p->fown.euid = opts->fown.euid;

	return 0;
}

static int dump_one_file(int pid, int fd, int lfd, struct fd_opts *opts, struct parasite_ctl *ctl,
			 struct drain_args *dfds)
{
	struct fd_parms p = FD_PARMS_INIT;
	const struct fdtype_ops *ops;
	struct fd_link link;

	if (fill_fd_params(pid, fd, lfd, opts, &p) < 0) {
		pr_err("Can't get stat on %d\n", fd);
		return -1;
	}

	p.fd_ctl = ctl; /* Some dump_opts require this to talk to parasite */
	p.dfds = dfds; /* epoll needs to verify if target fd exist */

#if 0
	if (S_ISSOCK(p.stat.st_mode))
		return dump_socket(&p, lfd, e);

	if (p.fs_type == ANON_INODE_FS_MAGIC) {
		char link[32];

		if (read_fd_link(lfd, link, sizeof(link)) < 0)
			return -1;

		if (is_eventfd_link(link))
			ops = &eventfd_dump_ops;
		else if (is_eventpoll_link(link))
			ops = &eventpoll_dump_ops;
		else if (is_inotify_link(link))
			ops = &inotify_dump_ops;
		else if (is_fanotify_link(link))
			ops = &fanotify_dump_ops;
		else if (is_signalfd_link(link))
			ops = &signalfd_dump_ops;
		else if (is_timerfd_link(link))
			ops = &timerfd_dump_ops;
#ifdef CONFIG_HAS_LIBBPF
		else if (is_bpfmap_link(link))
			ops = &bpfmap_dump_ops;
#endif
		else
			pr_err("Unknow fd type!\n");
			return -1;

		return do_dump_gen_file(&p, lfd, ops);
	}

	if (S_ISREG(p.stat.st_mode) || S_ISDIR(p.stat.st_mode) || S_ISLNK(p.stat.st_mode)) {
		if (fill_fdlink(lfd, &p, &link))
			return -1;

		p.link = &link;

		if (is_memfd(p.stat.st_dev))
			ops = &memfd_dump_ops;
		else if (link.name[1] == '/')
			ops = &regfile_dump_ops;
		else if (check_ns_proc(&link))
			ops = &nsfile_dump_ops;
		else
			return -1;

		return do_dump_gen_file(&p, lfd, ops);
	}

	if (S_ISFIFO(p.stat.st_mode)) {
		if (p.fs_type == PIPEFS_MAGIC)
			ops = &pipe_dump_ops;
		else
			ops = &fifo_dump_ops;

		return do_dump_gen_file(&p, lfd, ops);
	}

#endif
	pr_err("Unknow fd type!\n");
	return -1;
}

int dump_task_files_seized(struct parasite_ctl *ctl, struct drain_args *dfds)
{
	int *lfds = NULL;
	struct fd_opts *opts = NULL;
	int i, ret = -1;
	int off, nr_fds = min((int)PARASITE_MAX_FDS, dfds->nr_fds);
	int pid;

	lfds = xmalloc(nr_fds * sizeof(int));
	if (!lfds)
		goto err;

	opts = xmalloc(nr_fds * sizeof(struct fd_opts));
	if (!opts)
		goto err;

	ret = 0; /* Don't fail if nr_fds == 0 */
	for (off = 0; ret == 0 && off < dfds->nr_fds; off += nr_fds) {
		if (nr_fds + off > dfds->nr_fds)
			nr_fds = dfds->nr_fds - off;

		ret = drain_fds_seized(ctl, dfds, nr_fds, off, lfds, opts);
		if (ret)
			goto err;

		for (i = 0; i < nr_fds; i++) {
			ret = dump_one_file(pid, dfds->fds[i + off], lfds[i], opts + i, ctl, dfds);
			if (ret)
				break;
		}

		for (i = 0; i < nr_fds; i++)
			close(lfds[i]);
	}

err:
	xfree(opts);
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

int restore_fown(int fd, struct fown *fown)
{
	struct f_owner_ex owner;
	uid_t uids[3];

	if (fown->signum) {
		if (fcntl(fd, F_SETSIG, fown->signum)) {
			pr_perror("Can't set signal");
			return -1;
		}
	}

	/* May be untouched */
	if (!fown->pid)
		return 0;

	if (getresuid(&uids[0], &uids[1], &uids[2])) {
		pr_perror("Can't get current UIDs");
		return -1;
	}

	if (setresuid(fown->uid, fown->euid, uids[2])) {
		pr_perror("Can't set UIDs");
		return -1;
	}

	owner.type = fown->pid_type;
	owner.pid = fown->pid;

	if (fcntl(fd, F_SETOWN_EX, &owner)) {
		pr_perror("Can't setup %d file owner pid", fd);
		return -1;
	}

	if (setresuid(uids[0], uids[1], uids[2])) {
		pr_perror("Can't revert UIDs back");
		return -1;
	}

	if (prctl(PR_SET_DUMPABLE, 1, 0))
		pr_perror("Unable to set PR_SET_DUMPABLE");

	return 0;
}

int rst_file_params(int fd, struct fown *fown, int flags)
{
	if (set_fd_flags(fd, flags) < 0)
		return -1;
	if (restore_fown(fd, fown) < 0)
		return -1;
	return 0;
}

int rebuild_fd(struct file_desc *d)
{
	int ret;
	int new_fd;

	ret = d->ops->open(d, &new_fd);

	return ret;
}

int get_fd_type(struct stat *stat, char *fd_path, int fs_type)
{
	int type;
	int ret;
	char link[32];

	/* TODO: fix socket fd type */
	if (S_ISSOCK(stat->st_mode))
		return -1;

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
