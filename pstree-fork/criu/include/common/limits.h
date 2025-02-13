#ifndef __LIMITS_H__
#define __LIMITS_H__

#include <linux/limits.h>

#define MAP_FILE_MAX		64	/* path "/proc/self/map_files/<va>-<va>" */
#define PROC_PATH_MAX		64	/* path "/proc/<pid>/<file>" */
#define PROC_STR_MAX		256	/* output by procfs in one line */

#endif /* __LIMITS_H__ */
