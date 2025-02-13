/*
 * This file is partially copied from https://github.com/checkpoint-restore/criu
 * SPDX-License-Identifier: GPL-2.0
 *
 * This file may have been modified by Bytedance Ltd. and/or its affiliates
 * ("Bytedance's Modifications"). All Bytedance's Modifications are Copyright
 * (2023-2025) Bytedance Ltd. and/or its affiliates.
 */
#ifndef __ZDTM_NS__
#define __ZDTM_NS__

#include "lock.h"

extern futex_t sig_received;
extern char *pidfile;

extern void ns_create(int argc, char **argv);
extern int ns_init(int argc, char **argv);

extern void test_waitsig(void);
extern void parseargs(int, char **);

extern int init_notify(void);

#endif
