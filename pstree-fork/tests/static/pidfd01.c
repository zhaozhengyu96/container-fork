/*
 * This file is partially copied from https://github.com/checkpoint-restore/criu
 * SPDX-License-Identifier: GPL-2.0
 *
 * This file may have been modified by Bytedance Ltd. and/or its affiliates
 * ("Bytedance's Modifications"). All Bytedance's Modifications are Copyright
 * (2023-2025) Bytedance Ltd. and/or its affiliates.
 */
// SPDX-License-Identifier: GPL-2.0

#include <errno.h>
#include <linux/types.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#include "zdtmtst.h"

const char *test_doc = "Check for pidfd with poll the death notification";
const char *test_author = "Yunhui Cui <cuiyunhui@bytedance.com>";

static inline int sys_pidfd_open(pid_t pid, unsigned int flags)
{
	return syscall(__NR_pidfd_open, pid, flags);
}

static inline int sys_pidfd_send_signal(int pidfd, int sig, siginfo_t *info,
					unsigned int flags)
{
	return syscall(__NR_pidfd_send_signal, pidfd, sig, info, flags);
}

int main(int argc, char **argv)
{
	struct pollfd fds;
	int iter, nevents, pidfd, child_pid;

	test_init(argc, argv);

	fds.events = POLLIN;

	child_pid = fork();
	if (child_pid < 0) {
		pr_perror("failed to fork a child process\n");
		exit(-1);
	}

	if (child_pid == 0) {
		/* Child process just sleeps for a min and exits */
		sleep(60);
		exit(EXIT_SUCCESS);
	}

	/* Parent kills the child and waits for its death */
	pidfd = sys_pidfd_open(child_pid, 0);
	if (pidfd < 0) {
		pr_perror("pidfd_open failed\n");
		exit(-1);
	}

	test_daemon();
	test_waitsig();

	/* Send SIGKILL to the child */
	if (sys_pidfd_send_signal(pidfd, SIGKILL, NULL, 0)) {
		pr_perror("pidfd_send_signal failed");
		exit(-1);
	}

	/* Wait for the death notification */
	fds.fd = pidfd;
	nevents = poll(&fds, 1, -1);

	/* Check for error conditions */
	if (nevents < 0) {
		pr_perror("poll failed\n");
		exit(-1);
	}

	if (nevents != 1) {
		pr_perror("unexpected poll result: %d\n", nevents);
		exit(-1);
	}

	if (!(fds.revents & POLLIN)) {
		pr_perror("unexpected event type received: 0x%x\n", fds.revents);
		exit(-1);
	}

	/* Wait for child to prevent zombies */
	if (waitpid(child_pid, NULL, 0) < 0) {
		pr_perror("waitpid failed\n");
		exit(-1);
	}

	close(pidfd);
	pass();

	return 0;
}
