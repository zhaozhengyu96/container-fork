/*
 * This file is partially copied from https://github.com/checkpoint-restore/criu
 * SPDX-License-Identifier: GPL-2.0
 *
 * This file may have been modified by Bytedance Ltd. and/or its affiliates
 * ("Bytedance's Modifications"). All Bytedance's Modifications are Copyright
 * (2023-2025) Bytedance Ltd. and/or its affiliates.
 */
#ifndef __ZDTM_SYSCTL__
#define __ZDTM_SYSCTL__

extern int sysctl_read_int(const char *name, int *data);
extern int sysctl_write_int(const char *name, int val);

#endif
