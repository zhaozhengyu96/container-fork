/*
 * This file is partially copied from https://github.com/checkpoint-restore/criu
 * SPDX-License-Identifier: GPL-2.0
 *
 * This file may have been modified by Bytedance Ltd. and/or its affiliates
 * ("Bytedance's Modifications"). All Bytedance's Modifications are Copyright
 * (2023-2025) Bytedance Ltd. and/or its affiliates.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sched.h>
#include <pthread.h>
#include <compel/cmd.h>
#include <compel/infect-rpc.h>
#include <compel/infect-util.h>
#include <compel/infect.h>

#include "files.h"
#include "pstree.h"
#include "pr.h"
#include "spy.h"

#undef LOG_PREFIX
#define LOG_PREFIX "pidfd: "

/* new fd */
LIST_HEAD(pidfd_list);

static int dump_one_pidfd(int lfd, struct fd_desc *d)
{
	struct pidfd_info *pi;

	pi = container_of(d, struct pidfd_info, d);
	list_add_tail(&pi->list, &pidfd_list);

	return 0;
}

const struct fd_ops pid_fd_ops = {
	.size = sizeof(struct pidfd_info),
	.dump = dump_one_pidfd,
	.open = NULL,	/* See PARASITE_CMD_PIDFD */
};

int get_vpid(int pid_on_host)
{
	struct pid_info *p;

	p = get_pid_info(pid_on_host);
	if (p)
		return p->vpid;

	return -1;
}

static inline struct pidfd_item *pidfd_item(struct pidfd_item *pitm,
					    int fd, int shared_fd, int vpid)
{

	if (vpid == -1) {
		pr_err("get_vpid failed");
		return NULL;
	}
	pitm->fd = fd;
	pitm->shared_fd = shared_fd;

	/* the pid of pidfd point to. */
	pitm->pid = vpid;

	/*
	 * The inherited pidfd value is equal to that of the
	 * parent process, rebuild it too.
	 */
	if (pitm->shared_fd == pitm->fd)
		pitm->shared_fd = 0;

	return pitm;
}

int rebuild_pidfd(int idx)
{
	struct fd_desc *d;
	struct fd_info *f;
	struct pidfd_args *args;
	struct pidfd_info *tmp;
	struct pidfd_item *pitm;
	int nr_fds = 0;
	int pid;

	pid = get_pid_by_idx(idx);
	args = compel_parasite_args(ctl_arr[idx], *args);

	list_for_each_entry(tmp, &pidfd_list, list) {
		d = &tmp->d;
		if (idx != d->pid_idx) {
			/*
			 * The fd inherited by the child process has been added
			 * to the shared list.
			 */
			goto shared;
		}
		pitm = &args->pitem[nr_fds];
		pitm = pidfd_item(pitm, d->fd, 0, get_vpid(tmp->pid));
		if (!pitm) {
			pr_err("pidfd_item failed");
			return -1;
		}
		/* tmp->pid: pid on host,  pitm->pid: pid in Container */
		pr_debug("task: %d nr_fd = %d, non shared fd = %d, "
			 "-> (pid = %d, vpid = %d)\n",
			 pid, nr_fds, d->fd, tmp->pid, pitm->pid);

		nr_fds++;
shared:
		/*
		 * For shared fd, dup() of own process, fork().
		 * Shared with "open /proc/$pid/fd" is not supported.
		 */
		if (hlist_empty(&d->shared_list))
			continue;

		hlist_for_each_entry(f, &d->shared_list, node) {
			if (idx != f->pid_idx)
				continue;

			pitm = &args->pitem[nr_fds];
			pitm = pidfd_item(pitm, d->fd, f->fd, get_vpid(tmp->pid));
			if (!pitm) {
				pr_err("pidfd_item failed");
				return -1;
			}

			pr_debug("task: %d nr_fd = %d, (share fd = %d, fd = %d), "
				 "-> (pid = %d, vpid = %d)\n", pid, nr_fds, f->fd,
				 pitm->fd, tmp->pid, pitm->pid);

			nr_fds++;
		}
	}

	if (nr_fds) {
		args->nr = nr_fds;
		if (compel_rpc_call_sync(PARASITE_CMD_PIDFD, ctl_arr[idx])) {
			pr_err("Can't run parasite command %d\n", PARASITE_CMD_PIDFD);
			return -1;
		}
	}

	return 0;
}
