#ifndef __SYSCALL_H__
#define __SYSCALL_H__

#include <sys/syscall.h>

#ifndef SYS_pidfd_open
#define SYS_pidfd_open 434
#endif


#ifndef SYS_pidfd_getfd
#define SYS_pidfd_getfd 438
#endif

#endif /* __SYSCALL_H__ */
