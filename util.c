#include <sys/time.h>
#include <stdlib.h>
#include <stdio.h>
#include <execinfo.h>

#include "pr.h"
#include "util.h"

static enum log_level loglevel = LOGLEVEL_INFO;

static inline long timediff(struct timeval start, struct timeval end)
{
	return 1000000 * (end.tv_sec - start.tv_sec) + end.tv_usec - start.tv_usec;
}

#ifdef PERF_TEST
void time_trace(struct timeval *ts, int *index)
{
	gettimeofday(&ts[*index], NULL);
	*index += 1;
}

void show_time_traces(const char *prefix, struct timeval *ts, int size)
{
	int i;

	printf("%s spent us:", prefix);
	for (i = 0; i < size - 1; i++) {
		printf("\t%-10ld", timediff(ts[i], ts[i+1]));
	}

	printf("\n");
}
#endif /* PERF_TEST*/

enum log_level get_log_level(void)
{
	return loglevel;
}

int set_log_level(enum log_level level)
{
	if (level < LOGLEVEL_NOLOG || level >= LOGLEVEL_MAX)
		return -1;

	loglevel = level;

	return 0;
}

static inline void
__vprint_with_level(enum log_level level, const char *restrict fmt, va_list args)
{
	if (level <= LOGLEVEL_ERR)
		vfprintf(stderr, fmt, args);
	else
		vfprintf(stdout, fmt, args);
}

void vprint_with_level(enum log_level level, const char *restrict fmt, va_list args)
{
	if (level > loglevel)
		return;

	__vprint_with_level(level, fmt, args);
}

void __print_with_level(enum log_level level, const char *fmt, ...)
{
	va_list args;

	if (level > loglevel)
		return;

	va_start(args, fmt);
	__vprint_with_level(level, fmt, args);
	va_end(args);
}

void print_backtrace()
{
	void *buffer[64];
	char **symbols;

	int num = backtrace(buffer, 64);

	symbols = backtrace_symbols(buffer, num);
	if (symbols == NULL) {
		perror("backtrace_symbols");
		exit(EXIT_FAILURE);
	}

	for (int j = 0; j < num; j++)
		printf("%d: %s\n", gettid(), symbols[j]);

	free(symbols);
}
