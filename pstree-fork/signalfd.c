/*
 * This file is partially copied from https://github.com/checkpoint-restore/criu
 * SPDX-License-Identifier: GPL-2.0
 *
 * This file may have been modified by Bytedance Ltd. and/or its affiliates
 * ("Bytedance's Modifications"). All Bytedance's Modifications are Copyright
 * (2023-2025) Bytedance Ltd. and/or its affiliates.
 */
#include <unistd.h>
#include <signal.h>
#include <sys/signalfd.h>

#include "files.h"
#include "pr.h"

static int dump_one_signalfd(int fd, struct fd_desc *d)
{
	int signum;
	struct signalfd_info *si;

	si = container_of(d, struct signalfd_info, d);
	signum = fcntl(d->fd, F_GETSIG, 0);
	if (signum < 0) {
		pr_perror("Can't get owner signum on %d", d->fd);
		return -1;
	}
	si->signum = signum;
	return 0;
}

static void sigset_fill(sigset_t *to, unsigned long long from)
{
	int sig;

	sigemptyset(to);
	for (sig = 1; sig < NSIG; sig++) {
		if (from & (1ULL << (sig - 1))) {
			pr_debug("Add %d signal to mask\n", sig);
			sigaddset(to, sig);
		}
	}
}

static int signalfd_open(struct fd_desc *d, int *new_fd)
{
	struct signalfd_info *si;
	int fd;
	sigset_t mask;

	si = container_of(d, struct signalfd_info, d);
	pr_debug("Restoring signalfd %#08x\n", d->id);

	sigset_fill(&mask, si->sigmask);
	fd = signalfd(-1, &mask, 0);

	if (fd < 0) {
		pr_perror("Can't create signalfd %#08x", d->id);
		return -1;
	}

	if (set_fd_flags(fd, d->flags)) {
		pr_err("Can't restore flags on signalfd %#08x", d->id);
		goto err;
	}

	if (si->signum) {
		if (fcntl(fd, F_SETSIG, si->signum)) {
			pr_perror("Can't set signal");
			goto err;
		}
	}

	*new_fd = fd;
	d->rebuild_fd = fd;
	return 0;

err:
	close(fd);
	return -1;
}

const struct fd_ops signal_fd_ops = {
	.size = sizeof(struct signalfd_info),
	.dump = dump_one_signalfd,
	.open = signalfd_open,
};
