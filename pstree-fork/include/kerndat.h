/*
 * This file is partially copied from https://github.com/checkpoint-restore/criu
 * SPDX-License-Identifier: GPL-2.0
 *
 * This file may have been modified by Bytedance Ltd. and/or its affiliates
 * ("Bytedance's Modifications"). All Bytedance's Modifications are Copyright
 * (2023-2025) Bytedance Ltd. and/or its affiliates.
 */
#ifndef __CR_KERNDAT_H__
#define __CR_KERNDAT_H__

#include <sys/types.h>
#include <stdbool.h>
#include <sys/ioctl.h>

#ifndef INOTIFY_IOC_SETNEXTWD
typedef __signed__ int __s32;
#define INOTIFY_IOC_SETNEXTWD _IOW('I', 0, __s32)
#endif

/*
 * kerndat stands for "kernel data" and is a collection
 * of run-time information about current kernel
 */

extern int kerndat_init(void);

struct kerndat_s {
	dev_t shmem_dev;
	bool has_inotify_setnextwd;
};

extern struct kerndat_s kdat;

#endif /* __CR_KERNDAT_H__ */
