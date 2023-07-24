#ifndef __PERF_H__
#define __PERF_H__

struct thread_arg {
	int tpid;
	int pid_idx;
	int src_nspid;
	int dst_nspid;
	capability_t *c;
};

#ifdef PERF_TEST
extern void time_trace(struct timeval *ts, int *index);
extern void show_time_traces(const char *prefix, struct timeval *ts, int size);
#else
static inline void time_trace(struct timeval *ts, int *index) {}
static inline void show_time_traces(const char *prefix, struct timeval *ts, int size) {};
#endif /* PERF_TEST */

#define logtime() time_trace(timestamp, &index)

#endif /* __PERF_H__ */
