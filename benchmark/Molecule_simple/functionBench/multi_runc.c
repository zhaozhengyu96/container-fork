#include <stdio.h>
#include <stdlib.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <unistd.h>
#include <string.h>
#include <sys/mman.h>
#include <fcntl.h>
#include <sys/stat.h> 
#include <pthread.h>


void *worker(void *arg) {
	int pid;
	int fd;
	int status;
	char buf[128];
	char log[128];
	long i = (long)arg;
	struct timeval start;

	pid = fork();
	if (!pid) {
		// prepare target container by reuse it (dynamic bind mount function code)
		// NOTE: use trenv's runc!!! (the runc in containerd_bin/Molecule)
		char *newargv[] = { NULL, "c", "reuse", NULL, "xxx", "./update.json", NULL };

		sprintf(buf, "target%d", i);
		newargv[0] = "/root/tce/containerd/bin/ctr";
		newargv[3] = buf;
		execv(newargv[0], newargv);
		printf("ERROR: execv reuse fail\n");
		exit(-1);
	}

	waitpid(pid, &status, 0);
	gettimeofday(&start, NULL);

	pid = fork();
	if (!pid) {
		/* NOTE: use Molecule runc */
		char *newargv[] = { "../runc/runc", "--root", "/run/containerd/runc/k8s.io/", "fork2container", "--zygote", "template", "--target", NULL, NULL};

		sprintf(log, "/run/runc_log%d", i);
		fd = open(log, O_TRUNC | O_CREAT | O_RDWR, 0600);
		dup2(fd, 1);
		dup2(fd, 2);
		sprintf(buf, "target%d", i);
		newargv[7]= buf;
		execv(newargv[0], newargv);
		printf("ERROR: execv fork2container fail\n");
		exit(-1);
	}

	waitpid(pid, &status, 0);
	printf("reuse_end_time%d: %ld\n",  i, start.tv_sec * 1000 + start.tv_usec / 1000);
	return 0;
}

int main(int argc, char *argv[])
{
	struct timeval start;
	int nr_process;
	long i;
	long diff;
	FILE *f;
	size_t len = 0;
	pthread_t *threads;

	if (argc != 2) {
		printf("usage: %s <nr_process>\n", argv[0]);
		return -1;
	}

	nr_process = atoi(argv[1]);

	if (nr_process < 0) {
		printf("invalid process number!\n");
		exit(-1);
	}

	threads = malloc(sizeof(pthread_t) * nr_process);

	gettimeofday(&start, NULL);
	for (i = 0; i < nr_process; i++) {
		if (pthread_create(&threads[i], NULL, worker, (void *)(i+1)) != 0) {
			perror("Failed to create thread");
			return -1;
		}
	}

	for (i = 0; i < nr_process; i++) {
		pthread_join(threads[i], NULL);
	}

	printf("test_start_time: %ld (ms)\n",  start.tv_sec * 1000 + start.tv_usec / 1000);
	return 0;
}
