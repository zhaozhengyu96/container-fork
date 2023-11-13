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
#include <sys/capability.h>
#include <sys/prctl.h>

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
#include "prctl.h"

#define PAIR_PID_HASH_SIZE 127

struct udata udat;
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

static int dump_signal_queue(int pid_idx, bool group)
{
#define SI_BATCH 32
	struct ptrace_peeksiginfo_args arg;
	int tid = get_pid_by_idx(pid_idx);
	siginfo_t *queue = NULL;
	int nr = 0;
	int ret;

	pr_debug("Dump %s signals of %d\n", group ? "shared" : "private", tid);

	arg.nr = SI_BATCH;
	arg.off = 0;
	arg.flags = 0;
	if (group)
		arg.flags |= PTRACE_PEEKSIGINFO_SHARED;

	while (1) {
		siginfo_t si[SI_BATCH];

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
			return -1;
		}

		if (xrealloc_safe(&queue, (nr + ret) * sizeof(siginfo_t)))
			return -1;

		memcpy((queue + nr), si, ret * sizeof(siginfo_t));
		arg.off += ret;
		nr += ret;
	}

	if (!group) {
		udat.pnd_si[pid_idx].nr_priv = nr;
		udat.pnd_si[pid_idx].priv_si = queue;
	} else {
		udat.pnd_si[pid_idx].nr_shared = nr;
		udat.pnd_si[pid_idx].shared_si = queue;
	}

	return 0;
}

int dump_pending_signals(int pid_idx)
{
	if (dump_signal_queue(pid_idx, false))
		return -1;

	return dump_signal_queue(pid_idx, true);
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

static int fill_dontfork_vmas(struct init_args *args, struct sma *sma, int pid_idx)
{
	struct vm_area_list *vml;
	struct vma_area *vma;
	range_t *dvma;
	int nr = 0;

	vml = &vml_array[pid_idx];
	if (!vml->nr_dvmas) {
		args->dvma_fptr.nr = 0;
		return 0;
	}

	dvma = alloc_fptr(sma, &args->dvma_fptr, sizeof(*dvma), vml->nr_dvmas);
	if (!dvma) {
		pr_err("No space for MADV_DONTFORK vma\n");
		return -1;
	}

	list_for_each_entry(vma, &vml->dontfork, dontfork_list) {
		dvma[nr].start = vma->e.start;
		dvma[nr].len = vma->e.end - vma->e.start;
		nr++;
	}

	return 0;
}

static void get_injected_fds(struct init_args *args, int pid_idx)
{
	struct vma_area *vma;
	injectfd_t *ifd;
	int nr = 0;

	ifd = fptr_to_ptr(&args->ifd_fptr, fptr_base(args));
	list_for_each_entry(vma, &vml_array[pid_idx].h, list) {
		if (vma->e.status & VMA_AREA_MEMFD)
			vma->e.fd = ifd[nr++].rfd;
	}
}

static int fill_injected_fds(struct init_args *args, struct sma *sma, int pid_idx)
{
	struct vm_area_list *vml;
	struct vma_area *vma;
	injectfd_t *ifd;
	int nr = 0;

	vml = &vml_array[pid_idx];
	if (!vml->nr_memfd) {
		args->ifd_fptr.nr = 0;
		return 0;
	}

	ifd = alloc_fptr(sma, &args->ifd_fptr, sizeof(*ifd), vml->nr_memfd);
	if (!ifd) {
		pr_err("No space for injectfd\n");
		return -1;
	}

	list_for_each_entry(vma, &vml->h, list) {
		if (vma->e.status & VMA_AREA_MEMFD) {
			sprintf(ifd[nr].path, "/proc/self/map_files/%lx-%lx",
				vma->e.start, vma->e.end);
			ifd[nr].flags = vma->e.fdflags;
			nr++;
		}
	}

	return 0;
}

static int fill_pnd_sigs(struct init_args *args, struct sma *sma, int pid_idx)
{
	struct pnd_siginfo_t *pnd_si = &udat.pnd_si[pid_idx];
	siginfo_t *si;

	if (pnd_si->nr_priv) {
		si = alloc_fptr(sma, &args->priv_si_fptr, sizeof(*si),
				pnd_si->nr_priv);
		if (!si) {
			pr_err("No space for private pending signals\n");
			return -1;
		}

		memcpy(si, pnd_si->priv_si, sizeof(*si) * pnd_si->nr_priv);
	} else {
		args->priv_si_fptr.nr = 0;
	}

	if (pnd_si->nr_shared) {
		si = alloc_fptr(sma, &args->shrd_si_fptr, sizeof(*si),
				pnd_si->nr_shared);
		if (!si) {
			pr_err("No space for shared pending signals\n");
			return -1;
		}

		memcpy(si, pnd_si->shared_si, sizeof(*si) * pnd_si->nr_shared);
	} else {
		args->shrd_si_fptr.nr = 0;;
	}

	return 0;
}

int init_template_process(int pid_idx)
{
	int ret, tsock;
	int fds[2];
	struct init_args *args;
	struct sma sma;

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
	fds[1] = get_root_fd(udat.src_nspid);
	if (fds[1] < 0) {
		pr_err("get root fd of template process failed\n");
		return -1;
	}

	args = compel_parasite_args(ctl_arr[pid_idx], *args);
	smalloc_init(&sma, fptr_base(arg), PARASITE_ARG_SIZE - sizeof(*args),
		     SMALOOC_NOFREE);
	/* setup fault injection strategy */
	args->fi_strategy = fi_strategy;
	args->nr_thread = get_thread_nr(get_pid_by_idx(pid_idx));
	strncpy(args->cwd, fs_array[pid_idx].cwd + 1, PATH_MAX - 1);
	strncpy(args->root, fs_array[pid_idx].root + 1, PATH_MAX - 1);

	if (fill_pnd_sigs(args, &sma, pid_idx))
		return -1;

	if (fill_injected_fds(args, &sma, pid_idx))
		return -1;

	if (fill_dontfork_vmas(args, &sma, pid_idx))
		return -1;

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

	get_injected_fds(args, pid_idx);
	close(fds[0]);
	close(fds[1]);

	return 0;
}

/*
 * call by main process
 */
static int prepare_tsock_channel(int dst_nspid, int pid_idx, tsock_channel_t *tc)
{
	int netns;
	int sk, sk_len;
	int memfd;
	struct sockaddr_un *saddr;
	struct parasite_ctl *ctl = ctl_arr[pid_idx];

	netns = get_netns_fd(dst_nspid);
	if (switch_netns(netns)) {
		pr_err("Fail to switch to netns of target container\n");
		return -1;
	}

	/* create new socket in netns of target container */
	sk = socket(PF_UNIX, SOCK_SEQPACKET, 0);
	if (sk < 0) {
		pr_err("Fail to create socket in child netns\n");
		return -1;
	}

	if (switch_netns(udat.host_netns_fd)) {
		pr_err("Fail to switch to host netns\n");
		return -1;
	}

	saddr = &tc->saddr;
	saddr->sun_family = AF_UNIX;
	snprintf(saddr->sun_path, UNIX_PATH_MAX, "X/child-tsock-%d", pid_idx);
	sk_len = SUN_LEN(saddr) + 1;
	/* using abstract unix socket to bypass mntns */
	*saddr->sun_path = '\0';

	if (bind(sk, (struct sockaddr *)saddr, sk_len) < 0) {
		pr_err("Can't bind child transport socket\n");
		return -1;
	}

	if (listen(sk, 1)) {
		pr_err("Can't listen on child transport socket\n");
		return -1;
	}

	/* prepare for memfd to isolate parasite args area */
	memfd = memfd_create("args-area", MFD_ALLOW_SEALING);
	if (memfd < 0) {
		pr_err("Fail to create memfd to isolate parasite args area\n");
		return -1;
	}

	if (ftruncate(memfd, compel_get_args_size(ctl)) < 0) {
		pr_err("Fail to resize memfd, ret = %d\n", errno);
		return -1;
	}

	tc->sk = sk;
	tc->sk_len = sk_len;
	tc->memfd = memfd;

	return 0;
}

/*
 * call by worker process
 */
int isolate_tsock_channel(struct thread_arg *ta)
{
	int pid_idx = ta->pid_idx;
	tsock_channel_t *tc = ta->tc;
	int old_tsock, new_tsock;
	int memfd;
	int size;
	void *args;

	new_tsock = tc->tsock;
	memfd = tc->memfd;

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

void close_tsock_channel(tsock_channel_t tsock_ch[])
{
	int p, i;

	for_each_pid_no_first(p, i) {
		close(tsock_ch[i].sk);
		close(tsock_ch[i].tsock);
		close(tsock_ch[i].memfd);
	}

	xfree(tsock_ch);
}

static void *fork_child(void *arg)
{
	struct thread_arg *ta = arg;
	int dst_nspid = udat.dst_nspid;
	int pid_idx = ta->pid_idx;
	struct parasite_ctl *ctl = ctl_arr[pid_idx];
	tsock_channel_t *tc = ta->tc;
	struct fork_args *args;
	int new_tsock;

	if (prepare_tsock_channel(dst_nspid, pid_idx, tc))
		exit(-ERR_FORK_CHILD);

	/*
	 * The parasite args area is still shared, hold lock to serialize
	 * PARASITE_CMD_FORK.
	 */
	mutex_lock(&udat.m[pid_idx]);
	args = compel_parasite_args(ctl, *args);
	args->dst_nspid = dst_nspid;
	args->saddr = tc->saddr;
	args->memfd = tc->memfd;
	args->sk_len = tc->sk_len;
	/* parasite rely on /proc/<main-pid>/fd/<memfd> */
	args->spy_pid = getpid();
	args->args_size = compel_get_args_size(ctl);
	args->map_addr = compel_get_remote_map(ctl);
	args->text_size = compel_get_text_size(ctl);
	args->data_size = compel_get_data_size(ctl);
	args->local_mapfd = compel_get_local_mapfd(ctl);
	if (compel_rpc_call_sync(PARASITE_CMD_FORK, ctl)) {
		pr_err("Can't run parasite command %d\n", PARASITE_CMD_FORK);
		exit(-ERR_FORK_CHILD);
	}

	mutex_unlock(&udat.m[pid_idx]);

	/* build new tsock */
	new_tsock = accept(tc->sk, NULL, 0);
	if (new_tsock < 0) {
		pr_err("Can't accept connection to child transport socket");
		exit(-ERR_FORK_CHILD);
	}

	tc->tsock = new_tsock;
	op_wake(ta->sync);

	return NULL;
}

/*
 * call by main process
 */
int fork_children(int dst_nspid, tsock_channel_t tsock_ch[])
{
	int p, i;
	struct thread_arg *args;
	futex_t sync;

	logtime_begin();

	futex_set(&sync, tmpl_ctx.nr_pids - 1);
	args = xmalloc(sizeof(*args) * tmpl_ctx.nr_pids);
	if (!args) {
		pr_err("malloc args failed.\n");
		exit(-ERR_FORK_CHILD);
	}

	for_each_pid_no_first(p, i) {
		pthread_t th;

		args[i].pid_idx = i;
		args[i].sync = &sync;
		args[i].tc = &tsock_ch[i];
		pthread_create(&th, NULL, fork_child, &args[i]);
	}

	/* wait all thread finish */
	op_wait(&sync);

	if (fault_injected(FI_FORK_CHILD)) {
		pr_err("fault: fork child failure!\n");
		exit(-ERR_FORK_CHILD);
	}

	logtime_end();
	return 0;
}

int attach_container(int pid_idx)
{
	struct attach_args *args;
	struct parasite_ctl *ctl = ctl_arr[pid_idx];
	int cwd_count;
	int root_count;

	if (prepare_task_fs(pid_idx, &cwd_count, &root_count)) {
		pr_err("prepare task fs failed\n");
		return -1;
	}

	args = compel_parasite_args(ctl, *args);
	args->dst_nspid = udat.dst_nspid;

	if (compel_rpc_call_sync(PARASITE_CMD_ATTACH, ctl)) {
		pr_err("Can't run parasite command %d\n", PARASITE_CMD_ATTACH);
		return -1;
	}

	cleanup_task_fs(pid_idx, cwd_count, root_count);
	return 0;
}

static int save_cap(int pid, capability_t *c)
{
	return parse_capability(pid, c);
}

/*
 * No need to modify the capability configuration,
 * any container can be used as a seed container.
 */
int raise_task_cap(int pid_idx)
{
	struct __user_cap_header_struct cap_header;
	struct __user_cap_data_struct cap_data[PROC_CAP_SIZE];
	__u32 cap_mask;
	int ret, i, pid;

	pid = get_pid_by_idx(pid_idx);
	ret = save_cap(pid, &udat.tmpl_cap[pid_idx]);
	if (ret) {
		pr_err("Fail to save_cap\n");
		return -1;
	}
	cap_header.version = _LINUX_CAPABILITY_VERSION_3;
	/* Give all permissions directly */
	cap_mask = 0xffffffff;
	for (i = 0; i < PROC_CAP_SIZE; i++) {
		cap_data[i].effective = cap_mask;
		cap_data[i].permitted = cap_mask;
		cap_data[i].inheritable = cap_mask;
	}

	/*
	 * capset() requires that the new cap must be a subset of the original,
	 * so add PR_SET_CAPS to support it.
	 */
	ret = prctl(PR_SET_CAPS, (unsigned long)&cap_header, (unsigned long)cap_data, pid, 0);
	if (ret) {
		pr_err("sys_prctl PR_SET_CAPS pid:%d failed, ret = %d, errno = %d\n",
		       pid, ret, errno);
		return -1;
	}

	return 0;
}

int restore_task_cap(int pid_idx)
{
	struct __user_cap_header_struct cap_header;
	struct __user_cap_data_struct cap_data[PROC_CAP_SIZE];
	capability_t *c;
	__u32 cap_mask;
	int ret, i, pid;

	pid = get_pid_by_idx(pid_idx);
	c = &udat.tmpl_cap[pid_idx];
	cap_header.version = _LINUX_CAPABILITY_VERSION_3;
	for (i = 0; i < PROC_CAP_SIZE; i++) {
		cap_data[i].permitted = c->cap_prm[i];
		cap_data[i].effective = c->cap_eff[i];
		cap_data[i].inheritable = c->cap_inh[i];
	}

	/*
	 * capset() requires that the new cap must be a subset of the original,
	 * so add PR_SET_CAPS to support it.
	 */
	ret = prctl(PR_SET_CAPS, (unsigned long)&cap_header, (unsigned long)cap_data, pid, 0);
	if (ret) {
		pr_err("sys_prctl PR_SET_CAPS pid:%d failed, ret = %d, errno = %d\n",
		       pid, ret, errno);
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

	if (restore_task_cap(pid_idx)) {
		pr_err("Fail to restore_task_cap pid: %d\n", pid);
		return -1;
	}

	if (compel_resume_task(pid, state, state)) {
		pr_err("Can't unseize task %d\n", pid);
		return -1;
	}

	return 0;
}

/* This function will modify ctl_arr, so its caller must be worker process!! */
int resume_child_top_half(struct thread_arg *ta)
{
	int pid = ta->child_pid;
	struct parasite_ctl *ctl = ctl_arr[ta->pid_idx];

	if (compel_take_over_task(ctl, pid)) {
		pr_err("Can't take over child %d\n", pid);
		return -1;
	}

	if (compel_cure_remote(ctl)) {
		pr_err("Can't cure child %d\n", pid);
		return -1;
	}

	return 0;
}

int resume_child_bottom_half(struct thread_arg *ta)
{
	int pid = ta->child_pid;
	int state = COMPEL_TASK_ALIVE;

	if (compel_resume_task(pid, state, state)) {
		pr_err("Can't unseize child task %d\n", pid);
		return -1;
	}

	return 0;
}

int finish_fork(int pid_idx)
{
	struct done_args *args;

	args = compel_parasite_args(ctl_arr[pid_idx], *args);
	memcpy(&args->c, &udat.tmpl_cap[pid_idx], sizeof(capability_t));

	if (compel_rpc_call_sync(PARASITE_CMD_DONE, ctl_arr[pid_idx])) {
		pr_err("Can't run parasite command %d\n", PARASITE_CMD_DONE);
		return -1;
	}

	return 0;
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

int replace_fds(int pid_idx)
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
	if (args->nr_fds == 0) {
		xfree(fd_arr);
		return 0;
	}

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

int epoll_restore_tfd(int pid_idx)
{
	struct fd_desc *d;
	struct eventpoll_info *info;
	struct epoll_args *args;
	epoll_info_t *epolls;
	tfd_entry_t *tfds;
	struct sma sma;
	int i = 0;

	if (!udat.nr_epolls[pid_idx])
		return 0;

	args = compel_parasite_args(ctl_arr[pid_idx], *args);
	smalloc_init(&sma, fptr_base(arg), PARASITE_ARG_SIZE - sizeof(*args),
		     SMALOOC_NOFREE);
	epolls = alloc_fptr(&sma, &args->epoll_fptr, sizeof(epoll_info_t),
			    udat.nr_epolls[pid_idx]);
	if (!epolls) {
		pr_err("No space for epoll_fptr\n");
		return -1;
	}
	hlist_for_each_entry(d, &epoll_list, node) {
		if (d->pid_idx != pid_idx)
			continue;

		info = container_of(d, struct eventpoll_info, d);
		epolls[i].epoll_fd = d->fd;
		tfds = alloc_fptr(&sma, &epolls[i].tfd_fptr, sizeof(tfd_entry_t),
					info->nr_tfd);
		if (!tfds) {
			pr_err("No space for tfd_fptr\n");
			return -1;
		}
		memcpy(tfds, info->e, info->nr_tfd * sizeof(struct tfd_entry));
		i++;
	}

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

int fix_mappings(int pid_idx)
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
	args->dst_nspid = udat.dst_nspid;
	list_for_each_entry(vma, &vml_array[i].h, list) {
		args->e[j++] = vma->e;
	}

	if (compel_rpc_call_sync(PARASITE_CMD_REPLACE_VMAS, ctl_arr[i])) {
		pr_err("Can't run parasite command %d\n", PARASITE_CMD_REPLACE_VMAS);
		return -1;
	}

	return 0;
}

static void fill_flock(struct flock *lock, struct file_lock *fl)
{
	lock->l_whence = SEEK_SET;
	lock->l_start = fl->start;
	lock->l_len = fl->len;
	lock->l_pid = fl->pid;
	lock->l_type = fl->type;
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
				 fl->flag, fl->type, fl->pid, fl->fd, fl->start, fl->len);

			flt->lock_type = POSIX_LOCK;
			fill_flock(&flt->lock, fl);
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
		} else if (fl->flag & FL_OFD) {
			pr_debug("(ofd)flag: %d, type: %d, pid: %d, fd: %d, "
				 "start: %8llx, len: %8x \n",
				 fl->flag, fl->type, fl->pid, fl->fd, fl->start, fl->len);

			flt->lock_type = OFD_LOCK;
			fill_flock(&flt->lock, fl);
			/*
			 * must be zero for OFD, otherwise EINVAL
			 * see https://man7.org/linux/man-pages/man2/fcntl.2.html
			 */
			flt->lock.l_pid = 0;
		}

		args->nr_flocks++;
	}
}

int fix_file_lock(int pid_idx)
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

int reparent(int pid_idx)
{
	struct reparent_args *args;
	struct pid_info *ppid_info;
	int p = get_pid_by_idx(pid_idx);

	args = compel_parasite_args(ctl_arr[pid_idx], *args);
	/*
	 * The newly forked process keeps the same vpid value with parent,
	 * so we can find parent vpid from pstree.
	 */
	ppid_info = get_pid_info(get_ppid(p));
	args->dst_ppid = ppid_info->vpid;

	if (compel_rpc_call_sync(PARASITE_CMD_REPARENT, ctl_arr[pid_idx])) {
		pr_err("Can't run parasite command %d\n", PARASITE_CMD_REPARENT);
		return -1;
	}

	return 0;
}

int isolate_in_parallel(int dst_nspid, struct pstree_ctx *dst_ctx, tsock_channel_t tsock_ch[])
{
#define REBUILD_DONE	0
#define SETSID_DONE	1
#define ISOLATE_DONE	2
#define RESUME_DONE 	3

	struct thread_pool *pool;
	struct thread_arg *args;
	int p, i;
	int ret;

	pool = create_thread_pool(max(tmpl_ctx.nr_pids, FD_TYPES__MAX));
	if (!pool) {
		pr_err("create thread pool failed\n");
		return -1;
	}

	init_sync_arg(pool, REBUILD_DONE, FD_TYPES__MAX - 2);
	init_sync_arg(pool, SETSID_DONE, tmpl_ctx.nr_pids - 1);
	init_sync_arg(pool, ISOLATE_DONE, tmpl_ctx.nr_pids - 1);
	init_sync_arg(pool, RESUME_DONE, tmpl_ctx.nr_pids - 1);
	args = xmalloc(sizeof(*args) * tmpl_ctx.nr_pids);
	if (!args) {
		pr_err("malloc args failed\n");
		return -1;
	}

	/* setup rebuild_fd tasks */
	for (i = 0; i < FD_TYPES__MAX; i++) {
		if (i == FD_TYPES__UNIXSK || i == FD_TYPES__INOTIFY)
			continue;

		struct operate ops[] = {
			{&rebuild_one_fdtype, (void *)(long)i},
			{&op_wake, get_sync_arg(pool, REBUILD_DONE)},
		};

		ret = submit_tasks(pool, i, ops, sizeof(ops));
		if (ret) {
			pr_err("Failed to submit tasks, retval %d\n", ret);
			return -1;
		}
	};

	/* setup isolate & resume tasks */
	for_each_pid_no_first(p, i) {
		struct operate ops[] = {
			{&op_wait, get_sync_arg(pool, REBUILD_DONE)},
			{&isolate_tsock_channel, &args[i]},
			{&attach_container, (void *)(long)i},
			{&op_wake, get_sync_arg(pool, SETSID_DONE)},
			{&replace_fds, (void *)(long)i},
			{&fix_mappings, (void *)(long)i},
			{&fix_file_lock, (void *)(long)i},
			{&rebuild_pidfd, (void *)(long)i},
			{&rebuild_fown, (void *)(long)i},
			{&epoll_restore_tfd, (void *)(long)i},
			{&op_wait, get_sync_arg(pool, SETSID_DONE)},
			{&reparent, (void *)(long)i},
			{&finish_fork, (void *)(long)i},
			{&op_wake, get_sync_arg(pool, ISOLATE_DONE)},
			{&resume_child_top_half, &args[i]},
			{&op_wait, get_sync_arg(pool, ISOLATE_DONE)},
			{&resume_child_bottom_half, &args[i]},
			{&op_wake, get_sync_arg(pool, RESUME_DONE)},
		};

		/* setup thread argument */
		args[i].tc = &tsock_ch[i];
		args[i].child_pid = get_host_pid(get_pid_info(p)->vpid, dst_ctx);
		args[i].pid_idx = i;
		ret = submit_tasks(pool, i - 1, ops, sizeof(ops));
		if (ret) {
			pr_err("Failed to submit tasks, retval %d\n", ret);
			return -1;
		}
	}

	show_task_queues(pool);

	/*
	 * For sk-unix & inotify fd type, their rebuild functions change process's
	 * root and pwd (which are shared by all threads). So they can't be executed
	 * in parallel with others fd type rebuilding.
	 */
	if (rebuild_one_fdtype(FD_TYPES__UNIXSK)) {
		pr_err("rebuild fd type %d failed\n", FD_TYPES__UNIXSK);
		return -1;
	}

	if (rebuild_one_fdtype(FD_TYPES__INOTIFY)) {
		pr_err("rebuild fd type %d failed\n", FD_TYPES__INOTIFY);
		return -1;
	}

	run_all_threads(pool);
	op_wait(get_sync_arg(pool, RESUME_DONE));

	return 0;
}

int isolate_tasks(int dst_ppid, tsock_channel_t tsock_ch[])
{
	struct pstree_ctx dst_ctx = {
		.flags = DUMP_CRED,
		.nr_pids = 0,
	};

	logtime_begin();
	init_pid_hash(&dst_ctx);

	if (collect_pstree(dst_ppid, -1, &dst_ctx)) {
		pr_err("init_pstree for dst container failed.\n");
		return -1;
	}

	if (dst_ctx.nr_pids != tmpl_ctx.nr_pids) {
		pr_err("Number of processes mismatch!\n");
		return -1;
	}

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

	if (isolate_in_parallel(dst_ppid, &dst_ctx, tsock_ch)) {
		pr_err("isolate in parallel error\n");
		exit(-ERR_WORKER);
	}

	logtime_end();
	return 0;
}
