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
#include <signal.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <utime.h>
#include <time.h>

#include <sys/stat.h>
#include <poll.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/wait.h>

#include "zdtmtst.h"

#define TEST_STRING "Hello World!"

const char *test_doc = "Check poll()";
const char *test_author = "Cyrill Gorcunov <gorcunov@parallels.com>";

static void show_pollfd(struct pollfd *fds, size_t nfds)
{
	size_t i;

	for (i = 0; i < nfds; i++) {
		test_msg("%2zu) fd: %2d events %2x revents %2x\n", i, fds[i].fd, fds[i].events, fds[i].revents);
	}
}

int main(int argc, char *argv[])
{
	struct timespec delay;
	struct pollfd ufds[2];
	int p1[2], p2[2];
	int ret;
	int delta, status;
	pid_t pid;

	test_init(argc, argv);

	if (pipe(p1) || pipe(p2)) {
		pr_perror("Can't create pipes");
		exit(1);
	}

	memset(ufds, 0, sizeof(ufds));
	ufds[0].fd = p1[0];
	ufds[0].events = POLLIN;
	ufds[1].fd = p2[0];
	ufds[1].events = POLLIN;

	show_pollfd(ufds, 2);

	pid = test_fork();
	if (pid < 0) {
		pr_perror("Fork failed");
		exit(1);
	} else if (pid == 0) {
		do {
			ret = poll(ufds, 2, -1);
		} while (ret == -1 && errno == EINTR);

		if (ret == -1) {
			pr_perror("Poll-2 returned %d (events?!)", ret);
			fail();
			exit(1);
		}

		exit(0);
	}

	/* Wait to make sure we're in poll internals */
	delay.tv_sec = 1;
	delay.tv_nsec = 0;
	nanosleep(&delay, NULL);

	test_daemon();
	test_waitsig();
	write(p1[1], TEST_STRING, sizeof(TEST_STRING));

	/* Return immediately if child run or stopped(by SIGSTOP) */
	if (waitpid(pid, &status, 0) == -1) {
		pr_perror("Unable to wait child");
		exit(1);
	}

	if (!WIFEXITED(status) || WEXITSTATUS(status)) {
		fail("Child exited with error");
		exit(1);
	}

	pass();
	return 0;
}
