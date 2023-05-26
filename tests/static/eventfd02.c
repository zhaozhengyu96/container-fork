#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <sys/eventfd.h>

#include "zdtmtst.h"

const char *test_doc = "Eventfd with EFD_SEMAPHORE flag";

int efd;

int main(int argc, char **argv)
{
	long long val;

	test_init(argc, argv);

	efd = eventfd(100, EFD_SEMAPHORE);
	if (efd < 0) {
		pr_perror("eventfd");
		return 1;
	}

	test_waitsig();

	if (read(efd, &val, sizeof(val)) != sizeof(val)) {
		pr_perror("first read");
		return 1;
	}

	if (val != 1) {
		pr_err("Unexpected value");
		return 1;
	}

	/*
	 * If EFD_SEMAPHORE was specified and the eventfd counter
	 * has a nonzero value, then a read(2) returns 8 bytes
	 * containing the value 1, and the counter's value is
	 * decremented by 1.
	 */
	if (read(efd, &val, sizeof(val)) != sizeof(val)) {
		pr_perror("second read");
		return 1;
	}

	if (val != 1) {
		pr_err("Unexpected value");
		return 1;
	}

	pass();
	return 0;
}
