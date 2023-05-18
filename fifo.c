#include <unistd.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <stdlib.h>

#include "files.h"
#include "pr.h"

struct fifo_info {
	struct fd_desc d;
};

static int dump_one_fifo(int lfd, struct fd_desc *d)
{
	struct fd_link *link;

	link = malloc(sizeof(*link));
	if (!link) {
		return -ENOMEM;
	}

	/* get fifo path */
	if (fill_fdlink(d, link))
		return -1;

	d->link = link;

	return 0;
}

static int do_open_fifo(int ns_root_fd, struct fd_desc *d)
{
	int new_fifo, fake_fifo = -1;
	char *path = d->link->name;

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

out:
	close(fake_fifo);
	return new_fifo;
}

static int open_fifo_fd(struct fd_desc *d, int *new_fd)
{
	int fd;

	/*
	 * FIXME: get the right mnt root fd of target pid (tpid).
	 */
	int ns_root_fd = AT_FDCWD;

	fd = do_open_fifo(ns_root_fd, d);
	if (fd < 0)
		return -1;
	*new_fd = fd;
	return 0;
}

const struct fd_ops fifo_fd_ops = {
	.size = sizeof(struct fifo_info),
	.dump = dump_one_fifo,
	.open = open_fifo_fd,
};

