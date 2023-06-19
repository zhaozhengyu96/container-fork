#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/prctl.h>
#include <ctype.h>
#include <sys/sendfile.h>
#include <sched.h>
#include <sys/capability.h>
#include <sys/mount.h>
#include <elf.h>

#include "files.h"
#include "pr.h"
#include "spy.h"
#include "common/xmalloc.h"

struct reg_file_info {
	struct fd_desc d;
	bool size_mode_checked;
	char *path;

	char *name;
	bool has_mode;
	bool has_size;
	bool deleted;
};

static bool should_check_size(int flags)
{
	/* Skip size if file has O_APPEND and O_WRONLY flags (e.g. log file). */
	if (((flags & O_ACCMODE) == O_WRONLY) && (flags & O_APPEND))
		return false;

	return true;
}

int dump_one_reg_file(int lfd, struct fd_desc *d)
{
	struct fd_link _link, *link;
	struct reg_file_info *rfi;
	static char dot[] = ".";

	rfi = container_of(d, struct reg_file_info, d);
	if (!d->link) {
		if (fill_fdlink(d, &_link))
			return -1;
		link = &_link;
	} else
		link = d->link;

	pr_info("Dumping path for %d fd via self %d [%s]\n", d->fd, lfd, &link->name[1]);
	rfi->deleted = strip_deleted(link->name, link->len);

	/*
	 * The regular path we can handle should start with slash.
	 */
	if (link->name[1] != '/') {
		pr_err("The path [%s] is not supported\n", &link->name[1]);
		return -1;
	}

	rfi->name = xstrdup(&link->name[1]);
	rfi->has_mode = true;
	rfi->size_mode_checked = false;

	if (S_ISREG(d->stat.st_mode) && should_check_size(d->flags))
		rfi->has_size = true;

	/* change "/foo" into "foo" and "/" into "." */
	if (rfi->name[1] == '\0')
		rfi->path = xstrdup(dot);
	else
		rfi->path = xstrdup(rfi->name + 1);

	return 0;
}

int open_path(struct fd_desc *d, int (*open_cb)(int mntns_root, struct fd_desc *, void *), void *arg)
{
	int tmp, mntns_root;
	struct reg_file_info *rfi;

	mntns_root = udat.ns_root_fd;
	rfi = container_of(d, struct reg_file_info, d);

	if (rfi->deleted) {
		pr_warn("WARN: Invisible file %s not supported now\n", rfi->path);
		return -1;
	}

	tmp = open_cb(mntns_root, d, arg);
	if (tmp < 0) {
		pr_perror("Can't open file %s", rfi->path);
		return -1;
	}

	if ((rfi->has_size || rfi->has_mode) && !rfi->size_mode_checked) {
		struct stat st;

		if (fstat(tmp, &st) < 0) {
			pr_perror("Can't fstat opened file");
			return -1;
		}

		if (rfi->has_mode && (st.st_mode != d->stat.st_mode)) {
			pr_err("File %s has bad mode 0%o (expect 0%o)\n", rfi->path, (int)st.st_mode, d->stat.st_mode);
			return -1;
		}

		if (rfi->has_size && (st.st_size != d->stat.st_size)) {
			pr_err("File %s has bad size %lu (expect %lu )\n", rfi->path, st.st_size, d->stat.st_size);
			return -1;
		}

		/*
		 * This is only visible in the current process, so
		 * change w/o locks. Other tasks sharing the same
		 * file will get one via unix sockets.
		 */
		rfi->size_mode_checked = true;
	}

	return tmp;
}

static int do_open_reg_noseek(int ns_root_fd, struct fd_desc *d, void *arg)
{
	struct reg_file_info *rfi;
	u32 flags = *(u32 *)arg;
	int fd;

	rfi = container_of(d, struct reg_file_info, d);

	/* unnamed temporary files are restored as ghost files */
	flags &= ~O_TMPFILE;

	fd = openat(ns_root_fd, rfi->path, flags);
	if (fd < 0) {
		pr_perror("Can't open file %s on restore", rfi->path);
		return fd;
	}

	return fd;
}

static int do_open_reg(int ns_root_fd, struct fd_desc *d, void *arg)
{
	int fd;

	fd = do_open_reg_noseek(ns_root_fd, d, &d->flags);
	if (fd < 0)
		return fd;

	/*
	 * O_PATH opened files carry empty fops in kernel,
	 * just ignore positioning at all.
	 */
	if (!(d->flags & O_PATH)) {
		if (d->pos != -1ULL && lseek(fd, d->pos, SEEK_SET) < 0) {
			pr_perror("Can't restore file pos");
			close(fd);
			return -1;
		}
	}

	return fd;
}

static int open_reg_file(struct fd_desc *d, int *new_fd)
{
	int tmp;

	if (S_ISCHR(d->stat.st_mode)) {
		pr_warn("WARN: chrdev is not supported now\n");
		return -1;
	}

	tmp = open_path(d, do_open_reg, NULL);
	if (tmp < 0)
		return -1;
	*new_fd = tmp;
	d->rebuild_fd = tmp;
	return 0;
}

static char *reg_file_path(struct fd_desc *d, char *buf, size_t s)
{
	struct reg_file_info *rfi;

	rfi = container_of(d, struct reg_file_info, d);
	return rfi->path;
}

const struct fd_ops reg_fd_ops = {
	.size = sizeof(struct reg_file_info),
	.dump = dump_one_reg_file,
	.open = open_reg_file,
	.name = reg_file_path,
};
