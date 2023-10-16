#ifndef __UTIL_H__
#define __UTIL_H__

#include <sys/syscall.h>
#include <unistd.h>
#include "cmd.h"
#include "common/lock.h"

/* don't need to clean env */
#define MIN_FAST_EXIT		0x000000FF

#define KILL_MAIN		0x00010000
#define KILL_WORKER		0x00020000
#define KILL_TMPL_CNTR		0x00040000
#define KILL_TARGET_CNTR	0x00080000

#define ERR_DUMP_TASKS		(KILL_MAIN | KILL_TMPL_CNTR)
#define ERR_FORK_CHILD		(KILL_MAIN | KILL_TMPL_CNTR | KILL_TARGET_CNTR)
#define ERR_WORKER		(KILL_WORKER | KILL_TARGET_CNTR)
#define ERR_PARASITE		(KILL_WORKER | KILL_TARGET_CNTR)

struct thread_arg {
	int tpid;
	int pid_idx;
	int src_nspid;
	int dst_nspid;
	capability_t *c;
	int rc;
	int *child_vpid;
	futex_t *sync;
};

struct exit_info {
	bool is_main;
	int tmpl_cntr;
	int target_cntr;
};

static inline long timediff(struct timeval start, struct timeval end)
{
	return 1000000 * (end.tv_sec - start.tv_sec) + end.tv_usec - start.tv_usec;
}

extern void print_backtrace();

#ifdef PERF_TEST
extern void time_trace(struct timeval *ts, int *index);
extern void show_time_traces(const char *prefix, struct timeval *ts, int size);
#else
static inline void time_trace(struct timeval *ts, int *index) {}
static inline void show_time_traces(const char *prefix, struct timeval *ts, int size) {};
#endif /* PERF_TEST */

#define logtime() time_trace(timestamp, &index)
#define gettid() ((pid_t)syscall(SYS_gettid))

#endif /* __UTIL_H__ */
