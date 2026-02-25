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
pthread_t *threads;
char reqs[MAX_REQS][BUFFER_SIZE];

static inline long timediff(struct timeval start, struct timeval end)
{
	return 1000000 * (end.tv_sec - start.tv_sec) + end.tv_usec - start.tv_usec;
}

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
	char *req = (char*)arg;
	int pid;
	int status;
	char *newargv[] = { NULL, "c", "reuse", NULL, NULL, NULL, NULL };

	newargv[3] = strtok(req, ";");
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
	return NULL;
}

int main(int argc, char *argv[])
{
	char *pid_file;
	struct timeval start, end;

	if (argc < 2) {
		fprintf(stderr, "Usage: %s <config.txt>\n", argv[0]);
		return -1;
	}

	gettimeofday(&start, NULL);

	pid_file = argv[1];

	// dummy_container;rootfs;update.config;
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
	printf("test_start_time: %ld (ms)\n", start.tv_sec * 1000 + start.tv_usec / 1000);
	printf("ctr_ret_time: %ld (ms)\n", end.tv_sec * 1000 + end.tv_usec / 1000);
	printf("total time (ctr return): %ld (ms)\n", timediff(start, end) / 1000);

	return 0;
}
