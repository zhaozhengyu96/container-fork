#include <stdlib.h>
#include "fault-injection.h"
#include "pr.h"

enum faults fi_strategy;

int fault_injection_init(void)
{
	char *val;
	int start;

	val = getenv("PSTREE_FAULT");
	if (val == NULL)
		return 0;

	start = atoi(val);

	if (start <= 0 || start >= FI_MAX) {
		pr_err("PSTREE_FAULT out of bounds.\n");
		return -1;
	}

	fi_strategy = start;
	return 0;
}
