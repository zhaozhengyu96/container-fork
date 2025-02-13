/*
 * This file is partially copied from https://github.com/checkpoint-restore/criu
 * SPDX-License-Identifier: GPL-2.0
 *
 * This file may have been modified by Bytedance Ltd. and/or its affiliates
 * ("Bytedance's Modifications"). All Bytedance's Modifications are Copyright
 * (2023-2025) Bytedance Ltd. and/or its affiliates.
 */
#include <sys/mman.h>
#include <sys/stat.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <stdio.h>

#include "zdtmtst.h"

const char *test_author = "maxing.lan <maxing.lan@bytedance.com>";

#define err(exitcode, msg, ...)                \
	({                                     \
		pr_perror(msg, ##__VA_ARGS__); \
		exit(exitcode);                \
	})

#define LEN 6

const char* filename = "/home/shared_file_test";

int main(int argc, char **argv)
{
	int fd;
	void *addr_shared, *addr_private;
	char buf[100];

	test_init(argc, argv);

	fd = open(filename, O_CREAT | O_RDWR, S_IRUSR | S_IWUSR);
	if (fd < 0) {
		err(1, "Can't call shm_open");
	}

	if (ftruncate(fd, LEN) < 0)
		err(1, "Can't truncate");

	addr_shared = mmap(NULL, LEN, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (addr_shared == MAP_FAILED) {
		err(1, "Can't mmap");
		return 1;
	}

	strcpy(addr_shared, "write1");

	test_daemon();
	test_waitsig();

	if (memcmp(addr_shared, "write1", LEN)) {
		fail("content mismatch (shared)");
		return 1;
	}

	strcpy(addr_shared, "write2");

	if (pread(fd, buf, LEN, 0) != LEN) {
		fail("read problem");
		return 1;
	}

	if (memcmp(buf, "write2", LEN)) {
		fail("content mismatch (shared)");
		return 1;
	}

	pass();

	return 0;
}

