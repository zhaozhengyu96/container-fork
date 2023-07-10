#include <unistd.h>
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
#include <netdb.h>
#include <netinet/in.h>
#include <sys/types.h>
#include <unistd.h>
#include <sys/eventfd.h>
#include <sys/un.h>

#include "zdtmtst.h"

#define MAX 80
#define PORT 11111
#define INNER_PORT 11112
#define SA struct sockaddr
#define ZDTM_FAMILY	AF_INET6
#define ZDTM_SRV_FAMILY AF_INET6

#define idle_loop();	\
while(1) {		\
	sleep(1000000);	\
}

static void *udp_server(void *args)
{
	int socket_desc;
	struct sockaddr_in server_addr, client_addr;
	char client_message[100];
	char *msg = "Hi, I'm UDP server!";
	int client_struct_length = sizeof(client_addr);

	/* Clean buffers: */
	memset(client_message, '\0', sizeof(client_message));

	/* Create UDP socket: */
	socket_desc = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);

	if(socket_desc < 0){
		printf("Error while creating socket\n");
		exit(-1);
	}

	/* Set port and IP: */
	server_addr.sin_family = AF_INET;
	server_addr.sin_port = htons(2000);
	server_addr.sin_addr.s_addr = inet_addr("0.0.0.0");

	/* Bind to the set port and IP: */
	if(bind(socket_desc, (struct sockaddr*)&server_addr, sizeof(server_addr)) < 0){
		printf("Couldn't bind to the udp port\n");
		exit(-1);
	}


	/* Receive client's message: */
	int recv_size = recvfrom(socket_desc, client_message, sizeof(client_message), 0,
			(struct sockaddr*)&client_addr, &client_struct_length);
	if (recv_size <= 0) {
		printf("Couldn't receive\n");
		exit(-1);
	}


	/* Respond to client: */
	if (sendto(socket_desc, msg, strlen(msg), 0,
			(struct sockaddr*)&client_addr, client_struct_length) < 0){
		printf("Can't send\n");
		exit(-1);
	}

	idle_loop();

	/* Close the socket: */
	close(socket_desc);

	return NULL;
}

static void *tcp_server(void *args)
{
	uint16_t port = (uint16_t)(unsigned long)args;
	int sockfd, connfd, len;
	struct sockaddr_in servaddr, cli;
	char buff[MAX];
	char *resp = "Hi, I'm TCP server";

	/* socket create and verification */
	sockfd = socket(AF_INET, SOCK_STREAM, 0);
	if (sockfd == -1) {
		printf("socket creation failed...\n");
		exit(0);
	}
	bzero(&servaddr, sizeof(servaddr));

	/* assign IP, PORT */
	servaddr.sin_family = AF_INET;
	servaddr.sin_addr.s_addr = htonl(INADDR_ANY);
	servaddr.sin_port = htons(port);

	/* Binding newly created socket to given IP and verification */
	if ((bind(sockfd, (SA*)&servaddr, sizeof(servaddr))) != 0) {
		printf("tcp socket bind failed...\n");
		exit(0);
	}

	/* Now server is ready to listen and verification */
	if ((listen(sockfd, 5)) != 0) {
		printf("Listen failed...\n");
		exit(0);
	}
	len = sizeof(cli);

	/* Accept the data packet from client and verification */
	connfd = accept(sockfd, (SA*)&cli, &len);
	if (connfd < 0) {
		printf("TCP server accept failed ...\n");
		exit(-1);
	}

	/* Function for chatting between client and server */
	bzero(buff, MAX);
	read(connfd, buff, sizeof(buff));
	write(connfd, resp, strlen(resp));

	idle_loop();

	/* After chatting close the socket */
	close(sockfd);
}

static void *tcp_client(void *args)
{
	uint16_t port = (uint16_t)(unsigned long)args;
	int sockfd, connfd;
	struct sockaddr_in servaddr, cli;
	char buff[MAX];
	char *msg = "Hi, I'm TCP client";

	/* socket create and verification */
	sockfd = socket(AF_INET, SOCK_STREAM, 0);
	if (sockfd == -1) {
		printf("socket creation failed...\n");
		exit(0);
	}

	bzero(&servaddr, sizeof(servaddr));

	/* assign IP, PORT */
	servaddr.sin_family = AF_INET;
	servaddr.sin_addr.s_addr = inet_addr("127.0.0.1");
	servaddr.sin_port = htons(port);

	/* connect the client socket to server socket */
	if (connect(sockfd, (SA*)&servaddr, sizeof(servaddr))
		!= 0) {
		printf("connection with the server failed...\n");
		exit(0);
	}


	/* function for chat */
	bzero(buff, sizeof(buff));
	write(sockfd, msg, strlen(msg));

	while (read(sockfd, buff, sizeof(buff)) > 0) {
	}

	/* close the socket */
	close(sockfd);
}

int epoll()
{
	int epollfd1, fd;
	struct epoll_event ev;
	int i, ret;

	struct {
		int pipefd[2];
	} pipes[2];


	epollfd1 = epoll_create(1);
	if (epollfd1 < 0) {
		pr_perror("epoll_create failed");
		exit(1);
	}

	memset(&ev, 0, sizeof(ev));
	ev.events = EPOLLIN | EPOLLOUT;

	for (i = 0; i < ARRAY_SIZE(pipes); i++) {
		if (pipe(pipes[i].pipefd)) {
			pr_perror("Can't create pipe %d", i);
			exit(1);
		}

		if (i % 2) {
			int nfd;

			nfd = dup2(pipes[i].pipefd[0], i + 700);
			if (nfd < 0) {
				pr_perror("dup2");
				exit(1);
			}
			close(pipes[i].pipefd[0]);
			pipes[i].pipefd[0] = nfd;
		}

		ev.data.u64 = i;

		if (epoll_ctl(epollfd1, EPOLL_CTL_ADD, pipes[i].pipefd[0], &ev)) {
			pr_perror("Can't add pipe %d", pipes[i].pipefd[0]);
			exit(1);
		}
	}
	return 0;

}

int ipv6(int port)
{
	int fd, fd_s, clt;
	uint32_t crc;
	int val;
	socklen_t optlen;


	if ((fd_s = tcp_init_server(ZDTM_SRV_FAMILY, &port)) < 0) {
		pr_err("initializing server failed\n");
		return 1;
	}

	/*
	 *  Create a client socket before C/R to check that it can be connected
	 *  after.
	 */
	clt = socket(ZDTM_FAMILY, SOCK_STREAM, 0);
	if (clt < 0) {
		pr_perror("socket");
		return 1;
	}

	clt = tcp_init_client_with_fd(clt, ZDTM_FAMILY, "localhost", port);
	if (clt < 0)
		return 1;

	/* parent is server of TCP connection */
	fd = tcp_accept_server(fd_s);
	if (fd < 0) {
		pr_err("can't accept client connection\n");
		return 1;
	}
	return 0;
}

int uds()
{

	char *filename="zdtm_uds";
	int ssk_icon[4];
	struct sockaddr_un addr;
	unsigned int addrlen;

	char path[4096];
	char buf[64];
	char *cwd;

	int ret;

	cwd = get_current_dir_name();
	if (!cwd) {
		fail("getcwd");
		exit(1);
	}

	snprintf(path, sizeof(path), "%s/%s", cwd, filename);
	unlink(path);

	addr.sun_family = AF_UNIX;
	addrlen = strlen(path);
	if (addrlen >= sizeof(addr.sun_path))
		return 1;
	memcpy(addr.sun_path, path, addrlen);
	addrlen += sizeof(addr.sun_family);

	ssk_icon[0] = socket(AF_UNIX, SOCK_STREAM, 0);
	ssk_icon[1] = socket(AF_UNIX, SOCK_DGRAM, 0);
	ssk_icon[2] = socket(AF_UNIX, SOCK_SEQPACKET, 0);
	if (ssk_icon[0] < 0 || ssk_icon[1] < 0 || ssk_icon[2] < 0) {
		fail("socket");
		exit(1);
	}

	ret = bind(ssk_icon[0], (struct sockaddr *)&addr, addrlen);
	if (ret) {
		fail("bind");
		exit(1);
	}
	return 0;
}

int main(int argc, char **argv)
{
	pthread_t tid;
	pid_t pid;
	int pipe_fd1[2];
	int sv[2];
	int efd1,efd2;
	efd1 = eventfd(0, 0);
	efd2 = eventfd(0, 0);
	epoll();
	epoll();
	epoll();
	uds();

	pthread_create(&tid, NULL, udp_server, NULL);
	usleep(100000);

	/* To ensure fd consistent, let udp server start first */
	pthread_create(&tid, NULL, tcp_server, (void *)PORT);
	usleep(100000);
	pthread_create(&tid, NULL, tcp_server, (void *)INNER_PORT);
	usleep(100000);

	/* create shared fd */
	pipe(pipe_fd1);
	socketpair(AF_UNIX, SOCK_STREAM, 0, sv);
	ipv6(8880);
	ipv6(8881);


	/* The following fork many process */
	for (int i = 0; i < 5; i++) {
		if(fork() == 0) {
			idle_loop();
		}
	}

	pid = fork();
	if (!pid) {
		pid = fork();
		/* grandchild process */
		if (!pid) {
			pthread_create(&tid, NULL, tcp_client, (void *)INNER_PORT);
			idle_loop();
		}
		idle_loop();
	}

	idle_loop();

	return 0;
}
