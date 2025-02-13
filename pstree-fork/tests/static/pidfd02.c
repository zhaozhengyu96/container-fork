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
#include <fcntl.h>
#include <limits.h>
#include <linux/types.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <syscall.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>
#include <sys/socket.h>
#include <linux/kcmp.h>

#include "zdtmtst.h"

const char *test_doc = "Check for pidfd with pidfd_getfd";
const char *test_author = "Yunhui Cui <cuiyunhui@bytedance.com>";

#ifndef  __NR_pidfd_getfd
#define __NR_pidfd_getfd 438
#endif

static inline int sys_pidfd_open(pid_t pid, unsigned int flags)
{
	return syscall(__NR_pidfd_open, pid, flags);
}

static inline int sys_pidfd_send_signal(int pidfd, int sig, siginfo_t *info,
					unsigned int flags)
{
	return syscall(__NR_pidfd_send_signal, pidfd, sig, info, flags);
}

static inline int sys_pidfd_getfd(int pidfd, int fd, int flags)
{
	return syscall(__NR_pidfd_getfd, pidfd, fd, flags);
}

static int sys_kcmp(pid_t pid1, pid_t pid2, int type, unsigned long idx1,
		    unsigned long idx2)
{
	return syscall(__NR_kcmp, pid1, pid2, type, idx1, idx2);
}

static int sys_memfd_create(const char *name, unsigned int flags)
{
	return syscall(__NR_memfd_create, name, flags);
}

static int wait_for_pid(pid_t pid)
{
	int status, ret;

again:
	ret = waitpid(pid, &status, 0);
	if (ret == -1) {
		if (errno == EINTR)
			goto again;

		return -1;
	}

	if (!WIFEXITED(status))
		return -1;

	return WEXITSTATUS(status);
}

static int __child(int sk, int memfd)
{
	int ret;
	char buf[64];

	test_waitsig();
	ret = send(sk, &memfd, sizeof(memfd), 0);
	if (ret != sizeof(memfd)) {
		pr_perror("Child failed to send fd number\n");
		return -1;
	}

	while ((ret = recv(sk, buf, sizeof(buf), 0)) > 0) {
		if (!strcmp(buf, "exit")) {
			break;
		}
	}

	return 0;
}

static int child(int sk)
{
	int memfd, ret;

	memfd = sys_memfd_create("test", 0);
	if (memfd < 0) {
		pr_perror("Child create memfd failed\n");
		close(sk);
		return -1;
	} else {
		ret = __child(sk, memfd);
		close(memfd);
	}

	close(sk);
	return ret;
}

int main(int argc, char **argv)
{
	int ret, sk_pair[2];
	int fd, remote_fd, pidfd, sk;
	pid_t pid;

	test_init(argc, argv);

	if (socketpair(PF_LOCAL, SOCK_SEQPACKET, 0, sk_pair)) {
		pr_perror("failed to create socketpair");
		exit(-1);
	}
	sk = sk_pair[0];

	pid = fork();
	if (pid == 0) {
		close(sk_pair[0]);
		if (child(sk_pair[1]))
			exit(EXIT_FAILURE);
		exit(EXIT_SUCCESS);
	}

	close(sk_pair[1]);

	pidfd = sys_pidfd_open(pid, 0);
	if (pidfd < 0) {
		pr_perror("pidfd_open failed\n");
		exit(-1);
	}
	test_daemon();
	test_waitsig();

	if (sys_pidfd_send_signal(pidfd, SIGUSR1, NULL, 0)) {
		pr_perror("pidfd_send_signal failed");
		exit(-1);
	}

	/*
	 * Wait for the child to complete setup. It'll send the remote memfd's
	 * number when ready.
	 */
	ret = recv(sk_pair[0], &remote_fd, sizeof(remote_fd), 0);
	if (sizeof(remote_fd) != ret) {
		pr_perror("sk_pair recv failed\n");
		exit(-1);
	}

	fd = sys_pidfd_getfd(pidfd, remote_fd, 0);
	if (sys_kcmp(getpid(), pid, KCMP_FILE, fd, remote_fd)) {
		pr_perror("sys_kcmp failed\n");
		exit(-1);
	}

	send(sk, "exit", strlen("exit"), 0);
	wait_for_pid(pid);

	close(fd);
	close(pidfd);
	close(sk);
	pass();

	return 0;
}
