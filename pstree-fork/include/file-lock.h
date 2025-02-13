/*
 * This file is partially copied from https://github.com/checkpoint-restore/criu
 * SPDX-License-Identifier: GPL-2.0
 *
 * This file may have been modified by Bytedance Ltd. and/or its affiliates
 * ("Bytedance's Modifications"). All Bytedance's Modifications are Copyright
 * (2023-2025) Bytedance Ltd. and/or its affiliates.
 */
#ifndef __FILE_LOCK_H__
#define __FILE_LOCK_H__

#include "common/list.h"
#include "files.h"

#define FL_UNKNOWN -1
#define FL_POSIX   1
#define FL_FLOCK   2
#define FL_OFD	   4
#define FL_LEASE   8

/* for posix fcntl() and lockf() */
#ifndef F_RDLCK
#define F_RDLCK 0
#define F_WRLCK 1
#define F_UNLCK 2
#endif

/* for OFD locks fcntl() */
#ifndef F_OFD_GETLK
#define F_OFD_GETLK  36
#define F_OFD_SETLK  37
#define F_OFD_SETLKW 38
#endif

/* operations for bsd flock(), also used by the kernel implementation */
#define LOCK_SH 1 /* shared lock */
#define LOCK_EX 2 /* exclusive lock */
#define LOCK_NB \
	4 /* or'd with one of the above to prevent
				   blocking */
#define LOCK_UN 8 /* remove lock */

#define LOCK_MAND  32 /* This is a mandatory flock ... */
#define LOCK_READ  64 /* which allows concurrent read operations */
#define LOCK_WRITE 128 /* which allows concurrent write operations */
#define LOCK_RW	   192 /* which allows concurrent read & write ops */

/* for leases */
#define LEASE_BREAKING 4

struct file_lock {
	long long fl_id;
	int flag;
	int type;

	int creator; /* process, which created the lock */
	int maj, min;
	unsigned long i_no;
	long long start;
	char end[32];
	int len;

	struct list_head list; /* list of all file locks */

	int pid; /* pid of fd on whose the lock is found and owns the lock */
	int fd;
	unsigned int flock_cmd;
	struct fd_desc* d;
};

extern struct list_head file_lock_list;

extern struct file_lock *alloc_file_lock(void);
extern int parse_file_lock_buf(char *buf, struct file_lock *fl, bool is_blocked);

#endif /* __FILE_LOCK_H__ */
