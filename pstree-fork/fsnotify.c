/*
 * This file is partially copied from https://github.com/checkpoint-restore/criu
 * SPDX-License-Identifier: GPL-2.0
 *
 * This file may have been modified by Bytedance Ltd. and/or its affiliates
 * ("Bytedance's Modifications"). All Bytedance's Modifications are Copyright
 * (2023-2025) Bytedance Ltd. and/or its affiliates.
 */
#include <stdlib.h>
#include <sys/inotify.h>
#include <unistd.h>

#include "files.h"
#include "int.h"
#include "pr.h"
#include "spy.h"
#include "kerndat.h"

/* done in parse_fdinfo */
static int dump_one_inotify(int lfd, struct fd_desc *p)
{
	int ret;
	ret = fd_has_data(lfd);
	if (ret < 0)
		return -1;
	else if (ret > 0)
		pr_warn("The inotify events will be dropped\n");

	return ret;
}

static int restore_one_inotify(int inotify_fd, struct inotify_wd *iw)
{
	int ret = -1, target = -1;
	uint32_t mask;

	mask = iw->mask & IN_ALL_EVENTS;
	if (iw->mask & ~IN_ALL_EVENTS) {
		pr_info("\t\tfilter event mask %#x -> %#x\n", iw->mask, mask);
	}

	/* set wanted wd number directly, avoid loop */
	if (kdat.has_inotify_setnextwd) {
		if (ioctl(inotify_fd, INOTIFY_IOC_SETNEXTWD, iw->wd)) {
			pr_perror("Can't set next inotify wd");
			return -1;
		}
	}

	/* this loop is intented to create wanted wd number in fallback case */
	while (1) {
		int wd;

		wd = inotify_add_watch(inotify_fd, iw->path, mask);
		if (wd < 0) {
			pr_perror("Can't add watch for 0x%x with 0x%x path:%s", inotify_fd, iw->wd, iw->path);
			break;
		} else if (wd == iw->wd) {
			ret = 0;
			break;
		} else if (wd > iw->wd) {
			pr_err("Unsorted watch 0x%x found for 0x%x with 0x%x\n", wd, inotify_fd, iw->wd);
			break;
		}

		if (kdat.has_inotify_setnextwd)
			return -1;

		inotify_rm_watch(inotify_fd, wd);
	}

	return ret;
}

static int open_inotify_fd(struct fd_desc *d, int *new_fd)
{
	struct inotify_info *info;
	struct inotify_wd *iw;
	int tmp;
	int i;
	int prev_root_fd;
	int ret = -1;

	prev_root_fd = open("/", O_RDONLY);
	if (prev_root_fd < 0) {
		pr_perror("Can't open current root");
		goto err;
	}

	if (fchdir(udat.tpid_ns_root_fd) || chroot(".")) {
		pr_perror("Unable to change root dir");
		goto err;
	}

	info = container_of(d, struct inotify_info, d);

	tmp = inotify_init1(d->flags);
	if (tmp < 0) {
		pr_perror("Can't create inotify for %#08x", d->id);
		goto err;
	}

	/*
	 * when we create some wds and delete some wds, 
	 * it may show in fdinfo in reverse order as:
	 * 		inotify wd:5
	 * 		inotify wd:3
	 * 		inotify wd:1
	 * thus we should restore the last dumped one(wd:1) firstly.
	 * We also need make the wd number right, see restore_one_inotify().
	 */
	for (i = info->n_wd - 1; i >= 0; i--) {
		iw = info->wd[i];
		pr_debug("\tRestore 0x%x wd for %#08x\n", iw->wd, d->id);
		if (restore_one_inotify(tmp, iw)) {
			close(tmp);
			goto err;
		}
	}

	if (fchdir(prev_root_fd) || chroot(".")) {
		pr_perror("Unable to revert root dir");
		goto err;
	}

	*new_fd = tmp;
	d->rebuild_fd = tmp;
	ret = 0;
err:
	close(prev_root_fd);
	return ret;
}

const struct fd_ops inotify_fd_ops = {
	.size = sizeof(struct inotify_info),
	.dump = dump_one_inotify,
	.open = open_inotify_fd,
};
