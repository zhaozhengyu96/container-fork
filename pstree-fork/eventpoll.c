/*
 * This file is partially copied from https://github.com/checkpoint-restore/criu
 * SPDX-License-Identifier: GPL-2.0
 *
 * This file may have been modified by Bytedance Ltd. and/or its affiliates
 * ("Bytedance's Modifications"). All Bytedance's Modifications are Copyright
 * (2023-2025) Bytedance Ltd. and/or its affiliates.
 */
#include <errno.h>
#include <sys/epoll.h>
#include <stdlib.h>

#include "pr.h"
#include "spy.h"
#include "files.h"
#include "fdtree.h"
#include "pstree.h"

#undef LOG_PREFIX
#define LOG_PREFIX "epoll: "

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
 *     NOTE: we restore tfd in parasite, refer PARASITE_CMD_FIX_EPOLL.
 */

HLIST_HEAD(epoll_list);
typedef struct tfd_entry toff_t;

static int toff_cmp(const void *a, const void *b)
{
	if (((toff_t *)a)[0].tfd > ((toff_t *)b)[0].tfd)
		return 1;
	if (((toff_t *)a)[0].tfd < ((toff_t *)b)[0].tfd)
		return -1;
	if (((toff_t *)a)[0].idx > ((toff_t *)b)[0].idx)
		return 1;
	if (((toff_t *)a)[0].idx < ((toff_t *)b)[0].idx)
		return -1;
	return 0;
}

static int toff_cmp_idx(const void *a, const void *b)
{
	if (((toff_t *)a)[0].idx > ((toff_t *)b)[0].idx)
		return 1;
	if (((toff_t *)a)[0].idx < ((toff_t *)b)[0].idx)
		return -1;
	return 0;
}

static int dump_one_eventpoll(int lfd, struct fd_desc *d)
{
	struct eventpoll_info *info;
	struct tfd_entry *toff;
	int i;

	info = container_of(d, struct eventpoll_info, d);
	toff = info->e;

	/*
	 * In regular case there is no so many dup'ed
	 * descriptors so instead of complex mappings
	 * lets rather walk over members with O(n^2)
	 */
	if (info->nr_tfd) {
		qsort(toff, info->nr_tfd, sizeof(*toff), toff_cmp);

		for (i = 1; i < info->nr_tfd; i++)
			if (toff[i].tfd == toff[i - 1].tfd)
				toff[i].off = toff[i - 1].off + 1;

		qsort(toff, info->nr_tfd, sizeof(*toff), toff_cmp_idx);
	}


	hlist_add_head(&d->node, &epoll_list);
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

	d->rebuild_fd = tmp;
	*new_fd = tmp;
	return 0;

err_close:
	close(tmp);
	return -1;
}

static struct kid_elem *find_tfd(struct kid_elem *ke, kcmp_epoll_slot_t *slot)
{
	int i;
	struct kid_elem *t;

	for (i = 0; i < FD_TYPES__MAX; i++) {
		t = kid_lookup_epoll_tfd(&fd_trees[i], ke, slot);
		if (t)
			return t;
	}

	return NULL;
}

int flush_eventpoll_dinfo_queue(int pid_idx)
{
	struct fd_desc *d;
	struct eventpoll_info *info;
	ssize_t i;
	int pid;

	pid = get_pid_by_idx(pid_idx);
	hlist_for_each_entry(d, &epoll_list, node) {
		if (d->pid != pid)
			continue;

		udat.nr_epolls[pid_idx]++;
		info = container_of(d, struct eventpoll_info, d);
		for (i = 0; i < info->nr_tfd; i++) {
			struct tfd_entry *e = &(info->e[i]);
			struct kid_elem ke = {
				.pid = d->pid,
				.genid = make_gen_id((uint32_t)new_encode_dev(e->dev), (uint32_t)e->inode),
				.idx = e->tfd,
			};
			kcmp_epoll_slot_t slot = {
				.efd = d->fd,
				.tfd = e->tfd,
				.toff = e->off,
			};
			struct kid_elem *t = find_tfd(&ke, &slot);

			if (!t) {
				pr_debug("kid_lookup_epoll: no match pid %d efd %d tfd %d toff "
					 "%u\n", d->pid, d->fd, e->tfd, e->off);
				return -1;
			}

			pr_debug("kid_lookup_epoll: rbsearch match pid %d efd %d tfd %d toff %u -> %d\n", d->pid,
					d->fd, e->tfd, e->off, t->idx);

			/* Make sure the pid matches */
			if (t->pid != d->pid) {
				pr_debug("kid_lookup_epoll: pid mismatch %d %d efd %d tfd %d toff %u\n", d->pid,
					 t->pid, d->fd, e->tfd, e->off);
				return -1;
			}

			e->tfd = t->idx;
		}
	}

	return 0;
}

const struct fd_ops eventpoll_fd_ops = {
	.size = sizeof(struct eventpoll_info),
	.dump = dump_one_eventpoll,
	.open = eventpoll_open,
};
