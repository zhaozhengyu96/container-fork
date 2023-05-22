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
	unsigned int create : 1, reopen : 1;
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

static int open_pipe(struct fd_desc *d, int *new_fd)
{
	struct pipe_info *pi;
	struct fd_desc *peer;
	int tmp;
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
	set_fd_flags(tmp, d->flags);
	d->rebuild_fd = tmp;
	*new_fd = tmp;

	/* rebuild peer fd */
	peer = d->peer;
	if (peer) {
		tmp = pfd[!(d->flags & O_WRONLY)];
		set_fd_flags(tmp, peer->flags);
		peer->rebuild_fd = tmp;
	} else {
		close(pfd[!(d->flags & O_WRONLY)]);
	}

	return 0;
}

static int dump_one_pipe(int lfd, struct fd_desc *d)
{
	if ((d->flags & O_DIRECT)) {
		pr_err("The packetized mode for pipes is not supported yet\n");
		return -1;
	}

	/* no pipe specific info need to save */

	return 0;
}

struct fd_desc *find_pipe_peer(struct fd_desc *fd_desc)
{
	struct fd_desc *d;
	int i;

	for (i = 0; i < FD_HASH_SIZE; i++) {
		hlist_for_each_entry(d, &fd_desc_hash[i], hash) {
			if (d->stat.st_dev == fd_desc->stat.st_dev &&
					d->stat.st_ino == fd_desc->stat.st_ino &&
					d->id != fd_desc->id)
				return d;
		}
	}
	return NULL;
}

const struct fd_ops pipe_fd_ops = {
	.size = sizeof(struct pipe_info),
	.dump = dump_one_pipe,
	.open = open_pipe,
	.name = pipe_d_name,
};
