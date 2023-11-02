#include <asm-generic/errno.h>
#include <errno.h>
#include <sys/types.h>
#include <fcntl.h>
#include <sys/epoll.h>
#include <sys/prctl.h>
#include <sys/mman.h>
#include <linux/capability.h>
#include <linux/futex.h>
#include <linux/ptrace.h>

#include <compel/plugins/std.h>
#include <compel/infect-rpc.h>
#include <compel/infect.h>
#include <compel/plugins/plugin-fds.h>
#include <compel/cmd.h>

#define pr_err(fmt, ...)   print_on_level(1, "ERR (%s:%d): " fmt, __FILE__, __LINE__, ##__VA_ARGS__)
#define pr_info(fmt, ...)  print_on_level(3, fmt, ##__VA_ARGS__)
#define pr_debug(fmt, ...) print_on_level(4, fmt, ##__VA_ARGS__)

#include "common/bug.h"
#include "common/limits.h"
#include "fault-injection.h"

/* Clone and personalize thread */
#define PR_PERSONALIZED_CLONE		1000
/* Isolation eventfd & epollfd during fork */
#define PR_ISOLATE_FD			1001
/* Change parent for process */
#define PR_REPARENT			1002
/* Post fork callback info */
#define PR_SET_POST_FORK_CB		1003
#define PR_GET_POST_FORK_CB		1004
/* Set session ID */
#define PR_SET_SID			1006
/* Set process group ID */
#define PR_SET_PGID			1007

#define LEASE_BREAKING			4

#define MAX_NAMESPACES			10
#define BUF_SIZE			1024
#define MAX_MALLOC_SIZE			(1 << 21)

struct cgroup_v1_subsys {
	const char *subsys;
};

static struct cgroup_v1_subsys cgroup_v1[] = {
	{ "memory" },
	{ "cpuset" },
	{ "pids" },
	{ "freezer" },
	{ "devices" },
	{ "net_cls" },
	{ "net_prio" },
	{ "cpu" },
	{ "cpuacct" },
	{ "perf_event" },
	{ "hugetlb" },
	{ "blkio" },
	{ "systemd" },
	{ NULL },
};


/* copy from crun */
struct linux_namespace_s {
	const char *name;
	const char *ns_file;
	int value;
};

static struct linux_namespace_s namespaces[] = {
	{ "mount", "mnt", CLONE_NEWNS },
	{ "network", "net", CLONE_NEWNET },
	{ "ipc", "ipc", CLONE_NEWIPC },
	{ "uts", "uts", CLONE_NEWUTS },
	{ "user", "user", CLONE_NEWUSER },
#if CLONE_NEWCGROUP
	{ "cgroup", "cgroup", CLONE_NEWCGROUP },
#endif
#if CLONE_NEWTIME
	{ "time", "time", CLONE_NEWTIME },
#endif
	{ NULL, NULL, 0 }
};

struct linux_dirent {
	long           d_ino;
	off_t          d_off;
	unsigned short d_reclen;
	char           d_name[];
};

static int get_threads(int pid);
static int restore_fds_fown(struct fown *fown);

/*
 * Global data
 */
int host_root_fd = -1;
int tmpl_mntns_root = -1;
int *threads = NULL;
int nr_thread = 0;
char *tmpl_cwd = NULL;
char *tmpl_root = NULL;

/* tempalte pid */
int tpid = -1;
int tpid_ns = -1;
struct robust_list_head *futex_head = NULL;
size_t futex_len = 0;
int pdeath_signal = 0;
unsigned int child_subreaper = 0;

/* pending signals */
int nr_private = 0;
int nr_shared = 0;
siginfo_t *pnd_sigs = NULL;
/* injected fds */
int *injected_fd = NULL;
int injected_fd_nr = 0;
/* MADV_DONTFORK VMAS */
range_t *dvmas = NULL;
int nr_dvmas = 0;

/* original sid & pgid */
int pgid = -1;
int sid = -1;

/* fault injection test */
static enum faults fi_strategy;
bool fault_injected(enum faults f)
{
	return __fault_injected(f, fi_strategy);
}

static int inject_fds(struct init_args *args, injectfd_t *ifd)
{
	int fd;
	int i;

	injected_fd_nr = args->nr_fds;
	if (!injected_fd_nr)
		return 0;

	if (!(injected_fd = std_malloc(sizeof(int) * injected_fd_nr))) {
		pr_err("Can't alloc memory for injected_fd\n");
		return -1;
	}

	for (i = 0; i < args->nr_fds; i++) {
		fd = sys_open(ifd[i].path, ifd[i].flags, 0);
		if (fd < 0) {
			pr_err("open path %s with flags %d failed, ret=%d\n",
			       ifd[i].path, ifd[i].flags, fd);
			return -1;
		}

		ifd[i].rfd = fd;
		injected_fd[i] = fd;
	}

	return 0;
}

static int inherit_dontfork_vmas(struct init_args *args, range_t ranges[])
{
	int i;

	nr_dvmas = args->nr_dvmas;
	if (!nr_dvmas)
		return 0;

	if (!(dvmas = std_malloc(sizeof(range_t) * nr_dvmas))) {
		pr_err("Can't alloc memory for dvmas\n");
		return -1;
	}

	for (i = 0; i < nr_dvmas; i++) {
		if (sys_madvise(ranges[i].start, ranges[i].len, MADV_DOFORK)) {
			pr_err("Undo MADV_DOFORK for 0x%lx failed\n", ranges[i].start);
			return -1;
		}
	}

	memcpy(dvmas, ranges, sizeof(range_t) * nr_dvmas);
	return 0;
}

static int get_pnd_sigs(struct init_args *args, siginfo_t *from)
{
	size_t size;

	nr_private = args->nr_private;
	nr_shared = args->nr_shared;
	if (!(nr_shared + nr_private))
		return 0;

	size = (nr_private + nr_shared) * sizeof(siginfo_t);
	pnd_sigs = std_malloc(size);
	if (!pnd_sigs) {
		pr_err("Can't alloc memory for pnd_sigs\n");
		return -1;
	}

	memcpy(pnd_sigs, from, size);
	return 0;
}

static int get_fspath(struct init_args *args)
{
	if (!(tmpl_cwd = std_malloc(PATH_MAX))) {
		pr_err("Can't alloc memory for tmpl_cwd\n");
		return -1;
	}

	if (!(tmpl_root = std_malloc(PATH_MAX))) {
		pr_err("Can't alloc memory for tmpl_root\n");
		return -1;
	}

	memcpy(tmpl_cwd, args->cwd, PATH_MAX);
	memcpy(tmpl_root, args->root, PATH_MAX);
	return 0;
}

static int init_handle(struct init_args *args)
{
	int fds[2];
	char path[PROC_PATH_MAX];
	int ret;
	void *ptr;

	/* init fault injection */
	fi_strategy = args->fi_strategy;

	if (std_malloc_init(MAX_MALLOC_SIZE)) {
		pr_err("Can't init memory allocator\n");
		return -1;
	}

	/* recv host root fd from spy */
	ret = recv_fds(parasite_get_rpc_sock(), fds, 2, NULL, 0);
	if (ret < 0) {
		pr_err("Fail to recv root fds\n");
		return -1;
	}

	host_root_fd = fds[0];
	tmpl_mntns_root = fds[1];

	if (get_fspath(args))
		return -1;

	ptr = ADDR_ADD(args, sizeof(*args));
	if (get_pnd_sigs(args, ptr))
		return -1;

	/* Exclude main thread */
	nr_thread = args->nr_thread - 1;
	tpid = sys_getpid();
	if ((ret = get_threads(tpid))) {
		pr_err("get threads failed\n");
		return ret;
	}

	std_sprintf(path, "./proc/%d/ns/pid", tpid);
	tpid_ns = sys_openat(tmpl_mntns_root, path, O_RDONLY, 0);
	if (tpid_ns < 0) {
		pr_err("open tmpl pidns %s fail, ret = %d\n", path, tpid_ns);
		return tpid_ns;
	}

	sid = sys_getsid(0);
	if (sid < 0) {
		pr_err("Fail to get session id\n");
		return -1;
	}

	pgid = sys_getpgid(0);
	if (pgid < 0) {
		pr_err("Fail to get pgid\n");
		return -1;
	}

	if (sys_get_robust_list(tpid, &futex_head, &futex_len)) {
		pr_err("Fail to get robust_list\n");
		return -1;
	}

	if (sys_prctl(PR_GET_PDEATHSIG, (unsigned long)&pdeath_signal, 0, 0, 0)) {
		pr_err("Fail to get parent death signal\n");
		return -1;
	}

	if (sys_prctl(PR_GET_CHILD_SUBREAPER, (unsigned long)&child_subreaper, 0, 0, 0)) {
		pr_err("Fail to get child subreaper\n");
		return -1;
	}

	ptr += (nr_private + nr_shared) * sizeof(siginfo_t);
	if (inject_fds(args, ptr))
		return -1;

	ptr += args->nr_fds * sizeof(injectfd_t);
	if (inherit_dontfork_vmas(args, ptr))
		return -1;

	return 0;
}

static int restore_signals(void)
{
	int i, ret;
	siginfo_t *info;

	for (i = 0; i < nr_private; i++) {
		info = pnd_sigs + i;
		ret = sys_rt_sigqueueinfo(tpid, info->si_signo, info);
		if (ret) {
			pr_err("Unable to send siginfo %d %x with code %d\n",
				info->si_signo, info->si_code, ret);
			return -1;
		}
	}

	for (i = 0; i < nr_shared; i++) {
		info = pnd_sigs + nr_private + i;
		ret = sys_rt_tgsigqueueinfo(tpid, tpid, info->si_signo, info);
		if (ret) {
			pr_err("Unable to send siginfo %d %x with code %d\n",
				info->si_signo, info->si_code, ret);
			return -1;
		}
	}

	return 0;
}

static int inherit_misc_state(void)
{
	int ret;

	if (sys_set_robust_list(futex_head, futex_len)) {
		pr_err("Fail to set robust_list\n");
		return -1;
	}

	if (sys_prctl(PR_SET_PDEATHSIG, pdeath_signal, 0, 0 , 0)) {
		pr_err("Fail to set pdeath_signal\n");
		return -1;
	}

	if (sys_prctl(PR_SET_CHILD_SUBREAPER, child_subreaper, 0, 0, 0)) {
		pr_err("Fail to set child subreaper\n");
		return -1;
	}

	if (restore_signals()) {
		pr_err("Fail to restore signals\n");
		return -1;
	}

	if ((ret = sys_prctl(PR_SET_SID, sid, 0, 0, 0)) < 0) {
		pr_err("Fail to restore session id, ret = %d\n", ret);
		return -1;
	}

	return 0;
}

/*
 * Stubs for std compel plugin.
 */
int parasite_trap_cmd(int cmd, void *args)
{
	return 0;
}

void parasite_cleanup(void)
{
	int i;

	sys_close(host_root_fd);
	sys_close(tmpl_mntns_root);
	sys_close(tpid_ns);

	for (i = 0; i < injected_fd_nr; i++)
		sys_close(injected_fd[i]);

	for (i = 0; i < nr_dvmas; i++)
		sys_madvise(dvmas[i].start, dvmas[i].len, MADV_DONTFORK);

	std_malloc_destroy();
}

/* replace dst_fd with src_fd */
static int replace_one_fd(int src_fd, int dst_fd)
{
	int fd_flags;
	int ret;

	/*
	 * fd flags (FD_CLOEXEC) are stored in fdtable, which are
	 * inherited after fork(), but are cleared after dup2().
	 */
	fd_flags = sys_fcntl(dst_fd, F_GETFD, 0);
	if (fd_flags < 0) {
		pr_err("get fd %d flags failed\n", dst_fd);
		return fd_flags;
	}

	sys_close(dst_fd);
	sys_dup2(src_fd, dst_fd);
	if ((ret = sys_fcntl(dst_fd, F_SETFD, fd_flags))) {
		pr_err("set fd %d flags failed\n", dst_fd);
		return ret;
	}

	sys_close(src_fd);
	return 0;
}

static int replace_fd_handle(struct replace_args *args)
{
	int ret;
	int tsock;
	int *new_fd;
	int i;

	/* Borrow space from replace_args to avoid allocating memory. */
	if (sizeof(*args) + args->nr_fds * 2 * sizeof(int) > PARASITE_ARG_SIZE) {
		pr_err("No space for recv fds\n");
		return -1;
	}

	new_fd = ADDR_ADD(args, sizeof(*args) + args->nr_fds * sizeof(int));
	tsock = parasite_get_rpc_sock();
	ret = recv_fds(tsock, new_fd, args->nr_fds, NULL, 0);
	if (ret < 0) {
		pr_err("recv fds from spy failed");
		return ret;
	}

	pr_debug("nr_fds = %d, tsock = %d\n", args->nr_fds, tsock);

	for(i = 0; i < args->nr_fds; i++) {
		pr_debug("new_fd = %d, old_fd = %d\n", new_fd[i], args->dst_fds[i]);
		if (replace_one_fd(new_fd[i], args->dst_fds[i])) {
			pr_err("replace one fd failed\n");
			return -1;
		}
	}

	return ret;
}

static int fix_epoll_handle(struct epoll_args *args)
{
	int i, j;
	struct epoll_event event;
	epoll_info_t *ei;
	tfd_entry_t *e;
	int ret;

	if (fault_injected(FI_PARASITE)) {
		pr_err("fault: parasite failture!\n");
		sys_exit(-1);
	}

	for (i = 0; i < args->nr_epoll; i++) {
		ei = &args->epoll[i];

		for (j = 0; j < ei->nr_tfd; j++) {
			e = args->e + (ei->offset + j);
			event.events = e->events;
			event.data.u64 = e->data;
			ret = sys_epoll_ctl(ei->epoll_fd, EPOLL_CTL_ADD, e->tfd, &event);
			if (ret < 0) {
				pr_err("add fd %d to epollfd %d failed\n", e->tfd, ei->epoll_fd);
				return ret;
			}
		}
	}

	return 0;
}

static int fix_posix_lock(file_lock_t *flt)
{
	struct flock flk;

	/* prepare argument flk for sys_fcntl */
	memset(&flk, 0, sizeof(flk));
	flk = flt->lock;

	if (sys_fcntl(flt->fd, F_SETLKW, (unsigned long)&flk)) {
		pr_err("set posix file lock failed\n");
		return -1;
	}
	return 0;
}

static int fix_flock(file_lock_t *flt)
{
	if (sys_flock(flt->fd, flt->flock_cmd)) {
		pr_err("set flock failed\n");
		return -1;
	}
	return 0;
}

static int break_lease(file_lock_t *flt)
{
	int break_flags, ret;
	int flags;
	int target_type = flt->lease.type & (~LEASE_BREAKING);

	/*
	 * Flags for open call chosen in a way to even
	 * 'target lease type' returned by fcntl(F_GETLEASE)
	 * and lease type from the image.
	 */
	if (target_type == F_UNLCK) {
		break_flags = O_WRONLY;
	} else if (target_type == F_RDLCK) {
		break_flags = O_RDONLY;
	} else {
		pr_err("Incorrect target lease type\n");
		return -1;
	}

	flags = break_flags | O_NONBLOCK;
	ret = sys_open(flt->lease.path, flags, 0);
	if (ret >= 0) {
		pr_err("Conflicting lease wasn't found\n");
		return -1;
	} else if (ret != -EWOULDBLOCK) {
		pr_err("Can't break lease path %s ret %d", flt->lease.path, ret);
		return -1;
	}

	return 0;
}


static int fix_lease(file_lock_t *flt)
{
	int old_fsuid, ret;
	struct fown fown;
	uid_t task_uids[3];
	int type = flt->lease.type;

	if (type & LEASE_BREAKING)
		type = F_WRLCK;

	/*
	 * An unprivileged process may take out a lease only if
	 * uid of the file matches the fsuid of the process.
	 */
	old_fsuid = sys_setfsuid(flt->lease.uid);

	ret = sys_fcntl(flt->fd, F_SETLEASE, type);
	if (ret < 0) {
		pr_err("Can't set lease\n");
		sys_setfsuid(old_fsuid);
		return ret;
	}

	sys_setfsuid(old_fsuid);

	if (flt->lease.type & LEASE_BREAKING) {
		if (sys_getresuid((int *)&task_uids[0], (int *)&task_uids[1], (int *)&task_uids[2])) {
			pr_err("Can't get current UIDs");
			return -1;
		}

		/* Don't worry. This will be fixed in rebuild_fown(). */
		fown.uid = task_uids[0] + 1;
		fown.euid = task_uids[1] + 1;
		fown.fd = flt->fd;
		fown.pid = sys_getpid();
		fown.pid_type = F_OWNER_PID;
		fown.signum = 0;
		ret = restore_fds_fown(&fown);
		if (ret) {
			pr_err("can't prepare fown for breaking lease\n");
			return ret;
		}

		ret = break_lease(flt);
		if (ret) {
			pr_err("Can't restore breaking lease\n");
			return ret;
		}
	}

	return 0;
}

static int fix_ofd_lock(file_lock_t *flt)
{
	struct flock flk;
	int ret;

	/* prepare argument flk for sys_fcntl */
	memset(&flk, 0, sizeof(flk));
	flk = flt->lock;
	ret = sys_fcntl(flt->fd, F_OFD_SETLK, (unsigned long)&flk);
	if (ret) {
		pr_err("set ofd file lock failed ret value %d\n", ret);
		return -1;
	}

	return 0;
}

static int file_lock_handle(struct file_lock_args *args)
{
	file_lock_t *flt;
	int i;

	for (i = 0; i < args->nr_flocks; i++) {
		flt = &args->f[i];

		if (flt->lock_type == POSIX_LOCK) {
			if (fix_posix_lock(flt)) {
				pr_err("fix_posix_lock failed\n");
				return -1;
			}
		} else if (flt->lock_type == FLOCK_LOCK) {
			if (fix_flock(flt)) {
				pr_err("fix_flock failed\n");
				return -1;
			}
		} else if (flt->lock_type == LEASE_LOCK) {
			if (fix_lease(flt)) {
				pr_err("fix_lease failed\n");
				return -1;
			}
		} else if (flt->lock_type == OFD_LOCK) {
			if (fix_ofd_lock(flt)) {
				pr_err("fix_ofd_lock failed\n");
				return -1;
			}
		}
	}

	return 0;
}

static int pidfd_handle(struct pidfd_args *args)
{
	int i, pidfd;
	struct pidfd_item *pitm;
	int nr = args->nr;

	/* rebuild first, then dup. */
	for (i = 0; i < nr; i++) {
		pitm = &args->pitem[i];
		if (!pitm->shared_fd) {
			pidfd = sys_pidfd_open(pitm->pid, 0);
			if (pidfd < 0) {
				pr_err("sys_pidfd_open failed\n");
				return -1;
			}
			replace_one_fd(pidfd, pitm->fd);
		}
	}

	for (i = 0; i < nr; i++) {
		pitm = &args->pitem[i];
		if (pitm->shared_fd)
			sys_dup2(pitm->fd, pitm->shared_fd);
	}

	return 0;
}

static int restore_fds_fown(struct fown *fown)
{
	struct f_owner_ex owner;
	int uids[3];

	if (fown->signum) {
		if (sys_fcntl(fown->fd, F_SETSIG, fown->signum)) {
			pr_err("Can't set signum\n");
			return -1;
		}
	}

	/* May be untouched */
	if (!fown->pid)
		return 0;

	if (sys_getresuid(&uids[0], &uids[1], &uids[2])) {
		pr_err("Can't get current UIDs\n");
		return -1;
	}
	if (sys_setresuid(fown->uid, fown->euid, uids[2])) {
		pr_err("Can't set UIDs\n");
		return -1;
	}
	owner.type = fown->pid_type;
	owner.pid = fown->pid;
	if (sys_fcntl(fown->fd, F_SETOWN_EX, (long)&owner)) {
		pr_err("Can't setup %d file owner pid\n", fown->fd);
		return -1;
	}
	if (sys_setresuid(uids[0], uids[1], uids[2])) {
		pr_err("Can't revert UIDs back\n");
		return -1;
	}

	return 0;
}

static int fown_handle(struct fown_args *args)
{
	int i;

	for (i = 0; i < args->nr; i++)
		restore_fds_fown(&args->fown[i]);

	return 0;
}

static int restore_madvise(unsigned long addr, unsigned long len, uint64_t advs)
{
	unsigned long m;
	int ret;

	if (!advs)
		return 0;

	for (m = 0; m < sizeof(advs) * 8; m++) {
		if (!(advs & (1ul << m)))
			continue;

		ret = sys_madvise(addr, len, m);
		if (ret) {
			pr_err("madvise 0x%lx with 0x%lx failed, ret=%d\n",
			       addr, m, ret);
			return -1;
		}
		advs &= ~(1ul << m);
		if (!advs)
			return 0;
	}

	return 0;
}

static int __replace_mapping(vma_entry_t *vma_entry, int root)
{
	unsigned long len = vma_entry->end - vma_entry->start;
	unsigned long addr = vma_entry->start;
	int flags = vma_entry->flags | MAP_FIXED;
	int fd;

	/*
	 * TODO: Support private mapping.
	 *
	 * The reasons for not supporting private mappings is as follows:
	 * If a file is mapped with MAP_PRIVATE, it is unlikely that
	 * a process will open the file in write mode, because there
	 * will be a conflict if mutiple processes write this file,
	 * and the written content may not be seen by the reader with
	 * private mapping.
	 */
	if (!(vma_entry->flags & MAP_SHARED))
		return 0;

	if (vma_entry->fd == -1) {
		fd = sys_openat(root, vma_entry->rpath, vma_entry->fdflags, 0);
		if (fd < 0) {
			pr_err("Open %s for mmap failed\n", vma_entry->rpath);
			return -1;
		}
	} else {
		fd = vma_entry->fd;
	}

	addr = sys_mmap((void *)addr, len, vma_entry->prot, flags, fd,
			vma_entry->pgoff);
	if (addr != vma_entry->start) {
		pr_err("Can't restore 0x%lx mapping with %lx\n",
		       vma_entry->start, addr);
		return -1;
	}

	if (restore_madvise(addr, len, vma_entry->madv))
		return -1;

	if (vma_entry->fd == -1)
		sys_close(fd);

	return 0;
}

static int __fix_mlock(vma_entry_t *e)
{
	if (!(e->flags & MAP_LOCKED))
		return 0;
	return sys_mlock((void *)e->start,  e->end - e->start);
}

static int replace_vma_handle(struct vma_args *args)
{
	vma_entry_t *vma_entry;
	int i, dst_mntns_root;
	char path[PROC_PATH_MAX];
	int ret = 0;

	/* Assume that the root of init process is same as the mntns root. */
	std_sprintf(path, "./proc/%d/root", args->dst_nspid);
	dst_mntns_root = sys_openat(host_root_fd, path, O_DIRECTORY | O_PATH, 0);
	if (dst_mntns_root < 0) {
		pr_err("Open dst_mntns_root failed, ret=%d\n", dst_mntns_root);
		return -1;
	}

	for (i = 0; i < args->nr_vmas; i++) {
		vma_entry = args->e + i;

		if (vma_entry->replace_vma)
			ret = __replace_mapping(vma_entry, dst_mntns_root);
		else
			ret = __fix_mlock(vma_entry);
		if (ret)
			break;
	}

	sys_close(dst_mntns_root);
	return ret;
}

static int post_fork_callback(void)
{
	int (*cb)(void *);
	void *arg;
	int err;

	err = sys_prctl(PR_GET_POST_FORK_CB, (unsigned long)&cb,
			(unsigned long)&arg, 0, 0);
	if (err) {
		pr_err("get post fork call back failed\n");
		return err;
	}

	if (cb)
		err = cb(arg);

	return err;
}

/* TODO: add support for cgroup v2 */
static int attach_cgroups(int pid)
{
	char buf[PATH_MAX];
	char *name = NULL;
	char *s;
	int i, fd, size;

	memset(buf, 0, PATH_MAX);
	std_sprintf(buf, "./proc/%d/cgroup", pid);
	fd = sys_openat(host_root_fd, buf, O_RDONLY, 0);
	if (fd < 0) {
		pr_err("open path %s fail, errno = %d\n", buf, fd);
		return -1;
	}

	sys_read(fd, buf, sizeof(buf));
	sys_close(fd);

	/*
	 * Typical output (':' is a separator here)
	 * 4:cpu,cpuacct:/
	 * 2:name=systemd:/user.slice/user-1000.slice/session-1.scope
	 */
	for (i = 0; i < sizeof(buf); i++) {
		if (buf[i] == '/') {
			name = buf + i;
			break;
		}
	}

	/* find the first endline */
	while (i < sizeof(buf)) {
		if (buf[++i] == '\n') {
			buf[i] = '\0';
			break;
		}
	}

	if (i >= sizeof(buf)) {
		pr_err("cgroup path is too long!\n");
		return -1;
	}

	for (i = 0; cgroup_v1[i].subsys; i++) {
		memset(buf, 0, PATH_MAX);
		std_sprintf(buf, "./sys/fs/cgroup/%s/%s/cgroup.procs",
			    cgroup_v1[i].subsys, name);
		fd = sys_openat(host_root_fd, buf, O_RDWR, 0);
		if (fd < 0) {
			pr_err("open path %s fail, errno = %d\n", buf, fd);
			return -1;
		}

		memset(buf, 0, PATH_MAX);
		size = std_vprint_num(buf, sizeof(buf), sys_getpid(), &s);
		if (sys_write(fd, s, size) < 0) {
			pr_err("attach to cgroup %s failed\n", buf);
			return -1;
		}

		sys_close(fd);
	}

	return 0;
}

/* copy code from libcrun_join_process() of crun */
static int join_namespaces(int pid)
{
	int i, ret;
	char path[PROC_PATH_MAX];
	int fds[MAX_NAMESPACES] = { -1 };
	int fds_joined[MAX_NAMESPACES] = { 0 };

	for (i = 0; namespaces[i].ns_file; i++) {
		std_sprintf(path, "./proc/%d/ns/%s", pid, namespaces[i].ns_file);
		fds[i] = sys_openat(host_root_fd, path, O_RDONLY, 0);
		if (fds[i] < 0) {
			pr_err("open %s fail\n", path);
			return -1;
		}
	}

	for (i = 0; namespaces[i].ns_file; i++) {
		if (namespaces[i].value == CLONE_NEWUSER)
			continue;

		ret = sys_setns(fds[i], 0);
		if (ret == 0)
			fds_joined[i] = 1;
	}

	for (i = 0; namespaces[i].ns_file; i++) {
		ret = sys_setns(fds[i], 0);
		if (ret == 0)
			fds_joined[i] = 1;
		sys_close(fds[i]);
		pr_debug("fds_joned[%d] = %d\n", i, fds_joined[i]);
	}

	return 0;
}

/*
 * Get all threads of template process, but excluding current tid.
 * copy some code from https://linux.die.net/man/2/getdents64
 */
static int get_threads(int pid)
{
	int fd, nread;
	char path[PROC_PATH_MAX];
	char buf[BUF_SIZE];
	struct linux_dirent *d;
	int bpos;
	int curr_tid;
	int nr = 0;

	if (!nr_thread)
		return 0;

	if (!(threads = std_malloc(nr_thread * sizeof(int)))) {
		pr_err("Can't alloc memory for threads\n");
		return -1;
	}

	curr_tid = sys_gettid();

	/* if chroot in template process, then mntns_root != root */
	std_sprintf(path, "./proc/%d/task", pid);
	fd = sys_openat(tmpl_mntns_root, path, O_RDONLY, 0);
	if (fd < 0) {
		pr_err("open %s fail, err = %d\n", path, fd);
		return fd;
	}

	for (;;) {
		nread = sys_getdents(fd, (struct linux_dirent *)buf, BUF_SIZE);
		if (nread == -1) {
			pr_err("getdents of %s fail\n", path);
			sys_close(fd);
			return -1;
		}

		if (nread == 0)
			break;

		for (bpos = 0; bpos < nread;) {
			int tid;

			d = (struct linux_dirent *) (buf + bpos);
			tid = std_strtoul(d->d_name, NULL, 10);

			/* skip '.' & '..' & curr_tid */
			if (tid != 0 && tid != curr_tid) {
				threads[nr] = tid;
				nr++;
			}

			bpos += d->d_reclen;
		}
	}

	sys_close(fd);
	return 0;
}

static inline int update_fs(void)
{
	if (sys_chdir(tmpl_cwd) < 0) {
		pr_err("Fail to set cwd to %s\n", tmpl_cwd);
		return -1;
	}

	if (sys_chroot(tmpl_root) < 0) {
		pr_err("Fail to chroot to %s\n", tmpl_root);
		return -1;
	}

	return 0;
}

static int clone_threads(void)
{
	int i;
	long err, tid = 0;

	/*
	 * The cloned thread is in the TASK_TRACED state by default.
	 */
	for (i = 0; i < nr_thread; i++) {
		err = sys_prctl(PR_PERSONALIZED_CLONE, threads[i], (unsigned long)(&tid), tpid_ns, 0);
		if (err) {
			pr_err("personalized clone failed: tid = %d, err = %ld\n", threads[i], err);
			return err;
		}
	}

	return 0;
}

static int fork_handle(struct fork_args *args)
{
	int pid;

	args->child_error = 0;
	futex_set(&args->notify, 0);

	/*
	 * FIXME: handle different BACKWARDS
	 * TODO: To avoid cgroup_mutex/css_lock race, we can use sys_clone3 to
	 * join target cgroup directly. However, if cpu quota of target cgroup
	 * is too small, will slow down self.
	 */
	pid = sys_clone(SIGCHLD, 0, NULL, NULL, 0);
	if (!pid) {
		int dst_pidns;
		int old_tsock;
		int new_tsock;
		char path[PROC_PATH_MAX];
		int memfd;
		int size;
		int fd;

		/* join target netns before creating new tsock */
		if (join_namespaces(args->dst_nspid)) {
			pr_err("join target container's namespace fail\n");
			goto error;
		}

		std_sprintf(path, "./proc/%d/ns/pid", args->dst_nspid);
		dst_pidns = sys_openat(host_root_fd, path, O_RDONLY, 0);
		if (dst_pidns < 0) {
			pr_err("open dst pidns %s fail, ret = %d\n", path, dst_pidns);
			goto error;
		}

		/*
		 * Reparent to init process firstly, so we don't need to worry
		 * about whether target parent process are created or not. Note
		 * that, reparent operation also changes the pid value and pid
		 * namespace of current task.
		 */
		if (sys_prctl(PR_REPARENT, 1, dst_pidns, tpid, 0)) {
			pr_err("reparent to the init process of target container failed\n");
			goto error;
		}

		/*
		 * Open memfd to create new shmem. For it relies on memfd path of main
		 * process, so use it before return to main process.
		 */
		std_sprintf(path, "./proc/%d/fd/%d", args->spy_pid, args->memfd);
		memfd = sys_openat(host_root_fd, path, O_RDWR, 0);
		if (memfd < 0) {
			pr_err("open memfd %s fail, ret = %d\n", path, memfd);
			sys_exit(-1);
		}

		/* set child pid and kick parent */
		args->child_pid = sys_getpid();
		futex_set_and_wake(&args->notify, 1);

		/* create new tsock */
		new_tsock = sys_socket(PF_UNIX, SOCK_SEQPACKET, 0);
		if (new_tsock < 0) {
			pr_err("create new tsock fail\n");
			goto error;
		}

		if (sys_connect(new_tsock, (struct sockaddr *)&args->saddr, args->sk_len)) {
			pr_err("connect new tsock fail\n");
			goto error;
		}

		/* replace old tsock */
		old_tsock = parasite_get_rpc_sock();
		sys_close(old_tsock);
		sys_dup2(new_tsock, old_tsock);
		sys_close(new_tsock);

		/* isolate parasite text and data area */
		std_sprintf(path, "./proc/%d/fd/%d", args->spy_pid, args->local_mapfd);
		fd = sys_openat(host_root_fd, path, O_RDWR, 0);
		if (fd < 0) {
			pr_err("open mapfd %s  fail, ret = %d\n", path, fd);
			sys_exit(-1);
		}

		if (sys_mmap(args->map_addr, args->text_size, PROT_READ | PROT_EXEC,
				MAP_FILE | MAP_PRIVATE | MAP_FIXED, fd, 0) < 0) {
			pr_err("fail to remap parasite text area\n");
			sys_exit(-1);
		}

		if (sys_mmap(args->map_addr + args->text_size, args->data_size, PROT_READ | PROT_WRITE,
				MAP_FILE | MAP_PRIVATE | MAP_FIXED, fd, args->text_size) < 0) {
			pr_err("fail to remap parasite data area\n");
			sys_exit(-1);
		}

		/* isolate parasite args area */
		size = args->args_size;
		/* Use MAP_FIXED to replace previous mappings */
		if (sys_mmap(args, size, PROT_WRITE | PROT_READ,
			     MAP_SHARED | MAP_FIXED, memfd, 0) < 0) {
			pr_err("fail to remap parasite args area\n");
			sys_exit(-1);
		}

		sys_close(dst_pidns);
		sys_close(memfd);
		sys_close(fd);
		return RETURN_FROM_CHILD;

error:
		args->child_pid = -1;
		args->child_error = -1;
		futex_set_and_wake(&args->notify, 1);
		sys_exit(-1);
	} else if (pid > 0) {
		/* wait for child ready */
		futex_wait_while(&args->notify, 0);
		pr_debug("get child pid = %d\n", args->child_pid);
		return args->child_error;
	} else {
		pr_err("fail to fork child template process\n");
		return -1;
	}

	return 0;
}

static int attach_handle(struct attach_args *args)
{
	if (attach_cgroups(args->dst_nspid)) {
		pr_err("attach cgroups failed\n");
		return -1;
	}

	if (update_fs()) {
		pr_err("update task fs failed\n");
		return -1;
	}

	if (inherit_misc_state()) {
		pr_err("inherit misc state failed\n");
		return -1;
	}

	return 0;
}

static int reparent_handle(struct reparent_args *args)
{
	int ret;

	ret = sys_prctl(PR_REPARENT, args->dst_ppid, -1, -1, 0);
	if (ret) {
		pr_err("reparent to pid %d failed\n", args->dst_ppid);
		return ret;
	}

	/*
	 * All sids should be restored before pgid, they are separated by
	 * CMD_REPARENT.
	 */
	if (sid != pgid) {
		if ((ret = sys_prctl(PR_SET_PGID, pgid, 0, 0, 0)) < 0) {
			pr_err("restore pgid failed, ret =%d\n", ret);
			return ret;
		}
	}

	return 0;
}

/* tid == 0 restore current, otherwise child threads */
static int restore_thread_cap(int tid, capability_t *c)
{
	struct __user_cap_header_struct cap_header;
	struct __user_cap_data_struct cap_data[PROC_CAP_SIZE];
	int ret, i;

	cap_header.version = _LINUX_CAPABILITY_VERSION_3;
	for (i = 0; i < PROC_CAP_SIZE; i++) {
		cap_data[i].permitted = c->cap_prm[i];
		cap_data[i].effective = c->cap_eff[i];
		cap_data[i].inheritable = c->cap_inh[i];
	}

	if (tid)
		ret = sys_prctl(PR_SET_CAPS, (unsigned long)&cap_header,
			        (unsigned long)cap_data, tid, 0);
	else {
		cap_header.pid = 0;
		ret = sys_capset(&cap_header, cap_data);
	}
	if (ret)
		pr_err("%s restore capability pid:%d failed, ret = %d\n",
		       tid ? "prctl" : "capset", tid, ret);

	return ret;
}

static int done_handle(struct done_args *args)
{
	int ret, i;

	/*
	 * For kernel disallows to reparent process with multi-thread,
	 * this cmd should be invoked after PARASITE_CMD_REPARENT.
	 */
	if ((ret = clone_threads()))
		return ret;

	for (i = 0; i < nr_thread; i++) {
		if ((ret = restore_thread_cap(threads[i], &args->c)))
			return ret;
	}

	if ((ret = restore_thread_cap(0, &args->c)))
		return ret;

	/*
	 * Post fork cb is provided by user, may include malicious code,
	 * so must invoke it without privilege.
	 */
	ret = post_fork_callback();
	if (ret) {
		pr_err("post_fork_callback failed, ret = %d\n", ret);
		return ret;
	}

	for (i = 0; i < nr_thread; i++) {
		ret = sys_ptrace(PTRACE_DETACH, threads[i], NULL, NULL);
		if (ret < 0) {
			pr_err("Unable to detach from %d, ret = %d\n", threads[i], ret);
			return ret;
		}
	}

	return 0;
}

int parasite_daemon_cmd(int cmd, void *args)
{
	int ret = 0;

	switch (cmd) {
		case PARASITE_CMD_INIT:
			ret = init_handle(args);
			break;
		case PARASITE_CMD_FORK:
			ret = fork_handle(args);
			break;
		case PARASITE_CMD_ATTACH:
			ret = attach_handle(args);
			break;
		case PARASITE_CMD_REPLACE_FDS:
			ret = replace_fd_handle(args);
			break;
		case PARASITE_CMD_FIX_EPOLL:
			ret = fix_epoll_handle(args);
			break;
		case PARASITE_CMD_REPLACE_VMAS:
			ret = replace_vma_handle(args);
			break;
		case PARASITE_CMD_FILE_LOCK:
			ret = file_lock_handle(args);
			break;
		case PARASITE_CMD_PIDFD:
			ret = pidfd_handle(args);
			break;
		case PARASITE_CMD_FOWN:
			ret = fown_handle(args);
			break;
		case PARASITE_CMD_REPARENT:
			ret = reparent_handle(args);
			break;
		case PARASITE_CMD_DONE:
			ret = done_handle(args);
			break;
		default:
			return -2;
	}

	return ret;
}
