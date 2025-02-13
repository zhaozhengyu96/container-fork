/*
 * This file is partially copied from https://github.com/checkpoint-restore/criu
 * SPDX-License-Identifier: GPL-2.0
 *
 * This file may have been modified by Bytedance Ltd. and/or its affiliates
 * ("Bytedance's Modifications"). All Bytedance's Modifications are Copyright
 * (2023-2025) Bytedance Ltd. and/or its affiliates.
 */
#include <unistd.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <stdlib.h>

#include "files.h"
#include "pr.h"
#include "spy.h"
#include "common/xmalloc.h"

static LIST_HEAD(fifos);

/*
 * for fifo/pipe/memfd, peer means has same inode but isn't dupped.
 */
struct fifo_info {
	union {
		struct fd_desc d;
		struct reg_file_info rfi;
	};
	struct list_head fifo_list; /* All fifo_info with the same pipe_id */
	struct list_head list; /* global list of fifo */
	struct pipe_data *data;
};

void show_fifo_peer(void)
{
	struct fifo_info *info;
	struct fifo_info *tmp;

	list_for_each_entry(info, &fifos, list) {
		pr_debug("fifo peer head: pid %d, fd %d;\n", info->d.pid, info->d.fd);
		list_for_each_entry(tmp, &info->fifo_list, fifo_list) {
			pr_debug("others: pid %d, fd %d;\n", tmp->d.pid, tmp->d.fd);
		}
		pr_debug("\n");
	}
}

static int dump_one_fifo(int lfd, struct fd_desc *d)
{
	struct fifo_info *info;
	struct fifo_info *tmp;
	int ret = -1;

	info = container_of(d, struct fifo_info, d);

	lfd = open_as_lfd(d->pid, d->fd);
	if (lfd < 0) {
		pr_perror("Can't create local fd: pid = %d, fd = %d",
			  d->pid, d->fd);
		return -1;
	}

	ret = dump_one_reg_file(lfd, d);
	if (ret < 0) {
		pr_err("Can't open fifo as reg file\n");
		goto out;
	}

	INIT_LIST_HEAD(&info->fifo_list);
	list_for_each_entry(tmp, &fifos, list) {
		if (tmp->d.stat.st_ino == info->d.stat.st_ino) {
			list_add(&info->fifo_list, &tmp->fifo_list);
			break;
		}
	}

	if (list_empty(&info->fifo_list)) {
		info->data = xmalloc(sizeof(struct pipe_data));
		if (!info->data)
			goto out;

		info->data->dump_data = false;

		list_add_tail(&info->list, &fifos);

		tmp = info;
	}

	if (tmp->data && dump_one_pipe_data(lfd, tmp->data, d))
		goto out;

	ret = 0;
out:
	close(lfd);
	return ret;
}

static int do_open_fifo(int ns_root_fd, struct fd_desc *d)
{
	int new_fifo, fake_fifo = -1;
	struct fifo_info *info;
	struct fifo_info *peer;
	int peer_fd;
	char *path;

	info = container_of(d, struct fifo_info, d);
	path = info->rfi.path;
	if (!info->data) {
		pr_debug("fifo %d %d will be restored by peer later\n", d->pid, d->fd);
		return 0;
	}

	if (info->rfi.deleted) {
		if (mkfifoat(ns_root_fd, path, d->stat.st_mode & ~S_IFMT)) {
			pr_perror("Can't create new file for invisible fifo");
			return -1;
		}
	}

	/*
	 * The fifos (except read-write fifos) do wait until
	 * another pipe-end get connected, so to be able to
	 * proceed the restoration procedure we open a fake
	 * fifo here.
	 */
	fake_fifo = openat(ns_root_fd, path, O_RDWR);
	if (fake_fifo < 0) {
		pr_perror("Can't open fake fifo %#x [%s]", d->id, path);
		return -1;
	}

	new_fifo = openat(ns_root_fd, path, d->flags);
	if (new_fifo < 0) {
		pr_perror("Can't open fifo %#x [%s]", d->id, path);
		goto out;
	}

	if (info->data && restore_pipe_data(fake_fifo, info->data)) {
		close(new_fifo);
		new_fifo = -1;
		goto out;
	}

	/* rebuild peer fd */
	list_for_each_entry(peer, &info->fifo_list, fifo_list) {
		peer_fd = open_proc(fake_fifo, peer->d.flags);
		if (peer_fd < 0) {
			pr_perror("Unable to reopen fifo");
			close(new_fifo);
			new_fifo = -1;
			goto out;
		}

		peer->d.rebuild_fd = peer_fd;
	}

out:
	if (info->rfi.deleted)
		unlinkat(ns_root_fd, path, 0);
	close(fake_fifo);
	if (new_fifo == -1) {
		list_for_each_entry(peer, &info->fifo_list, fifo_list) {
			if (peer->d.rebuild_fd >= 0)
				close(peer->d.rebuild_fd);
		}
	}

	return new_fifo;
}

static int open_fifo_fd(struct fd_desc *d, int *new_fd)
{
	int fd;

	if (d->rebuild_fd >= 0) {
		*new_fd = d->rebuild_fd;
		return 0;
	}

	/*
	 * TODO: If we support invisible file in file-reg.c, use
	 * open_path(d, do_open_fifo, info) instead.
	 */
	fd = do_open_fifo(udat.ns_root_fd, d);
	if (fd < 0)
		return -1;
	*new_fd = fd;
	d->rebuild_fd = fd;

	return 0;
}

const struct fd_ops fifo_fd_ops = {
	.size = sizeof(struct fifo_info),
	.dump = dump_one_fifo,
	.open = open_fifo_fd,
};

