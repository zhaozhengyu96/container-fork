/*
 * Copyright 2023-2025 Bytedance Ltd. and/or its affiliates
 * SPDX-License-Identifier: GPL-2.0
 */
#include <arpa/inet.h> // inet_addr()
#include <netdb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h> // bzero()
#include <sys/socket.h>
#include <unistd.h> // read(), write(), close()
#define MAX 80
#define PORT 11111
#define SA struct sockaddr

int main()
{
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
	servaddr.sin_port = htons(PORT);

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
	read(sockfd, buff, sizeof(buff));
	printf("From Server: %s\n", buff);

	// close the socket
	close(sockfd);
}
