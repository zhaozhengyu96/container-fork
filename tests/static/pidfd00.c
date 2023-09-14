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
#include <sys/stat.h>
#include <sys/ioctl.h>
#include <sys/signalfd.h>

#include "zdtmtst.h"
#include "lock.h"

static futex_t sig_pidfd;

static inline int sys_pidfd_open(pid_t pid, unsigned int flags)
{
	return syscall(__NR_pidfd_open, pid, flags);
}

static inline int sys_pidfd_send_signal(int pidfd, int sig, siginfo_t *info,
					unsigned int flags)
{
	return syscall(__NR_pidfd_send_signal, pidfd, sig, info, flags);
}

static void sig_hand(int signo)
{
	futex_set_and_wake(&sig_pidfd, signo);
}

static void register_signal_pidfd(void)
{
	struct sigaction sa = {
		.sa_handler = sig_hand,
		.sa_flags = SA_RESTART,
	};
	sigemptyset(&sa.sa_mask);

	if (sigaction(SIGIO, &sa, NULL)) {
		fprintf(stderr, "Can't set SIGIO handler: %m\n");
		exit(1);
	}
}

int main(int argc, char **argv)
{
	int pidfd, pid;
	int pidfd2, pidfd3;

	test_init(argc, argv);
	register_signal_pidfd();

	pidfd = sys_pidfd_open(getpid(), 0);
	if (pidfd < 0) {
		pr_perror("pidfd_open failed\n");
		exit(-1);
	}

	pid = fork();
	if (!pid) {
		/* Child process */

		pidfd2 = dup(pidfd);
		pidfd3 = dup(pidfd2);

		test_waitsig();

		if (sys_pidfd_send_signal(pidfd3, SIGIO, NULL, 0)) {
			pr_perror("pidfd_send_signal failed\n");
			exit(-1);
		}
		exit(0);
	}

	test_daemon();
	test_waitsig();

	kill(pid, SIGUSR1);
	futex_wait_while(&sig_pidfd, 0);
	if (waitpid(pid, NULL, 0) < 0) {
		pr_perror("Unable to wait pid: %d", pid);
		exit(-1);
	}

	close(pidfd);
	pass();

	return 0;
}
