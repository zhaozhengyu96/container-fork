/*
 * This file is partially copied from https://github.com/checkpoint-restore/criu
 * SPDX-License-Identifier: GPL-2.0
 *
 * This file may have been modified by Bytedance Ltd. and/or its affiliates
 * ("Bytedance's Modifications"). All Bytedance's Modifications are Copyright
 * (2023-2025) Bytedance Ltd. and/or its affiliates.
 */
#include <stdbool.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <linux/limits.h>

#include "zdtmtst.h"

const char *test_doc = "Check tmpfs mount";
const char *test_author = "Pavel Emelianov <xemul@parallels.com>";

char *dirname = "/run";

#define TEST_WORD  "testtest"
#define TEST_WORD2 "TESTTEST"

int main(int argc, char **argv)
{
	int fd, fdo, ret = 1;
	char buf[1024], fname[PATH_MAX], overmount[PATH_MAX];

	test_init(argc, argv);

	ssprintf(fname, "%s/test.file", dirname);
	fdo = open(fname, O_RDWR | O_CREAT, 0644);
	if (fdo < 0) {
		pr_perror("open failed");
		goto err;
	}

	if (write(fdo, TEST_WORD, sizeof(TEST_WORD)) != sizeof(TEST_WORD)) {
		pr_perror("write() failed");
		goto err;
	}

	test_daemon();
	test_waitsig();

	lseek(fdo, 0, SEEK_SET);
	buf[sizeof(TEST_WORD) + 1] = '\0';
	if (read(fdo, buf, sizeof(TEST_WORD)) != sizeof(TEST_WORD)) {
		fail("Read failed");
		goto err;
	}

	if (strcmp(buf, TEST_WORD)) {
		fail("File corrupted");
		goto err;
	}

	pass();
	ret = 0;
err:
	close(fdo);
	unlink(fname);
	return ret;
}
