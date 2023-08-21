/*
 * Main routine for pstree fork
 */

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <getopt.h>

#include <compel/log.h>
#include "kerndat.h"
#include "sockets.h"
#include "pstree.h"
#include "fdtree.h"
#include "memory.h"
#include "spy.h"
#include "util.h"
#include "pr.h"
#include "files.h"

/*
 * Command line options (see usage()).
 */
char *cli_flags = "hvt:d:i:eb:";

int vflag;
int tflag;
int iflag;

int dst_ppid_arr[512];
int nr_used = 0;

pthread_t *per_task_th;
struct thread_arg *th_args;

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
		"  -b|--batch-dst-ppid	store batch of dst-ppid in file, will fork\n"
		"			process tree for every dst-ppid\n");
}

static int parse_pid_file(const char *fname)
{
	char buf[32];
	FILE *f;
	int pid;

	f = fopen(fname, "r");
	if (!f) {
		pr_err("fopen %s failed\n", fname);
		return -1;
	}

	while(fgets(buf, sizeof(buf), f) != NULL) {
		pid = atoi(buf);
		if (pid <= 0) {
			pr_err("Invalid pid value: pid = %s\n", buf);
			return -1;
		}

		if (nr_used > 512) {
			pr_err("Too may dst_ppids\n");
			return -1;
		}

		dst_ppid_arr[nr_used++] = pid;
	}

	fclose(f);
	return 0;
}

static void *init_one_task(void *arg)
{
	struct thread_arg *ta = arg;

	collect_mappings(ta->tpid, ta->pid_idx);
	dump_task_fs(ta->tpid, ta->pid_idx);
	infect_one_task(ta->tpid, ta->pid_idx);
	futex_set_and_wake(&ta->stop, 1);

	/*
	 * Don't exit! otherwise, template process will exit ptrace mode
	 * and continue to run.
	 */
	futex_wait_while(&ta->resume, 0);

	resume_task(ctl_arr[ta->pid_idx]);

	return NULL;
}

static void resume_template_task(void)
{
	int p, i;

	/*
	 * We cannot resume template tasks in parallel, like:
	 *	for_each_pid_no_first(p, i) {
	 *		futex_set_and_wake(&th_args[i].resume, 1);
	 *	}
	 *	for_each_pid_no_first(p, i) {
	 *		pthread_join(per_task_th[i], NULL);
	 *	}
	 *
	 * Because we only have one spy process for all the template processes,
	 * this task is the parent of all tracees. This will mess up logic of
	 * resume_task() if the template has multiple processes. Because
	 * compel_stop_on_syscall() calls `wait4(-1, &status, __WALL, NULL)`
	 * but only want to wait child tracee threads related to `ctl->rpid`.
	 */
	for_each_pid_no_first(p, i) {
		futex_set_and_wake(&th_args[i].resume, 1);
		pthread_join(per_task_th[i], NULL);
	}
}

static void *dump_fd_thread(void *arg)
{
	enum fd_type type = (int)(unsigned long)arg;
	struct fd_desc *d;

	for_each_fd_desc(d) {
		if (d->fd_type == type) {
			if (parse_fdinfo(d->pid, d->fd, d)) {
				pr_err("pid=%d get fd=%d fdinfo failed\n", d->pid, d->fd);
				continue;
			}
			if (d->ops)
				d->ops->dump(-1, d);
		}
	}
}

static void *init_fdtree_thread(void *arg)
{
	pthread_t th[FD_TYPES__MAX];
	futex_t *sk_collected = arg;
	enum fd_type type;

	fdtree_init();

	for (type = 0; type < FD_TYPES__MAX; type++) {
		if (!is_socket_type(type))
			pthread_create(&th[type], NULL, &dump_fd_thread, (void *)type);
	}

	/* dump sockets */
	futex_wait_while(sk_collected, 0);
	for (type = 0; type < FD_TYPES__MAX; type++) {
		if (is_socket_type(type))
			pthread_create(&th[type], NULL, &dump_fd_thread, (void *)type);
	}

	for (type = 0; type < FD_TYPES__MAX; type++)
		pthread_join(th[type], NULL);

	flush_eventpoll_dinfo_queue();
	return NULL;
}

static void *collect_sockets_thread(void *arg)
{
	futex_t *sk_collected = arg;

	collect_sockets();
	futex_set_and_wake(sk_collected, 1);
	return NULL;
}

static void print_vmsg(unsigned int lvl, const char *fmt, va_list parms)
{
	printf("\tLC%u: ", lvl);
	vprintf(fmt, parms);
}

static void init_in_parallel(int src_nspid)
{
	int p, i;
	pthread_t fdtree_th;
	pthread_t socket_th;
	futex_t sk_collected;

	vml_array = malloc(sizeof(struct vm_area_list) * nr_pids);
	if (!vml_array)
		return;

	ctl_arr = malloc(sizeof(void *) * nr_pids);
	if(!ctl_arr)
		return;

	fs_array = malloc(nr_pids * sizeof(struct task_fs));
	if(!fs_array)
		return;

	per_task_th = malloc(sizeof(*per_task_th) * nr_pids);
	if (!per_task_th)
		return;

	th_args = malloc(sizeof(*th_args) * nr_pids);
	if (!th_args)
		return;

#ifndef PERF_TEST
	compel_log_init(print_vmsg, COMPEL_LOG_DEBUG);
#endif

	setup_alarm_handler();
	alarm(5);

	futex_init(&sk_collected);
	pthread_create(&socket_th, NULL, &collect_sockets_thread, &sk_collected);
	pthread_create(&fdtree_th, NULL, &init_fdtree_thread, &sk_collected);
	for_each_pid_no_first(p, i) {
		th_args[i].tpid = p;
		th_args[i].pid_idx = i;
		th_args[i].src_nspid = src_nspid;
		futex_init(&th_args[i].stop);
		futex_init(&th_args[i].resume);
		pthread_create(&per_task_th[i], NULL, &init_one_task, &th_args[i]);
	}

	pthread_join(socket_th, NULL);
	pthread_join(fdtree_th, NULL);
	for_each_pid_no_first(p, i) {
		futex_wait_while(&th_args[i].stop, 0);
		pr_debug("thread %d finished\n", i);
	}

	alarm(0);
	dump_mappings();
}

/*
 * Do any common initialize work
 */
static void pre_fork(int tpid)
{
	struct timeval timestamp[2];
	int index = 0;

	logtime();
	expand_fdtable();
	kerndat_init();
	init_tpid_data(tpid);
	init_pstree(tpid);
	init_in_parallel(tpid);
	cleanup_injected_fd();
	parse_anon_shmems();

	logtime();
	show_time_traces("pre_fork", timestamp, index);
}

int main (int argc, char **argv)
{
	int i, c, pid;
	int tpid = 0;
	struct timeval timestamp[2];
	int index = 0;

	logtime();
	static struct option long_options[] = {
		{"help", no_argument, 0, 'h'},
		{"verbose", no_argument, 0, 'v'},
		{"external-tcp", no_argument, 0, 'e'},
		{"template-pid", required_argument, 0, 't'},
		{"dst-ppid", required_argument, 0, 'd'},
		{"inherit-fd", required_argument, 0, 'i'},
		{"batch-dst-ppid", required_argument, 0, 'b'},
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
				break;

			case 'v':
				vflag++;
				break;

			case 't':
				tpid = atoi(optarg);
				if (tpid <= 0)
					goto bad_arg;
				break;
			case 'd':
				pid = atoi(optarg);
				dst_ppid_arr[nr_used++] = pid;
				if (pid <= 0)
					goto bad_arg;
				break;

			case 'i':
				break;

			case 'e':
				udat.external_tcp = 1;
				break;

			case 'b':
				if(parse_pid_file(optarg))
					exit(-1);
				break;

			default:
				usage(argv[0]);
				abort();
		}
	}

	if (tpid == 0 || nr_used == 0) {
		printf("Both -t and -d/-b arguments must be supplied!\n");
		return -1;
	}

	pre_fork(tpid);

	for (i = 0; i < nr_used; i++) {
		pr_debug("\npstree_fork iterate: %d\n\n", i);
		do_fork(tpid, dst_ppid_arr[i]);
		post_fork(dst_ppid_arr[i]);
	}

	resume_template_task();

	logtime();
	show_time_traces("total time", timestamp, index);
	return 0;

bad_arg:
	printf("invalid argument for -%c: %s\n", c, optarg);
	return -1;
}
