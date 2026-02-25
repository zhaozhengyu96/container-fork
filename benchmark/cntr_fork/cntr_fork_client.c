#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <pthread.h>
#include <sys/time.h>
#include <sys/wait.h>

#define BUFFER_SIZE  512
#define MAX_REQS 1000

int count;
char *sunpath;
pthread_t *threads;
char reqs[MAX_REQS][BUFFER_SIZE];

static inline long timediff(struct timeval start, struct timeval end)
{
	return 1000000 * (end.tv_sec - start.tv_sec) + end.tv_usec - start.tv_usec;
}

/*
 * Parse file of multpile requests like:
 * dst_ppid:xxx1
 * dst_ppid:xxx2
 */
int parse_req(char *filename)
{
	char *tmp;
	FILE *file;

	file = fopen(filename, "r");
	if (file == NULL) {
		perror("Failed to open file");
		return -1;
	}

	while (fgets(reqs[count], sizeof(reqs[count]), file) != NULL && count < MAX_REQS) {
		if ((tmp = strstr(reqs[count], "\n"))) {
			*tmp = '\0';
		}
		count++;
	}

	fclose(file);
	return 0;
}

void *send_req(void *arg)
{
	int len;
	struct timeval tv1, tv2, tv_;
	struct sockaddr_un addr;
	char resp[BUFFER_SIZE];
	char *req = (char*)arg;
	char *dst_ppid;
	int pid;
	int status;
	char *newargv[] = { NULL, "c", "reuse", NULL, NULL, NULL, NULL };

	gettimeofday(&tv1, NULL);
	dst_ppid = strtok(req, ";");
	newargv[3] = strtok(NULL, ";");
	newargv[4] = strtok(NULL, ";");
	newargv[5]= strtok(NULL, ";");

	pid = fork();
	if (!pid) {
		newargv[0] = "/root/tce/containerd/bin/ctr";

		execv(newargv[0], newargv);
		printf("ERROR: execv fail\n");
		exit(-1);
	}
        
	waitpid(pid, &status, 0);
        gettimeofday(&tv_, NULL);
	int sockfd = socket(AF_UNIX, SOCK_STREAM, 0);
	if (sockfd == -1) {
		perror("Failed to create socket");
		return NULL;
	}

	memset(&addr, 0, sizeof(addr));
	addr.sun_family = AF_UNIX;
	strncpy(addr.sun_path, sunpath, sizeof(addr.sun_path) - 1);

	if (connect(sockfd, (struct sockaddr *)&addr, sizeof(addr)) == -1) {
		perror("Failed to connect");
		return NULL;
	}

	if (write(sockfd, dst_ppid, strlen(dst_ppid)) == -1) {
		perror("Failed to send req");
		return NULL;
	}

	len = read(sockfd, resp, sizeof(resp) - 1);
	if (len < 0) {
		perror("Failed to receive resp");
		return NULL;
	}
	resp[len] = '\0';

	gettimeofday(&tv2, NULL);
	printf("Time spent of [%s]: %ld us\n\n", dst_ppid, timediff(tv1, tv2));
	printf("Time spent of [%s](pstree fork): %ld us\n\n", dst_ppid, timediff(tv_, tv2));

	close(sockfd);
	return NULL;
}

int main(int argc, char *argv[])
{
	char *pid_file;
	struct timeval start, end;

	if (argc < 3) {
		fprintf(stderr, "Usage: %s <sunpath> <filename>\n", argv[0]);
		return -1;
	}

	gettimeofday(&start, NULL);

	sunpath = argv[1];
	pid_file = argv[2];

	// dst_ppid:xxx;dummy_container;rootfs;update.config;
	if (parse_req(pid_file)) {
		printf("parse request_file failed\n");
		return -1;
	}

	// flush stdout to avoid child process inherit its data buffer
	fflush(stdout);
	threads = malloc(sizeof(pthread_t) * count);

	for (int i = 0; i < count; i++) {
		if (pthread_create(&threads[i], NULL, send_req, (void *)reqs[i]) != 0) {
			perror("Failed to create thread");
			return 1;
		}
	}

	for (int i = 0; i < count; i++) {
		pthread_join(threads[i], NULL);
	}

	gettimeofday(&end, NULL);
	printf("Total Time spent: %ld us\n", timediff(start, end));

	return 0;
}
