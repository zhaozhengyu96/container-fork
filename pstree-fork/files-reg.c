/*
 * This file is partially copied from https://github.com/checkpoint-restore/criu
 * SPDX-License-Identifier: GPL-2.0
 *
 * This file may have been modified by Bytedance Ltd. and/or its affiliates
 * ("Bytedance's Modifications"). All Bytedance's Modifications are Copyright
 * (2023-2025) Bytedance Ltd. and/or its affiliates.
 */
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <errno.h>
#include <string.h>
#include <sys/types.h>
#include <sys/sendfile.h>

#include "files.h"
#include "pr.h"
#include "spy.h"
#include "pstree.h"
#include "common/xmalloc.h"

struct task_fs *fs_array;
static LIST_HEAD(remaps);

/*
 * For pseudo filesystem, its files can't be copied to target container.
 * Then, the file content may be different between template container and
 * target container. Two rules are used to check invalid pseudo fs:
 *
 * 1. don't support ghost file;
 * 2. don't support openning file with non-zero file offset;
 */
static int invalid_pseudo_fs(char *path, int pos)
{
	if (strncmp(path, "/proc/", 6) && strncmp(path, "/sys/", 5))
		return false;
	if (is_ghost_file(path))
		return true;
	if (pos)
		return true;

	return false;
}

static bool should_check_size(int flags)
{
	/* Skip size if file has O_APPEND and O_WRONLY flags (e.g. log file). */
	if (((flags & O_ACCMODE) == O_WRONLY) && (flags & O_APPEND))
		return false;

	return true;
}

/* Trim "a/b/c/d" to "a/b/d" */
static int trim_last_parent(char *path)
{
	char *fname, *p;

	p = strrchr(path, '/');
	fname = p + 1;
	if (!p || *fname == '\0')
		return -1;

	while (p >= path && *p == '/')
		p--;

	if (p < path)
		return -1;

	while (p >= path && *p != '/')
		p--;
	p++;

	while (*fname != '\0')
		*p++ = *fname++;
	*p = '\0';

	return 0;
}

int copy_file(int fd_out, int fd_in, size_t bytes)
{
	ssize_t written = 0;
	ssize_t ret;

	while (1) {
		ret = sendfile(fd_out, fd_in, NULL, bytes);
		if (ret < 0) {
			pr_perror("Can't transfer data for ghost file for %d, from %d to %d",
				  udat.dst_nspid, fd_in, fd_out);
			return -1;
		}

		if (ret == 0) {
			if (bytes && (written != bytes)) {
				pr_err("Ghost file size mismatch %zu/%zu for %d, from %d to %d\n",
				       written, bytes, udat.dst_nspid, fd_out, fd_in);
				return -1;
			}
			break;
		}

		written += ret;
	}

	return 0;
}

static int copy_one_chunk(int out_fd, int in_fd, off_t off, size_t len)
{
	int ret;

	while (len > 0) {
		if (lseek(out_fd, off, SEEK_SET) < 0) {
			pr_perror("Can't seek file");
			return -1;
		}

		ret = sendfile(out_fd, in_fd, &off, len);
		if (ret <= 0) {
			pr_debug("ret %d\n", ret);
			pr_perror("Can't send ghost to outfd");
			return -1;
		}

		len -= ret;
	}

	return 0;
}

static int copy_by_chunks(int out_fd, int in_fd, size_t file_size)
{
	char *buf = NULL;
	int ret;
	off_t data, hole = 0;
	off_t len, off;

	while (hole < file_size ) {
		data = lseek(in_fd, hole, SEEK_DATA);
		if (data < 0) {
			if (errno == ENXIO)
				/* No data */
				break;
			else if (hole == 0) {
				/* No SEEK_HOLE/DATA by FS */
				data = 0;
				hole = file_size;
			} else {
				pr_perror("Can't seek file data");
				return -1;
			}
		} else {
			hole = lseek(in_fd, data, SEEK_HOLE);
			if (hole < 0) {
				pr_perror("Can't seek file hole");
				return -1;
			}
		}

		len = hole - data;
		off = data;

		if (copy_one_chunk(out_fd, in_fd, off, len)) {
			pr_err("copy_one_chunk fail\n");
			return -1;
		}
	}

	return 0;
}

static int mkreg_ghost(char *path, struct reg_file_info *rfi)
{
	int gfd, ret = 0;
	int lfd;

	/* since sendfile update file offset, we open lfd by proc to make new file */
	lfd = open_proc(rfi->remap.content_fd, O_RDWR);
	gfd = openat(udat.ns_root_fd, path, O_WRONLY | O_CREAT | O_EXCL, rfi->d.stat.st_mode);
	if (gfd < 0) {
		/* can fail if parent dir doesn't exist, will try grand parent dir again */
		pr_debug("open path %s failed, reason %s\n", path, strerror(errno));
		return -1;
	}

	if (rfi->remap.chunks) {
		pr_debug("use chunks for path %s\n", path);
		ret = copy_by_chunks(gfd, lfd, rfi->d.stat.st_size);
	} else {
		pr_debug("use sendfile for path %s\n", path);
		ret = copy_file(gfd, lfd, rfi->d.stat.st_size);
	}

	if (ret < 0) {
		pr_err("copy file content for path %s failed\n", path);
		unlink(path);
	}

	close(gfd);
	close(rfi->remap.content_fd);
	close(lfd);

	return ret;
}

static int ghost_apply_metadata(const char *path, struct reg_file_info *rfi)
{
	struct timespec tv[2];
	int ret = -1;

	if (S_ISLNK(rfi->d.stat.st_mode)) {
		if (lchown(path, rfi->d.stat.st_uid, rfi->d.stat.st_gid) < 0) {
			pr_perror("Can't reset user/group on ghost %s", path);
			goto err;
		}

		/*
		 * We have no lchmod() function, and fchmod() will fail on
		 * O_PATH | O_NOFOLLOW fd. Yes, we have fchmodat()
		 * function and flag AT_SYMLINK_NOFOLLOW described in
		 * man 2 fchmodat, but it is not currently implemented. %)
		 */
	} else {
		if (fchownat(udat.ns_root_fd, path, rfi->d.stat.st_uid, rfi->d.stat.st_gid, 0) < 0) {
			pr_perror("Can't reset user/group on ghost %s", path);
			goto err;
		}

		if (fchmodat(udat.ns_root_fd, path, rfi->d.stat.st_mode, 0)) {
			pr_perror("Can't set perms %o on ghost %s", rfi->d.stat.st_mode, path);
			goto err;
		}
	}

	tv[0] = rfi->d.stat.st_atim;
	tv[1] = rfi->d.stat.st_mtim;
	if (utimensat(udat.ns_root_fd, path, tv, AT_SYMLINK_NOFOLLOW)) {
		pr_perror("Can't set access and modification times on ghost %s", path);
		goto err;
	}

	ret = 0;
err:
	return ret;
}

static int create_ghost(struct reg_file_info *rfi)
{
	char path[PATH_MAX];
	int ret;
	char *msg;

	snprintf(path, sizeof(path), "./%s", rfi->remap.rpath);
	ret = -1;

again:
	if ((ret = mkreg_ghost(path, rfi)) < 0)
		msg = "Can't create ghost regfile";

	if (ret < 0) {
		/*
		 * Use grand parent, if parent directory does not exist.
		 * By this way, we can definitely find a existing directory.
		 */
		if (errno == ENOENT) {
			if (trim_last_parent(path) < 0) {
				pr_err("trim failed: @%s@\n", path);
				goto err;
			}
			goto again;
		}

		pr_perror("%s, remap path %s", msg, path);
		goto err;
	}

	rfi->remap.rpath = xstrdup(path + 1);
	pr_debug("Remap rpath is %s\n", rfi->remap.rpath);

	ret = -1;
	if (ghost_apply_metadata(path, rfi))
		goto err;

	ret = 0;
err:
	return ret;
}


static inline void ghost_path(char *path, int plen, struct reg_file_info *rfi)
{
	snprintf(path, plen, "%s.cr.%x.ghost-%d", rfi->path, rfi->d.id, udat.dst_nspid);
}

static int open_remap_ghost(struct reg_file_info *rfi)
{
	pr_debug("prepare to open ghost path of %s\n", rfi->path);
	if (rfi->remap.rpath[0])
		return 0;

	ghost_path(rfi->remap.rpath, PATH_MAX, rfi);

	if (create_ghost(rfi)) {
		pr_err("create_ghost failed %s\n", rfi->remap.rpath);
		return -1;
	}

	return 0;
}

int prepare_remaps(void)
{
	struct reg_file_info *rfi;
	int ret = 0;

	list_for_each_entry(rfi, &remaps, remap_list) {
		ret = open_remap_ghost(rfi);
		if (ret) {
			pr_err("prepare_remaps failed for path %s\n", rfi->remap.rpath);
			break;
		}
	}

	return ret;
}

static int clean_one_remap(struct reg_file_info *rfi)
{
	struct file_remap *remap = &rfi->remap;
	int mnt_id, ret;
	struct mount_info *mi;
	char path[PATH_MAX], *rel_path;

	if (remap->rpath[0] == 0)
		return 0;

	/* remove fake files */
	snprintf(path, sizeof(path), ".%s", remap->rpath);
	ret = unlinkat(udat.ns_root_fd, path, 0);
	if (ret) {
		pr_perror("Couldn't unlink remap %s", path);
		return -1;
	}
	remap->rpath[0] = 0;

	/* remove ghost files */
	if (unlinkat(udat.ns_root_fd, rfi->path, 0)) {
		if (errno != ENOENT) {
			pr_perror("Failed to unlink the original ghost file");
			return -1;
		}
	}
	rm_parent_dirs(udat.ns_root_fd, rfi->path, rfi->remap.count);

	pr_debug("clean up tmp created path %s", rfi->remap.rpath + 1);
	return 0;
}

int try_clean_remaps()
{
	struct reg_file_info *rfi;
	int ret = 0;

	list_for_each_entry(rfi, &remaps, remap_list) {
			ret |= clean_one_remap(rfi);
	}

	return ret;
}

/* Tiny files don't need to generate chunks in ghost image. */
#define GHOST_CHUNKS_THRESH	(3 * 4096)

static int dump_ghost_path(char *path, struct reg_file_info *rfi)
{
	char pathbuf[PATH_MAX];
	int lfd, ret;

	pr_debug("dump deleted file or dir (id %#x), path: %s\n", rfi->d.id, path);

	rfi->deleted = true;

	lfd = open_as_lfd(rfi->d.pid, rfi->d.fd);
	if (lfd < 0) {
		pr_perror("Can't create local fd for  ghost symbol %s", path);
		return -1;
	}

	if (S_ISLNK(rfi->d.stat.st_mode)) {
		ret = readlinkat(lfd, "", pathbuf, sizeof(pathbuf) - 1);
		if (ret < 0) {
			pr_perror("Can't readlinkat ghost symbol %s", path);
			close(lfd);
			return -1;
		}

		if (ret != rfi->d.stat.st_size) {
			pr_err("Buffer for readlinkat is too small: ret %d, st_size %ld, buf %u %s\n", ret,
			       rfi->d.stat.st_size, PATH_MAX, pathbuf);
			close(lfd);
			return -1;
		}

		pathbuf[ret] = 0;
		rfi->symlnk_target = xstrdup(pathbuf);
	}

	if (S_ISREG(rfi->d.stat.st_mode)) {
		int fd, ret;

		/*
		 * Reopen file locally since it may have no read
		 * permissions when drained
		 */
		sprintf(pathbuf, "/proc/self/fd/%d", lfd);
		fd = open(pathbuf, O_RDONLY);
		if (fd < 0) {
			pr_perror("Can't open ghost original file");
			close(lfd);
			return -1;
		}
		rfi->remap.content_fd = fd;

		if (rfi->d.stat.st_size >= GHOST_CHUNKS_THRESH)
			rfi->remap.chunks = true;
	}

	close(lfd);

	return 0;
}

static int dump_ghost_remap(char *path, struct reg_file_info *rfi)
{
	pr_info("Dumping ghost file for fd %d id %#x\n", rfi->d.fd, rfi->d.id);

	if (rfi->d.stat.st_size > DEFAULT_GHOST_LIMIT) {
		pr_err("Can't dump ghost file %s of %ld size beyond 1M limit\n", path, rfi->d.stat.st_size);
		return -1;
	}

	if (dump_ghost_path(path, rfi)) {
		pr_err("dump_ghost_path failed\n");
		return -1;
	}

	/* other ghost scenoria done in other places, only regular file left */
	if (S_ISREG(rfi->d.stat.st_mode))
		list_add_tail(&rfi->remap_list, &remaps);

	return 0;
}

static int check_ghost_path(struct fd_link *link, struct reg_file_info *rfi)
{
	char *rpath = link->name;
	struct stat pst;
	int flags = 0;
	int ret;

	/*
	 * Devpts devices/files are generated by the kernel itself so we
	 * should not try to generate any kind of ghost files here even
	 * if file is no longer exist.
	 */
	if (rfi->d.fs_type == DEVPTS_SUPER_MAGIC) {
		strip_deleted(rpath, link->len);
		return 0;
	}

	if (S_ISDIR(rfi->d.stat.st_mode)) {
		rfi->deleted = strip_deleted(rpath, link->len);
		return 0;
	}

	if (S_ISLNK(rfi->d.stat.st_mode))
		flags = AT_SYMLINK_NOFOLLOW;

	if (rfi->d.stat.st_nlink == 0) {
		/*
		 * Unpleasant, but easy case. File is completely invisible
		 * from the FS. Just dump its contents and that's it. But
		 * be careful whether anybody still has any of its hardlinks
		 * also open.
		 */
		strip_deleted(rpath, link->len);
		pr_debug("find totally ghost file %s\n", rpath);
		return dump_ghost_remap(rpath, rfi);
	}

	ret = fstatat(udat.tpid_ns_root_fd, rpath, &pst, flags);
	if (ret < 0) {
		/*
		 * Linked file, but path is not accessible (unless any
		 * other error occurred). We can create a temporary link to it
		 * using linkat with AT_EMPTY_PATH flag and remap it to this
		 * name.
		 */
		if (errno == ENOENT) {
			strip_deleted(rpath, link->len);
			pr_debug("find partial ghost file %s\n", rpath);
			/*
			 * In our scenes, linkat with AT_EMPTY_PATH will cross two overlayfs,
			 * between template container and forked container, and give us "Invalid
			 * cross-device link" error, so fallback to dump file content.
			 */
			return dump_ghost_remap(rpath, rfi);
		}

		pr_perror("Can't stat path");
		return -1;
	}

	if (pst.st_ino != rfi->d.stat.st_ino ||
	    pst.st_dev != rfi->d.stat.st_dev) {
		pr_err("Unaccessible path opened %lu:%lu, need %lu:%lu\n",
		       pst.st_dev, pst.st_ino, rfi->d.stat.st_dev,
		       rfi->d.stat.st_ino);
		return -1;
	}

	return 0;
}

int dump_one_reg_file(int lfd, struct fd_desc *d)
{
	struct fd_link *link;
	struct reg_file_info *rfi;
	char dot[] = ".";

	rfi = container_of(d, struct reg_file_info, d);
	rfi->remap.rpath = (char *)xzalloc(PATH_MAX);
	if (!d->link) {
		if (dump_fdlink(d))
			return -1;
	}

	link = d->link;

	pr_debug("Dumping path for %d fd via self %d [%s]\n", d->fd, lfd, &link->name[1]);

	/*
	 * The regular path we can handle should start with slash.
	 */
	if (link->name[1] != '/') {
		pr_err("The path [%s] is not supported\n", &link->name[1]);
		return -1;
	}

	if (invalid_pseudo_fs(&link->name[1], d->pos)) {
		pr_err("Invalid pseudo fs path [%s], pos = %d\n", &link->name[1], d->pos);
		return -1;
	}

	if (check_ghost_path(link, rfi)) {
		pr_err("check_ghost_path failed\n");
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

static int linkat_hard(int odir, char *opath, int ndir, char *npath, int flags)
{
	int ret;

	if (!faccessat(ndir, npath, F_OK, AT_SYMLINK_NOFOLLOW)) {
		pr_info("already created\n");
		return 0;
	}

	ret = linkat(odir, opath, ndir, npath, flags);

	return ret;
}

/*
 * This routine properly resolves d's path handling totally/partially invisible.
 * The open_cb is a routine that does actual open, it differs for
 * files, directories, fifos, etc.
 */
static int rfi_remap(struct reg_file_info *rfi)
{
	char path[PATH_MAX];
	int mntns_root;

	mntns_root = udat.ns_root_fd;

	snprintf(path, sizeof(path), ".%s", rfi->remap.rpath);
	pr_debug("Link %s -> %s\n", rfi->path, path);

	/* make sure the wanted ghost file exists when open it */
	if (linkat_hard(mntns_root, path, mntns_root, rfi->path, 0) < 0) {
		return -1;
	}

	return 0;
}

int open_path(struct fd_desc *d, int (*open_cb)(int mntns_root,
						struct fd_desc *,
						void *), void *arg)
{
	int tmp, mntns_root;
	struct reg_file_info *rfi;
	int count = 0;

	mntns_root = udat.ns_root_fd;
	rfi = container_of(d, struct reg_file_info, d);

	if (rfi->deleted) {
		if (S_ISLNK(d->stat.st_mode)) {
			if (!rfi->symlnk_target) {
				pr_err("Ghost symlink target is NULL for %s", rfi->path);
				return -1;
			}

			count = make_parent_dirs_if_need(mntns_root, rfi->path);

			if (symlinkat(rfi->symlnk_target, mntns_root, rfi->path) < 0) {
				pr_perror("symlink(%s, %s) failed", rfi->symlnk_target, rfi->path);
				return -1;
			}
		} else if (S_ISDIR(d->stat.st_mode)) {
			count = make_parent_dirs_if_need(mntns_root, rfi->path);
			mkdirat(mntns_root, rfi->path, d->stat.st_mode);
		} else {
			count = make_parent_dirs_if_need(mntns_root, rfi->path);
			if (rfi_remap(rfi)) {
				pr_err("rfi_remap failed\n");
				return -1;
			}
		}

		if (count < 0) {
			pr_warn("Can't make_parent_dirs for path %s\n", rfi->path);
			return -1;
		}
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

		if (rfi->has_mode && st.st_mode != d->stat.st_mode) {
			pr_err("File %s has bad mode 0%o (expect 0%o)\n",
			       rfi->path, (int)st.st_mode, d->stat.st_mode);
			return -1;
		}

		if (rfi->has_size && st.st_size != d->stat.st_size) {
			pr_err("File %s has bad size %lu (expect %lu )\n",
			       rfi->path, st.st_size, d->stat.st_size);
			return -1;
		}

		/*
		 * This is only visible in the current process, so
		 * change w/o locks. Other tasks sharing the same
		 * file will get one via unix sockets.
		 */
		rfi->size_mode_checked = true;
	}

	if (rfi->deleted) {
		if (S_ISLNK(d->stat.st_mode))
			unlinkat(mntns_root, rfi->path, 0);
		else if (S_ISDIR(d->stat.st_mode))
			unlinkat(mntns_root, rfi->path, AT_REMOVEDIR);

		rfi->remap.count = count;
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

static int dump_one_task_fs(char *path, char *buf, bool *deleted)
{
	size_t len;

	buf[0] = '.';
	len = read_fd_link(path, &buf[1], PATH_MAX - 1);
	if (len < 0) {
		pr_perror("Can't read link for %s\n", path);
		return -1;
	}

	/* don't support to restore invalid pseudo */
	if (invalid_pseudo_fs(&buf[1], 0)) {
		pr_err("Invalid pseudo fs path [%s]\n", &buf[1]);
		return -1;
	}

	*deleted = strip_deleted(buf, len + 1);
	return 0;
}

int dump_task_fs(int pid_idx)
{
	char *cwd, *root;
	char path[PROC_PATH_MAX];
	bool deleted = 0;
	int pid;
	int ret = 0;

	cwd = fs_array[pid_idx].cwd;
	root = fs_array[pid_idx].root;
	pid = get_pid_by_idx(pid_idx);

	/* dump cwd */
	sprintf(path, "/proc/%d/cwd", pid);
	ret = dump_one_task_fs(path, cwd, &deleted);
	fs_array[pid_idx].cwd_deleted = deleted;

	/* dump root */
	sprintf(path, "/proc/%d/root", pid);
	ret |= dump_one_task_fs(path, root, &deleted);
	fs_array[pid_idx].root_deleted = deleted;

	/* report error lazily allows sanity checker to go further */
	return ret;
}

int prepare_task_fs(int pid_idx, int *cwd_count, int *root_count)
{
	struct task_fs *fs = &fs_array[pid_idx];

	if (fs->cwd_deleted) {
		*cwd_count = make_parent_dirs_if_need(udat.ns_root_fd, fs->cwd);
		if (*cwd_count < 0)
			return -1;
		mkdirat(udat.ns_root_fd, fs->cwd, S_IRWXUGO);
	}

	if (fs->root_deleted) {
		*root_count = make_parent_dirs_if_need(udat.ns_root_fd, fs->root);
		if (*root_count < 0)
			return -1;
		mkdirat(udat.ns_root_fd, fs->root, S_IRWXUGO);
	}

	return 0;
}

int cleanup_task_fs(int pid_idx, int cwd_count, int root_count)
{
	struct task_fs *fs = &fs_array[pid_idx];

	if (fs->cwd_deleted) {
		unlinkat(udat.ns_root_fd, fs->cwd, AT_REMOVEDIR);
		rm_parent_dirs(udat.ns_root_fd, fs->cwd, cwd_count);
	}

	if (fs->root_deleted) {
		unlinkat(udat.ns_root_fd, fs->root, AT_REMOVEDIR);
		rm_parent_dirs(udat.ns_root_fd, fs->root, root_count);
	}

	return 0;
}
