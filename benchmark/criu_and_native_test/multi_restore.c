#include <stdio.h>
#include <stdlib.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <unistd.h>
#include <string.h>
#include <sys/mman.h>
#include <semaphore.h>
#include <fcntl.h>
#include <sys/stat.h> 


int main(int argc, char *argv[])
{
	struct timeval start, end;
	int nr_process, i;
	long diff;
	char *newargv[] = { NULL, "c", "restore", "--rw", "--live", NULL, NULL, NULL};
	char *test_case;
	FILE *f;
	size_t len = 0;
	sem_t *sem1;
	sem_t *sem2;

	if (argc != 3) {
		printf("usage: xxx nr_process test_case\n");
		printf(" supported test cases:\n"
			"	501.graph-pagerank\n"
			"	411.image-recognition\n"
			"	210.thumbnailer\n"
			"	020.network-benchmark\n"
			"	110.dynamic-html\n");
		return 0;
	}

	nr_process = atoi(argv[1]);
	test_case = argv[2];

	if (nr_process < 0) {
		printf("invalid process number!\n");
		exit(-1);
	}

	sem1 = sem_open("xxx_sem1", O_RDWR | O_CREAT, S_IRUSR | S_IWUSR, 0);
	sem2 = sem_open("xxx_sem2", O_RDWR | O_CREAT, S_IRUSR | S_IWUSR, 0);

	for (i = 1; i <= nr_process; i++) {
		int pid;
		char name[128];
		char image[128];


		pid = fork();

		// children
		if (!pid) {
			newargv[0] = "/root/tce/containerd/bin/ctr";
			sprintf(name, "restore-%s-%d", test_case, i);
			sprintf(image, "checkpoint/%s", test_case);
			newargv[5] = name;
			newargv[6] = image;
	
			sem1 = sem_open("xxx_sem1", O_RDWR);
			sem2 = sem_open("xxx_sem2", O_RDWR);

			// tell main process I'm ready
			sem_post(sem1);

			// wait to start test
			sem_wait(sem2);

			// ctr c reuse containerid, rootfs, update.json
			execv(newargv[0], newargv);

			printf("ERROR: execv fail\n");
			exit(-1);
		}
	}

	// wait for children ready
	for (i = 1; i <= nr_process; i++) {
		sem_wait(sem1);
	}

	// start to test
	gettimeofday(&start, NULL);
	for (i = 1; i <= nr_process; i++) {
		sem_post(sem2);
	}

	// wait all children to finish their work
	for (i = 1; i <= nr_process; i++) {
		wait(0);
	}
	gettimeofday(&end, NULL);

	diff = (end.tv_sec - start.tv_sec) * 1000000 + (end.tv_usec - start.tv_usec);

	printf("startTime: %ld\n",  start.tv_sec * 1000 + start.tv_usec / 1000);
	printf("retTime: %ld\n",  end.tv_sec * 1000 + end.tv_usec / 1000);
	printf("total time: %.3f (ms)\n", diff / 1000.0);

	return 0;
}
