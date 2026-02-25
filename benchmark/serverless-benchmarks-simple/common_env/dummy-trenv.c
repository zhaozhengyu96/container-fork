#include <dirent.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <sys/wait.h>
#include <sys/time.h>

int exec_flag = 0;

void my_handler(int signum)
{
	exec_flag = 1;
}

void parse_and_set(char *input);
int remove_dir(const char *dir);

int main()
{
	char fifo_path[30];
	char env[50];
	char *fdstr;
	struct sigaction sa;
	int fifofd_wr;

	fdstr = getenv("AGENTFIFOFD");
	if (!fdstr) {
		printf("Get agent fifofd fail\n");
		exit(-1);
	}

	// open fifo
	sprintf(env, "AGENTFIFOFD=%s", fdstr);
	sprintf(fifo_path, "/proc/self/fd/%s", fdstr);
	// will block util runc open read fifo fd
	fifofd_wr = open(fifo_path, O_WRONLY | O_CLOEXEC, 0);

	// remove dirty files in /run
	remove_dir("/run");

	// clear env
	clearenv();
	putenv(env);

	// tell runc we are recycled
	write(fifofd_wr, "recycled", 8);

	// register signal handle
	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = my_handler;
	sa.sa_flags = 0;
	sigaction(SIGUSR1, &sa, NULL);

	for (;;) {
		pause();
		if (exec_flag) {
			char len_buf[9];
			long len;
			int fifofd_rd;
			char *data;

			// read env and args from fifo
			// will not block since write pipe fd is already opened by self
			fifofd_rd = open(fifo_path, O_RDONLY | O_CLOEXEC, 0);
			read(fifofd_rd, len_buf, sizeof(long));
			len_buf[8] = '\0';
			len = atol(len_buf);
			data = (char *) malloc(len * sizeof(char));
			read(fifofd_rd, data, len);
			// close original fifo fd
			close(atoi(fdstr));
			parse_and_set(data);
			// should never return!!!
		}
	}

	return 0;
}

// remove dir recursively
// This code is copy from internet
int remove_dir(const char *dir)
{
	char cur_dir[] = ".";
	char up_dir[] = "..";
	char dir_name[128];
	DIR *dirp;
	struct dirent *dp;
	struct stat dir_stat;

	if (0 != access(dir, F_OK)) {
		return 0;
	}

	if (0 > stat(dir, &dir_stat)) {
		perror("get directory stat error");
		return -1;
	}

	// regular file
	if (S_ISREG(dir_stat.st_mode)) {
		remove(dir);
	} else if (S_ISDIR(dir_stat.st_mode)) {
		dirp = opendir(dir);
		while ((dp = readdir(dirp)) != NULL) {
			// exclude . and ..
			if ((0 == strcmp(cur_dir, dp->d_name)) ||
			    (0 == strcmp(up_dir, dp->d_name))) {
				continue;
			}

			sprintf(dir_name, "%s/%s", dir, dp->d_name);
			remove_dir(dir_name);
		}
		closedir(dirp);

		rmdir(dir);
	} else {
		perror("unknow file type!");
	}

	return 0;
}

void parse_and_set(char *input)
{
	char *path;
	char *arg;
	char *args[100] = {NULL};
	char *pathtoken;
	char *argtoken;
	int i;
	int status;
	struct timeval start, end;

	FILE *file = fopen("/stdout.txt", "w+");

	gettimeofday(&start, NULL);
	int pid = fork();
	if (pid != 0) {
		waitpid(-1, &status, 0);
		gettimeofday(&end, NULL);
		fprintf(file, "criu_start_time: %ld (ms)\n", start.tv_sec * 1000 + start.tv_usec / 1000);
		fprintf(file, "criu_end_time: %ld (ms)\n", end.tv_sec * 1000 + end.tv_usec / 1000);
		fclose(file);
		return;
	}

	// redirect stdout, stderr to example.txt
	int fd = fileno(file);
	dup2(fd, 1);
	dup2(fd, 2);

	path = strtok(input, ";");
	arg = strtok(NULL, ";");

	if (path) {
		pathtoken = strtok(path, ",");
		while (pathtoken != NULL) {
			putenv(pathtoken);
			pathtoken = strtok(NULL, ",");
		}
	}
	if (arg) {
		i = 0;
		argtoken = strtok(arg, ",");
		while (argtoken != NULL) {
			args[i++] = argtoken;
			argtoken = strtok(NULL, ",");
		}
	}
	execv(args[0], args);
}
