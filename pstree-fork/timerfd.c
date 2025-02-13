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
#include <errno.h>
#include <fcntl.h>
#include <sys/timerfd.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include "files.h"
#include "pr.h"

#undef LOG_PREFIX
#define LOG_PREFIX "timerfd: "

#ifndef TFD_IOC_SET_TICKS
#define TFD_IOC_SET_TICKS _IOW('T', 0, u64)
#endif

struct restore_timerfd {
	int fd;
	int clockid;
	int settime_flags;
	unsigned long ticks;
	struct itimerspec val;
};

static int dump_one_timerfd(int lfd, struct fd_desc *d)
{
	/*
	 * Timerfd info alreay saved by parse_fdinfo().
	 */

	return 0;
}

static int timerfd_arm(struct restore_timerfd *t)
{
	int ret = -1;

	if (t->settime_flags & TFD_TIMER_ABSTIME) {
		struct timespec ts;
		if (clock_gettime(t->clockid, &ts)) {
			pr_perror("Can't get current time");
			return -1;
		}

		t->val.it_value.tv_sec += (time_t)ts.tv_sec;

		pr_debug("Adjust it_value(%llu, %llu) -> it_value(%llu, %llu)\n",
				(unsigned long long)ts.tv_sec, (unsigned long long)ts.tv_nsec,
				(unsigned long long)t->val.it_value.tv_sec,
				(unsigned long long)t->val.it_value.tv_nsec);
	}

	ret = timerfd_settime(t->fd, t->settime_flags, &t->val, NULL);
	if (t->ticks)
		ret |= ioctl(t->fd, TFD_IOC_SET_TICKS, (unsigned long)&t->ticks);
	if (ret) {
		pr_perror("Can't restore ticks/time for timerfd.");
		return -1;
	}

	return 0;
}

static int timerfd_open(struct fd_desc *d, int *new_fd)
{
	struct timerfd_info *ti;
	int tmp = -1;
	struct restore_timerfd t;

	ti = container_of(d, struct timerfd_info, d);
	pr_debug("Creating timerfd clockid %d settime_flags %x ticks %llu "
		"it_value(%llu, %llu) it_interval(%llu, %llu)\n",
		ti->clockid, ti->settime_flags, (unsigned long long)ti->ticks,
		(unsigned long long)ti->vsec, (unsigned long long)ti->vnsec, (unsigned long long)ti->isec,
		(unsigned long long)ti->insec);

	tmp = timerfd_create(ti->clockid, 0);
	if (tmp < 0) {
		pr_perror("Can't create for %#x", ti->clockid);
		return -1;
	}

	t.fd = tmp;
	t.clockid = ti->clockid;
	t.ticks = (unsigned long)ti->ticks;
	t.settime_flags = ti->settime_flags;
	t.val.it_interval.tv_sec = (time_t)ti->isec;
	t.val.it_interval.tv_nsec = (long)ti->insec;
	t.val.it_value.tv_sec = (time_t)ti->vsec;
	t.val.it_value.tv_nsec = (long)ti->vnsec;
	timerfd_arm(&t);

	*new_fd = tmp;
	d->rebuild_fd = tmp;

	return 0;
}

const struct fd_ops timer_fd_ops = {
	.size = sizeof(struct timerfd_info),
	.dump = dump_one_timerfd,
	.open = timerfd_open,
};