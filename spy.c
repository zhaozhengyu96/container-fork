#include <stdio.h>
#include <unistd.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <sys/ptrace.h>

#include <compel/log.h>
#include <compel/infect-rpc.h>

#include "pie/parasite.h"
#include "pstree.h"

#define PARASITE_CMD_FORK PARASITE_USER_CMDS
#define PAIR_PID_HASH_SIZE 127

struct pair_pid_info {
	int pid;
	int peer_pid;
	struct hlist_node hash;
};

static struct hlist_head pair_pid_hash[PAIR_PID_HASH_SIZE];

void init_pair_pid_hash(void)
{
	int i;

	for (i = 0; i < PAIR_PID_HASH_SIZE; i++)
		INIT_HLIST_HEAD(&pair_pid_hash[i]);
}

void add_pair_pid_hash(int pid, int peer_pid)
{
	struct pair_pid_info *pr;
	pr = (struct pair_pid_info *)malloc(sizeof *pr);
	pr->pid = pid;
	pr->peer_pid = peer_pid;
	hlist_add_head(&pr->hash, &pair_pid_hash[pid % PAIR_PID_HASH_SIZE]);
}

int get_pair_pid(int pid)
{
	struct pair_pid_info *p;

	hlist_for_each_entry(p, &pair_pid_hash[pid % PAIR_PID_HASH_SIZE], hash) {
		if (p->pid == pid)
			return p->peer_pid;
	}
	return -1;
}


static void print_vmsg(unsigned int lvl, const char *fmt, va_list parms)
{
	printf("\tLC%u: ", lvl);
	vprintf(fmt, parms);
}

/* dst_cpid is the target container init process id */
int do_infection(int tpid, int dst_ppid, int dst_cpid, int *peer_pid)
{
#define err_and_ret(msg)              \
	do {                          \
		fprintf(stderr, msg); \
		return -1;            \
	} while (0)

	int state;
	struct parasite_ctl *ctl;
	struct infect_ctx *ictx;

	compel_log_init(print_vmsg, COMPEL_LOG_DEBUG);

	printf("Stopping task\n");
	state = compel_stop_task(tpid);
	if (state < 0)
		err_and_ret("Can't stop task");

	printf("Preparing parasite ctl\n");
	ctl = compel_prepare(tpid);
	if (!ctl)
		err_and_ret("Can't prepare for infection");

	printf("Configuring contexts\n");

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

	printf("Infecting\n");
	if (compel_infect(ctl, 1, PARASITE_ARG_SIZE_MIN))
		err_and_ret("Can't infect victim");

	/*
	 * Now get the area with arguments and run two
	 * commands one by one.
	 */
	struct pair_pid {
		int ppid;
		int cpid;
		int new_pid;
	};
	struct pair_pid *args;
	args = compel_parasite_args(ctl, struct pair_pid);
	args->ppid = dst_ppid;
	args->cpid = dst_cpid;

	printf("Running cmd 1\n");
	if (compel_rpc_call_sync(PARASITE_CMD_FORK, ctl))
		err_and_ret("Can't run parasite command 1");

	/* printf("Curing\n"); */
	/* if (compel_cure(ctl)) */
	/* 	err_and_ret("Can't cure victim"); */

	/* if (compel_resume_task(tpid, state, state)) */
	/* 	err_and_ret("Can't unseize task"); */

	*peer_pid = args->new_pid;
	printf("Done\n");
	return 0;
}

int do_fork(int tpid, int dst_pid)
{
	int p;

	init_pstree(tpid);
	add_pair_pid_hash(tpid, 1);

	for_each_pid(p) {
		//don't clone the template container init process
		if (p == tpid)
			continue;
		int tpid_ppid, tpid_ppid_pair, peer_pid;
		tpid_ppid = get_ppid(p);
		tpid_ppid_pair = get_pair_pid(tpid_ppid);
		if (do_infection(p, tpid_ppid_pair, dst_pid, &peer_pid))
			return -1;

		add_pair_pid_hash(p, peer_pid);
	}

	return 0;
}
