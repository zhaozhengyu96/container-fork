#include <errno.h>
#include <sys/epoll.h>

#include "pr.h"
#include "files.h"

#undef LOG_PREFIX
#define LOG_PREFIX "epoll: "

static int dump_one_eventpoll(int lfd, struct fd_desc *d)
{
	/*
	 * Tfd entries are saved by parse_fdinfo(), no other
	 * info need to dump.
	 */

	return 0;
}

static int eventpoll_open(struct fd_desc *d, int *new_fd)
{
	struct eventpoll_info *info;
	int tmp;

	info = container_of(d, struct eventpoll_info, d);

	tmp = epoll_create(1);
	if (tmp < 0) {
		pr_perror("Can't create epoll %#08x", d->id);
		return -1;
	}

	if (set_fd_flags(tmp, d->flags) < 0) {
		pr_perror("Can't restore file flags on epoll %#08x", d->id);
		goto err_close;
	}

	*new_fd = tmp;
	return 1;

err_close:
	close(tmp);
	return -1;
}

static int eventpoll_retore_tfd(int fd, int id, struct tfd_entry *e)
{
	struct epoll_event event;

	event.events = e->events;
	event.data.u64 = e->data;
	if (epoll_ctl(fd, EPOLL_CTL_ADD, e->tfd, &event)) {
		pr_perror("Can't add event on %#08x", id);
		return -1;
	}

	return 0;
}

/*
 * https://man7.org/linux/man-pages/man7/epoll.7.html
 *
 * 5.  Can I send an epoll file descriptor over a UNIX domain socket
 *     to another process?
 *
 *     Yes, but it does not make sense to do this, since the
 *     receiving process would not have copies of the file
 *     descriptors in the interest list.
 *
 *     FIXME: we have to retore tfd in parasite!
 */
static int eventpoll_post_open(struct fd_desc *d, int fd)
{
	struct eventpoll_info *info;
	int i;

	info = container_of(d, struct eventpoll_info, d);

	for (i = 0; i < info->nr_tfd; i++) {
		if (eventpoll_retore_tfd(fd, d->id,  &info->e[i]))
			return -1;
	}

	return 0;
}

const struct fd_ops eventpoll_fd_ops = {
	.size = sizeof(struct eventpoll_info),
	.dump = dump_one_eventpoll,
	.open = eventpoll_open,
};
