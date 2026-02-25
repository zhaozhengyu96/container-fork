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
	char *newargv[] = { NULL, "c", "reuse", NULL, NULL, NULL, NULL };
	char *arg_f;
	char *line;
	FILE *f;
	size_t len = 0;
	sem_t *sem1;
	sem_t *sem2;

	if (argc != 3) {
		printf("usage: xxx nr_process arg_file\n");
		return 0;
	}

	nr_process = atoi(argv[1]);
	arg_f = argv[2];

	if (nr_process < 0) {
		printf("invalid process number!\n");
		exit(-1);
	}

	// container_id   rootfs   update.config
	f = fopen(arg_f, "r");
	if (f == NULL) {
		printf("open %s file fail\n", arg_f);
		exit(-1);
	}

	sem1 = sem_open("xxx_sem1", O_RDWR | O_CREAT, S_IRUSR | S_IWUSR, 0);
	sem2 = sem_open("xxx_sem2", O_RDWR | O_CREAT, S_IRUSR | S_IWUSR, 0);
	line = malloc(1000);

	for (i = 0; i < nr_process; i++) {
		int pid;
		char *tmp = NULL;

		getline(&line, &len, f);

		// strip '\n'
		if ((tmp = strstr(line, "\n"))) {
			*tmp = '\0';
		}

		pid = fork();

		// children
		if (!pid) {
			newargv[0] = "/root/tce/containerd/bin/ctr";
			newargv[3] = strtok(line, ";");
			newargv[4] = strtok(NULL, ";");
			newargv[5]= strtok(NULL, ";");
	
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
	for (i = 0; i < nr_process; i++) {
		sem_wait(sem1);
	}

	// start to test
	gettimeofday(&start, NULL);
	for (i = 0; i < nr_process; i++) {
		sem_post(sem2);
	}

	// wait all children to finish their work
	for (i = 0; i < nr_process; i++) {
		wait(0);
	}
	gettimeofday(&end, NULL);

	diff = (end.tv_sec - start.tv_sec) * 1000000 + (end.tv_usec - start.tv_usec);

	printf("total time: %f\n", diff / 1000000.0); 
	free(line);

	return 0;
}
