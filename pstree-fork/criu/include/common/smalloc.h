#ifndef __COMMON_SMALLOC_H__
#define __COMMON_SMALLOC_H__

#define ALIGN_SIZE		8
#define ALIGN_UP(n, a)		(((n) + ((a) - 1)) & ~((a) - 1))
#define ALIGN_DOWN(n, a)	((n) & ~((a) - 1))

#define SMALOOC_NOFREE		1

/* simple memory allocator. */
struct sma {
	void *start;
	void *end;
	void *next;
	int flags;
};

static inline void smalloc_init(struct sma *sma, void *start, size_t size,
				int flags)
{
	sma->start = (void *)ALIGN_UP((size_t)start, ALIGN_SIZE);
	sma->next = sma->start;
	sma->end = (void *)ALIGN_DOWN((size_t)start + size, ALIGN_SIZE);
	sma->flags = flags;
}

static inline void smalloc_destroy(struct sma *sma)
{
	if ((sma->flags & SMALOOC_NOFREE) || !(sma->start))
		return;

#ifdef CR_NOGLIBC
#include <compel/plugins/std/syscall.h>
	sys_munmap(sma->start, sma->end - sma->start);
#endif
}

static inline void *smalloc(struct sma *sma, size_t n)
{
	void *ptr;

	if (n == 0)
		return NULL;

	ptr = sma->next;
	sma->next += ALIGN_UP(n, ALIGN_SIZE);
	if (sma->next > sma->end)
		return NULL;

	return ptr;
}

#endif /* __COMMON_SMALLOC_H__ */
