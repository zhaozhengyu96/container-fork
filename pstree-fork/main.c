/*
 * This file is partially copied from https://github.com/checkpoint-restore/criu
 * SPDX-License-Identifier: GPL-2.0
 *
 * This file may have been modified by Bytedance Ltd. and/or its affiliates
 * ("Bytedance's Modifications"). All Bytedance's Modifications are Copyright
 * (2023-2025) Bytedance Ltd. and/or its affiliates.
 */
/*
 * Main routine for pstree fork
 */

#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <getopt.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <sys/capability.h>

#include <compel/log.h>
#include "common/err.h"
#include "common/lock.h"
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
#include "common/limits.h"
#include "fault-injection.h"
#include "thread-pool.h"

extern int sanity_check(int);

char *sk_path;
int sk;
struct exit_info exit_info;
bool checker = false;
int nr_chk_err = 0;
futex_t resume_start;
futex_t resume_done;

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

void child_reaper(int sig)
{
	int status;
	pid_t pid;

	/*
	 * SIGCHLD simply indicates that there are terminated processes, but it
	 * does not confirm the number of processes, so we waitpid in loop.
	 */
	for (;;) {
		pid = waitpid(-1, &status, 0);
		if (pid > 0) {
			if (WIFEXITED(status))
				pr_debug("worker %d exited with %d \n", pid, WEXITSTATUS(status));
			else if (WIFSIGNALED(status))
				pr_warn("worker %d was killed by %d: %s\n", pid, WTERMSIG(status),
					strsignal(WTERMSIG(status)));
			else if (WIFSTOPPED(status))
				pr_warn("worker %d was stopped by %d\n", pid, WSTOPSIG(status));
		} else if (errno == ECHILD) {
			break;
		} else {
			pr_perror("wait child failed");
			exit(-ERR_ALL);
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
		pr_perror("signal() failed");
		return -1;
	}

	if (signal(SIGQUIT, sighandler) == SIG_ERR) {
		pr_perror("signal() failed");
		return -1;
	}

	if (signal(SIGABRT, sighandler) == SIG_ERR) {
		pr_perror("signal() failed");
		return -1;
	}

	if (signal(SIGTERM, sighandler) == SIG_ERR) {
		pr_perror("signal() failed");
		return -1;
	}

	if (signal(SIGSEGV, sighandler) == SIG_ERR) {
		pr_perror("signal() failed");
		return -1;
	}

	return 0;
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

static void usage(char *cmd, const char *cli_flags)
{
	printf("Usage: %s [%s]\n", cmd, cli_flags);
	printf("\nOptions:\n"
		"  -h|--help		show help text\n"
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
		"  -l|--log-level	set max log level:\n"
		"			    0 NOLOG\n"
		"			    1 ERR\n"
		"			    2 WARN\n"
		"			    3 INFO\n"
		"			    4 DEBUG\n"
		"  -c|--checker		sanity check to ensure pstree-fork successfully\n");
}

/*
 * Return: -1 - Invalid parameters.
 *	    0 - Run in server mode.
 *	    1 - Run one shot.
 */
static int parse_args(int argc, char **argv)
{
	const char *cli_flags = "ht:d:i:es:l:c";
	int option_index = 0;
	int one_shot = 0;
	int c;
	const struct option long_options[] = {
		{"help", no_argument, 0, 'h'},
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
		c = getopt_long(argc, argv, cli_flags, long_options, &option_index);
		/* Detect the end of the options. */
		if (c == -1)
			break;

		switch(c) {
			case 'h':
				usage(argv[0], cli_flags);
				exit(0);

			case 't':
				udat.src_nspid = atoi(optarg);
				if (udat.src_nspid <= 0)
					goto bad_arg;
				break;

			case 'd':
				one_shot = 1;
				udat.dst_nspid = atoi(optarg);
				if (udat.dst_nspid <= 0)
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
				usage(argv[0], cli_flags);
				return -1;
		}
	}

	if (udat.src_nspid == 0 || (!sk_path && !udat.dst_nspid && !checker)) {
		pr_err("Both -t and -d/-s/-c arguments must be supplied!\n");
		return -1;
	}

	return one_shot;
bad_arg:
	pr_err("invalid argument for -%c: %s\n", c, optarg);
	return -1;
}

/* The real logic is executed in thread pool */
static int resume_template_tasks(void)
{
	futex_set_and_wake(&resume_start, 0);
	op_wait(&resume_done);

	return 0;
}

static void print_vmsg(unsigned int lvl, const char *fmt, va_list parms)
{
	__print_with_level(lvl, "\tLC%u: ", lvl);
	vprint_with_level(lvl, fmt, parms);
}

int init_memory(void)
{
	int nr_pids = tmpl_ctx.nr_pids;

	if (!(vml_array = xmalloc(sizeof(struct vm_area_list) * nr_pids)))
		return -1;

	if (!(ctl_arr = xzalloc(sizeof(void *) * nr_pids)))
		return -1;

	if (!(fs_array = xmalloc(nr_pids * sizeof(struct task_fs))))
		return -1;

	if (!(udat.nr_fds = xmalloc(nr_pids * sizeof(int))))
		return -1;

	if (!(udat.tmpl_cap = xmalloc(nr_pids * sizeof(capability_t))))
		return -1;

	if (!(udat.nr_epolls = xzalloc(sizeof(int) * nr_pids)))
		return -1;

	if (!(udat.pnd_si = xmalloc(sizeof(struct pnd_siginfo_t) * nr_pids)))
		return -1;

	udat.m = mmap(0, sizeof(mutex_t) * nr_pids, PROT_READ | PROT_WRITE,
		      MAP_ANONYMOUS | MAP_SHARED, -1, 0);
	if (udat.m == MAP_FAILED) {
		pr_perror("Can't mmap memory for shared mutex of udat");
		return -1;
	}

	return 0;
}

static int dump_in_parallel(void)
{
#define PSTREE_STOP	0
#define SK_COLLECTED	1
#define FDTREE_READY	2
#define DUMP_FD_DONE	3
#define DUMP_FINISH	4

	struct thread_pool *pool;
	int p, i;
	int ret;

	pool = create_thread_pool(1 + max(tmpl_ctx.nr_pids, FD_TYPES__MAX));
	if (!pool) {
		pr_err("create thread pool failed\n");
		return -1;
	}

	fd_tree_init();
	pthread_spin_init(&memfds_lock, 0);

	/* init sync variables */
	init_sync_arg(pool, PSTREE_STOP, tmpl_ctx.nr_pids - 1);
	init_sync_arg(pool, SK_COLLECTED, 1);
	init_sync_arg(pool, FDTREE_READY, tmpl_ctx.nr_pids - 1);
	init_sync_arg(pool, DUMP_FD_DONE, FD_TYPES__MAX);
	init_sync_arg(pool, DUMP_FINISH, tmpl_ctx.nr_pids);
	futex_set(&resume_start, tmpl_ctx.nr_pids - 1);
	futex_set(&resume_done, tmpl_ctx.nr_pids - 1);

	/* setup collect_sockets task */
	for (i = 0; i < 1; i++) {
		struct operate ops[] = {
			{&collect_sockets, NULL},
			{&op_wake, get_sync_arg(pool, SK_COLLECTED)},
			{&op_wake, get_sync_arg(pool, DUMP_FINISH)},
		};

		ret = submit_tasks(pool, i, ops, sizeof(ops));
		if (ret) {
			pr_err("Failed to submit tasks, retval %d\n", ret);
			return -1;
		}
	};

	/* setup build fdtree tasks & dump misc tasks */
	for_each_pid_no_first(p, i) {
		struct operate ops[] = {
			{&stop_one_task, (void *)(long)p},
			{&op_wake, get_sync_arg(pool, PSTREE_STOP)},
			{&build_fdtree, (void *)(long)i},
			{&op_wake, get_sync_arg(pool, FDTREE_READY)},
			{&collect_mappings, (void *)(long)i},
			{&dump_task_fs, (void *)(long)i},
			{&dump_pending_signals, (void *)(long)i},
		};

		ret = submit_tasks(pool, i, ops, sizeof(ops));
		if (ret) {
			pr_err("Failed to submit tasks, retval %d\n", ret);
			return -1;
		}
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
		ret = submit_tasks(pool, i + 1, ops, sizeof(ops));
		if (ret) {
			pr_err("Failed to submit tasks, retval %d\n", ret);
			return -1;
		}
	}

	/* infect & cmd_init */
	for_each_pid_no_first(p, i) {
		struct operate ops[] = {
			{&raise_task_cap, (void *)(long)i},
			{&op_wait, get_sync_arg(pool, DUMP_FD_DONE)},
			{&flush_eventpoll_dinfo_queue, (void *)(long)i},
			{&infect_one_task, (void *)(long)i},
			{&init_template_process, (void *)(long)i},
			{&dump_shmem_fd, (void *)(long)i},
			{&op_wake, get_sync_arg(pool, DUMP_FINISH)},
			{&op_wait, &resume_start},
			{&resume_task, (void *)(long)i},
			{&op_wake, &resume_done},
		};

		ret = submit_tasks(pool, i, ops, sizeof(ops));
		if (ret) {
			pr_err("Failed to submit tasks, retval %d\n", ret);
			return -1;
		}
	}

	show_task_queues(pool);

	/* timeout to interrupt template tasks */
	alarm(10);
	run_all_threads(pool);
	op_wait(get_sync_arg(pool, PSTREE_STOP));
	alarm(0);

	if (pstree_changed(udat.src_nspid)) {
		pr_err("Template pstree changed during stopping\n");
		exit(-ERR_DUMP_TASKS);
	}

	/* wait for all dump work to complete */
	op_wait(get_sync_arg(pool, DUMP_FINISH));
        show_special_fds();

	return 0;
}

/*
 * Do any common initialize work
 */
static int dump_tasks(int src_nspid)
{
	logtime_begin();
	expand_fdtable();

	if (kerndat_init()) {
		pr_err("kerndat_init failed.\n");
		exit(-ERR_DUMP_TASKS);
	}

	if (init_tpid_data(src_nspid)) {
		pr_err("init_tpid_data failed.\n");
		exit(-ERR_DUMP_TASKS);
	}

	if (init_pstree(src_nspid)) {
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

	if (dump_in_parallel()) {
		pr_err("init in parallel failed.\n");
		exit(-ERR_DUMP_TASKS);
	}

	if (fault_injected(FI_DUMP_TASKS)) {
		pr_err("fault: pre fork failure!\n");
		exit(-ERR_DUMP_TASKS);
	}

	logtime_end();

	return 0;
}

int parse_request(int connfd)
{
	char buf[32];
	int dst_ppid, len;

	len = recv(connfd, buf, sizeof(buf), 0);
	if (len <= 0) {
		pr_perror("Can't receive!");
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

	return dst_ppid;
}

int ack_request(int connfd, int state)
{
	char buf[16];
	int size;

	size = snprintf(buf, 10, "ack:%d", state);
	if (send(connfd, buf, size, 0) == -1) {
		pr_perror("Can't send, sockfd=%d", connfd);
	}

	close(connfd);
	return 0;
}

static void restore_tasks(tsock_channel_t tsock_ch[])
{
	expand_fdtable();
	exit_info.is_main = false;
	/*
	 * Parasite args area is still shared yet, execute CMD_FORK
	 * in serial
	 */
	fork_children(udat.dst_nspid, tsock_ch);

	if (isolate_tasks(udat.dst_nspid, tsock_ch)) {
		pr_err("isolate_tasks failed.\n");
		exit(-ERR_WORKER);
	}

	if (fault_injected(FI_WORKER)) {
		pr_err("fault: worker process failure!\n");
		exit(-ERR_WORKER);
	}
}

static void run_oneshot(tsock_channel_t tsock_ch[])
{
	int status;
	pid_t pid;

	/* create worker process to do real pstree-fork */
	pid = fork();
	if (pid < 0) {
		pr_perror("create worker process");
		exit(-ERR_DUMP_TASKS);
	} else if (!pid) {
		restore_tasks(tsock_ch);
		exit(0);
	}

	if (waitpid(pid, &status, 0) < 0) {
		pr_perror("wait worker process %d", pid);
		exit(-ERR_ALL);
	}
}

static void run_as_server(tsock_channel_t tsock_ch[])
{
	sigset_t set;
	int connfd;
	pid_t pid;

	if (setup_server(sk_path)) {
		pr_err("Init unix domain socket failed!\n");
		exit(-ERR_DUMP_TASKS);
	}

	/* Dispatch handler of signal SIGCHLD to other threads */
	sigemptyset(&set);
	sigaddset(&set, SIGCHLD);
	if (pthread_sigmask(SIG_BLOCK, &set, NULL)) {
		pr_perror("sigmask for main process");
		exit(-ERR_DUMP_TASKS);
	}

	/*
	 * To avoid waitpid conflicts, setting SIGCHLD handler after
	 * invoking do_infection().
	 */
	if (signal(SIGCHLD, &child_reaper) == SIG_ERR) {
		pr_perror("Can't set SIGCHLD handler");
		exit(-ERR_DUMP_TASKS);
	}

	for (;;) {
		if ((connfd = accept(sk, NULL, 0)) < 0) {
			pr_perror("accept failed\n");
			exit(-ERR_DUMP_TASKS);
		}

		/* create worker process to do real pstree-fork */
		pid = fork();
		if (pid < 0) {
			pr_perror("create worker process");
			exit(-ERR_DUMP_TASKS);
		} else if (!pid) {
			udat.dst_nspid = parse_request(connfd);
			exit_info.target_cntr = udat.dst_nspid;
			/*
			 * Resume SIGCHLD handler because the worker
			 * process needs to trace child processes.
			 */
			if (signal(SIGCHLD, SIG_DFL) == SIG_ERR) {
				pr_perror("Can't resume SIGCHLD handler");
				exit(-ERR_FORK_CHILD);
			}

			restore_tasks(tsock_ch);
			ack_request(connfd, 0);
			exit(0);
		}

		close(connfd);
	}

	/*
	 * Resume SIGCHLD handler because the function resume_template_tasks()
	 * needs to wait for template processes to stop.
	 */
	if (signal(SIGCHLD, SIG_DFL) == SIG_ERR) {
		pr_perror("Can't resume SIGCHLD handler");
		exit(-ERR_RESUME_TMPL);
	}
}

int main (int argc, char **argv)
{
	tsock_channel_t *tsock_ch;
	int one_shot;

	logtime_begin();
	one_shot = parse_args(argc, argv);
	if (one_shot < 0)
		return -1;

	if (fault_injection_init()) {
		pr_err("Failed to initialize fault injection\n");
		return -1;
	}

	/* set new pgid to isolate kill domain */
	if (setpgid(0, 0)) {
		pr_err("Set pgid failed\n");
		return -1;
	}

	exit_info.is_main = true;
	exit_info.tmpl_cntr = udat.src_nspid;
	exit_info.target_cntr = udat.dst_nspid;
	if (on_exit(exit_handler, NULL)) {
		pr_err("Register exit handler failed\n");
		return -1;
	}

	if (register_signals()) {
		pr_err("Register signal handler failed\n");
		return -1;
	}

	if (checker) {
		if (sanity_check(udat.src_nspid)) {
			pr_err("checker: sanity check failed\n");
			return -1;
		}

		pr_info("checker: %d unsupported features are used by template container\n",
				nr_chk_err);
		return nr_chk_err;
	}

	if (dump_tasks(udat.src_nspid)) {
		pr_err("dump_tasks failed.\n");
		exit(-ERR_DUMP_TASKS);
	}

	tsock_ch = xmalloc(tmpl_ctx.nr_pids * sizeof(tsock_channel_t));
	if (!tsock_ch) {
		pr_err("malloc tsock channel failed\n");
		exit(-ERR_DUMP_TASKS);
	}

	if (one_shot) {
		run_oneshot(tsock_ch);
	} else {
		run_as_server(tsock_ch);
	}

	logtime_end();

	if (resume_template_tasks()) {
		/* should kill template process */
		pr_err("resume_template_tasks failed\n");
		exit(-ERR_RESUME_TMPL);
	}

	return 0;
}
