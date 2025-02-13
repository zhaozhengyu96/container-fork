/*
 * This file is partially copied from https://github.com/checkpoint-restore/criu
 * SPDX-License-Identifier: GPL-2.0
 *
 * This file may have been modified by Bytedance Ltd. and/or its affiliates
 * ("Bytedance's Modifications"). All Bytedance's Modifications are Copyright
 * (2023-2025) Bytedance Ltd. and/or its affiliates.
 */
#include <sys/types.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <linux/fs.h>
#include <stdlib.h>
#include <fcntl.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "files.h"
#include "pr.h"
#include "memory.h"

/*
 * The dentry name of memfd file always has MFD_NAME_PREFIX.
 * See linux shmem_file_setup().
 */
#define MFD_NAME_PREFIX "/memfd:"
#define MFD_NAME_PREFIX_LEN (sizeof(MFD_NAME_PREFIX) - 1)

/*
 * for fifo/pipe/memfd, peer means has same inode but isn't dupped.
 */
struct memfd_info {
	struct fd_desc d;
	struct list_head list;		/* global list of memfd */
	struct list_head memfd_list;	/* memfd with the same inode */
	uint32_t seals;
	int lfd;
	char *name;
};

static LIST_HEAD(memfds);
pthread_spinlock_t memfds_lock;

void show_memfd_peer(void)
{
	struct memfd_info *info;
	struct memfd_info *tmp;

	list_for_each_entry(info, &memfds, list) {
		pr_debug("memfd peer head: pid %d, fd %d, lfd %d;\n", info->d.pid, info->d.fd, info->lfd);
		list_for_each_entry(tmp, &info->memfd_list, memfd_list) {
			pr_debug("others: pid %d, fd %d, lfd %d;\n", tmp->d.pid, tmp->d.fd, tmp->lfd);
		}
		pr_debug("\n");
	}
}

static int dump_memfd_inode(struct memfd_info *info)
{
	struct fd_desc *d = &info->d;
	struct stat st;
	int fd;

	fd = open_as_lfd(d->pid, d->fd);
	if (fd < 0) {
		pr_perror("failed for open local memfd");
		return -1;
	}

	if (fstat(fd, &st)) {
		pr_perror("Can't get file stat (%i)", fd);
		goto err;
	}

	d->stat.st_mode = st.st_mode;
	info->seals = fcntl(fd, F_GET_SEALS);
	if (info->seals == -1) {
		pr_perror("failed to get seals for memfd=%s",
			  d->link->name + 1);
		goto err;
	}

	info->lfd = fd;
	return 0;
err:
	close(fd);
	return -1;
}

static int dump_one_memfd(int lfd, struct fd_desc *d)
{
	struct memfd_info *info;
	struct memfd_info *tmp;

	if (dump_fdlink(d)) {
		pr_perror("failed to get memfd link");
		return -1;
	}

	info = container_of(d, struct memfd_info, d);

	if (strncmp(d->link->name + 1, MFD_NAME_PREFIX, MFD_NAME_PREFIX_LEN))
		info->name = d->link->name + 1;
	else
		info->name = d->link->name + 1 + MFD_NAME_PREFIX_LEN;

	strip_deleted(d->link->name, d->link->len);

	INIT_LIST_HEAD(&info->memfd_list);
	pthread_spin_lock(&memfds_lock);
	list_for_each_entry(tmp, &memfds, list) {
		if (tmp->d.stat.st_dev == info->d.stat.st_dev &&
		    tmp->d.stat.st_ino == info->d.stat.st_ino) {
			list_add(&info->memfd_list, &tmp->memfd_list);
			break;
		}
	}

	if (list_empty(&info->memfd_list)) {
		if (dump_memfd_inode(info)) {
			pthread_spin_unlock(&memfds_lock);
			return -1;
		}
		list_add_tail(&info->list, &memfds);
	}
	pthread_spin_unlock(&memfds_lock);

	return 0;
}

int restore_memfd_shmem_content(struct memfd_info *info, int fd,
				unsigned long shmid, unsigned long size)
{
	if (!size)
		return 0;

	if (ftruncate(fd, size) < 0) {
		pr_perror("Can't resize shmem 0x%lx size=%ld", shmid, size);
		return -1;
	}

	if (ioctl(fd, FICLONE, info->lfd) == -1) {
		pr_perror("Can't build shmem reflink %d->%d\n", info->lfd, fd);
		return -1;
	}

	return 0;
}

static int memfd_open_inode(struct memfd_info *info)
{
	struct fd_desc *d = &info->d;
	int fd, ret;
	struct stat *st = &d->stat;

	fd = memfd_create(info->name, MFD_ALLOW_SEALING);
	if (fd < 0) {
		pr_perror("Can't create mem fd");
		return -1;
	}

	if (restore_memfd_shmem_content(info, fd, d->stat.st_ino, d->stat.st_size))
		goto err_out;

	ret = cr_fchperm(fd, 0, 0, st->st_mode);
	if (ret) {
		pr_perror("Can't set permissions { uid %d gid %d mode %#o }",
			  0, 0, (int)st->st_mode);
		goto err_out;
	}

	return fd;
err_out:
	close(fd);
	return -1;
}

static int open_memfd(struct fd_desc *d, int *new_fd)
{
	struct memfd_info *info;
	struct memfd_info *tmp;
	int fd, tmpfd;

	if (d->rebuild_fd >= 0) {
		*new_fd = d->rebuild_fd;
		return 0;
	}

	info = container_of(d, struct memfd_info, d);
	if (!info->lfd) {
		pr_debug("memfd %d %d will be restored by peer later\n", d->pid, d->fd);
		return 0;
	}

	fd = memfd_open_inode(info);
	if (fd < 0)
		return -1;

	/* rebuild memfd with same inode */
	list_for_each_entry(tmp, &info->memfd_list, memfd_list) {
		tmpfd = open_proc(fd, tmp->d.flags);
		if (tmpfd < 0) {
			pr_perror("Can't clone memfd");
			goto err_out;
		};

		if (lseek(tmpfd, tmp->d.pos, SEEK_SET) < 0) {
			pr_perror("Can't set file offset=%llu", tmp->d.pos);
			close(tmpfd);
			goto err_out;
		}

		tmp->d.rebuild_fd = tmpfd;
	}

	tmpfd = open_proc(fd, info->d.flags);
	if (tmpfd < 0) {
		pr_perror("Can't clone memfd");
		goto err_out;
	}
	close(fd);
	fd = tmpfd;

	if (lseek(fd, d->pos, SEEK_SET) < 0) {
		pr_perror("Can't set file offset=%llu", tmp->d.pos);
		goto err_out;
	}

	d->rebuild_fd = fd;
	*new_fd = fd;

	return 0;
err_out:
	list_for_each_entry(tmp, &info->memfd_list, memfd_list) {
		if (tmp->d.rebuild_fd >= 0)
			close(tmp->d.rebuild_fd);
	}
	close(fd);
	return -1;
}

static char *memfd_d_name(struct fd_desc *d, char *buf, size_t s)
{
	struct memfd_info *info;

	info = container_of(d, struct memfd_info, d);

	if (snprintf(buf, s, "%s%s", MFD_NAME_PREFIX, info->name) >= s) {
		pr_perror("Buffer too small for memfd name %s", info->name);
		return NULL;
	}

	return buf;
}

const struct fd_ops memfd_fd_ops = {
	.size = sizeof(struct memfd_info),
	.dump = dump_one_memfd,
	.open = open_memfd,
	.name = memfd_d_name,
};

int apply_memfd_seals(void)
{
	/*
	 * We apply the seals after all the mappings are done because the seal
	 * F_SEAL_FUTURE_WRITE prevents future write access (added in
	 * Linux 5.1). Thus we must make sure all writable mappings are opened
	 * before applying this seal.
	 */
	struct memfd_info *info;

	list_for_each_entry(info, &memfds, list) {
		if (info->d.rebuild_fd == -1)
			continue;

		if (fcntl(info->d.rebuild_fd, F_ADD_SEALS, info->seals) < 0) {
			pr_perror("Cannot apply seals on memfd %s",
				  info->d.link->name + 1);
			return -1;
		}
	}

	return 0;
}
