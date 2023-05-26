#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <sys/eventfd.h>

#include "zdtmtst.h"

const char *test_doc = "Eventfd read & write";

int efd;

int main(int argc, char **argv)
{
	long long tmp = 100;
	long long val;

	test_init(argc, argv);

	efd = eventfd(0, 0);
	if (efd < 0) {
		pr_perror("eventfd");
		return 1;
	}

	test_waitsig();

	if (write(efd, &tmp, sizeof(tmp)) != sizeof(tmp)) {
		pr_perror("write");
		exit(1);
	}

	if (read(efd, &val, sizeof(val)) != sizeof(val)) {
		pr_perror("read");
		return 1;
	}

	if (val != 100) {
		pr_perror("val");
	}

	pass();
	return 0;
}
