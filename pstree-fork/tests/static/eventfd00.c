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

const char *test_doc = "Eventfd read & write";

int efd;

int main(int argc, char **argv)
{
	long long tmp = 100;
	long long val;

	test_init(argc, argv);

	efd = eventfd(0, 0);
	if (efd < 0) {
		pr_perror("eventfd");
		return 1;
	}

	test_waitsig();

	if (write(efd, &tmp, sizeof(tmp)) != sizeof(tmp)) {
		pr_perror("write");
		exit(1);
	}

	if (read(efd, &val, sizeof(val)) != sizeof(val)) {
		pr_perror("read");
		return 1;
	}

	if (val != 100) {
		pr_perror("val");
	}

	pass();
	return 0;
}
