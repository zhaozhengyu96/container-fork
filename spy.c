#include "cmd.h"
#include <errno.h>
#include <stdio.h>
#include <unistd.h>
#include <string.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <sys/ptrace.h>
#include <linux/ptrace.h>
#include <signal.h>
#include <pthread.h>

#include <compel/log.h>
#include <compel/infect-rpc.h>
#include <compel/infect-util.h>
#include <compel/cmd.h>

#include "criu/include/common/err.h"
#include "pie/parasite.h"
#include "sockets.h"
#include "pstree.h"
#include "memory.h"
#include "pr.h"
#include "files.h"
#include "spy.h"
#include "common/bug.h"
#include "common/compiler.h"
#include "criu/soccr/soccr.h"
#include "common/xmalloc.h"
#include "file-lock.h"
#include "util.h"
#include "fault-injection.h"
#include "thread-pool.h"

#define PAIR_PID_HASH_SIZE 127
#define PARASITE_ARG_SIZE  (64 * PARASITE_ARG_SIZE_MIN)

struct udata udat;
struct tsock_channel *tsock_ch;
static struct hlist_head pid_pair_hash[PAIR_PID_HASH_SIZE];

static int init_dst_ppid_data(int dst_ppid)
{
	udat.ns_root_fd = get_root_fd(dst_ppid);
	if (udat.ns_root_fd < 0)
		return -1;

	udat.netns_fd = get_netns_fd(dst_ppid);
	if (udat.netns_fd < 0)
		return -1;

	return 0;
}

int init_tpid_data(int tpid)
{
	udat.tpid_netns_fd = get_netns_fd(tpid);
	if (udat.tpid_netns_fd == -1) {
		pr_err("init tpid_netns_fd failed\n");
		return -1;
	}

	udat.tpid_ns_root_fd = get_root_fd(tpid);
	if (udat.tpid_ns_root_fd == -1) {
		pr_err("init tpid_ns_root_fd failed\n");
		return -1;
	}

	udat.host_netns_fd = get_netns_fd(getpid());
	if (udat.host_netns_fd == -1) {
		pr_err("init host_netns_fd failed\n");
		return -1;
	}

	return 0;
}

static void init_pid_pair_hash(void)
{
	int i;

	for (i = 0; i < PAIR_PID_HASH_SIZE; i++)
		INIT_HLIST_HEAD(&pid_pair_hash[i]);
}

/* Used to store parasite_ctl */
struct parasite_ctl **ctl_arr;

static struct parasite_ctl *do_infection(int tpid)
{
	struct parasite_ctl *ctl;
	struct infect_ctx *ictx;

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

extern int tpid;
int init_template_process(int pid_idx)
{
	int ret, tsock;
	int fds[2];
	struct init_args *args;
	struct vma_area *vma;
	injectfd_t *ifd;
	dontfork_vma_t *dvma;
	int src_nspid = tpid;
	int nr;

	/* host root fd */
	fds[0] = get_root_fd(getpid());
	if (fds[0] < 0) {
		pr_err("get root fd of host failed\n");
		return -1;
	}

	/*
	 * Get mntns root fd fo template container. Don't use tpid,
	 * for it may chroot!
	 */
	fds[1] = get_root_fd(src_nspid);
	if (fds[1] < 0) {
		pr_err("get root fd of template process failed\n");
		return -1;
	}

	args = compel_parasite_args(ctl_arr[pid_idx], *args);
	strncpy(args->cwd, fs_array[pid_idx].cwd + 1, FS_MAX_LEN - 1);
	strncpy(args->root, fs_array[pid_idx].root + 1, FS_MAX_LEN - 1);

	/* fill pending signals */
	args->pnd_sigs_off = sizeof(struct init_args);
	compel_copy_sigpnd(ctl_arr[pid_idx], ADDR_ADD(args, args->pnd_sigs_off),
			   &args->nr_private, &args->nr_shared);

	/* fill vma related args */
	args->nr_fds = vml_array[pid_idx].nr_memfd;
	args->injectfd_off = sizeof(siginfo_t) * (args->nr_private + args->nr_shared) +
		args->pnd_sigs_off;
	args->nr_dontfork_vmas = vml_array[pid_idx].nr_dontfork_vmas;
	args->dontfork_vmas_off = sizeof(injectfd_t) * args->nr_fds + args->injectfd_off;
	BUG_ON(sizeof(dontfork_vma_t) * args->nr_dontfork_vmas + args->dontfork_vmas_off  > PARASITE_ARG_SIZE);

	ifd = ADDR_ADD(args, args->injectfd_off);
	nr = 0;
	list_for_each_entry(vma, &vml_array[pid_idx].h, list) {
		if (vma->e.status & VMA_AREA_MEMFD) {
			sprintf(ifd[nr].path, "/proc/self/map_files/%lx-%lx",
				vma->e.start, vma->e.end);
			ifd[nr].flags = vma->e.fdflags;
			nr++;
		}
	}
	BUG_ON(nr != vml_array[pid_idx].nr_memfd);

	dvma = ADDR_ADD(args, args->dontfork_vmas_off);
	nr = 0;
	list_for_each_entry(vma, &vml_array[pid_idx].dontfork, dontfork_list) {
		dvma[nr].start = vma->e.start;
		dvma[nr].len = vma->e.end - vma->e.start;
		nr++;
	}
	BUG_ON(nr != vml_array[pid_idx].nr_dontfork_vmas);

	/* setup fault injection strategy */
	args->fi_strategy = fi_strategy;
	ret = compel_rpc_call(PARASITE_CMD_INIT, ctl_arr[pid_idx]);
	if (ret) {
		pr_err("Parasite failed to init victim process\n");
		return ret;
	}

	tsock = compel_rpc_sock(ctl_arr[pid_idx]);
	ret = send_fds(tsock, NULL, 0, fds, 2, NULL, 0);
	if (ret) {
		pr_err("Can't send host root fd to socket\n");
		return ret;
	}

	ret = compel_rpc_sync(PARASITE_CMD_INIT, ctl_arr[pid_idx]);
	if (ret) {
		pr_err("Can't sync rpc of PARASITE_CMD_INIT\n");
		return ret;
	}

	nr = 0;
	list_for_each_entry(vma, &vml_array[pid_idx].h, list) {
		if (vma->e.status & VMA_AREA_MEMFD)
			vma->e.fd = ifd[nr++].rfd;
	}
	BUG_ON(nr != vml_array[pid_idx].nr_memfd);

	close(fds[0]);
	close(fds[1]);

	return 0;
}

/*
 * call by main process
 */
static int fork_one_process(int dst_nspid, int pid_idx)
{
	int new_tsock;
	struct fork_args *args;
	struct parasite_ctl *ctl = ctl_arr[pid_idx];
	struct tsock_channel *tc = &tsock_ch[pid_idx];

	args = compel_parasite_args(ctl, *args);
	args->dst_nspid = dst_nspid;
	args->saddr = tc->saddr;
	args->memfd = tc->memfd;
	args->sk_len = tc->sk_len;
	/* parasite rely on /proc/<main-pid>/fd/<memfd> */
	args->spy_pid = getpid();
	args->args_size = compel_get_args_size(ctl);
	if (compel_rpc_call_sync(PARASITE_CMD_FORK, ctl)) {
		pr_err("Can't run parasite command %d\n", PARASITE_CMD_FORK);
		exit(-ERR_FORK_CHILD);
	}

	/* build new tsock */
	new_tsock = accept(tc->sk, NULL, 0);
	if (new_tsock < 0) {
		pr_err("Can't accept connection to child transport socket");
		exit(-ERR_FORK_CHILD);
	}

	tc->tsock = new_tsock;

	return args->child_pid;
}

/*
 * call by main process
 */
static int prepare_tsock_channel(int dst_nspid, int pid_idx)
{
	int netns;
	int sk, sk_len;
	int memfd;
	struct sockaddr_un *saddr;
	struct parasite_ctl *ctl = ctl_arr[pid_idx];
	struct tsock_channel *tc = &tsock_ch[pid_idx];

	netns = get_netns_fd(dst_nspid);
	if (switch_netns(netns)) {
		pr_err("Fail to switch to netns of target container\n");
		exit(-ERR_FORK_CHILD);
	}

	/* create new socket in netns of target container */
	sk = socket(PF_UNIX, SOCK_SEQPACKET, 0);
	if (sk < 0) {
		pr_err("Fail to create socket in child netns\n");
		exit(-ERR_FORK_CHILD);
	}

	if (switch_netns(udat.host_netns_fd)) {
		pr_err("Fail to switch to host netns\n");
		exit(-ERR_FORK_CHILD);
	}

	saddr = &tc->saddr;
	saddr->sun_family = AF_UNIX;
	snprintf(saddr->sun_path, UNIX_PATH_MAX, "X/child-tsock-%d", pid_idx);
	sk_len = SUN_LEN(saddr) + 1;
	/* using abstract unix socket to bypass mntns */
	*saddr->sun_path = '\0';

	if (bind(sk, (struct sockaddr *)saddr, sk_len) < 0) {
		pr_err("Can't bind child transport socket\n");
		exit(-ERR_FORK_CHILD);
	}

	if (listen(sk, 1)) {
		pr_err("Can't listen on child transport socket\n");
		exit(-ERR_FORK_CHILD);
	}

	/* prepare for memfd to isolate parasite args area */
	memfd = memfd_create("args-area", MFD_ALLOW_SEALING);
	if (memfd < 0) {
		pr_err("Fail to create memfd to isolate parasite args area\n");
		exit(-ERR_FORK_CHILD);
	}

	if (ftruncate(memfd, compel_get_args_size(ctl)) < 0) {
		pr_err("Fail to resize memfd, ret = %d\n", errno);
		exit(-ERR_FORK_CHILD);
	}

	tc->sk = sk;
	tc->sk_len = sk_len;
	tc->memfd = memfd;

	return 0;
}

/*
 * call by worker process
 */
static int isolate_tsock_channel(int pid_idx)
{
	int old_tsock, new_tsock;
	int memfd;
	int size;
	void *args;

	new_tsock = tsock_ch[pid_idx].tsock;
	memfd = tsock_ch[pid_idx].memfd;

	/* isolate tsock */
	old_tsock = compel_rpc_sock(ctl_arr[pid_idx]);
	close(old_tsock);
	dup2(new_tsock, old_tsock);

	/* isolate args area of parasite */
	args = compel_parasite_args(ctl_arr[pid_idx], *args);
	size = compel_get_args_size(ctl_arr[pid_idx]);
	munmap(args, size);
	args = mmap(args, size, PROT_WRITE | PROT_READ, MAP_SHARED, memfd, 0);
	if (args == MAP_FAILED) {
		pr_err("Remapping new parasite args area fail\n");
		return -1;
	}

	close(new_tsock);
	close(memfd);

	return 0;
}

void close_tsock_channel(void)
{
	int p, i;

	for_each_pid_no_first(p, i) {
		close(tsock_ch[i].sk);
		close(tsock_ch[i].tsock);
		close(tsock_ch[i].memfd);
	}
}

void *fork_child(void *arg)
{
	struct thread_arg *ta = arg;
	int dst_nspid = ta->dst_nspid;
	int i = ta->pid_idx;

	prepare_tsock_channel(dst_nspid, i);
	*(ta->child_vpid) = fork_one_process(dst_nspid, i);
	op_wake(ta->sync);

	return NULL;
}

int fork_children(int dst_nspid, int *child_vpids)
{
	int p, i;
	struct thread_arg *args;
	futex_t sync;
	int index = 0;
	struct timeval timestamp[2];

	logtime();

	futex_set(&sync, tmpl_ctx.nr_pids - 1);
	args = xmalloc(sizeof(*args) * tmpl_ctx.nr_pids);
	if (!args) {
		pr_err("malloc args failed.\n");
		return -1;
	}

	for_each_pid_no_first(p, i) {
		pthread_t th;

		args[i].dst_nspid = dst_nspid;
		args[i].pid_idx = i;
		args[i].child_vpid = &child_vpids[i];
		args[i].sync = &sync;
		pthread_create(&th, NULL, fork_child, &args[i]);
	}

	/* wait all thread finish */
	op_wait(&sync);

	if (fault_injected(FI_FORK_CHILD)) {
		pr_err("fault: fork child failure!\n");
		exit(-ERR_FORK_CHILD);
	}

	logtime();
	show_time_traces("fork_children", timestamp, index);
	return 0;
}

static int attach_container(struct parasite_ctl *ctl, int dst_nspid)
{
	struct attach_args *args;

	args = compel_parasite_args(ctl, *args);
	args->dst_nspid = dst_nspid;

	if (compel_rpc_call_sync(PARASITE_CMD_ATTACH, ctl)) {
		pr_err("Can't run parasite command %d\n", PARASITE_CMD_ATTACH);
		return -1;
	}

	return 0;
}

int resume_task(int pid_idx)
{
	int state = COMPEL_TASK_ALIVE;
	int pid = get_pid_by_idx(pid_idx);
	struct parasite_ctl *ctl = ctl_arr[pid_idx];

	if (compel_cure(ctl)) {
		pr_err("Can't cure victim %d\n", pid);
		return -1;
	}

	if (compel_resume_task(pid, state, state)) {
		pr_err("Can't unseize task %d\n", pid);
		return -1;
	}

	return 0;
}

/* This function will modify ctl_arr, so its caller must be worker process!! */
static int resume_one_child(int pid, int pid_idx)
{
	struct parasite_ctl *ctl = ctl_arr[pid_idx];
	int state = COMPEL_TASK_ALIVE;

	if (compel_take_over_task(ctl, pid)) {
		pr_err("Can't take over child %d\n", pid);
		return -1;
	}

	if (compel_cure_remote(ctl)) {
		pr_err("Can't cure child %d\n", pid);
		return -1;
	}

	if (compel_resume_task(pid, state, state)) {
		pr_err("Can't unseize child task %d\n", pid);
		return -1;
	}

	return 0;
}

extern int *child_vpids;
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

static void *do_finish_thread(void *arg)
{
	struct thread_arg *ta = arg;
	struct done_args *args;

	args = compel_parasite_args(ctl_arr[ta->pid_idx], *args);
	memcpy(&args->c, ta->c, sizeof(*ta->c));

	if (compel_rpc_call_sync(PARASITE_CMD_DONE, ctl_arr[ta->pid_idx])) {
		pr_err("Can't run parasite command %d\n", PARASITE_CMD_DONE);
		return ERR_PTR(-1);
	}

	return NULL;
}

/*
 * Noitfy template process that child process has finished post_fork
 * stage.
 */
static int finish_fork(int dst_ppid)
{
	int p, i;
	int ret = 0;
	capability_t c;
	pthread_t *th;
	struct thread_arg *args;
	void *status;

	th = xmalloc(sizeof(*th) * tmpl_ctx.nr_pids);
	if (!th) {
		pr_err("malloc th failed.\n");
		return -1;
	}

	args = xmalloc(sizeof(*args) * tmpl_ctx.nr_pids);
	if (!args) {
		pr_err("malloc args failed.\n");
		ret = -1;
		goto err_args;
	}

	parse_capability(dst_ppid, &c);

	for_each_pid_no_first(p, i) {
		args[i].pid_idx = i;
		args[i].c = &c;
		if (pthread_create(&th[i], NULL, &do_finish_thread, &args[i])) {
			pr_err("create do_finish_thread failed\n");
			return -1;
		}
	}

	for_each_pid_no_first(p, i) {
		if (pthread_join(th[i], &status) || PTR_ERR(status)) {
			pr_err("execute do_finish_thread failed\n");
			return -1;
		}
		pr_debug("finish_fork thread %d finished\n", i);
	}

	xfree(args);
err_args:
	xfree(th);
	return ret;
}

static void alarm_handler(int signo)
{
	/* A curren syscall will be exited with EINTR */
	pr_err("FATAL: Unable to interrupt the current task\n");
	BUG();
}

int setup_alarm_handler(void)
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

int stop_one_task(int tpid)
{
	struct pid_info *pi;
	int status;
	int state;
	int ret;
	int t;

	for_each_thread(pi, tpid, t) {
		if (t == tpid)
			continue;
		/* when the TRACER died, the task will resume automatically */
		if (compel_interrupt_task(t) != 0) {
			pr_err("Can't interrupt thread:%d\n", t);
			return -1;
		}
	}

	for_each_thread(pi, tpid, t) {
		if (t == tpid)
			continue;
		ret = wait4(t, &status, __WALL, NULL);
		if (ret < 0) {
			pr_err("Unable to stop thread %d\n", t);
			return -1;
		}
	}

	/*
	 * wait4() may hang for some reason. Enable timer and fire SIGALRM
	 * if timeout reached. SIGALRM handler will do  the necessary
	 * cleanups and terminate current process.
	 */
	state = compel_stop_task(tpid);
	if (state < 0) {
		pr_err("Can't stop task %d\n", tpid);
		return -1;
	}

	return 0;
}

int infect_one_task(int pid_idx)
{
	ctl_arr[pid_idx] = do_infection(get_pid_by_idx(pid_idx));
	if (!ctl_arr[pid_idx]) {
		pr_err("Can't prepare parasite_ctl for pid_idx:%d\n", pid_idx);
		return -1;
	}

	return 0;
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
	fds->fds[j] = new_fd;
	fds->nr_fds++;
}

static int replace_fds(int pid_idx)
{
	struct fd_desc *d;
	struct fd_info *f;
	struct replace_args *args;
	struct fd_array *fd_arr;
	int ret, tsock;
	int size;
	int i = pid_idx;

	size = sizeof(struct replace_args) + udat.nr_fds[i] * sizeof(int);
	BUG_ON(size > PARASITE_ARG_SIZE);

	args = compel_parasite_args(ctl_arr[i], struct replace_args);
	args->nr_fds = 0;
	fd_arr = xmalloc(sizeof(int) + udat.nr_fds[i] * sizeof(int));
	if (!fd_arr) {
		pr_err("malloc fd_arr failed.\n");
		return -1;
	}
	fd_arr->nr_fds = 0;

	for_each_fd_desc(d) {
		/* pidfd is re-created in parasite, and tty is not isolated */
		if (!d->ops || !d->ops->open)
			continue;

		if (d->pid_idx == pid_idx)
			prepare_fds(args, fd_arr, d->fd, d->rebuild_fd);

		hlist_for_each_entry(f, &d->shared_list, node) {
			if (f->pid_idx != pid_idx)
				continue;
			prepare_fds(args, fd_arr, f->fd, d->rebuild_fd);
		}
	}
	BUG_ON(args->nr_fds > udat.nr_fds[i]);

	ret = compel_rpc_call(PARASITE_CMD_REPLACE_FDS, ctl_arr[i]);
	if (ret) {
		pr_err("Parasite failed to replace descriptors\n");
		xfree(fd_arr);
		return ret;
	}

	tsock = compel_rpc_sock(ctl_arr[i]);
	ret = send_fds(tsock, NULL, 0, fd_arr->fds, fd_arr->nr_fds, NULL, 0);
	if (ret) {
		pr_err("Can't send FDs to socket\n");
		return ret;
	}

	ret |= compel_rpc_sync(PARASITE_CMD_REPLACE_FDS, ctl_arr[i]);

	xfree(fd_arr);
	return ret;
}

static int epoll_restore_tfd(int pid_idx)
{
	struct fd_desc *d;
	struct eventpoll_info *info;
	struct epoll_args *args;
	epoll_info_t *ei;
	int i = 0;
	int offset = 0;
	int size = 0;
	int total_size = 0;

	args = compel_parasite_args(ctl_arr[pid_idx], *args);
	hlist_for_each_entry(d, &epoll_list, node) {
		if (d->pid_idx != pid_idx)
			continue;

		info = container_of(d, struct eventpoll_info, d);
		ei = &args->epoll[i];
		ei->epoll_fd = d->fd;
		ei->nr_tfd = info->nr_tfd;
		ei->offset = offset;

		size = info->nr_tfd * sizeof(struct tfd_entry);
		memcpy(args->e + offset, info->e, size);
		offset += info->nr_tfd;
		total_size += size;
		i++;
	}

	args->nr_epoll = i;
	BUG_ON(i > 64 || sizeof(*args) + total_size > PARASITE_ARG_SIZE);

	if (compel_rpc_call_sync(PARASITE_CMD_FIX_EPOLL, ctl_arr[pid_idx])) {
		pr_err("Can't run parasite command %d\n", PARASITE_CMD_FIX_EPOLL);
		return -1;
	}

	return 0;
}

static void print_soccr_vmsg(unsigned int lvl, const char *fmt, ...)
{
	va_list args;

	va_start(args, fmt);
	__print_with_level(lvl, "\tSOCCR%u: ", lvl);
	vprint_with_level(lvl, fmt, args);
	va_end(args);
}

static int fix_mappings(int pid_idx, int dst_nspid)
{
	struct vma_args *args;
	struct vma_area *vma;
	unsigned long size;
	int i = pid_idx;
	int j = 0;

	if (vml_array[i].nr == 0)
		return 0;

	size = sizeof(struct vma_args) + vml_array[i].nr * sizeof(vma_entry_t);
	BUG_ON(size > PARASITE_ARG_SIZE);

	args = compel_parasite_args(ctl_arr[i], struct vma_args);
	args->nr_vmas = vml_array[i].nr;
	args->dst_nspid = dst_nspid;
	list_for_each_entry(vma, &vml_array[i].h, list)
		args->e[j++] = vma->e;

	if (compel_rpc_call_sync(PARASITE_CMD_REPLACE_VMAS, ctl_arr[i])) {
		pr_err("Can't run parasite command %d\n", PARASITE_CMD_REPLACE_VMAS);
		return -1;
	}

	return 0;
}

static void fill_file_lock(struct file_lock_args *args, int pid_idx)
{
	struct file_lock *fl;
	file_lock_t *flt;
	unsigned int cmd;
	struct stat st;
	struct reg_file_info *rfi;
	int j;

	list_for_each_entry(fl, &file_lock_list, list) {
		if (!(fl->flag & (FL_FLOCK | FL_POSIX | FL_LEASE)))
			continue;
		if (fl->d->pid_idx != pid_idx)
			continue;

		j = args->nr_flocks;
		flt = &args->f[j];
		flt->fd = fl->fd;

		if (fl->flag & FL_FLOCK) {
			pr_debug("(flock)flag: %d, type: %d, cmd: %d, pid: %d, fd: %d\n",
				 fl->flag, fl->type, cmd, fl->pid, fl->fd);

			flt->lock_type = FLOCK_LOCK;
			flt->flock_cmd = fl->flock_cmd;

		} else if (fl->flag & FL_POSIX) {
			pr_debug("(posix)flag: %d, type: %d, pid: %d, fd: %d, "
				 "start: %8llx, len: %8x \n",
				 fl->flag, fl->type, fl->pid, fl->fd, fl->start, fl->len, getpid());

			flt->lock_type = POSIX_LOCK;
			flt->pl.l_whence = SEEK_SET;
			flt->pl.l_start = fl->start;
			flt->pl.l_len = fl->len;
			flt->pl.l_pid = fl->pid;
			flt->pl.l_type = fl->type;
		} else if (fl->flag & FL_LEASE) {
			pr_debug("(lease)flag: %d, type: %d, pid: %d, fd: %d, "
				 "start: %8llx, len: %8x \n",
				 fl->flag, fl->type, fl->pid, fl->fd, fl->start, fl->len);

			if (fstat(fl->d->rebuild_fd, &st))
				pr_perror("Can't get file stat (%i)", fl->fd);

			rfi = container_of(fl->d, struct reg_file_info, d);
			flt->lease.path[0] = '/';
			strcpy(flt->lease.path + 1, rfi->path);

			flt->lock_type = LEASE_LOCK;
			flt->lease.type = fl->type;
			flt->lease.uid = st.st_uid;
		}

		args->nr_flocks++;
	}
}

static int fix_file_lock(int pid_idx)
{
	struct file_lock_args *args;
	int size;

	args = compel_parasite_args(ctl_arr[pid_idx], *args);
	args->nr_flocks = 0;
	fill_file_lock(args, pid_idx);

	size = sizeof(struct file_lock_args) + args->nr_flocks * sizeof(file_lock_t);
	BUG_ON(size > PARASITE_ARG_SIZE);

	if (compel_rpc_call_sync(PARASITE_CMD_FILE_LOCK, ctl_arr[pid_idx])) {
		pr_err("Can't run parasite command %d\n", PARASITE_CMD_FILE_LOCK);
		return -1;
	}

	return 0;
}

static int reparent(void)
{
	int p, i;
	struct reparent_args *args;
	struct pid_info *ppid_info;

	for_each_pid_no_first(p, i) {
		args = compel_parasite_args(ctl_arr[i], *args);
		/*
		 * The newly forked process keeps the same pid value with parent,
		 * so we can find parent vpid from pstree.
		 */
		ppid_info = get_pid_info(get_ppid(p));
		args->dst_ppid = ppid_info->vpid;

		if (compel_rpc_call_sync(PARASITE_CMD_REPARENT, ctl_arr[i])) {
			pr_err("Can't run parasite command %d\n", PARASITE_CMD_REPARENT);
			return -1;
		}
	}

	return 0;
}

static void *isolate_thread(void *arg)
{
	struct thread_arg *ta = arg;
	int cwd_count;
	int root_count;
	int p, i;

	i = ta->pid_idx;

	/* using new tsock to talk with the child of template process */
	if (isolate_tsock_channel(i)) {
		pr_err("isolate tsock channel failed\n");
		return ERR_PTR(-1);
	}

	if (prepare_task_fs(i, &cwd_count, &root_count)) {
		pr_err("prepare task fs failed\n");
		return ERR_PTR(-1);
	}

	if (attach_container(ctl_arr[i], ta->dst_nspid)) {
		pr_err("attach container failed\n");
		return ERR_PTR(-1);
	}

	cleanup_task_fs(i, cwd_count, root_count);

	if (replace_fds(i)) {
		pr_err("replace_fds failed\n");
		return ERR_PTR(-1);
	}

	if (fix_mappings(i, ta->dst_nspid)) {
		pr_err("fix mappings failed\n");
		return ERR_PTR(-1);
	}

	if (fix_file_lock(i)) {
		pr_err("fix file lock failed\n");
		return ERR_PTR(-1);
	}

	if (rebuild_pidfd(i)) {
		pr_err("rebuild_pidfd failed\n");
		return ERR_PTR(-1);
	}

	if (rebuild_fown(i)) {
		pr_err("rebuild_fown failed\n");
		return ERR_PTR(-1);
	}

	if (epoll_restore_tfd(i)) {
		pr_err("epoll restore tfd failed\n");
		return ERR_PTR(-1);
	}

	return NULL;
}

static int isolate_in_parallel(int dst_nspid)
{
	int p, i;
	pthread_t *th;
	struct thread_arg *args;
	void *status;

	th = xmalloc(sizeof(*th) * tmpl_ctx.nr_pids);
	if (!th) {
		pr_err("malloc th failed.\n");
		return -1;
	}

	args = xmalloc(sizeof(*args) * tmpl_ctx.nr_pids);
	if (!args) {
		pr_err("malloc args failed.\n");
		return -1;
	}

	for_each_pid_no_first(p, i) {
		args[i].pid_idx = i;
		args[i].dst_nspid = dst_nspid;
		if (pthread_create(&th[i], NULL, &isolate_thread, &args[i])) {
			pr_err("create isolate_thread failed");
			return -1;
		}
	}

	for_each_pid_no_first(p, i) {
		if (pthread_join(th[i], &status) || PTR_ERR(status)) {
			pr_err("execute isolate_thread %i failed\n", i);
			return -1;
		}
		pr_debug("isolate thread %d finished\n", i);
	}

	xfree(args);
	xfree(th);
	return 0;
}

int isolate_tasks(int dst_ppid)
{
	struct timeval timestamp[2];
	int index = 0;

	logtime();
	if (init_dst_ppid_data(dst_ppid)) {
		pr_err("init dst ppid data error\n");
		exit(-ERR_WORKER);
	}

	if (find_container_ip()) {
		pr_err("find container ip error\n");
		exit(-ERR_WORKER);
	}

	/* setup log for libsoccr */
	libsoccr_set_log(get_log_level(), print_soccr_vmsg);
	if (copy_tmpfs()) {
		pr_err("copy tempfs error\n");
		exit(-ERR_WORKER);
	}

	if (prepare_remaps()) {
		pr_err("prepare_remaps error\n");
		exit(-ERR_WORKER);
	}

	if (rebuild_fds()) {
		pr_err("rebuild fds error\n");
		exit(-ERR_WORKER);
	}

	if (try_clean_remaps()) {
		pr_err("try_clean_remaps error\n");
		exit(-ERR_WORKER);
	}

	if (isolate_in_parallel(dst_ppid)) {
		pr_err("isolate in parallel error\n");
		exit(-ERR_WORKER);
	}

	if (reparent()) {
		pr_err("reparent error\n");
		exit(-ERR_WORKER);
	}

	close_rebuild_fds();

	if (finish_fork(dst_ppid)) {
		pr_err("finish_fork error\n");
		exit(-ERR_WORKER);
	}

	if (resume_child_tasks(dst_ppid)) {
		pr_err("resume_child_tasks error\n");
		exit(-ERR_WORKER);
	}

	logtime();
	show_time_traces("isolate_tasks", timestamp, index);

	return 0;
}
