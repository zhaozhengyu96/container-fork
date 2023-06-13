#ifndef __CR_KERNDAT_H__
#define __CR_KERNDAT_H__

#include <sys/types.h>

/*
 * kerndat stands for "kernel data" and is a collection
 * of run-time information about current kernel
 */

extern int kerndat_init(void);

struct kerndat_s {
	dev_t shmem_dev;
};

extern struct kerndat_s kdat;

#endif /* __CR_KERNDAT_H__ */
