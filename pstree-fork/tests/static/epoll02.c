/*
 * This file is partially copied from https://github.com/checkpoint-restore/criu
 * SPDX-License-Identifier: GPL-2.0
 *
 * This file may have been modified by Bytedance Ltd. and/or its affiliates
 * ("Bytedance's Modifications"). All Bytedance's Modifications are Copyright
 * (2023-2025) Bytedance Ltd. and/or its affiliates.
 */
#include <unistd.h>

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <sys/epoll.h>
#include <sys/types.h>
#include <unistd.h>
#include <stdlib.h>
#include <stdio.h>
#include <stdint.h>
#include <inttypes.h>

#include "zdtmtst.h"

const char *test_doc = "Check for epoll with fifo";

#define DUPFDNO 999

int main(int argc, char *argv[])
{
	char filename[64];
	mode_t mode = S_IFIFO | 0700;
	int epollfd1, epollfd2, fd;
	struct epoll_event ev;
	int i, ret;

	int fifos[250];

	test_init(argc, argv);

	epollfd1 = epoll_create(1);
	if (epollfd1 < 0) {
		pr_perror("epoll_create failed");
		exit(1);
	}
	epollfd2 = epoll_create(1);
	if (epollfd2 < 0) {
		pr_perror("epoll_create failed");
		exit(1);
	}

	memset(&ev, 0, sizeof(ev));
	ev.events = EPOLLIN;

	for (i = 0; i < ARRAY_SIZE(fifos); i++) {
		snprintf(filename, 64, "fifo_test_%d", i);
		if (mkfifo(filename, mode)) {
			pr_perror("can't make fifo \"%s\"", filename);
			exit(1);
		}

		fifos[i] = open(filename, O_RDWR);
		if (fifos[i] < 0) {
			pr_perror("can't open %s", filename);
			return 1;
		}

		ev.data.u64 = i;
		fd = dup2(fifos[i], DUPFDNO);
		if (fd < 0) {
			pr_perror("Can't dup %d to %d", fifos[i], DUPFDNO);
			exit(1);
		}

		test_msg("epoll %d add %d native\n", epollfd1, fifos[i]);
		if (epoll_ctl(epollfd1, EPOLL_CTL_ADD, fifos[i], &ev)) {
			pr_perror("Can't add fifo %d", fifos[i]);
			exit(1);
		}

		test_msg("epoll %d add %d dup'ed from %d\n", epollfd1, fd, fifos[i]);
		if (epoll_ctl(epollfd2, EPOLL_CTL_ADD, fd, &ev)) {
			pr_perror("Can't add fifo %d", fd);
			exit(1);
		}

		close(fd);
		test_msg("epoll source %d closed\n", fd);
	}

	test_daemon();
	test_waitsig();

	ret = 0;
	for (i = ARRAY_SIZE(fifos) - 1; i >= 0; i--) {
		uint8_t cw = 1, cr;

		if (write(fifos[i], &cw, sizeof(cw)) != sizeof(cw)) {
			pr_perror("Unable to write into a fifo");
			return 1;
		}

		if (epoll_wait(epollfd1, &ev, 1, -1) != 1) {
			pr_perror("Unable to wain events");
			return 1;
		}
		if (ev.data.u64 != i) {
			pr_err("fifo=%d ev.fd=%d ev.data.u64=%#llx (%d expected)\n", fifos[i], ev.data.fd, (long long)ev.data.u64, i);
			ret |= 1;
		}

		if (epoll_wait(epollfd2, &ev, 1, -1) != 1) {
			pr_perror("Unable to wain events");
			return 1;
		}
		if (ev.data.u64 != i) {
			pr_err("fifo=%d ev.fd=%d ev.data.u64=%#llx (%d expected)\n", fifos[i], ev.data.fd, (long long)ev.data.u64, i);
			ret |= 1;
		}

		if (read(fifos[i], &cr, sizeof(cr)) != sizeof(cr)) {
			pr_perror("read");
			return 1;
		}
	}

	for (i = 0; i < ARRAY_SIZE(fifos); i++) {
		snprintf(filename, 64, "fifo_test_%d", i);
		if (unlink(filename) < 0) {
			fail("can't unlink %s", filename);
		}
	}

	if (ret)
		return 1;

	pass();
	return 0;
}
