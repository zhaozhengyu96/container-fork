/*
 * Copyright 2023-2025 Bytedance Ltd. and/or its affiliates
 * SPDX-License-Identifier: GPL-2.0
 */
#include <unistd.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <arpa/inet.h>
#include <stdlib.h>
#include <errno.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/types.h>

#define MAX 80
#define PORT 11111
#define INNER_PORT 11112
#define SA struct sockaddr

/* Post fork callback info */
#define PR_SET_POST_FORK_CB		1003
#define PR_GET_POST_FORK_CB		1004

static void *udp_server(void *args)
{
	int socket_desc;
	struct sockaddr_in server_addr, client_addr;
	char client_message[100];
	char *msg = "Hi, I'm UDP server!";
	int client_struct_length = sizeof(client_addr);

	// Clean buffers:
	memset(client_message, '\0', sizeof(client_message));

	// Create UDP socket:
	socket_desc = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);

	if(socket_desc < 0){
		printf("Error while creating socket\n");
		exit(-1);
	}

	// Set port and IP:
	server_addr.sin_family = AF_INET;
	server_addr.sin_port = htons(2000);
	server_addr.sin_addr.s_addr = inet_addr("0.0.0.0");

	// Bind to the set port and IP:
	if(bind(socket_desc, (struct sockaddr*)&server_addr, sizeof(server_addr)) < 0){
		printf("Couldn't bind to the udp port\n");
		exit(-1);
	}

	printf("UDP server listening..\n");

	/*
	 * FIXME: personalized clone require template tid in freeze or sleep
	 * mode, it's better to seize all threads in spy.c
	 */

	// Receive client's message:
	int recv_size = recvfrom(socket_desc, client_message, sizeof(client_message), 0,
			(struct sockaddr*)&client_addr, &client_struct_length);
	if (recv_size <= 0) {
		printf("Couldn't receive\n");
		exit(-1);
	}


	printf("Received message from IP: %s and port: %i\n",
			inet_ntoa(client_addr.sin_addr), ntohs(client_addr.sin_port));

	printf("UDP msg from client: %s\n", client_message);

	// Respond to client:
	if (sendto(socket_desc, msg, strlen(msg), 0,
			(struct sockaddr*)&client_addr, client_struct_length) < 0){
		printf("Can't send\n");
		exit(-1);
	}

	while(1) {
		sleep(1000000);
	}

	// Close the socket:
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

	// socket create and verification
	sockfd = socket(AF_INET, SOCK_STREAM, 0);
	if (sockfd == -1) {
		printf("socket creation failed...\n");
		exit(0);
	}
	bzero(&servaddr, sizeof(servaddr));

	// assign IP, PORT
	servaddr.sin_family = AF_INET;
	servaddr.sin_addr.s_addr = htonl(INADDR_ANY);
	servaddr.sin_port = htons(port);

	// Binding newly created socket to given IP and verification
	if ((bind(sockfd, (SA*)&servaddr, sizeof(servaddr))) != 0) {
		printf("tcp socket bind failed...\n");
		exit(0);
	}

	// Now server is ready to listen and verification
	if ((listen(sockfd, 5)) != 0) {
		printf("Listen failed...\n");
		exit(0);
	}
	printf("TCP server listening..\n");
	len = sizeof(cli);

	// Accept the data packet from client and verification
	connfd = accept(sockfd, (SA*)&cli, &len);
	if (connfd < 0) {
		printf("TCP server accept failed ...\n");
		exit(-1);
	}

	// Function for chatting between client and server
	bzero(buff, MAX);
	read(connfd, buff, sizeof(buff));
	printf("TCP msg from client: %d  %s\n", getpid(), buff);
	write(connfd, resp, strlen(resp));

	while(1) {
		sleep(1000000);
	}

	// After chatting close the socket
	close(sockfd);
}

static void *tcp_client(void *args)
{
	uint16_t port = (uint16_t)(unsigned long)args;
	int sockfd, connfd;
	struct sockaddr_in servaddr, cli;
	char buff[MAX];
	char *msg = "Hi, I'm TCP client";

	// socket create and verification
	sockfd = socket(AF_INET, SOCK_STREAM, 0);
	if (sockfd == -1) {
		printf("socket creation failed...\n");
		exit(0);
	}

	bzero(&servaddr, sizeof(servaddr));

	// assign IP, PORT
	servaddr.sin_family = AF_INET;
	servaddr.sin_addr.s_addr = inet_addr("127.0.0.1");
	servaddr.sin_port = htons(port);

	// connect the client socket to server socket
	if (connect(sockfd, (SA*)&servaddr, sizeof(servaddr))
		!= 0) {
		printf("connection with the server failed...\n");
		exit(0);
	}

	printf("connected to the server..\n");

	// function for chat
	bzero(buff, sizeof(buff));
	write(sockfd, msg, strlen(msg));

	while (read(sockfd, buff, sizeof(buff)) > 0) {
		printf("From Server: %s\n", buff);
	}

	// close the socket
	close(sockfd);
	printf("TCP client exit\n");
}

static int post_fork_cb(void *arg)
{
	printf("Hi, I'm post_fork_cb of pid %d\n", getpid());
	return 0;
}

int main(int argc, char **argv)
{
	pthread_t tid;
	pid_t pid;
	int fd[2];
	int sv[2];

	/* register post fork callback */
	prctl(PR_SET_POST_FORK_CB, &post_fork_cb, 0, 0, 0);

	pthread_create(&tid, NULL, udp_server, NULL);
	usleep(100000);

	// To ensure fd consistent, let udp server start first
	pthread_create(&tid, NULL, tcp_server, (void *)PORT);
	usleep(100000);
	pthread_create(&tid, NULL, tcp_server, (void *)INNER_PORT);
	usleep(100000);

	// create shared fd
	pipe(fd);
	socketpair(AF_UNIX, SOCK_STREAM, 0, sv);

	pid = fork();
	//child1 process
	if (!pid) {
		while(1) {
			sleep(1000);
		}
	}
	pid = fork();
	//child2 process
	if (!pid) {
		pid = fork();
		//grandchild process
		if (!pid) {
			int fd_new[2];
			int fd_dup[2];

			pipe(fd_new);
			fd_dup[0] = dup(fd_new[0]);
			fd_dup[1] = dup(fd_new[1]);
			printf("grandchild process create shared fd %d,%d %d,%d\n",
			       fd_new[0], fd_dup[0], fd_new[1], fd_dup[1]);

			close(fd[0]);
			printf("grandchild pid=%d close shared fd=%d for test\n",
			       getpid(), fd[0]);

			pthread_create(&tid, NULL, tcp_client, (void *)INNER_PORT);
			while(1) {
				sleep(1000);
			}
		}
		while(1) {
			sleep(1000);
		}
	}

	while (1) {
		sleep(1000);
	}

	return 0;
}
