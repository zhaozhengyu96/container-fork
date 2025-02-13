/*
 * This file is partially copied from https://github.com/checkpoint-restore/criu
 * SPDX-License-Identifier: GPL-2.0
 *
 * This file may have been modified by Bytedance Ltd. and/or its affiliates
 * ("Bytedance's Modifications"). All Bytedance's Modifications are Copyright
 * (2023-2025) Bytedance Ltd. and/or its affiliates.
 */
#ifndef __PR_H__
#define __PR_H__

#include <stdio.h>
#include <errno.h>
#include <stdarg.h>
#include <string.h>

#ifndef LOG_PREFIX
#define LOG_PREFIX
#endif

enum log_level {
	LOGLEVEL_NOLOG,
	LOGLEVEL_ERR,
	LOGLEVEL_WARN,
	LOGLEVEL_INFO,
	LOGLEVEL_DEBUG,
	LOGLEVEL_MAX
};

extern void __print_with_level(enum log_level level, const char *fmt, ...)
	__attribute__((__format__ (__printf__, 2, 3)));
extern void vprint_with_level(enum log_level level, const char *restrict fmt, va_list args);
extern enum log_level get_log_level(void);
extern int set_log_level(enum log_level level);

/*
 * Although output may be suppressed by loglevel,
 * additional show function execution overhead still exits.
 * Avoid such calling overhead by using this helper.
 */
static inline int show_debug_info(void)
{
	return get_log_level() == LOGLEVEL_DEBUG ? 1 : 0;
}

#define pr_err(fmt, ...) \
	__print_with_level(LOGLEVEL_ERR, "ERR (%s:%d): " LOG_PREFIX fmt, __FILE__, __LINE__, ##__VA_ARGS__)

#define pr_err_once(fmt, ...) \
	do {                                        \
		static bool __printed;              \
		if (!__printed) {                   \
			pr_err(fmt, ##__VA_ARGS__); \
			__printed = 1;              \
		}                                   \
	} while (0)

#define pr_perror(fmt, ...) pr_err(fmt ": %s\n", ##__VA_ARGS__, strerror(errno))

#define pr_warn(fmt, ...) \
	__print_with_level(LOGLEVEL_WARN, "WARN (%s:%d): " LOG_PREFIX fmt, __FILE__, __LINE__, ##__VA_ARGS__)

#define pr_info(fmt, ...) \
	__print_with_level(LOGLEVEL_INFO, "INFO (%s:%d): " LOG_PREFIX fmt, __FILE__, __LINE__, ##__VA_ARGS__)

#define pr_debug(fmt, ...) \
	__print_with_level(LOGLEVEL_DEBUG, "DEBUG (%s:%d): " LOG_PREFIX fmt, __FILE__, __LINE__, ##__VA_ARGS__)

#endif
