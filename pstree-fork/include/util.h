/*
 * Copyright 2023-2025 Bytedance Ltd. and/or its affiliates 
 * SPDX-License-Identifier: GPL-2.0
 */
#ifndef __UTIL_H__
#define __UTIL_H__

#include <sys/syscall.h>
#include <unistd.h>

#include "spy.h"
#include "cmd.h"
#include "common/lock.h"

/* don't need to clean env */
#define MIN_FAST_EXIT		0x000000FF

#define KILL_MAIN		0x00010000
#define KILL_WORKER		0x00020000
#define KILL_TMPL_CNTR		0x00040000
#define KILL_TARGET_CNTR	0x00080000

#define ERR_ALL			(KILL_MAIN | KILL_WORKER | KILL_TMPL_CNTR | KILL_TARGET_CNTR)
#define ERR_DUMP_TASKS		(KILL_MAIN | KILL_TMPL_CNTR)
#define ERR_FORK_CHILD		(KILL_MAIN | KILL_TMPL_CNTR | KILL_TARGET_CNTR)
#define ERR_RESUME_TMPL		(KILL_MAIN | KILL_TMPL_CNTR)
#define ERR_WORKER		(KILL_WORKER | KILL_TARGET_CNTR)
#define ERR_PARASITE		(KILL_WORKER | KILL_TARGET_CNTR)

#define TIME_SLOTS 8

struct thread_arg {
	int child_pid;
	int pid_idx;
	futex_t *sync;
	tsock_channel_t *tc;
};

struct exit_info {
	bool is_main;
	int tmpl_cntr;
	int target_cntr;
};

struct time_recorder {
	int ts_idx;			/* current idx of ts array */
	struct timeval ts[TIME_SLOTS];	/* logtime array */
};

static inline long timediff(struct timeval start, struct timeval end)
{
	return 1000000 * (end.tv_sec - start.tv_sec) + end.tv_usec - start.tv_usec;
}

extern void print_backtrace();
extern int logtime(struct time_recorder *ts);
extern void showtime(struct time_recorder *ts);

#define logtime_begin()			\
	struct time_recorder tr = {	\
		.ts_idx = 0,		\
		.ts = {0},		\
	};				\
	logtime(&tr)

#define logtime_end()					\
	do {						\
		logtime(&tr);				\
		printf("%s spent us:", __func__);	\
		showtime(&tr);				\
	} while (0)

#define gettid() ((pid_t)syscall(SYS_gettid))

#endif /* __UTIL_H__ */
