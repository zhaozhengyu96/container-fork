/*
 * Copyright 2023-2025 Bytedance Ltd. and/or its affiliates
 * SPDX-License-Identifier: GPL-2.0
 */
#include <sys/time.h>
#include <stdlib.h>
#include <stdio.h>
#include <execinfo.h>

#include "pr.h"
#include "util.h"
#include "common/bug.h"

static enum log_level loglevel = LOGLEVEL_INFO;

int logtime(struct time_recorder *tr)
{
	BUG_ON(tr->ts_idx > TIME_SLOTS);
	gettimeofday(&tr->ts[tr->ts_idx++], NULL);
	return 0;
}

void showtime(struct time_recorder *tr)
{
	int i;

	for (i = 0; i < tr->ts_idx - 1; i++) {
		printf("\t%-10ld", timediff(tr->ts[i], tr->ts[i + 1]));
	}

	printf("\n");
}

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

void print_backtrace(void)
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
