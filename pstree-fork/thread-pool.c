/*
 * This file is partially copied from https://github.com/checkpoint-restore/criu
 * SPDX-License-Identifier: GPL-2.0
 *
 * This file may have been modified by Bytedance Ltd. and/or its affiliates
 * ("Bytedance's Modifications"). All Bytedance's Modifications are Copyright
 * (2023-2025) Bytedance Ltd. and/or its affiliates.
 */
#include <errno.h>
#include <pthread.h>
#include <dlfcn.h>
#include <sys/time.h>

#include "pr.h"
#include "util.h"
#include "common/xmalloc.h"
#include "common/err.h"
#include "common/lock.h"
#include "thread-pool.h"

static void *task_thread(void *arg)
{
	struct thread_ctx *ctx = arg;
	struct task_queue *queue = &ctx->queue;
	int (*func)(void *);
	int ret;
	int i;

	while(1) {
		futex_wait_until(&ctx->run, 1);

		for (i = 0; i < queue->nr_tasks; i++) {
			/* skip noop operate */
			func = queue->tasks[i].op_func;
			if (!func)
				continue;

			/* special handle for logtime */
			if (func == (void *)&op_logtime) {
				func(ctx);
				continue;
			}

			ret = func(queue->tasks[i].op_arg);
			if (ret) {
				Dl_info info;

				memset(&info, 0, sizeof(Dl_info));
				dladdr(func, &info);
				pr_err("function %s (%p) failed\n", info.dli_sname, func);
				BUG();
			}
		}

		queue->nr_tasks = 0;
		futex_set(&ctx->run, 0);
	}

	return NULL;
}

struct thread_pool* create_thread_pool(int nr)
{
	struct thread_pool *pool;
	struct thread_ctx *ctx;
	int i;

	pool = xzalloc(sizeof(*pool) + nr * sizeof(struct thread_ctx));
	if (!pool)
		return NULL;

	for (i = 0; i < nr; i++) {
		ctx = &pool->threads[i];
		ctx->tid = i;
		if (pthread_create(&ctx->th, NULL, &task_thread, ctx))
			return NULL;
	}

	pool->nr_threads = nr;
	return pool;
}

int destroy_thread_pool(struct thread_pool *pool)
{
	return 0;
}

int submit_tasks(struct thread_pool *pool, int tid, struct operate *ops,
	         int ops_size)

{
	struct thread_ctx *ctx = &pool->threads[tid];
	struct task_queue *curr = &ctx->queue;
	int csize = curr->nr_tasks;
	int size = ops_size / sizeof(*ops);

	if (futex_get(&ctx->run))
		return -EBUSY;
	if (csize + size > TASK_QUEUE_SIZE)
		return -ENOMEM;

	memcpy(&curr->tasks[csize], ops, ops_size);
	curr->nr_tasks += size;

	return 0;
}

void show_task_queues(struct thread_pool *pool)
{
	int i, j;
	Dl_info info;
	void *addr;
	struct task_queue *q;

	if (!show_debug_info())
		return;

	for (i = 0; i < pool->nr_threads; i++) {
		q = &pool->threads[i].queue;
		pr_debug("task_queue %d: nr = %d\n", i, q->nr_tasks);

		for (j = 0; j < q->nr_tasks; j++) {
			memset(&info, 0, sizeof(Dl_info));
			addr = q->tasks[j].op_func;
			dladdr(addr, &info);
			pr_debug("	task %d = %p, %s\n", j, addr, info.dli_sname);
		}
	}
}

int get_idle_thread(struct thread_pool *pool)
{
	int i;

	for (i = 0; i < pool->nr_threads; i++) {
		if (pool->threads[i].queue.nr_tasks == 0)
			return i;
	}

	return -1;
}

int run_all_threads(struct thread_pool *pool)
{
	int i;

	for (i = 0; i < pool->nr_threads; i++)
		futex_set_and_wake(&pool->threads[i].run, 1);

	return 0;
}

int run_one_thread(struct thread_pool *pool, int tid)
{
	futex_set_and_wake(&pool->threads[tid].run, 1);
	return 0;
}

int op_wait(futex_t *f)
{
	futex_wait_until(f, 0);
	return 0;
}

int op_wake(futex_t *f)
{
	/*
	 * Wakeup by the last thread. atomic_dec_and_test() atomically decrements
	 * arg by 1 and returns true if the result is 0.
	 */
	if (atomic_dec_and_test(&f->raw))
		futex_wake(f);
	return 0;
}

int op_logtime(struct thread_ctx *ctx)
{
	return logtime(&ctx->tr);
}

void show_task_queue_traces(struct thread_pool *pool)
{
	struct thread_ctx *ctx;
	int i, j;

	for (i = 0; i < pool->nr_threads; i++) {
		ctx = &pool->threads[i];
		printf("task_queue %d (us):", i);
		showtime(&ctx->tr);
	}
}
