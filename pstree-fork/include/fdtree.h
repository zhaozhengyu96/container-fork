/*
 * This file is partially copied from https://github.com/checkpoint-restore/criu
 * SPDX-License-Identifier: GPL-2.0
 *
 * This file may have been modified by Bytedance Ltd. and/or its affiliates
 * ("Bytedance's Modifications"). All Bytedance's Modifications are Copyright
 * (2023-2025) Bytedance Ltd. and/or its affiliates.
 */
#ifndef __FD_TREE_H
#define __FD_TREE_H

#include <stdint.h>
#include <unistd.h>
#include <pthread.h>
#include "rbtree.h"
#include "files.h"

enum kcmp_type {
	KCMP_FILE,
	KCMP_VM,
	KCMP_FILES,
	KCMP_FS,
	KCMP_SIGHAND,
	KCMP_IO,
	KCMP_SYSVSEM,
	KCMP_EPOLL_TFD,

	KCMP_TYPES,
};

struct kid_tree {
	struct rb_root root;
	unsigned int kcmp_type;
	unsigned long subid;
};

#define DECLARE_KCMP_TREE(name, type) \
	struct kid_tree name = {      \
		.root = RB_ROOT,      \
		.kcmp_type = type,    \
		.subid = 1,           \
	}

/* Slot for KCMP_EPOLL_TFD */
typedef struct {
	uint32_t efd; /* epoll file descriptor */
	uint32_t tfd; /* target file number */
	uint32_t toff; /* target offset within same numbered sequence */
} kcmp_epoll_slot_t;

struct kid_elem {
	pid_t pid;
	unsigned int genid;
	unsigned int idx;
};

extern bool checker;
extern int nr_chk_err;
extern struct kid_tree fd_trees[FD_TYPES__MAX];
/* this proctect both fd_trees and fd_desc_hash & d->shared_list, they are shared and under condition */
extern pthread_spinlock_t fd_tree_locks[FD_TYPES__MAX];

extern struct kid_elem *kid_lookup_epoll_tfd(struct kid_tree *tree, struct kid_elem *elem, kcmp_epoll_slot_t *slot);
extern  int build_fdtree(int pid_idx);
extern uint32_t kid_generate_gen(struct kid_tree *tree, struct kid_elem *elem, int *new_id);
extern struct fd_desc *fd_tree_join(pid_t pid, int fd, int pid_idx);
extern int fd_tree_init(void);
extern void show_shared_fd(void);

static inline uint32_t make_gen_id(uint32_t st_dev, uint32_t st_ino)
{
	return st_dev ^ st_ino;
}

static inline void kcmp_tree_init(struct kid_tree *tree, int type)
{
	tree->root = RB_ROOT;
	tree->kcmp_type = type;
	tree->subid = 1;
}

#endif
