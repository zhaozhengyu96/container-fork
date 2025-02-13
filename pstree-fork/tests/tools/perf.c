/*
 * Copyright 2023-2025 Bytedance Ltd. and/or its affiliates
 * SPDX-License-Identifier: GPL-2.0
 */
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <stdlib.h>
#include <errno.h>
#include <sys/types.h>
#include <sys/epoll.h>
#include <sys/stat.h>
#include <unistd.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/types.h>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <sys/un.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "zdtmtst.h"

#ifndef F_LINUX_SPECIFIC_BASE
#define F_LINUX_SPECIFIC_BASE 1024
#endif

#ifndef F_ADD_SEALS
#define F_ADD_SEALS (F_LINUX_SPECIFIC_BASE + 9)
#define F_GET_SEALS (F_LINUX_SPECIFIC_BASE + 10)
#define MFD_ALLOW_SEALING 2U

static int memfd_create(const char *name, unsigned int flags)
{
        return syscall(SYS_memfd_create, name, flags);
}
#endif

#define idle_loop();	\
while(1) {		\
	sleep(1000000);	\
}

/* control the base set ombination of fds*/
#define EVENTFD_NUMS 9
#define EPOLL_NUMS 5
#define EPOLL_PIPES 4
#define UDS_NUMS 1
#define TCP_NUMS 1
#define UDP_NUMS 1
#define FILE_NUMS 3
#define SHM_NUMS 2
#define MEMFD_NUMS 1
#define FIFO_NUMS 2

union sockaddr_inet {
	struct sockaddr_in v4;
	struct sockaddr_in6 v6;
};

static int udp_init_server(int family, int port)
{
	union sockaddr_inet addr;
	int sockfd;

	sockfd = socket(family, SOCK_DGRAM, 0);
	if (sockfd < 0) {
		pr_perror("UDP socket creation failed");
		return -1;
	}

	memset(&addr, 0, sizeof(addr));
	if (family == AF_INET) {
		addr.v4.sin_family = family;
		inet_pton(family, "0.0.0.0", &(addr.v4.sin_addr));
		addr.v4.sin_port = htons(port);
	} else if (family == AF_INET6) {
		addr.v6.sin6_family = family;
		inet_pton(family, "::0", &(addr.v6.sin6_addr));
		addr.v6.sin6_port = htons(port);
	} else
		return -1;

	if (bind(sockfd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
		pr_perror("bind port %d failed", port);
		return -1;
	}

	return sockfd;
}

static void touch_file(int fd, int n_pages)
{
	unsigned char buffer[PAGE_SIZE];
	static int random_fd = 0;
	ssize_t bytes;
	int i;

	random_fd = open("/dev/urandom", O_RDONLY);
	if (random_fd == -1) {
		perror("Failed to open /dev/random");
		return;
	}

	for (i = 0; i < n_pages; i++) {
		bytes = read(random_fd, buffer, PAGE_SIZE);
		if (bytes != PAGE_SIZE) {
			pr_perror("read random file %d %s\n");
			continue;
		}

		bytes = write(fd, buffer, PAGE_SIZE);
		if (bytes != PAGE_SIZE)
			pr_perror("write to fd %d", fd);
	}

	close(random_fd);
}

/* control the number of fds by multiplying the base set */
int multi_factor = 1;

/*
 * control the pstree process numbers.
 * NOTICE: we have 3 additional process by manual,
 * so total process nums is PROCESS_FORKED + 3.
 */
#define PROCESS_FORKED 5

int pid_index = 0;
int port = 8888;

struct pipe_pair
{
	int pipefd[2];
};

struct uds_pair
{
	int udsfd[2];
};

static void *thread_fn(void *args)
{
	idle_loop();
}

int prepare_threads(int thread_nums)
{
	pthread_t tid;
	int i;

	for (i = 0; i < thread_nums; i++)
		pthread_create(&tid, NULL, thread_fn, NULL);

	return 0;
}

int eventfds()
{
	int *efd;
	int i, eventfd_nums;

	eventfd_nums = EVENTFD_NUMS * multi_factor;
	efd = (int *)malloc(eventfd_nums * sizeof(int));

	for (i = 0; i < eventfd_nums; i++)
		efd[i] = eventfd(0, 0);

	return 0;
}

int epoll()
{
	int *epollfd;
	struct epoll_event *ev;
	int i, j, epoll_nums;
	struct pipe_pair pipes[EPOLL_PIPES];

	epoll_nums = EPOLL_NUMS * multi_factor;
	epollfd = (int *)malloc(epoll_nums * sizeof(int));
	ev = (struct epoll_event *)malloc(epoll_nums * sizeof(struct epoll_event));

	for (j = 0; j < ARRAY_SIZE(pipes); j++) {
		if (pipe(pipes[j].pipefd)) {
			pr_perror("Can't create pipe %d", j);
			exit(1);
		}
	}

	for (i = 0; i < epoll_nums; i++) {
		epollfd[i] = epoll_create(1);
		if (epollfd[i] < 0) {
			pr_perror("epoll_create failed");
			exit(1);
		}

		memset(&ev[i], 0, sizeof(ev[i]));
		ev[i].events = EPOLLIN | EPOLLOUT;

		for (j = 0; j < ARRAY_SIZE(pipes); j++) {
			ev[i].data.u64 = pipes[j].pipefd[0];

			if (epoll_ctl(epollfd[i], EPOLL_CTL_ADD, pipes[j].pipefd[0], &ev[i])) {
				pr_perror("Can't add pipe %d", pipes[j].pipefd[0]);
				exit(1);
			}
		}
	}

	return 0;
}

int fifo(void)
{
	char path[128];
	int i, fd;
	int pid = getpid();

	/* open shared fifo file */
	for (i = 0; i < FIFO_NUMS; i++) {
		sprintf(path, "myfifo_%d", i);
		fd = open(path, O_RDWR);
		if (fd < 0) {
			printf("open fifo file");
			continue;
		}
	}

	/* open per-process fifo file */
	for (i = 0; i < FIFO_NUMS; i++) {
		sprintf(path, "myfifo_%d_%d", pid, i);
		if (mkfifo(path, 0666)) {
			pr_perror("create fifo %d", i);
			continue;
		}

		fd = open(path, O_RDWR);
		if (fd < 0) {
			printf("open fifo file");
			continue;
		}
	}

	return 0;
}

int inet()
{
	int *fd, *fd_s, *clt;
	int i, j, inet_nums;
	int family[2] = {AF_INET, AF_INET6};
	int ports[2];

	/* IPV4 and IPV6 */
	inet_nums = TCP_NUMS * multi_factor;
	fd = (int *)malloc(2 * inet_nums * sizeof(int));
	fd_s = (int *)malloc(2 * inet_nums * sizeof(int));
	clt = (int *)malloc(2 * inet_nums * sizeof(int));

	for (i = 0; i < inet_nums; i++) {
		ports[0] = port + pid_index * inet_nums * 2 + i;
		ports[1] = port + pid_index * inet_nums * 2 + inet_nums + i;
		for (j = 0; j < 2; j++) {
			int index = i + j * inet_nums;
			if ((fd_s[index] = tcp_init_server(family[j], &ports[j])) < 0) {
				pr_err("initializing server failed\n");
				return 1;
			}

			clt[index] = socket(family[j], SOCK_STREAM, 0);
			if (clt < 0) {
				pr_perror("socket");
				return 1;
			}

			clt[index] = tcp_init_client_with_fd(clt[index], family[j], "localhost", ports[j]);
			if (clt < 0)
				return 1;

			/* parent is server of TCP connection */
			fd[index] = tcp_accept_server(fd_s[index]);
			if (fd < 0) {
				pr_err("can't accept client connection\n");
				return 1;
			}
		}
	}

	/* UDP v4 and v6 */
	for (i = 0; i < UDP_NUMS; i++) {
		ports[0] = port + pid_index * UDP_NUMS * 2 + i;
		ports[1] = port + pid_index * UDP_NUMS * 2 + i + UDP_NUMS;
		for (j = 0; j < 2; j++) {
			if (udp_init_server(family[j], ports[j]) < 0) {
				perror("UDP server creation failed");
				return -1;
			}

			if (socket(family[j], SOCK_DGRAM, 0) < 0) {
				perror("UDP client creation failed");
				return -1;
			}
		}
	}

	return 0;
}

int uds()
{
	int *uds_sk;
	struct uds_pair* sv;

	struct sockaddr_un addr;
	unsigned int addrlen;
	char path[4096];
	char buf[64];
	char *cwd;
	int ret;
	int i, uds_nums;
	int index;

	char *filename="zdtm_uds";
	uds_nums = UDS_NUMS * multi_factor;
	uds_sk = (int *)malloc(3 * uds_nums * sizeof(int));
	sv = (struct uds_pair *) malloc(uds_nums * sizeof(struct uds_pair));

	cwd = get_current_dir_name();
	if (!cwd) {
		fail("getcwd");
		exit(1);
	}

	for (i = 0; i < uds_nums; i++) {
		index = pid_index * uds_nums + i;
		snprintf(path, sizeof(path), "%s/%s-%d", cwd, filename, index);
		unlink(path);

		addr.sun_family = AF_UNIX;
		addrlen = strlen(path);
		if (addrlen >= sizeof(addr.sun_path))
			return 1;
		memcpy(addr.sun_path, path, addrlen);
		addrlen += sizeof(addr.sun_family);

		uds_sk[i] = socket(AF_UNIX, SOCK_STREAM, 0);
		uds_sk[uds_nums + i] = socket(AF_UNIX, SOCK_DGRAM, 0);
		uds_sk[2 * uds_nums + i] = socket(AF_UNIX, SOCK_SEQPACKET, 0);
		if (uds_sk[i] < 0 || uds_sk[uds_nums + i] < 0 ||
		    uds_sk[2 * uds_nums + i] < 0) {
			fail("socket");
			exit(1);
		}

		ret = bind(uds_sk[i], (struct sockaddr *)&addr, addrlen);
		if (ret) {
			fail("bind");
			exit(1);
		}

		socketpair(AF_UNIX, SOCK_STREAM, 0, sv[i].udsfd);
	}

	return 0;
}

int regular(void)
{
	char path[128];
	int i, fd;
	int pid = getpid();

	/* open shared regular files */
	for (i = 0; i < FILE_NUMS; i++) {
		sprintf(path, "regfile_%d", i);
		fd = open(path, O_RDWR);
		if (fd < 0) {
			printf("open regular file");
			continue;
		}
	}

	/* open per-process regular files */
	for (i = 0; i < FILE_NUMS; i++) {
		sprintf(path, "regfile_%d_%d", pid, i);
		fd = open(path, O_CREAT | O_RDWR);
		if (fd < 0) {
			printf("open regular file");
			continue;
		}

		if (ftruncate(fd, (i + 1) * PAGE_SIZE)) {
			pr_perror("truncate regular file");
			continue;
		}

		touch_file(fd, i + 1);
	}

	/* open /dev/shm/ files */
	for (i = 0; i < SHM_NUMS; i++) {
		sprintf(path, "/dev/shm/shm_%d", i);
		fd = open(path, O_RDWR);
		if (fd < 0) {
			pr_perror("open shm file %m\n");
			continue;
		}
	}

	return 0;
}

int memfd(void)
{
       int i, fd;

       for (i = 0; i < MEMFD_NUMS; i++) {
               fd = memfd_create("somename", MFD_ALLOW_SEALING);
               if (fd < 0) {
                       pr_perror("create memfd");
                       continue;
               }

	       if (ftruncate(fd, (i + 1) * PAGE_SIZE)) {
			pr_perror("truncate memfd file");
			close(fd);
			continue;
		}

	       touch_file(fd, (i + 1));
       }

       return 0;
}

int prepare_fds()
{
	regular();
	eventfds();
	epoll();
	fifo();
	inet();
	uds();
	memfd();

	return 0;
}

int prepare_files(void)
{
	char path[128];
	int fd, i;


	/* prepare regular files shared by all process */
	for (i = 0; i < FILE_NUMS; i++) {
		sprintf(path, "regfile_%d", i);
		fd = open(path, O_CREAT | O_RDWR);
		if (fd < 0) {
			pr_perror("create regular file");
			continue;
		}

		if (ftruncate(fd, (i + 1) * PAGE_SIZE * 1024)) {
			pr_perror("truncate regular file");
			close(fd);
			continue;
		}

		touch_file(fd, (i + 1) * 1024);
		close(fd);
	}

	/* prepare /dev/shm file */
	for (i = 0; i < SHM_NUMS; i++) {
		sprintf(path, "/dev/shm/shm_%d", i);
		fd = open(path, O_CREAT | O_RDWR);
		if (fd < 0) {
			pr_perror("create shm file");
			continue;
		}

		if (ftruncate(fd, (i + 1) * PAGE_SIZE * 2048)) {
			pr_perror("truncate shm file");
			close(fd);
			continue;
		}

		touch_file(fd, (i + 1) * 2048);
		close(fd);
	}

	memfd();

	/* prepare fifo file shared by all process */
	for (i = 0; i < FIFO_NUMS; i++) {
		sprintf(path, "myfifo_%d", i);
		if (mkfifo(path, 0666))
			pr_perror("create fifo %d", i);
	}

	return 0;
}

int main(int argc, char **argv)
{
	pid_t pid;

	test_init(argc, argv);
	prepare_files();
	prepare_threads(10);
	/* The following fork many process */
	for (int i = 0; i < PROCESS_FORKED; i++) {
		pid_index++;
		if(fork() == 0) {
			prepare_fds();
			idle_loop();
		}
	}

	pid_index++;
	pid = fork();
	if (!pid) {
		pid = fork();
		/* grandchild process */
		if (!pid) {
			prepare_fds();
			prepare_threads(5);
			idle_loop();
		}
		pid_index++;
		prepare_fds();
		idle_loop();
	}

	/* skip the pid_index taken by the above */
	pid_index += 2;
	prepare_fds();
	test_daemon();
	test_waitsig();
	pass();
	return 0;
}
