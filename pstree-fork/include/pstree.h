/*
 * This file is partially copied from https://github.com/checkpoint-restore/criu
 * SPDX-License-Identifier: GPL-2.0
 *
 * This file may have been modified by Bytedance Ltd. and/or its affiliates
 * ("Bytedance's Modifications"). All Bytedance's Modifications are Copyright
 * (2023-2025) Bytedance Ltd. and/or its affiliates.
 */
#ifndef __PSTREE_H__
#define __PSTREE_H__

#include <common/list.h>
#define PID_HASH_SIZE 31

#define DUMP_THREAD		0x0001
#define DUMP_PIDFD		0x0002
#define DUMP_CRED		0x0004

struct pid_info {
	int pid;
	int ppid;
	int pidfd;

	/* cred in pid namespace */
	int vtgid;
	int vpid;
	int vpgid;
	int vsid;

	struct hlist_node hash;

	/* child process */
	int nr_child;
	int *children;

	/* child thread (including main thread) */
	int nr_thread;
	int *threads;
};

struct pstree_ctx {
	int flags;
	int nr_pids;
	int nr_tids;
	int *pid_array;
	struct hlist_head hash[PID_HASH_SIZE];
};

extern struct pstree_ctx tmpl_ctx;

#define for_each_child(pi, p, c)		\
	pi = get_pid_info(p);			\
	for (int __i = 0; __i < pi->nr_child && (c = pi->children[__i]); __i++)

#define for_each_thread(pi, p, t)		\
	pi = get_pid_info(p);			\
	for (int __i = 0; __i < pi->nr_thread && (t = pi->threads[__i]); __i++)

#define for_each_pid(p, i) 		\
	for (i = 0; i < tmpl_ctx.nr_pids && (p = tmpl_ctx.pid_array[i]); i++)

#define for_each_pid_no_first(p, i) 	\
	for (i = 1; i < tmpl_ctx.nr_pids && (p = tmpl_ctx.pid_array[i]); i++)

static inline void init_pid_hash(struct pstree_ctx *ctx)
{
	int i;

	for (i = 0; i < PID_HASH_SIZE; i++)
		INIT_HLIST_HEAD(&ctx->hash[i]);
}

/* get init pid of template containre */
static inline int get_pid_by_idx(int pid_idx)
{
	return tmpl_ctx.pid_array[pid_idx];
}

extern int get_ppid(int pid);
extern struct pid_info *get_pid_info(int pid);
extern int get_thread_nr(int pid);
extern void show_pids(void);
extern int init_pstree(int pid);
extern int collect_pstree(int pid, int ppid, struct pstree_ctx *ctx);
extern int get_host_pid(int vpid, struct pstree_ctx *ctx);
extern int pstree_changed(int pid);

#endif
