#ifndef __PERF_H__
#define __PERF_H__

#ifdef PERF_TEST
extern void time_trace(struct timeval *ts, int *index);
extern void show_time_traces(const char *prefix, struct timeval *ts, int size);
#else
static inline void time_trace(struct timeval *ts, int *index) {}
static inline void show_time_traces(const char *prefix, struct timeval *ts, int size) {};
#endif /* PERF_TEST */

#define logtime() time_trace(timestamp, &index)

#endif /* __PERF_H__ */
