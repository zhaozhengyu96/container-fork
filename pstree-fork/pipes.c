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
#include <fcntl.h>

#include "files.h"
#include "pr.h"
#include "common/xmalloc.h"

static LIST_HEAD(pipes);

/*
 * for fifo/pipe/memfd, peer means has same inode but isn't dupped.
 */
struct pipe_info {
	struct fd_desc d;
	struct list_head pipe_list;	/* All pipe_info with the same pipe_id
					 * This is pure circular list without head
					 */
	struct list_head list; /* global list of pipes */
	struct pipe_data *data;
};

void show_pipe_peer(void)
{
	struct pipe_info *info;
	struct pipe_info *tmp;

	list_for_each_entry(info, &pipes, list) {
		pr_debug("pipe peer head: pid %d, fd %d;\n", info->d.pid, info->d.fd);
		list_for_each_entry(tmp, &info->pipe_list, pipe_list) {
			pr_debug("others: pid %d, fd %d;\n", tmp->d.pid, tmp->d.fd);
		}
		pr_debug("\n");
	}
}

static inline u32 pipe_id(const struct fd_desc *d)
{
	return d->stat.st_ino;
}

static char *pipe_d_name(struct fd_desc *d, char *buf, size_t s)
{
	if (snprintf(buf, s, "pipe:[%u]", pipe_id(d)) >= s) {
		pr_perror("Not enough room for pipe %u identifier string", pipe_id(d));
		return NULL;
	}

	return buf;
}

/* pfd must has write privilege */
int restore_pipe_data(int pfd, struct pipe_data *data)
{
	ssize_t bytes;

	if (!data->dump_data)
		return -1;

	if (fcntl(pfd, F_SETPIPE_SZ, data->size) < 0) {
		pr_perror("Can't set pipe size");
		return -1;
	}

	bytes = tee(data->pipe, pfd, data->size, SPLICE_F_NONBLOCK);
	if (bytes < 0 && errno != EAGAIN) {
		pr_perror("Can't pick pipe data");
		return -1;
	}

	return 0;
}

static int open_pipe(struct fd_desc *d, int *new_fd)
{
	struct pipe_info *peer;
	struct pipe_info *pi;
	int tmp, peer_fd;
	int pfd[2];

	/* skip if new fd is rebuild by peer */
	if (d->rebuild_fd >= 0) {
		*new_fd = d->rebuild_fd;
		return 0;
	}

	pi = container_of(d, struct pipe_info, d);
	if (!pi->data) {
		pr_debug("pipe %d %d will be restored by peer later\n", d->pid, d->fd);
		return 0;
	}

	if (pipe(pfd) < 0) {
		pr_perror("Can't create pipe");
		return -1;
	}

	tmp = pfd[d->flags & O_WRONLY];

	if (!pi->data) {
		pr_err("No data pipe for pipe pid=%d fd=%d\n", pi->d.pid, pi->d.fd);
		goto err_out;
	}

	if (restore_pipe_data(pfd[1], pi->data))
		goto err_out;

	/* rebuild peer fd */
	list_for_each_entry(peer, &pi->pipe_list, pipe_list) {
		peer_fd = open_proc(tmp, peer->d.flags);
		if (peer_fd < 0) {
			pr_perror("Unable to reopen pipe");
			goto err_out;
		}

		peer->d.rebuild_fd = peer_fd;
	}

	if (set_fd_flags(tmp, d->flags)) {
		pr_perror("Can't restore file flags on pipe %#08x", d->id);
		goto err_out;
	}

	d->rebuild_fd = tmp;
	close(pfd[!(d->flags & O_WRONLY)]);
	*new_fd = tmp;

	return 0;
err_out:
	close(pfd[0]);
	close(pfd[1]);
	list_for_each_entry(peer, &pi->pipe_list, pipe_list) {
		if (peer->d.rebuild_fd >= 0)
			close(peer->d.rebuild_fd);
	}
	return -1;
}

int dump_one_pipe_data(int lfd, struct pipe_data *data, struct fd_desc *d)
{
	int pipe, pipe_size;

	if (data->dump_data)
		return 0;

	if (d->flags & O_WRONLY)
		pipe = open_proc(lfd, O_RDONLY);
	else
		pipe = dup(lfd);
	if (pipe < 0) {
		pr_perror("Can't open pipe fd for pipe data");
		return -1;
	}

	pipe_size = fcntl(lfd, F_GETPIPE_SZ);
	if (pipe_size < 0) {
		pr_perror("Can't get pipe size");
		close(pipe);
		return -1;
	}

	data->pipe = pipe;
	data->size = pipe_size;
	data->dump_data = true;

	return 0;
}

static int dump_one_pipe(int lfd, struct fd_desc *d)
{
	struct pipe_info *info;
	struct pipe_info *tmp;
	int ret = -1;

	if ((d->flags & O_DIRECT)) {
		pr_err("The packetized mode for pipes is not supported yet\n");
		return -1;
	}

	info = container_of(d, struct pipe_info, d);

	lfd = open_as_lfd(d->pid, d->fd);
	if (lfd < 0) {
		pr_perror("Can't create local fd: pid = %d, fd = %d",
			  d->pid, d->fd);
		return -1;
	}

	INIT_LIST_HEAD(&info->pipe_list);
	list_for_each_entry(tmp, &pipes, list) {
		if (pipe_id(&tmp->d) == pipe_id(&info->d)) {
			list_add(&info->pipe_list, &tmp->pipe_list);
			break;
		}
	}

	if (list_empty(&info->pipe_list)) {
		info->data = xmalloc(sizeof(struct pipe_data));
		if (!info->data)
			goto out;

		info->data->dump_data = false;

		list_add_tail(&info->list, &pipes);

		tmp = info;
	}

	/* Now tmp is the first entry on pipe_list */
	if (tmp->data && dump_one_pipe_data(lfd, tmp->data, d))
		goto out;

	ret = 0;
out:
	close(lfd);
	return ret;
}

const struct fd_ops pipe_fd_ops = {
	.size = sizeof(struct pipe_info),
	.dump = dump_one_pipe,
	.open = open_pipe,
	.name = pipe_d_name,
};
