#include <unistd.h>
#include <stdlib.h>
#include <signal.h>
#include <string.h>
#include <sys/wait.h>

#include "zdtmtst.h"

const char *test_doc = "pipe read & write";

#define TEST_STRING "Hello world"

int main(int argc, char **argv)
{
	char buf[sizeof(TEST_STRING)];
	int pipefd[2];
	int ret;

	test_init(argc, argv);

	ret = pipe(pipefd);
	if (ret)
		return 1;

	test_waitsig();

	ret = write(pipefd[1], TEST_STRING, sizeof(TEST_STRING));
	if (ret != sizeof(TEST_STRING)) {
		pr_perror("write failed: %d", ret);
		goto err;
	}

	ret = read(pipefd[0], buf, sizeof(TEST_STRING));
	if (ret != sizeof(TEST_STRING)) {
		pr_perror("read failed: %d", ret);
		goto err;
	}

	if (strcmp(TEST_STRING, buf)) {
		pr_perror("data curruption");
		goto err;
	}

	pass();
	return 0;
err:
	pr_perror("FAIL");
	return 1;
}
