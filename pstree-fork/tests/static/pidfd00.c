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
#include <sys/stat.h>
#include <sys/ioctl.h>
#include <sys/signalfd.h>
#include <linux/sched.h>

#include "zdtmtst.h"
#include "lock.h"

const char *test_doc = "Check for pidfd with pidfd_send_signal";
const char *test_author = "Yunhui Cui <cuiyunhui@bytedance.com>";

#ifndef P_PIDFD
#define P_PIDFD 3
#endif

#ifndef __NR_waitid
#define __NR_waitid 284
#endif

#ifndef __NR_clone3
#define __NR_clone3 435
#endif

#define ptr_to_u64(ptr) ((__u64)((uintptr_t)(ptr)))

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
	int pidfd, pidfd_child = -1, pid;
	int pidfd2, pidfd3;
	pid_t parent_tid = -1;

	siginfo_t info = {
		.si_signo = 0,
	};

	struct clone_args args = {
		.parent_tid = ptr_to_u64(&parent_tid),
		.pidfd = ptr_to_u64(&pidfd_child),
		.flags = CLONE_PIDFD | CLONE_PARENT_SETTID,
		.exit_signal = SIGCHLD,
	};

	test_init(argc, argv);
	register_signal_pidfd();

	pidfd = sys_pidfd_open(getpid(), 0);
	if (pidfd < 0) {
		pr_perror("pidfd_open failed\n");
		exit(-1);
	}

	pid = syscall(__NR_clone3, &args, sizeof(struct clone_args));
	if (pid < 0) {
		pr_perror("sys_clone3 failed");
		exit(-1);
	}
	if (!pid) {
		/* Child process */

		pidfd2 = dup(pidfd);
		pidfd3 = dup(pidfd2);

		test_waitsig();

		if (sys_pidfd_send_signal(pidfd3, SIGIO, NULL, 0)) {
			pr_perror("pidfd_send_signal failed\n");
			exit(-1);
		}
		exit(EXIT_SUCCESS);
	}

	test_daemon();
	test_waitsig();

	if (sys_pidfd_send_signal(pidfd_child, SIGUSR1, NULL, 0)) {
		pr_perror("pidfd_send_signal failed\n");
		exit(-1);
	}

	futex_wait_while(&sig_pidfd, 0);

	if (syscall(__NR_waitid, P_PIDFD, pidfd_child, &info, WEXITED, 0) < 0) {
		pr_perror("Unable to wait pid: %d", pid);
		exit(-1);
	}

	if (!WIFEXITED(info.si_status) || WEXITSTATUS(info.si_status)) {
		pr_perror("Unexpected si_status");
		exit(-1);
	}

	if (info.si_signo != SIGCHLD) {
		pr_perror("Unexpected si_signo");
		exit(-1);
	}

	if (info.si_code != CLD_EXITED) {
		pr_perror("Unexpected si_code");
		exit(-1);
	}

	if (info.si_pid != parent_tid) {
		pr_perror("Unexpected si_pid");
		exit(-1);
	}

	close(pidfd);
	pass();

	return 0;
}
