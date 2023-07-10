#include <errno.h>
#include <stdio.h>
#include <unistd.h>
#include <string.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <sys/ptrace.h>
#include <linux/ptrace.h>
#include <signal.h>

#include <compel/log.h>
#include <compel/infect-rpc.h>
#include <compel/infect-util.h>
#include <compel/cmd.h>

#include "pie/parasite.h"
#include "sockets.h"
#include "pstree.h"
#include "memory.h"
#include "pr.h"
#include "files.h"
#include "spy.h"
#include "common/bug.h"
#include "../../../soccr/soccr.h"
#include "file-lock.h"
#include "util.h"

#define PAIR_PID_HASH_SIZE 127
#define PARASITE_ARG_SIZE  (16 * PARASITE_ARG_SIZE_MIN)

struct pid_pair_info {
	int pid;
	int peer;
	struct hlist_node hash;
};

struct udata udat;
static struct hlist_head pid_pair_hash[PAIR_PID_HASH_SIZE];

static void init_dst_ppid_data(int dst_ppid)
{
	udat.ns_root_fd = get_root_fd(dst_ppid);
	udat.netns_fd = get_netns_fd(dst_ppid);
}

void init_tpid_data(int tpid)
{
	udat.tpid_netns_fd = get_netns_fd(tpid);
	udat.tpid_ns_root_fd = get_root_fd(tpid);
	udat.host_netns_fd = get_netns_fd(getpid());
}

static void init_pid_pair_hash(void)
{
	int i;

	for (i = 0; i < PAIR_PID_HASH_SIZE; i++)
		INIT_HLIST_HEAD(&pid_pair_hash[i]);
}

static void add_pid_pair_hash(int pid, int peer)
{
	struct pid_pair_info *pr;
	pr = (struct pid_pair_info *)malloc(sizeof *pr);
	pr->pid = pid;
	pr->peer = peer;
	hlist_add_head(&pr->hash, &pid_pair_hash[pid % PAIR_PID_HASH_SIZE]);
}

static int get_peer_pid(int pid)
{
	struct pid_pair_info *p;

	hlist_for_each_entry(p, &pid_pair_hash[pid % PAIR_PID_HASH_SIZE], hash) {
		if (p->pid == pid)
			return p->peer;
	}
	return -1;
}



/* Used to store parasite_ctl */
struct parasite_ctl **ctl_arr;

static void print_vmsg(unsigned int lvl, const char *fmt, va_list parms)
{
	printf("\tLC%u: ", lvl);
	vprintf(fmt, parms);
}

static struct parasite_ctl *do_infection(int tpid)
{
	int state;
	struct parasite_ctl *ctl;
	struct infect_ctx *ictx;

	/*
	 * wait4() may hang for some reason. Enable timer and fire SIGALRM
	 * if timeout reached. SIGALRM handler will do  the necessary
	 * cleanups and terminate current process.
	 */
	alarm(1);
	state = compel_stop_task(tpid);
	alarm(0);

	if (state < 0) {
		pr_err("Can't stop task %d\n", tpid);
		return NULL;
	}

	ctl = compel_prepare(tpid);
	if (!ctl) {
		pr_err("Can't prepare for infection %d\n", tpid);
		return NULL;
	}

	/*
	 * First -- the infection context. Most of the stuff
	 * is already filled by compel_prepare(), just set the
	 * log descriptor for parasite side, library cannot
	 * live w/o it.
	 */
	ictx = compel_infect_ctx(ctl);
	ictx->log_fd = STDERR_FILENO;

	/* don't use memfd, because we want to isolate stack */
	ictx->flags |= INFECT_NO_MEMFD;

	parasite_setup_c_header(ctl);

	if (compel_infect(ctl, 1, PARASITE_ARG_SIZE)) {
		pr_err("Can't infect victim %d\n", tpid);
		return NULL;
	}

	return ctl;
}

#define SI_BATCH 32

static int dump_signal_queue(siginfo_t *si, int tid, bool group)
{
	struct ptrace_peeksiginfo_args arg;
	int nr = 0;
	int ret;

	pr_debug("Dump %s signals of %d\n", group ? "shared" : "private", tid);

	arg.nr = SI_BATCH;
	arg.off = 0;
	arg.flags = 0;
	if (group)
		arg.flags |= PTRACE_PEEKSIGINFO_SHARED;

	while (1) {
		ret = ptrace(PTRACE_PEEKSIGINFO, tid, &arg, si);
		if (ret == 0) {
			break; /* Finished */
		}

		if (ret < 0) {
			if (errno == EIO) {
				pr_warn("ptrace doesn't support PTRACE_PEEKSIGINFO\n");
			} else {
				pr_err("ptrace cmd PTRACE_PEEKSIGINFO fail, err = %d\n", errno);
			}
			exit(-1);
		}

		arg.off += ret;
		si += ret;
		nr += ret;
	}

	return nr;
}

/* dst_nspid identifies the namespaces to be joined */
int init_template_pstree(int tpid, int dst_nspid)
{
	int nr;
	int p, ret, tsock;
	int i = -1;
	int root_fd;
	int fds[2];
	struct init_args *args;

	/* host root fd */
	fds[0] = get_root_fd(getpid());

	/* template container mntns root fd */
	fds[1] = get_root_fd(tpid);

	for_each_pid(p) {
		/* skip init process of template container */
		if (++i == 0)
			continue;

		args = compel_parasite_args(ctl_arr[i], *args);
		args->dst_nspid = dst_nspid;

		strncpy(args->cwd, fs_array[i].cwd + 1, FS_MAX_LEN - 1);
		strncpy(args->root, fs_array[i].root + 1, FS_MAX_LEN - 1);

		/*
		 * TODO: don't interrupt template process again. It's better
		 * to dump pending signals before parasite_start_daemon().
		 */
		ptrace(PTRACE_INTERRUPT, p, NULL, NULL);
		if (wait4(p, NULL, __WALL, NULL) != p) {
			pr_perror("Waited pid mismatch (pid: %d)", p);
			return -1;
		}

		/* dump pending signals */
		nr = dump_signal_queue(args->pnd_sigs, p, false);
		args->nr_private = nr;
		nr = dump_signal_queue(args->pnd_sigs + nr, p, true);
		args->nr_shared = nr;

		ptrace(PTRACE_CONT, p, NULL, NULL);

		ret = compel_rpc_call(PARASITE_CMD_INIT, ctl_arr[i]);
		if (ret) {
			pr_err("Parasite failed to init victim process\n");
			return ret;
		}

		tsock = compel_rpc_sock(ctl_arr[i]);
		ret = send_fds(tsock, NULL, 0, fds, 2, NULL, 0);
		if (ret)
			pr_err("Can't send host root fd to socket\n");

		ret |= compel_rpc_sync(PARASITE_CMD_INIT, ctl_arr[i]);
	}

	close(root_fd);
	return 0;
}

static int fork_one_process(struct parasite_ctl *ctl, int dst_ppid)
{
	struct fork_args *args;

	args = compel_parasite_args(ctl, *args);
	args->dst_ppid = dst_ppid;

	if (compel_rpc_call_sync(PARASITE_CMD_FORK, ctl))
		pr_err("Can't run parasite command %d\n", PARASITE_CMD_FORK);

	return args->child_pid;
}

static void resume_task(struct parasite_ctl *ctl)
{
	int state = COMPEL_TASK_ALIVE;
	int pid = compel_get_rpid(ctl);

	if (compel_cure(ctl)) {
		printf("Can't cure victim %d\n", pid);
		return;
	}

	if (compel_resume_task(pid, state, state)) {
		pr_err("Can't unseize task %d\n", pid);
		return;
	}
}

/*
 * Noitfy template process that child process has finished post_fork
 * stage.
 */
static void finish_fork(int dst_ppid)
{
	int p;
	int i = -1;
	capability_t c;
	struct done_args *args;

	parse_capability(dst_ppid, &c);

	for_each_pid(p) {
		/* skip init process of template container */
		if (++i == 0)
			continue;

		args = compel_parasite_args(ctl_arr[i], *args);
		memcpy(&args->c, &c, sizeof(c));

		if (compel_rpc_call_sync(PARASITE_CMD_DONE, ctl_arr[i])) {
			pr_err("Can't run parasite command %d\n", PARASITE_CMD_DONE);
		}
	}
}

static void alarm_handler(int signo)
{
	pr_err("Timeout reached. Try to interrupt\n");
	/* A curren syscall will be exited with EINTR */
	return;
}

static int setup_alarm_handler(void)
{
	struct sigaction sa = {
		.sa_handler = alarm_handler,
		.sa_flags = 0, /* Don't restart syscalls */
	};

	sigemptyset(&sa.sa_mask);
	sigaddset(&sa.sa_mask, SIGALRM);
	if (sigaction(SIGALRM, &sa, NULL)) {
		pr_err("Unable to setup SIGALRM handler\n");
		return -1;
	}

	return 0;
}

void infect_pstree(void)
{
	int i = 0;
	int p;

#ifndef PERF_TEST
	compel_log_init(print_vmsg, COMPEL_LOG_DEBUG);
#endif
	setup_alarm_handler();

	ctl_arr = malloc(nr_pids * sizeof(void *));

	for_each_pid(p) {
		ctl_arr[i] = do_infection(p);
		if (!ctl_arr[i])
			exit(-1);
		i++;
	}
}

struct fd_array {
	int nr_fds;
	int fds[0];
};

static void inline prepare_fds(struct replace_args *args, struct fd_array *fds,
				int old_fd, int new_fd)
{
	int j;

	j = args->nr_fds;
	args->dst_fds[j] = old_fd;
	args->nr_fds++;

	j = fds->nr_fds;
	/* FIXME: rebuild_fd is not corretly now, bypass it */
	if (new_fd >= 0) {
		fds->fds[j] = new_fd;
	} else {
		fds->fds[j] = 2;
	}

	fds->nr_fds++;
}

static int replace_fds(void)
{
	struct fd_desc *d;
	struct fd_info *f;
	struct replace_args **args_arr;
	struct fd_array **fds_arr;
	int p, ret, tsock;
	int i = -1;

	args_arr = malloc(nr_pids * sizeof(void *));
	fds_arr = malloc(nr_pids * sizeof(void *));

	for_each_pid(p) {
		int size;

		/* skip init process of template container */
		if (++i == 0)
			continue;

		size = sizeof(struct replace_args) + udat.nr_fds[i] * sizeof(int);
		BUG_ON(size > PARASITE_ARG_SIZE);

		args_arr[i] = compel_parasite_args(ctl_arr[i], struct replace_args);
		args_arr[i]->nr_fds = 0;
		fds_arr[i] = malloc(sizeof(int) + udat.nr_fds[i] * sizeof(int));
		fds_arr[i]->nr_fds = 0;
	}

	for_each_fd_desc(d) {
		i = d->pid_idx;
		prepare_fds(args_arr[i], fds_arr[i], d->fd, d->rebuild_fd);

		hlist_for_each_entry(f, &d->shared_list, node) {
			i = f->pid_idx;
			prepare_fds(args_arr[i], fds_arr[i], f->fd, d->rebuild_fd);
		}
	}

	i = -1;
	for_each_pid(p) {
		/* skip init process of template container */
		if (++i == 0)
			continue;

		ret = compel_rpc_call(PARASITE_CMD_REPLACE_FDS, ctl_arr[i]);
		if (ret) {
			pr_err("Parasite failed to replace descriptors\n");
			return ret;
		}

		tsock = compel_rpc_sock(ctl_arr[i]);
		ret = send_fds(tsock, NULL, 0, fds_arr[i]->fds, fds_arr[i]->nr_fds, NULL, 0);
		if (ret)
			pr_err("Can't send FDs to socket\n");

		ret |= compel_rpc_sync(PARASITE_CMD_REPLACE_FDS, ctl_arr[i]);
	}

	return 0;
}

static int eventpoll_retore_tfd(void)
{
	struct fd_desc *d;
	struct eventpoll_info *info;
	struct epoll_args *args;
	int i, j;

	for_each_fd_desc(d) {
		int size;

		if (d->fd_type != FD_TYPES__EVENTPOLL)
			continue;

		info = container_of(d, struct eventpoll_info, d);
		i = d->pid_idx;

		args = compel_parasite_args(ctl_arr[i], *args);
		args->epoll_fd = d->fd;
		args->nr_tfd = info->nr_tfd;

		size = info->nr_tfd * sizeof(struct tfd_entry);
		BUG_ON(sizeof(*args) + size > PARASITE_ARG_SIZE);
		memcpy(args->e, info->e, info->nr_tfd * sizeof(struct tfd_entry));

		if (compel_rpc_call_sync(PARASITE_CMD_FIX_EPOLL, ctl_arr[i]))
			pr_err("Can't run parasite command %d\n", PARASITE_CMD_FIX_EPOLL);
	}
}

static void print_soccr_vmsg(unsigned int lvl, const char *fmt, ...)
{
	va_list args;

	va_start(args, fmt);
	printf("\tSOCCR%u: ", lvl);
	vprintf(fmt, args);
	va_end(args);
}

static void fix_mappings(void)
{
	struct vma_args *args;
	struct vma_area *vma;
	unsigned long size;
	int i = -1;
	int j;
	int p;

	for_each_pid(p) {
		/* skip init process of template container */
		if (++i == 0)
			continue;

		if (vml_array[i].nr == 0)
			continue;

		size = sizeof(struct vma_args) + vml_array[i].nr * sizeof(vma_entry_t);
		BUG_ON(size > PARASITE_ARG_SIZE);

		args = compel_parasite_args(ctl_arr[i], struct vma_args);
		args->nr_vmas = vml_array[i].nr;

		j = 0;
		list_for_each_entry(vma, &vml_array[i].h, list)
			args->e[j++] = vma->e;

		if (compel_rpc_call_sync(PARASITE_CMD_REPLACE_VMAS, ctl_arr[i]))
			pr_err("Can't run parasite command %d\n", PARASITE_CMD_REPLACE_VMAS);
	}
}

static void fill_file_lock(struct file_lock_args **args_arr)
{
	struct file_lock *fl;
	struct file_lock_args *args;
	file_lock_t *flt;
	unsigned int cmd;
	int i, j;

	list_for_each_entry(fl, &file_lock_list, list) {
		if (!(fl->flag & (FL_FLOCK | FL_POSIX)))
			continue;

		i = fl->d->pid_idx;
		args = args_arr[i];
		j = args->nr_flocks;
		flt = &args->f[j];
		flt->fd = fl->fd;

		if (fl->flag & FL_FLOCK) {
			pr_info("(flock)flag: %d, type: %d, cmd: %d, pid: %d, fd: %d\n", fl->flag, fl->type, cmd,
				fl->pid, fl->fd);


			flt->lock_type = FLOCK_LOCK;
			flt->flock_cmd = fl->flock_cmd;

		} else if (fl->flag & FL_POSIX) {
			pr_info("(posix)flag: %d, type: %d, pid: %d, fd: %d, "
				"start: %8llx, len: %8x \n",
				fl->flag, fl->type, fl->pid, fl->fd, fl->start, fl->len, getpid());

			flt->lock_type = POSIX_LOCK;
			flt->pl.l_whence = SEEK_SET;
			flt->pl.l_start = fl->start;
			flt->pl.l_len = fl->len;
			flt->pl.l_pid = fl->pid;
			flt->pl.l_type = fl->type;
		}

		args->nr_flocks++;
	}
}

static void fix_file_lock(void)
{
	struct file_lock_args **args_arr;
	int p;
	int i = -1;

	args_arr = malloc(nr_pids * sizeof(void *));

	for_each_pid(p) {
		if (++i == 0)
			continue;
		args_arr[i] = compel_parasite_args(ctl_arr[i], struct file_lock_args);
		args_arr[i]->nr_flocks = 0;
	}

	fill_file_lock(args_arr);

	i = -1;
	for_each_pid(p) {
		/* skip init process of template container */
		if ( ++i == 0 )
			continue;

		if (compel_rpc_call_sync(PARASITE_CMD_FILE_LOCK, ctl_arr[i]))
			pr_err("fix file lock failed\n");
	}
}

int do_fork(int tpid, int dst_ppid)
{
	struct timeval timestamp[2];
	int index = 0;
	int p;
	int i = -1;

	logtime();
	init_dst_ppid_data(dst_ppid);
	add_pid_pair_hash(tpid, 1);

#ifndef PERF_TEST
	/* setup log for libsoccr */
	libsoccr_set_log(10, print_soccr_vmsg);
#endif
	copy_tmpfs();
	rebuild_fds();
	open_mappings();

	for_each_pid(p) {
		int cwd_count;
		int root_count;
		int parent;
		int child_pid;

		i++;
		// don't clone the template container init process
		if (p == tpid)
			continue;

		prepare_task_fs(p, i, &cwd_count, &root_count);
		parent = get_peer_pid(get_ppid(p));
		child_pid = fork_one_process(ctl_arr[i], parent);
		add_pid_pair_hash(p, child_pid);
		cleanup_task_fs(p, i, cwd_count, root_count);
	}

	replace_fds();
	fix_mappings();
	fix_file_lock();
	close_rebuild_fds();
	logtime();
	show_time_traces("do_fork", timestamp, index);

	return 0;
}

void post_fork(int dst_ppid)
{
	struct timeval timestamp[2];
	int index = 0;

	logtime();
	eventpoll_retore_tfd();
	finish_fork(dst_ppid);
	logtime();
	show_time_traces("post_fork", timestamp, index);
}
