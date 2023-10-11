/*
 * Main routine for pstree fork
 */

#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <getopt.h>
#include <sys/wait.h>

#include <compel/log.h>
#include "criu/include/common/err.h"
#include "kerndat.h"
#include "sockets.h"
#include "pstree.h"
#include "fdtree.h"
#include "memory.h"
#include "spy.h"
#include "util.h"
#include "pr.h"
#include "files.h"
#include "common/xmalloc.h"
#include "fault-injection.h"
#include "thread-pool.h"

extern int sanity_check(int);
/*
 * Command line options (see usage()).
 */
char *cli_flags = "hvt:d:i:es:l:c";

int vflag;
int tflag;
int iflag;

pthread_t *tracer_th;
pthread_t *per_task_th;
struct thread_arg *th_args;
int tpid;
char *sk_path;
int sk;
struct exit_info exit_info;
bool checker = false;
int nr_chk_err = 0;
int *child_vpids;

void exit_handler(int status, void *arg)
{
	/* for normal exit and fast exit */
	if (status >= -MIN_FAST_EXIT)
		return;

	status = -status;
	pr_info("Fatal Error: error code = -0x%08x\n", status);

	/* kill target container */
	if ((status & KILL_TARGET_CNTR) && (exit_info.target_cntr > 0)) {
		pr_info("Fatal Error: kill target container %d\n", exit_info.target_cntr);
		kill(exit_info.target_cntr, SIGKILL);
	}

	/* kill template container */
	if ((status & KILL_TMPL_CNTR) && (exit_info.tmpl_cntr > 0)) {
		pr_info("Fatal Error: kill template container %d\n", exit_info.tmpl_cntr);
		kill(exit_info.tmpl_cntr, SIGKILL);
	}

	/* call from signal handler, generate core dump for debugging */
	if (arg) {
		signal(SIGTERM, SIG_DFL);
		*(int *)0 = 0xdeadbeaf;
	} else {
		print_backtrace();
	}
}

void *wait_child(void *arg)
{
	int status;
	pid_t pid;

	for(;;) {
		pid = waitpid(-1, &status, 0);
		if (pid > 0) {
			if (WIFEXITED(status))
				pr_debug("worker %d exited with %d \n", pid, WEXITSTATUS(status));
			else if (WIFSIGNALED(status))
				pr_warn("worker %d was killed by %d: %s\n", pid, WTERMSIG(status),
					strsignal(WTERMSIG(status)));
			else if (WIFSTOPPED(status))
				pr_warn("worker %d was stopped by %d\n", pid, WSTOPSIG(status));
		}
	}
}

void sighandler(int sig)
{
	pr_info("Fatal Error: %s process %d recv sig %d\n",
		exit_info.is_main ? "main" : "worker", gettid(), sig);

	/* sent to every process in the process group */
	if (exit_info.is_main) {
		kill(0, SIGTERM);
		exit_handler(-(KILL_TMPL_CNTR | KILL_TARGET_CNTR), &sig);
	} else {
		exit_handler(-ERR_WORKER, &sig);
	}
}

int register_signals(void)
{
	if (signal(SIGINT, sighandler) == SIG_ERR) {
		pr_err("signal() failed");
		return -1;
	}

	if (signal(SIGQUIT, sighandler) == SIG_ERR) {
		pr_err("signal() failed");
		return -1;
	}

	if (signal(SIGABRT, sighandler) == SIG_ERR) {
		pr_err("signal() failed");
		return -1;
	}

	if (signal(SIGTERM, sighandler) == SIG_ERR) {
		pr_err("signal() failed");
		return -1;
	}

	if (signal(SIGSEGV, sighandler) == SIG_ERR) {
		pr_err("signal() failed");
		return -1;
	}

	return 0;
}

/*
 * When storing pipe data and rebuilding fds for the target container, we
 * opens a large number of fds. This makes the kernel spend a lot of time
 * expanding the file descriptor table.
 *
 * Preallocate a large fd table to improve performance.
 */
static inline void expand_fdtable(void)
{
	dup2(0, 2048);
	close(2048);
}

int setup_server(char *path)
{
	struct sockaddr_un addr;
	int addrlen, ret;

	sk = socket(AF_UNIX, SOCK_STREAM, 0);
	if (sk < 0) {
		pr_perror("Can't creating uds socket");
		return -1;
	}

	unlink(path);
	addr.sun_family = AF_UNIX;
	addrlen = strlen(path);
	if (addrlen >= sizeof(addr.sun_path))
		return -1;
	memcpy(addr.sun_path, path, addrlen);
	addrlen += sizeof(addr.sun_family);

	ret = bind(sk, (struct sockaddr *)&addr, addrlen);
	if (ret < 0){
		pr_perror("Can't binding uds");
		return -1;
	}

	ret = listen(sk, 5);
	if (ret < 0) {
		pr_perror("Can't listen on uds");
		return -1;
	}

	pr_info("listening...\n");
	return 0;
}

static void usage(char *cmd)
{
	printf("Usage: %s [%s]\n", cmd, cli_flags);
	printf("\nOptions:\n"
		"  -h|--help		show help text\n"
		"  -v|--verbose		verbose mode, dump all debug info\n"
		"  -t|--template-pid	leading pid of template process tree\n"
		"  -d|--dst-ppid	parent pid of newly forked process tree\n"
		"  -i|--inherit-fd fd[num]:RES\n"
		"			Inherit file descriptors, treating fd NUM as being\n"
		"			already opened via an existing RES, which can be:\n"
		"			    pipe[inode]\n"
		"			    file[mnt_id:inode]\n"
		"			    path/to/file\n"
		"  -e|--external-tcp	reconnect to external tcp server automatically\n"
		"  -s|--sock-path	the unix domain socket path of pstree-fork server\n"
		"  -l|--log-level       set log level\n"
		"  -c|--checker		sanity check to ensure pstree-fork successfully\n");
}

/*
 * This thread is primarily used to ptrace one template process:
 *	1. stop the template process and its threads.
 *	2. inject a parasite engine
 *	3. resume it
 */
#define INIT_TASK	1
#define RESUME_TASK	2
static void *tracer_thread(void *arg)
{
	struct thread_arg *ta;
	int tpid, pid_idx;

	ta = arg;
	tpid = ta->tpid;
	pid_idx = ta->pid_idx;

	if (stop_one_task(tpid)) {
		pr_err("stop_one_task failed\n");
		return ERR_PTR(-1);
	}

	futex_set_and_wake(&ta->done, 1);
	futex_wait_until(&ta->work, INIT_TASK);

	if (infect_one_task(tpid, pid_idx)) {
		pr_err("infect_one_task failed\n");
		goto err_out;
	}

	if (init_template_process(ta->src_nspid, pid_idx)) {
		pr_err("init_template_process failed\n");
		goto err_out;
	}

	futex_set_and_wake(&ta->done, 1);
	futex_wait_until(&ta->work, RESUME_TASK);

	/* If resume failed, kill tmpl process */
	if (resume_task(ctl_arr[pid_idx])) {
		pr_err("resume task failed\n");
		goto err_out;
	}

	return NULL;
err_out:
	ta->rc = -1;
	futex_set_and_wake(&ta->done, 1);
	return ERR_PTR(-1);
}

static inline int __wait_tracers_ret(void)
{
	int p, i;

	for_each_pid_no_first(p, i) {
		futex_wait_while(&th_args[i].done, 0);
		if (th_args[i].rc)
			return -1;
	}

	return 0;
}

static int start_tracer_threads(int src_nspid)
{
	int p, i;

	for_each_pid_no_first(p, i) {
		th_args[i].tpid = p;
		th_args[i].pid_idx = i;
		th_args[i].src_nspid = src_nspid;
		th_args[i].rc = 0;
		futex_init(&th_args[i].work);
		futex_init(&th_args[i].done);
		if (pthread_create(&tracer_th[i], NULL, &tracer_thread, &th_args[i])) {
			pr_err("create init_one_task thread failed");
			return -1;
		}
	}

	return __wait_tracers_ret();
}

/* The real logic is executed in tracer_thread() */
static int init_template_tasks(void)
{
	int p, i;

	for_each_pid_no_first(p, i) {
		futex_set(&th_args[i].done, 0);
		futex_set_and_wake(&th_args[i].work, INIT_TASK);
	}

	return __wait_tracers_ret();
}

/* The real logic is executed in tracer_thread() */
static int resume_template_tasks(void)
{
	int p, i;
	void *status;

	/*
	 * We cannot resume template tasks in parallel, like:
	 *	for_each_pid_no_first(p, i) {
	 *		futex_set_and_wake(&th_args[i].work, RESUME_TASK);
	 *	}
	 *	for_each_pid_no_first(p, i) {
	 *		pthread_join(tracer_th[i], NULL);
	 *	}
	 *
	 * Because we only have one spy process for all the template processes,
	 * this task is the parent of all tracees. This will mess up logic of
	 * resume_task() if the template has multiple processes. Because
	 * compel_stop_on_syscall() calls `wait4(-1, &status, __WALL, NULL)`
	 * but only want to wait child tracee threads related to `ctl->rpid`.
	 */
	for_each_pid_no_first(p, i) {
		futex_set_and_wake(&th_args[i].work, RESUME_TASK);
		if (pthread_join(tracer_th[i], &status) || PTR_ERR(status)) {
			pr_err("execute resume_task of tracer_thread for pid %d failed\n", p);
			return -1;
		}
	}

	return 0;
}

static int resume_child_tasks(int dst_ppid)
{
	int pid, i;
	struct pstree_ctx dst_ctx = {
		.flags = DUMP_CRED,
		.nr_pids = 0,
	};

	init_pid_hash(&dst_ctx);
	if (collect_pstree(dst_ppid, -1, &dst_ctx)) {
		pr_err("init_pstree for dst container failed.\n");
		return -1;
	}

	if (dst_ctx.nr_pids != tmpl_ctx.nr_pids) {
		pr_err("Number of processes mismatch!\n");
		return -1;
	}

	/*
	 * We cannot resume child tasks in muti-threads, see comments in
	 * resume_template_tasks() for details.
	 */
	for (i = 1; i < dst_ctx.nr_pids; i++) {
		pid = get_host_pid(child_vpids[i], &dst_ctx);

		if (resume_one_child(pid, i)) {
			pr_info("Can't resume child pid %d vpid=%d\n",
				pid, child_vpids[i]);
			return -1;
		}
	}

	/*
	 * Leave the job of cleaning up pstree_ctx to the exiting of worker
	 * process.
	 */
	return 0;
}

/*
 * This thread is executed in parallel with threads collect_sockets_thread()
 * and dump_fd_thread(), we put these functions together just for performance
 * reason.
 */
static void *dump_misc_thread(void *arg)
{
	struct thread_arg *ta;
	int pid_idx;

	ta = arg;
	pid_idx = ta->pid_idx;

	if (collect_mappings(pid_idx)) {
		pr_err("collect_mappings failed\n");
		return ERR_PTR(-1);
	}

	if (dump_task_fs(pid_idx)) {
		pr_err("dump_task_fs failed\n");
		return ERR_PTR(-1);
	}

	return NULL;
}

int dump_one_fdtype(void *arg)
{
	enum fd_type type = (int)(unsigned long)arg;
	struct fd_desc *d;

	for_each_fd_desc(d) {
		if (d->fd_type == type) {
			if (dump_fd_desc(d))
				return -1;
		}
	}

	return 0;
}

static void *dump_fd_thread(void *arg)
{
	enum fd_type type = (int)(unsigned long)arg;
	struct fd_desc *d;

	for_each_fd_desc(d) {
		if (d->fd_type == type) {
			if (dump_fd_desc(d))
				return ERR_PTR(-1);
		}
	}

	return NULL;
}

static void *init_fdtree_thread(void *arg)
{
	pthread_t th[FD_TYPES__MAX];
	futex_t *sk_collected = arg;
	enum fd_type type;
	void *status;

	if (fdtree_init()) {
		pr_err("fdtree_init failed.\n");
		return ERR_PTR(-1);
	}

	for (type = 0; type < FD_TYPES__MAX; type++) {
		if (!is_socket_type(type)) {
			if (pthread_create(&th[type], NULL, &dump_fd_thread, (void *)type)) {
				pr_err("create dump_fd_thread for non-socket type failed\n");
				return ERR_PTR(-1);
			}
		}
	}

	/* dump sockets */
	futex_wait_while(sk_collected, 0);
	for (type = 0; type < FD_TYPES__MAX; type++) {
		if (is_socket_type(type)) {
			if (pthread_create(&th[type], NULL, &dump_fd_thread, (void *)type)) {
				pr_err("create dump_fd_thread for socket type failed\n");
				return ERR_PTR(-1);
			}
		}
	}

	for (type = 0; type < FD_TYPES__MAX; type++) {
		if (pthread_join(th[type], &status) || PTR_ERR(status)) {
			pr_err("execute dump_fd_thread %d failed\n", type);
			return ERR_PTR(-1);
		}
	}

	if (flush_eventpoll_dinfo_queue()) {
		pr_err("flush eventpoll dinfo failed.\n");
		return ERR_PTR(-1);
	}

	return NULL;
}

static void *collect_sockets_thread(void *arg)
{
	futex_t *sk_collected = arg;

	if (collect_sockets(NULL)) {
		pr_err("collect_sockets failed\n");
		return ERR_PTR(-1);
	}
	futex_set_and_wake(sk_collected, 1);
	return NULL;
}

static void print_vmsg(unsigned int lvl, const char *fmt, va_list parms)
{
	__print_with_level(lvl, "\tLC%u: ", lvl);
	vprint_with_level(lvl, fmt, parms);
}

int init_memory(void)
{
	int nr_pids = tmpl_ctx.nr_pids;

	vml_array = xmalloc(sizeof(struct vm_area_list) * nr_pids);
	if (!vml_array)
		return -1;

	ctl_arr = xzalloc(sizeof(void *) * nr_pids);
	if(!ctl_arr)
		goto err_ctl_arr;

	fs_array = xmalloc(nr_pids * sizeof(struct task_fs));
	if(!fs_array)
		goto err_fs_array;

	tracer_th = xmalloc(sizeof(*tracer_th) * nr_pids);
	if (!tracer_th)
		goto err_tracer_th;

	per_task_th = xmalloc(sizeof(*per_task_th) * nr_pids);
	if (!per_task_th)
		goto err_per_task_th;

	th_args = xmalloc(sizeof(*th_args) * nr_pids);
	if (!th_args)
		goto err_th_args;

	tsock_ch = xmalloc(nr_pids * sizeof(struct tsock_channel));
	if (!tsock_ch)
		goto err_tsock_ch;

	child_vpids = xmalloc(nr_pids * sizeof(int));
	if (!child_vpids)
		goto err_child_vpids;

	udat.nr_fds = xmalloc(tmpl_ctx.nr_pids * sizeof(int));
	if (!udat.nr_fds)
		goto err_udat_nr_fds;

	return 0;

err_udat_nr_fds:
	xfree(child_vpids);
err_child_vpids:
	xfree(tsock_ch);
err_tsock_ch:
	xfree(th_args);
err_th_args:
	xfree(per_task_th);
err_per_task_th:
	xfree(tracer_th);
err_tracer_th:
	xfree(fs_array);
err_fs_array:
	xfree(ctl_arr);
err_ctl_arr:
	xfree(vml_array);
	return -1;
}

static int init_in_parallel(void)
{
#define SK_COLLECTED	0
#define FDTREE_READY	1
#define DUMP_FD_DONE	2

	struct thread_pool *pool;
	int p, i;

	pool = create_thread_pool(1 + max(tmpl_ctx.nr_pids, FD_TYPES__MAX));
	if (!pool) {
		pr_err("create thread pool failed\n");
		return -1;
	}

	/* init fd_tree_lock*/
	pthread_spin_init(&fd_tree_lock, 0);

	/* init sync variables */
	init_sync_arg(pool, SK_COLLECTED, 1);
	init_sync_arg(pool, FDTREE_READY, tmpl_ctx.nr_pids - 1);
	init_sync_arg(pool, DUMP_FD_DONE, FD_TYPES__MAX);

	/* setup collect_sockets task */
	for (i = 0; i < 1; i++) {
		struct operate ops[] = {
			{&collect_sockets, NULL},
			{&op_wake, get_sync_arg(pool, SK_COLLECTED)},
		};

		submit_tasks(pool, i, ops, sizeof(ops));
	};

	/* setup build fdtree tasks & dump misc tasks */
	for_each_pid_no_first(p, i) {
		struct operate ops[] = {
			{&build_fdtree, (void *)(long)i},
			{&op_wake, get_sync_arg(pool, FDTREE_READY)},
			{&collect_mappings, (void *)(long)i},
			{&dump_task_fs, (void *)(long)i},
		};

		submit_tasks(pool, i, ops, sizeof(ops));
	}

	/* setup dump fd tasks */
	for (i = 0; i < FD_TYPES__MAX; i++) {
		struct operate ops[] = {
			{&op_wait, get_sync_arg(pool, FDTREE_READY)},
			{NULL, NULL}, /* nop operate */
			{&dump_one_fdtype, (void *)(long)i},
			{&op_wake, get_sync_arg(pool, DUMP_FD_DONE)},
		};

		if (is_socket_type(i)) {
			struct operate op = {&op_wait, get_sync_arg(pool, SK_COLLECTED)};
			ops[1] = op;
		}

		/* skip the first thread used by collect socket */
		submit_tasks(pool, i+1, ops, sizeof(ops));
	}

	dump_all_tasks(pool);
	run_all_threads(pool);
	op_wait(get_sync_arg(pool, DUMP_FD_DONE));
	flush_eventpoll_dinfo_queue();

	return 0;
}

/*
 * Do any common initialize work
 */
static int dump_tasks(int tpid)
{
	struct timeval timestamp[2];
	int index = 0;

	logtime();
	expand_fdtable();

	if (kerndat_init()) {
		pr_err("kerndat_init failed.\n");
		exit(-ERR_DUMP_TASKS);
	}

	if (init_tpid_data(tpid)) {
		pr_err("init_tpid_data failed.\n");
		exit(-ERR_DUMP_TASKS);
	}

	if (init_pstree(tpid)) {
		pr_err("init_pstree failed.\n");
		exit(-ERR_DUMP_TASKS);
	}

	if (init_memory()) {
		pr_err("init memory failed.\n");
		exit(-ERR_DUMP_TASKS);
	}

	compel_log_init(print_vmsg, get_log_level());
	if (setup_alarm_handler()) {
		pr_err("setup_alarm_handler failed.\n");
		exit(-ERR_DUMP_TASKS);
	}
	alarm(10);

	if (start_tracer_threads(tpid)) {
		pr_err("start tracer threads failed.\n");
		exit(-ERR_DUMP_TASKS);
	}

	alarm(0);

	if (pstree_changed(tpid)) {
		pr_err("Template pstree changed during stopping\n");
		exit(-ERR_DUMP_TASKS);
	}

	if (init_in_parallel()) {
		pr_err("init in parallel failed.\n");
		exit(-ERR_DUMP_TASKS);
	}

	if (init_template_tasks()) {
		pr_err("init template processes failed.\n");
		exit(-ERR_DUMP_TASKS);
	}

	if (fault_injected(FI_DUMP_TASKS)) {
		pr_err("fault: pre fork failure!\n");
		exit(-ERR_DUMP_TASKS);
	}

	if (dump_shmem_fds()) {
		pr_err("dump_shmem_fds failed.\n");
		exit(-ERR_DUMP_TASKS);
	}

	logtime();
	show_time_traces("dump_tasks", timestamp, index);

	return 0;
}

int parse_request(int *new_sk)
{
	char buf[32];
	int dst_ppid, len;
	int connfd;

	connfd = accept(sk, NULL, 0);
	if (connfd < 0) {
		pr_perror("accept");
		return -1;
	}

	len = recv(connfd, buf, sizeof(buf), 0);
	if (len <= 0) {
		pr_err("Can't receive!\n");
		return -1;
	}

	buf[len] = '\0';
	if (sscanf(buf, "dst_ppid:%d", &dst_ppid) != 1) {
		pr_err("Parse dst_ppid failed %s %d\n", buf, dst_ppid);
		return -1;
	}

	if (dst_ppid <= 0) {
		pr_err("Invalid dst_ppid value: dst_ppid = %d\n", dst_ppid);
		return -1;
	}

	*new_sk = connfd;
	return dst_ppid;
}

int ack_request(int connfd, int state)
{
	char buf[10];
	int size;

	size = snprintf(buf, 10, "ack:%d", state);
	if (send(connfd, buf, size, 0) == -1) {
		pr_perror("Can't send!\n");
	}

	close(connfd);
	return 0;
}

int main (int argc, char **argv)
{
	int c, connfd;
	int status, ret;
	int dst_ppid = 0;
	int one_shot = 0;
	pthread_t child_reaper;
	struct timeval timestamp[2];
	int index = 0;

	logtime();
	if (fault_injection_init()) {
		pr_err("Failed to initialize fault injection\n");
		return -1;
	}

	/* set new pgid to isolate kill domain */
	if (setpgid(0, 0)) {
		pr_err("Set pgid failed\n");
		return -1;
	}

	if (on_exit(exit_handler, NULL)) {
		pr_err("Register exit handler failed\n");
		return -1;
	}

	if (register_signals()) {
		pr_err("Register signal handler failed\n");
		return -1;
	}

	static struct option long_options[] = {
		{"help", no_argument, 0, 'h'},
		{"verbose", no_argument, 0, 'v'},
		{"external-tcp", no_argument, 0, 'e'},
		{"template-pid", required_argument, 0, 't'},
		{"dst-ppid", required_argument, 0, 'd'},
		{"inherit-fd", required_argument, 0, 'i'},
		{"sock-path", required_argument, 0, 's'},
		{"log-level", required_argument, 0, 'l'},
		{"checker", required_argument, 0, 'c'},
		{0, 0, 0, 0}
	};

	while(1) {
		/* getopt_long stores the option index here. */
		int option_index = 0;

		c = getopt_long(argc, argv, cli_flags, long_options, &option_index);

		/* Detect the end of the options. */
		if (c == -1)
			break;

		switch(c) {
			case 'h':
				usage(argv[0]);
				exit(0);

			case 'v':
				vflag++;
				break;

			case 't':
				tpid = atoi(optarg);
				if (tpid <= 0)
					goto bad_arg;
				break;

			case 'd':
				one_shot = 1;
				dst_ppid = atoi(optarg);
				if (dst_ppid <= 0)
					goto bad_arg;
				break;

			case 'i':
				break;

			case 'e':
				udat.external_tcp = 1;
				break;

			case 's':
				sk_path = optarg;
				break;

			case 'l':
				if (set_log_level(atoi(optarg))) {
					printf("The log-level should be in [%d,%d)\n",
					       LOGLEVEL_NOLOG, LOGLEVEL_MAX);
					goto bad_arg;
				}
				break;

			case 'c':
				/* checker */
				checker = true;
				break;

			default:
				usage(argv[0]);
				exit(-1);
		}
	}

	if (tpid == 0 || (!sk_path && !dst_ppid && !checker)) {
		pr_err("Both -t and -d/-s/-c arguments must be supplied!\n");
		return -1;
	} else {
		exit_info.is_main = true;
		exit_info.tmpl_cntr = tpid;
		exit_info.target_cntr = dst_ppid;
	}

	if (checker) {
		if (sanity_check(tpid)) {
			pr_err("checker: sanity check failed\n");
			return -1;
		}

		pr_info("checker: %d unsupported features are used by template container\n",
				nr_chk_err);
		return nr_chk_err;
	}

	/* server mode */
	if (!one_shot && setup_server(sk_path)) {
		pr_err("Init unix domain socket failed!\n");
		return -1;
	}

	if (dump_tasks(tpid)) {
		pr_err("dump_tasks failed.\n");
		exit(-ERR_DUMP_TASKS);
	}

	/*
	 * To avoid waitpid conflicts, child reaper thread should be launched
	 * after invoking do_infection().
	 */
	if (!one_shot && pthread_create(&child_reaper, NULL, wait_child, NULL)) {
		pr_perror("Can't create a thread");
		exit(-ERR_DUMP_TASKS);
	}

	for (;;) {
		if (!one_shot) {
			dst_ppid = parse_request(&connfd);
			exit_info.target_cntr = dst_ppid;
		}

		/*
		 * Parasite args area is still shared yet, execute CMD_FORK
		 * in serial
		 */
		fork_children(dst_ppid, child_vpids);

		/* create worker process to do real pstree-fork */
		if (!fork()) {
			exit_info.is_main = false;

			if (isolate_tasks(tpid, dst_ppid)) {
				pr_err("isolate_tasks failed.\n");
				exit(-ERR_WORKER);
			}

			if (post_fork(dst_ppid)) {
				pr_err("post_fork failed.\n");
				exit(-ERR_WORKER);
			}

			if (resume_child_tasks(dst_ppid)) {
				pr_err("resume child tasks failed.\n");
				exit(-ERR_WORKER);
			}

			if (fault_injected(FI_WORKER)) {
				pr_err("fault: worker process failure!\n");
				exit(-ERR_WORKER);
			}

			if (!one_shot)
				ack_request(connfd, ret);
			exit(0);
		}

		close_tsock_channel();

		if (!one_shot) {
			close(connfd);
		} else {
			waitpid(-1, &status, 0);
			break;
		}
	}

	logtime();
	show_time_traces("total time", timestamp, index);

	if (resume_template_tasks()) {
		/* should kill template process */
		pr_err("resume_template_tasks failed\n");
		exit(-ERR_DUMP_TASKS);
	}

	return 0;

bad_arg:
	pr_err("invalid argument for -%c: %s\n", c, optarg);
	return -1;
}
