#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <sys/eventfd.h>

#include "zdtmtst.h"

const char *test_doc = "Eventfd non-block read";

int efd;

int main(int argc, char **argv)
{
	long long val;
	int ret;

	test_init(argc, argv);

	efd = eventfd(0, EFD_NONBLOCK);
	if (efd < 0) {
		pr_perror("eventfd");
		return 1;
	}

	test_waitsig();

	if (read(efd, &val, sizeof(val)) != -1 || errno != EAGAIN) {
		pr_perror("non-block read");
		return 1;
	}

	pass();
	return 0;
}
