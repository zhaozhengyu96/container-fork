/*
 * This file is partially copied from https://github.com/checkpoint-restore/criu
 * SPDX-License-Identifier: GPL-2.0
 *
 * This file may have been modified by Bytedance Ltd. and/or its affiliates
 * ("Bytedance's Modifications"). All Bytedance's Modifications are Copyright
 * (2023-2025) Bytedance Ltd. and/or its affiliates.
 */
#include <sys/types.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <sched.h>
#include <signal.h>
#include <sys/wait.h>
#include <stdlib.h>

#include "zdtmtst.h"

const char *test_doc = "Test simple char dev (null, full, zero, random, urandom).";
const char *test_author = "Zeng <zengjin.321@bytedance.com>";

#define TEST_STRING "Hello World!"

#define TYPE_NULL	0
#define TYPE_FULL	1
#define TYPE_ZERO	2
#define TYPE_RANDOM	3

int open_dev(char *path)
{
	int fd;

	fd = open(path, O_RDWR | O_CREAT, 0666);
	if (fd == -1) {
		pr_perror("Can't open %s", path);
		return -1;
	}

	lseek(fd, 0, SEEK_SET);
	test_msg("open fd = %d for %s\n", fd, path);
	return fd;
}

int test_dev(int fd, int type)
{
	char buf[32] = { 0 };
	int ret;
	int i;
	int sum = 0;

	ret = write(fd, TEST_STRING, sizeof(TEST_STRING));
	if (type == TYPE_FULL) {
		if (ret != -1 && errno != ENOSPC) {
			pr_perror("Unexpected write to /dev/full");
			return -1;
		}
	} else if (ret != sizeof(TEST_STRING)) {
		pr_perror("Unable to write a test string (fd = %d)", fd);
		return -1;
	}

	ret = read(fd, buf, sizeof(buf));
	if (type == TYPE_NULL) {
		if (ret != 0) {
			pr_perror("Unexpected read from /dev/null, size = %d\n", ret);
			return -1;
		}

		return 0;
	} else if (ret != sizeof(buf)) {
		pr_perror("Fail to read device (fd = %d), ret = %d\n", fd, ret);
		return -1;
	}

	for (i = 0; i < sizeof(buf); i++)
		sum += (int)buf[i];

	if (type == TYPE_RANDOM && sum == 0) {
		fail("Unexpected read data for random device");
		return -1;
	}

	if (type != TYPE_RANDOM && sum != 0) {
		fail("Unexpected read data for non-random device");
		return -1;
	}

	return 0;
}

int main(int argc, char **argv)
{
	int fd1, fd2, fd3, fd4, fd5;

	test_init(argc, argv);

	fd1 = open_dev("/dev/null");
	fd2 = open_dev("/dev/full");
	fd3 = open_dev("/dev/zero");
	fd4 = open_dev("/dev/random");
	fd5 = open_dev("/dev/urandom");

	test_daemon();
	test_waitsig();

	test_dev(fd1, TYPE_NULL);
	test_dev(fd2, TYPE_FULL);
	test_dev(fd3, TYPE_ZERO);
	test_dev(fd4, TYPE_RANDOM);
	test_dev(fd5, TYPE_RANDOM);

	pass();

	return 0;
}
