#ifndef __THREAD_POOL_H__
#define __THREAD_POOL_H__

#define TASK_QUEUE_SIZE		32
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
	struct task_queue queue;	/* task qeueue */
};

struct thread_pool {
	int nr_threads;
	struct thread_ctx threads[];
};


extern struct thread_pool* create_thread_pool(int nr);
extern int destroy_thread_pool(struct thread_pool *pool);
extern int submit_tasks(struct thread_pool *pool, int tid, struct task_queue *q);
extern int get_idle_thread(struct thread_pool *pool);
extern int run_all_threads(struct thread_pool *pool);
extern int run_one_thread(struct thread_pool *pool, int tid);
extern int op_wait(futex_t *f);
extern int op_wake(futex_t *f);

#endif
