/*
 * This file is partially copied from https://github.com/checkpoint-restore/criu
 * SPDX-License-Identifier: GPL-2.0
 *
 * This file may have been modified by Bytedance Ltd. and/or its affiliates
 * ("Bytedance's Modifications"). All Bytedance's Modifications are Copyright
 * (2023-2025) Bytedance Ltd. and/or its affiliates.
 */
#include <linux/limits.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <dirent.h>

#include "zdtmtst.h"

static int get_ns_ino(int p, char *ns)
{
	struct stat s;
	char buf[64];

	sprintf(buf, "/proc/%d/ns/%s", p, ns);
	if (stat(buf, &s)) {
		fail("stat %s", buf);
		return -1;
	}

	return s.st_ino;
}

static int ns_cmp(int p1, int p2)
{
	struct dirent *de1, *de2;
	DIR *ns1, *ns2;
	char buf[64];

	sprintf(buf, "/proc/%d/ns", p1);
	ns1 = opendir(buf);
	if (!ns1) {
		fail("opendir ns1");
		return -1;
	}

	sprintf(buf, "/proc/%d/ns", p2);
	ns2 = opendir(buf);
	if (!ns2) {
		fail("opendir ns2");
		return -1;
	}

	while ((de1 = readdir(ns1))) {
		de2 = readdir(ns2);
		if (!de2) {
			fail("readdir ns2");
			return -1;
		}

		if (de1->d_name[0] == '.' && de2->d_name[0] == '.')
			continue;

		if (get_ns_ino(p1, de1->d_name) != get_ns_ino(p2, de2->d_name)) {
			fail("ns1=%s[%d] ns2=%s[%d]", de1->d_name, de1->d_ino,
			     de2->d_name, de2->d_ino);
			return -1;
		}
	}

	closedir(ns1);
	closedir(ns2);
	return 0;
}

int main(int argc, char **argv)
{
	test_init(argc, argv);

	if (ns_cmp(1, getpid()))
		return -1;

	test_waitsig();

	if (ns_cmp(1, getpid()))
		return -1;

	pass();
	return 0;
}
