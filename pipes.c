#include <unistd.h>
#include <sys/types.h>
#include <fcntl.h>

#include "files.h"
#include "pr.h"

static LIST_HEAD(pipes);

struct pipe_info {
	struct fd_desc d;
	struct list_head pipe_list; /* All pipe_info with the same pipe_id
				     * This is pure circular list without head */
	struct list_head list; /* global list of pipes */
	unsigned int create : 1, reopen : 1;
	int size;
};

static inline u32 pipe_id(const struct fd_desc *d)
{
	return d->stat.st_ino;
}

static char *pipe_d_name(struct fd_desc *d, char *buf, size_t s)
{
	if (snprintf(buf, s, "pipe:[%u]", pipe_id(d)) >= s) {
		pr_err("Not enough room for pipe %u identifier string\n", pipe_id(d));
		return NULL;
	}

	return buf;
}

static int clone_one_pipe(int fd, int flags)
{
	char path[32];
	int ret;

	sprintf(path, "/proc/self/fd/%d", fd);
	ret = open(path, flags);
	if (ret < 0)
		pr_perror("Unable to reopen the pipe %s", path);

	return ret;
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

	if (pipe(pfd) < 0) {
		pr_perror("Can't create pipe");
		return -1;
	}

	tmp = pfd[d->flags & O_WRONLY];

	if (pi->size > 0 && fcntl(tmp, F_SETPIPE_SZ, pi->size) < 0) {
		pr_perror("Can't set pipe size");
		goto err_out;
	}

	/* rebuild peer fd */
	list_for_each_entry(peer, &pi->pipe_list, pipe_list) {
		peer_fd = clone_one_pipe(tmp, peer->d.flags);
		if (peer_fd < 0)
			goto err_out;

		peer->d.rebuild_fd = peer_fd;
		/* All pipe peers should share the same inode */
		if (peer->size != pi->size)
			pr_err("pipe size inconsistent\n");
	}

	set_fd_flags(tmp, d->flags);
	d->rebuild_fd = tmp;
	close(pfd[!(d->flags & O_WRONLY)]);
	*new_fd = tmp;

	return 0;
err_out:
	close(pfd[0]);
	close(pfd[1]);
	return -1;
}

static int open_local_fd(struct fd_desc *d)
{
	char path[32];

	sprintf(path, "/proc/%d/fd/%d", d->pid, d->fd);
	return open(path, d->flags);
}

static int get_pipe_size(struct fd_desc *d)
{
	int lfd, pipe_size;

	lfd = open_local_fd(d);
	if (lfd < 0) {
		pr_perror("Can't create local fd for pipe");
		return -1;
	}

	pipe_size = fcntl(lfd, F_GETPIPE_SZ);
	if (pipe_size < 0)
		pr_perror("Can't get pipe size");

	close(lfd);

	return pipe_size;
}

static int dump_one_pipe(int lfd, struct fd_desc *d)
{
	struct pipe_info *info;
	struct pipe_info *tmp;

	if ((d->flags & O_DIRECT)) {
		pr_err("The packetized mode for pipes is not supported yet\n");
		return -1;
	}

	info = container_of(d, struct pipe_info, d);

	INIT_LIST_HEAD(&info->pipe_list);
	list_for_each_entry(tmp, &pipes, list) {
		if (pipe_id(&tmp->d) == pipe_id(&info->d)) {
			list_add(&info->pipe_list, &tmp->pipe_list);
			break;
		}
	}

	if (list_empty(&info->pipe_list))
		list_add_tail(&info->list, &pipes);

	info->size = get_pipe_size(d);
	if (info->size < 0)
		return -1;

	return 0;
}

const struct fd_ops pipe_fd_ops = {
	.size = sizeof(struct pipe_info),
	.dump = dump_one_pipe,
	.open = open_pipe,
	.name = pipe_d_name,
};
