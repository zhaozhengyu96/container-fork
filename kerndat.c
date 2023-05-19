#include <unistd.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/mman.h>
#include <errno.h>

#include "kerndat.h"
#include "pr.h"

/*
 * This file is copied from criu/kerndat.c
 */

struct kerndat_s kdat = {};

static int kerndat_get_shmemdev(void)
{
	void *map;
	char maps[128];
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

int kerndat_init(void)
{
	int ret;

	if (kerndat_get_shmemdev()) {
		pr_err("kerndat_get_shmemdev failed when initializing kerndat.\n");
		ret = -1;
	}

	return ret;
}
