/*
 * This file is partially copied from https://github.com/checkpoint-restore/criu
 * SPDX-License-Identifier: GPL-2.0
 *
 * This file may have been modified by Bytedance Ltd. and/or its affiliates
 * ("Bytedance's Modifications"). All Bytedance's Modifications are Copyright
 * (2023-2025) Bytedance Ltd. and/or its affiliates.
 */
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <sys/eventfd.h>

#include "zdtmtst.h"

const char *test_doc = "Eventfd non-block read";

int efd;

int main(int argc, char **argv)
{
	long long val;
	int ret;

	test_init(argc, argv);

	efd = eventfd(0, EFD_NONBLOCK);
	if (efd < 0) {
		pr_perror("eventfd");
		return 1;
	}

	test_waitsig();

	if (read(efd, &val, sizeof(val)) != -1 || errno != EAGAIN) {
		pr_perror("non-block read");
		return 1;
	}

	pass();
	return 0;
}
