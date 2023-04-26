#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <stdio.h>
#include <errno.h>

#include "fdtree.h"

int main()
{
	pid_t pid = getpid();
	int newfd, tmpfd;
	int rc;

	newfd = socket(AF_UNIX, SOCK_STREAM, 0);
	if (newfd < 0) {
		printf("error socket\n");
		return -1;
	}
	tmpfd = dup(newfd);
	if (tmpfd < 0) {
		printf("error dup\n");
		return -1;
	}
	if (fd_tree_join(pid, newfd)) {
		printf("join socket fd failed\n");
		return -1;
	}
	rc = fd_tree_join(pid, tmpfd);
	if (rc != -EEXIST) {
		printf("error: join dump fd should fail, rc=%d\n", rc);
		return -1;
	}
	printf("pid=%d fd=%d fd=%d is the same fd, test succeed\n",
	       pid, newfd, tmpfd);

	return 0;
}
