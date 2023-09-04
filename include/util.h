#ifndef __PERF_H__
#define __PERF_H__

#include "common/lock.h"

struct thread_arg {
	int tpid;
	int pid_idx;
	int src_nspid;
	int dst_nspid;
	capability_t *c;
	futex_t stop;
	futex_t resume;
};

struct exit_info {
	/* whether to resume template task */
	int resume;
	int target_to_kill;

};

extern void print_backtrace();

#ifdef PERF_TEST
extern void time_trace(struct timeval *ts, int *index);
extern void show_time_traces(const char *prefix, struct timeval *ts, int size);
#else
static inline void time_trace(struct timeval *ts, int *index) {}
static inline void show_time_traces(const char *prefix, struct timeval *ts, int size) {};
#endif /* PERF_TEST */

#define logtime() time_trace(timestamp, &index)

#endif /* __PERF_H__ */
