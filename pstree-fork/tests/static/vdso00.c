/*
 * This file is partially copied from https://github.com/checkpoint-restore/criu
 * SPDX-License-Identifier: GPL-2.0
 *
 * This file may have been modified by Bytedance Ltd. and/or its affiliates
 * ("Bytedance's Modifications"). All Bytedance's Modifications are Copyright
 * (2023-2025) Bytedance Ltd. and/or its affiliates.
 */
#include <stdio.h>
#include <stdlib.h>

#include <unistd.h>

#include <sys/time.h>
#include <sys/types.h>
#include "zdtmtst.h"

const char *test_doc = "Check if we can use vDSO after restore\n";
const char *test_author = "Cyrill Gorcunov <gorcunov@openvz.org";

int main(int argc, char *argv[])
{
	struct timeval tv;
	struct timezone tz;

	test_init(argc, argv);
	test_msg("%s pid %d\n", argv[0], getpid());

	gettimeofday(&tv, &tz);
	test_msg("%d time: %10li\n", getpid(), tv.tv_sec);

	test_daemon();
	test_waitsig();

	/* this call will fail if vDSO is corrupted */
	gettimeofday(&tv, &tz);
	test_msg("%d time: %10li\n", getpid(), tv.tv_sec);

	pass();

	return 0;
}
