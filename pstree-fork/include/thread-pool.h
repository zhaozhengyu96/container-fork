/*
 * This file is partially copied from https://github.com/checkpoint-restore/criu
 * SPDX-License-Identifier: GPL-2.0
 *
 * This file may have been modified by Bytedance Ltd. and/or its affiliates
 * ("Bytedance's Modifications"). All Bytedance's Modifications are Copyright
 * (2023-2025) Bytedance Ltd. and/or its affiliates.
 */
#ifndef __THREAD_POOL_H__
#define __THREAD_POOL_H__

#include "common/bug.h"
#include "common/lock.h"
#include "util.h"

#define TASK_QUEUE_SIZE		32
#define SYNC_ARG_SIZE		32
#define cpu_relax()		asm volatile("rep; nop")


struct operate {
	void *op_func;
	void *op_arg;
};

/* static task queue */
struct task_queue {
	int nr_tasks;
	struct operate tasks[TASK_QUEUE_SIZE];
};

struct thread_ctx {
	futex_t run;			/* kick thread to run */
	pthread_t th;			/* ID returned by pthread_create() */
	int tid;			/* thread id (numbering from 0) */
	struct time_recorder tr;	/* log time */
	struct task_queue queue;	/* task qeueue */
};

struct sync_arg {
	futex_t f;
} __cacheline_aligned;

struct thread_pool {
	int nr_threads;
	struct sync_arg area[SYNC_ARG_SIZE];
	struct thread_ctx threads[];
};


static inline void *get_sync_arg(struct thread_pool *pool, unsigned int i)
{
	BUG_ON(i >= SYNC_ARG_SIZE);
	return &pool->area[i];
}

static inline void init_sync_arg(struct thread_pool *pool, unsigned int i, int val)
{
	BUG_ON(i >= SYNC_ARG_SIZE);
	futex_set(&pool->area[i].f, val);
}

static inline void *get_thread_ctx(struct thread_pool *pool, int tid)
{
	return &pool->threads[tid];
}

extern struct thread_pool* create_thread_pool(int nr);
extern int destroy_thread_pool(struct thread_pool *pool);
extern int submit_tasks(struct thread_pool *pool, int tid, struct operate *ops,
			int opt_size);
extern void show_task_queues(struct thread_pool *pool);
extern int get_idle_thread(struct thread_pool *pool);
extern int run_all_threads(struct thread_pool *pool);
extern int run_one_thread(struct thread_pool *pool, int tid);
extern int op_wait(futex_t *f);
extern int op_wake(futex_t *f);
extern int op_logtime(struct thread_ctx *ctx);
extern void show_task_queue_traces(struct thread_pool *pool);

#endif
