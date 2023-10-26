#include <compel/plugins/std/syscall.h>
#include <compel/plugins/std/string.h>
#include <sys/mman.h>

#define PAGE_SIZE	4096
#define ALIGN_SIZE	8
#define ALIGN_UP(n, size) (((n) + ((size) - 1)) & ~((size) - 1))

void *start = NULL;
void *end = NULL;
void *nextp = NULL;

int std_malloc_init(size_t size)
{
	long ret;

	size = ALIGN_UP(size, PAGE_SIZE);
	/* This memory should be shared between templace process and
	 * its child process.
	 */
	ret = sys_mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_ANON | MAP_SHARED, -1, 0);
	if (ret < 0)
		return -1;

	start = (void *)ret;
	end = (void *)(ret + size);
	nextp = start;

	return 0;
}

void std_malloc_destroy(void)
{
	if (start)
		sys_munmap(start, end - start);
}

void *std_malloc(size_t n)
{
	void *ptr;

	if (n == 0)
		return NULL;

	ptr = nextp;
	nextp += ALIGN_UP(n, ALIGN_SIZE);
	if (nextp > end)
		return NULL;
	return ptr;
}

void *std_zalloc(size_t n)
{
	void *ptr;

	if (!(ptr = std_malloc(n)))
		return NULL;
	return memset(ptr, 0, n);
}
