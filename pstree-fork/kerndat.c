/*
 * This file is partially copied from https://github.com/checkpoint-restore/criu
 * SPDX-License-Identifier: GPL-2.0
 *
 * This file may have been modified by Bytedance Ltd. and/or its affiliates
 * ("Bytedance's Modifications"). All Bytedance's Modifications are Copyright
 * (2023-2025) Bytedance Ltd. and/or its affiliates.
 */
#include <unistd.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/mman.h>
#include <errno.h>
#include <sys/inotify.h>

#include "common/limits.h"
#include "kerndat.h"
#include "pr.h"

/*
 * This file is copied from criu/kerndat.c
 */

struct kerndat_s kdat = {};

static int kerndat_get_shmemdev(void)
{
	void *map;
	char maps[MAP_FILE_MAX];
	struct stat buf;
	int page_size;
	int ret = 0;

	page_size = getpagesize();
	map = mmap(NULL, page_size, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, 0, 0);
	if (map == MAP_FAILED) {
		pr_perror("Can't mmap memory for shmemdev test");
		return -1;
	}

	sprintf(maps, "/proc/self/map_files/%lx-%lx", (unsigned long)map, (unsigned long)map + page_size);
	if (stat(maps, &buf) < 0) {
		/*
		 * Kernel disables messing with map_files.
		 * But libcompel need it.
		 */
		pr_perror("Can't stat self map_files %d", errno);
		ret = -1;
	} else {
		kdat.shmem_dev = buf.st_dev;
	}

	munmap(map, page_size);
	return ret;
}

static int kerndat_has_inotify_setnextwd(void)
{
	int ret = 0;
	int fd;

	fd = inotify_init();
	if (fd < 0) {
		pr_perror("Can't create inotify");
		return -1;
	}

	if (ioctl(fd, INOTIFY_IOC_SETNEXTWD, 0x10)) {
		if (errno != ENOTTY) {
			pr_perror("Can't call ioctl");
			ret = -1;
		}
	} else {
		kdat.has_inotify_setnextwd = true;
	}

	close(fd);
	return ret;
}

int kerndat_init(void)
{
	int ret = 0;

	if (kerndat_get_shmemdev()) {
		pr_err("kerndat_get_shmemdev failed when initializing kerndat.\n");
		ret = -1;
	}

	if (!ret && kerndat_has_inotify_setnextwd()) {
		pr_err("kerndat_has_inotify_setnextwd failed when initializing kerndat.\n");
		ret = -1;
	}

	return ret;
}
