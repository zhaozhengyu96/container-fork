/*
 * This file is partially copied from https://github.com/checkpoint-restore/criu
 * SPDX-License-Identifier: GPL-2.0
 *
 * This file may have been modified by Bytedance Ltd. and/or its affiliates
 * ("Bytedance's Modifications"). All Bytedance's Modifications are Copyright
 * (2023-2025) Bytedance Ltd. and/or its affiliates.
 */
#include <linux/limits.h>

#include "zdtmtst.h"

static int cg_cmp(int p1, int p2)
{
	char s1[PATH_MAX];
	char s2[PATH_MAX];
	FILE *cgf1, *cgf2;

	sprintf(s1, "/proc/%d/cgroup", p1);
	cgf1 = fopen(s1, "r");
	if (!cgf1) {
		fail("fopen cgroup1");
		return -1;
	}

	sprintf(s1, "/proc/%d/cgroup", p2);
	cgf2 = fopen(s1, "r");
	if (!cgf2) {
		fail("fopen cgroup2");
		return -1;
	}

	while (fgets(s1, PATH_MAX, cgf1)) {
		if (!fgets(s2, PATH_MAX, cgf2)) {
			fail("fgets s2");
			return -1;
		}

		if (strcmp(s1, s2)) {
			fail("cgroup1=%s cgroup2=%s", s1, s2);
			return -1;
		}
	}

	fclose(cgf1);
	fclose(cgf2);
	return 0;
}

int main(int argc, char **argv)
{
	test_init(argc, argv);

	if (cg_cmp(1, getpid()))
		return -1;

	test_waitsig();

	if (cg_cmp(1, getpid()))
		return -1;

	pass();
	return 0;
}
