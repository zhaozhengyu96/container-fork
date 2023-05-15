#include <errno.h>
#include <sys/types.h>
#include <fcntl.h>

#include <compel/plugins/std.h>
#include <compel/infect-rpc.h>
#include <compel/plugins/plugin-fds.h>
#include <compel/cmd.h>

/*
 * cloning flags: (copy from linux kernel)
 */
#define CSIGNAL         0x000000ff      /* signal mask to be sent at exit */
#define CLONE_VM        0x00000100      /* set if VM shared between processes */
#define CLONE_FS        0x00000200      /* set if fs info shared between processes */
#define CLONE_FILES     0x00000400      /* set if open files shared between processes */
#define CLONE_SIGHAND   0x00000800      /* set if signal handlers and blocked signals shared */
#define CLONE_PIDFD     0x00001000      /* set if a pidfd should be placed in parent */
#define CLONE_PTRACE    0x00002000      /* set if we want to let tracing continue on the child too */
#define CLONE_VFORK     0x00004000      /* set if the parent wants the child to wake it up on mm_release */
#define CLONE_PARENT    0x00008000      /* set if we want to have the same parent as the cloner */
#define CLONE_THREAD    0x00010000      /* Same thread group? */
#define CLONE_NEWNS     0x00020000      /* New mount namespace group */
#define CLONE_SYSVSEM   0x00040000      /* share system V SEM_UNDO semantics */
#define CLONE_SETTLS    0x00080000      /* create a new TLS for the child */
#define CLONE_PARENT_SETTID     0x00100000      /* set the TID in the parent */
#define CLONE_CHILD_CLEARTID    0x00200000      /* clear the TID in the child */
#define CLONE_DETACHED          0x00400000      /* Unused, ignored */
#define CLONE_UNTRACED          0x00800000      /* set if the tracing process can't force CLONE_PTRACE on this clone */
#define CLONE_CHILD_SETTID      0x01000000      /* set the TID in the child */
#define CLONE_NEWCGROUP         0x02000000      /* New cgroup namespace */
#define CLONE_NEWUTS            0x04000000      /* New utsname namespace */
#define CLONE_NEWIPC            0x08000000      /* New ipc namespace */
#define CLONE_NEWUSER           0x10000000      /* New user namespace */
#define CLONE_NEWPID            0x20000000      /* New pid namespace */
#define CLONE_NEWNET            0x40000000      /* New network namespace */
#define CLONE_IO                0x80000000      /* Clone io context */


/* Clone and personalize thread */
#define PR_PERSONALIZED_CLONE           1000
/* Isolation eventfd & epollfd during fork */
#define PR_ISOLATE_FD                   1001
/* Change parent for process */
#define PR_REPARENT                     1002


#define MAX_NAMESPACES			10
#define MAX_NUM_THREADS 		1024
#define BUF_SIZE			1024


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
	{ "pid", "pid", CLONE_NEWPID },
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


/*
 * Global data
 */

int initialized = 0;
int threads[MAX_NUM_THREADS] = { 0 };
int nr = 0;
int pidfd = -1;


/*
 * Stubs for std compel plugin.
 */
int parasite_trap_cmd(int cmd, void *args)
{
	return 0;
}
void parasite_cleanup(void)
{
}

/* copy from criu/pie/parasite.c */
static int fill_fds_fown(int fd, struct fd_opts *p)
{
	int flags, ret;
	struct f_owner_ex owner_ex;
	uint32_t v[2];

	/*
	 * For O_PATH opened files there is no owner at all.
	 */
	flags = sys_fcntl(fd, F_GETFL, 0);
	if (flags < 0) {
		return -1;
	}
	if (flags & O_PATH) {
		p->fown.pid = 0;
		return 0;
	}

	ret = sys_fcntl(fd, F_GETOWN_EX, (long)&owner_ex);
	if (ret) {
		return -1;
	}

	/*
	 * Simple case -- nothing is changed.
	 */
	if (owner_ex.pid == 0) {
		p->fown.pid = 0;
		return 0;
	}

	ret = sys_fcntl(fd, F_GETOWNER_UIDS, (long)&v);
	if (ret) {
		return -1;
	}

	p->fown.uid = v[0];
	p->fown.euid = v[1];
	p->fown.pid_type = owner_ex.type;
	p->fown.pid = owner_ex.pid;

	return 0;
}

/* copy from criu/pie/parasite.c */
static int fill_fds_opts(struct drain_args *fds, struct fd_opts *opts)
{
	int i;

	for (i = 0; i < fds->nr_fds; i++) {
		int flags, fd = fds->fds[i];
		struct fd_opts *p = opts + i;

		flags = sys_fcntl(fd, F_GETFD, 0);
		if (flags < 0) {
			return -1;
		}

		p->flags = (char)flags;

		if (fill_fds_fown(fd, p))
			return -1;
	}

	return 0;
}

static int drain_fds_handle(struct drain_args *args)
{
	int ret, tsock;
	struct fd_opts *opts;

	/*
	 * See the drain_fds_size() in criu code, the memory
	 * for this args is ensured to be large enough to keep
	 * an array of fd_opts at the tail.
	 */
	opts = ((void *)args) + sizeof(*args) + args->nr_fds * sizeof(args->fds[0]);
	ret = fill_fds_opts(args, opts);
	if (ret)
		return ret;

	tsock = parasite_get_rpc_sock();
	ret = send_fds(tsock, NULL, 0, args->fds, args->nr_fds, opts, sizeof(struct fd_opts));

	return ret;
}

/* replace dst_fd with src_fd */
static int replace_fd(int src_fd, int dst_fd)
{
	sys_close(dst_fd);
	sys_dup2(src_fd, dst_fd);
	sys_close(src_fd);

	return 0;
}

static int replace_fd_handle(struct replace_args *args)
{
	int src_fd;
	int dst_fd;

	dst_fd = args->dst_fd;
	src_fd = fds_recv_fd();
	replace_fd(src_fd, dst_fd);

	return 0;
}


/* copy code from libcrun_join_process() of crun */
static __used int join_namespaces(int pid)
{
	int i, ret;
	char path[256];
	int fds[MAX_NAMESPACES] = { -1 };
	int fds_joined[MAX_NAMESPACES] = { 0 };

	for (i = 0; namespaces[i].ns_file; i++) {
		std_sprintf(path, "/proc/%d/ns/%s", pid, namespaces[i].ns_file);
		fds[i] = sys_open(path, O_RDONLY, 0);
		if (fds[i] < 0) {
			print_on_level(COMPEL_LOG_ERROR, "open %s fail\n", path);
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
		print_on_level(COMPEL_LOG_DEBUG, "fds_joned[%d] = %d\n", i, fds_joined[i]);
	}


	// sys_setsid()

	/* We need to fork once again to join the PID namespace.  */
	pid = sys_clone(SIGCHLD, 0, NULL, NULL, 0);
	if (pid) {
		/* Just return the PID to the parent helper and exit.  */
		sys_exit(0);
	} else {
		/* Inside the grandchild process. The real process used for the container. */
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
	char path[32];
	char buf[BUF_SIZE];
	struct linux_dirent *d;
	int bpos;
	int curr_tid;

	curr_tid = sys_gettid();

	std_sprintf(path, "/proc/%d/task", pid);
	fd = sys_open(path, O_RDONLY, 0);
	if (fd < 0) {
		print_on_level(COMPEL_LOG_ERROR, "open %s fail, err = %d\n", path, fd);
		return -1;
	}

	for (;;) {
		nread = sys_getdents(fd, (struct linux_dirent *)buf, BUF_SIZE);
		if (nread == -1) {
			print_on_level(COMPEL_LOG_ERROR, "getdents of %s fail\n", path);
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


static int __used clone_threads(void)
{
	int i;
	long tid = 0;
	long err;

	/* pidfd is inherited from parent */
	for (i = 0; i < nr; i++) {
		/*
		 * The grandchild process and the template process in different
		 * pidns, using pidfd to cross pidns
		 */
		err = sys_prctl(PR_PERSONALIZED_CLONE, threads[i], (unsigned long)(&tid), pidfd, 0);
		print_on_level(COMPEL_LOG_DEBUG, "personalized clone: input tid = %d, return tid = %ld, err = %ld\n", threads[i], tid, err);
	}

	sys_close(pidfd);
	return 0;
}

static int fork_handle(struct fork_args *args)
{
	int pid;
	int dst_ppid;
	int dst_nspid;

	futex_set(&args->notify, 0);
	dst_ppid = args->dst_ppid;
	dst_nspid = args->dst_nspid;
	print_on_level(COMPEL_LOG_DEBUG, "dst_ppid = %d\n", dst_ppid);

	//FIXME: whether it is appropriate to isolate fd in the kernel?
	sys_prctl(PR_ISOLATE_FD, 1, 0, 0, 0);

	/*
	 * FIXME: handle different BACKWARDS
	 * TODO: To avoid cgroup_mutex/css_lock race, we can use sys_clone3 to
	 * join target cgroup directly. However, if cpu quota of target cgroup
	 * is too small, will slow down self.
	 */
	pid = sys_clone(SIGCHLD, 0, NULL, NULL, 0);

	if (!pid) {
		// TODO:
		// fix named fd
		// call post fork handle (call by runtime-agent???)

		int fd;
		char buf[32], *s;
		int size;

		// attach cgroup
		size = std_vprint_num(buf, sizeof(buf), sys_getpid(), &s);
		fd = sys_open("/sys/fs/cgroup/cpu/default/busybox/cgroup.procs", O_RDWR, 0);
		sys_write(fd, s, size);
		sys_close(fd);

		join_namespaces(dst_nspid);
		sys_prctl(PR_REPARENT, dst_ppid, 0, 0, 0);

		/* only grandchild reach here */
		print_on_level(COMPEL_LOG_DEBUG, "grandchild pid = %ld\n", sys_getpid());
		clone_threads();

		/* set childgrand pid */
		args->child_pid = sys_getpid();
		futex_set_and_wake(&args->notify, 1);

		return RETURN_FROM_CHILD;
	} else {
		int status;
		if (sys_wait4(pid, &status, 0, NULL) == -ECHILD) {
			print_on_level(COMPEL_LOG_DEBUG, "sys_wait4 error in waiting process:  %d\n", pid);
		}

		/* wait for grandchild */
		futex_wait_while(&args->notify, 0);
		print_on_level(COMPEL_LOG_DEBUG, "get grandchild pid = %d\n", args->child_pid);
	}

	return 0;
}

int parasite_daemon_cmd(int cmd, void *args)
{
	int pid;
	int ret = 0;
	common_t *c = args;

	if (!initialized) {
		/* init common args area */
		futex_set(&c->kick_parent, 0);
		futex_set(&c->kick_child, 0);

		pid = sys_getpid();
		get_threads(pid);
		pidfd = sys_pidfd_open(pid, 0);
		if (pidfd < 0) {
			print_on_level(COMPEL_LOG_ERROR, "open pidfd %d fail, err = %d\n",
					pid, pidfd);
			return -1;
		}
		initialized = 1;
	}

	switch (cmd) {
		case PARASITE_CMD_DRAIN_FDS:
			ret = drain_fds_handle(args);
			break;
		case PARASITE_CMD_FORK:
			ret = fork_handle(args);
			break;
		case PARASITE_CMD_REPLACE_FD:
			ret = replace_fd_handle(args);
			break;
		case PARASITE_CMD_DONE:
			ret = RETURN_FROM_CHILD;
			break;
		default:
			return -2;
	}

	return ret;
}
