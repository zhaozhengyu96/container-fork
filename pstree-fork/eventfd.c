/*
 * This file is partially copied from https://github.com/checkpoint-restore/criu
 * SPDX-License-Identifier: GPL-2.0
 *
 * This file may have been modified by Bytedance Ltd. and/or its affiliates
 * ("Bytedance's Modifications"). All Bytedance's Modifications are Copyright
 * (2023-2025) Bytedance Ltd. and/or its affiliates.
 */
#include <unistd.h>
#include <errno.h>
#include <sys/types.h>
#include <sys/eventfd.h>

#include "files.h"
#include "pr.h"

#undef LOG_PREFIX
#define LOG_PREFIX "eventfd: "

struct eventfd_file_info {
	struct fd_desc d;
};

static int dump_one_eventfd(int lfd, struct fd_desc *d)
{
	/*
	 * Eventfd count alreay saved by parse_fdinfo(), no other
	 * info need to dump.
	 */

	return 0;
}

static int eventfd_open(struct fd_desc *d, int *new_fd)
{
	int tmp;

	/*
	 * FIXME: how to restore EFD_SEMAPHORE flag?
	 */
	tmp = eventfd(d->eventfd_count, 0);
	if (tmp < 0) {
		pr_perror("Can't create eventfd %#08x", d->id);
		return -1;
	}

	if (set_fd_flags(tmp, d->flags)) {
		pr_perror("Can't restore flags on eventfd %#08x", d->id);
		goto err_close;
	}

	d->rebuild_fd = tmp;
	*new_fd = tmp;
	return 0;

err_close:
	close(tmp);
	return -1;
}

const struct fd_ops eventfd_fd_ops = {
	.size = sizeof(struct eventfd_file_info),
	.dump = dump_one_eventfd,
	.open = eventfd_open,
};
