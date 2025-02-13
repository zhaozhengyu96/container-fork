/*
 * This file is partially copied from https://github.com/checkpoint-restore/criu
 * SPDX-License-Identifier: GPL-2.0
 *
 * This file may have been modified by Bytedance Ltd. and/or its affiliates
 * ("Bytedance's Modifications"). All Bytedance's Modifications are Copyright
 * (2023-2025) Bytedance Ltd. and/or its affiliates.
 */
#ifndef __CR_MEMORY_H__
#define __CR_MEMORY_H__

#include <unistd.h>
#include <sys/syscall.h>
#include <pthread.h>

#include "compel/cmd.h"

/*
 * VMA_AREA status:
 *
 *  - none
 *	VmaEntry is just allocated and has not been used
 *	for anything yet
 *  - regular
 *  	VmaEntry represent some memory area which should be
 *  	dumped and restored; this is a general sign that we
 *  	should not skip the area content from processing in
 *  	compare with special areas such as vsyscall
 *  - stack
 *  	the memory area is used in application stack so we
 *  	should be careful about guard page here
 *  - vsyscall
 *  	special memory area injected into the task memory
 *  	space by the kernel itself, represent virtual syscall
 *  	implementation and it is specific to every kernel version,
 *  	its contents should not be dumped ever
 *  - vdso,vvar
 *  	the vDSO area, it might reqire additional memory
 *  	contents modification especially when tasks are
 *  	migrating between different kernel versions
 *  - heap
 *  	"heap" area in application, currently for information only
 *  - file private
 *  	stands for privately memory mapped files
 *  - file shared
 *  	stands for shared memory mapped files
 *  - anon shared
 *  	represent shared anonymous memory areas
 *  - anon private
 *  	represent private anonymous memory areas
 *  - SysV IPC
 *  	IPC shared memory area
 *  - socket
 *  	memory map for socket
 *  - AIO ring
 *  	memory area serves AIO buffers
 *  - unsupported
 *  	stands for any unknown memory areas, usually means
 *  	we don't know how to work with it and should stop
 *  	processing exiting with error; while the rest of bits
 *  	are part of image ABI, this particular one must never
 *  	be used in image.
 */
#define VMA_AREA_NONE	  (0 << 0)
#define VMA_AREA_REGULAR  (1 << 0)
//#define VMA_AREA_STACK	  (1 << 1)
//#define VMA_AREA_VSYSCALL (1 << 2)
//#define VMA_AREA_VDSO	  (1 << 3)
//#define VMA_AREA_HEAP	  (1 << 5)

#define VMA_FILE_PRIVATE (1 << 6)
#define VMA_FILE_SHARED	 (1 << 7)
#define VMA_ANON_SHARED	 (1 << 8)
//#define VMA_ANON_PRIVATE (1 << 9)

//#define VMA_AREA_SYSVIPC (1 << 10)
#define VMA_AREA_SOCKET	 (1 << 11)
#define VMA_AREA_VVAR	 (1 << 12)
#define VMA_AREA_AIORING (1 << 13)
#define VMA_AREA_MEMFD	 (1 << 14)

#define VMA_CLOSE	  (1 << 28)
#define VMA_NO_PROT_WRITE (1 << 29)
#define VMA_PREMMAPED	  (1 << 30)
#define VMA_UNSUPP	  (1 << 31)

#ifndef F_LINUX_SPECIFIC_BASE
#define F_LINUX_SPECIFIC_BASE 1024
#endif

#ifndef F_ADD_SEALS
#define F_ADD_SEALS (F_LINUX_SPECIFIC_BASE + 9)
#define F_GET_SEALS (F_LINUX_SPECIFIC_BASE + 10)
#define MFD_ALLOW_SEALING 2U

static inline int memfd_create(const char *name, unsigned int flags)
{
	return syscall(SYS_memfd_create, name, flags);
}
#endif

struct vm_area_list {
	struct list_head h;
	struct list_head dontfork;
	unsigned int nr;
	unsigned int nr_memfd;
	unsigned int nr_dvmas;		/* number of MADV_DONTFORK vmas */
};

struct vma_area {
	vma_entry_t e;
	struct list_head list;
	struct list_head dontfork_list;
	struct fd_desc *fd_desc;
	struct stat *vmst;
	int vm_socket_id;
	int shmid;
	int pid;
};

extern struct vm_area_list *vml_array;

extern int collect_mappings(int pid_idx);
extern int dump_shmem_fd(int pid_idx);
extern void show_mappings(void);
extern pthread_spinlock_t memfds_lock;

#endif /* __CR_MEMORY_H__ */
