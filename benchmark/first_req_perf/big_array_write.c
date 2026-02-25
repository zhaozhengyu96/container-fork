#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/time.h>
#include <signal.h>

#define ARRAY_SIZE 100000000
int invoke = 0;

void fill_array(int *array, size_t size) {
	srand(100);
	for (size_t i = 0; i < size; i++) {
		array[i] = rand();
	}
}

void handle_sigusr1(int signum) {
	invoke = 1;
}

static inline long timediff(struct timeval start, struct timeval end)
{
	return 1000000 * (end.tv_sec - start.tv_sec) + end.tv_usec - start.tv_usec;
}

int main(int argc, char *argv[])
{
	float wr_pct;
	char *tmp;

	tmp = getenv("WRITE_PERCENT");
	if (tmp == NULL) {
		fprintf(stdout, "please set env WRITE_PERCENT\n");
		return 0;
	}

	wr_pct = atof(tmp);
	fprintf(stdout, "write percent = %f\n", wr_pct);

	int *big_array = (int *)malloc(ARRAY_SIZE * sizeof(int));
	if (!big_array) {
		perror("malloc failed");
		return 1;
	}

	struct sigaction sa;
	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = handle_sigusr1;
	sa.sa_flags = 0;
	sigaction(SIGUSR1, &sa, NULL);

	fprintf(stdout, "Filling array with random data...\n");
	fflush(stdout);
	fill_array(big_array, ARRAY_SIZE);

	while (1) {
		pause();

		if (invoke) {
			struct timeval start, end;
			invoke = 0;
			gettimeofday(&start, NULL);
			for (size_t i = 0; i < (size_t)(ARRAY_SIZE * wr_pct); i+= 16)
				big_array[i] += 1;
			gettimeofday(&end, NULL);
			fprintf(stdout, "handle_time: %ld (us)\n", timediff(start, end));
			fflush(stdout);
		}
	}

	free(big_array);
	return 0;
}
