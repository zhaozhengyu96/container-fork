/*
 * This file is partially copied from https://github.com/checkpoint-restore/criu
 * SPDX-License-Identifier: GPL-2.0
 *
 * This file may have been modified by Bytedance Ltd. and/or its affiliates
 * ("Bytedance's Modifications"). All Bytedance's Modifications are Copyright
 * (2023-2025) Bytedance Ltd. and/or its affiliates.
 */
#ifndef __SPY_H__
#define __SPY_H__
#include <sys/un.h>
#include <compel/cmd.h>

struct udata {
	int src_nspid;		/* init pid of template container */
	int dst_nspid;		/* init pid of target (dst) container */
	int ns_root_fd;		/* root fd of dst ppid */
	int netns_fd;		/* netns fd for dst ppid */
	int addr_ip[4];		/* container IP for dst ppid */
	int tpid_netns_fd;
	int tpid_addr_ip[4];
	int host_netns_fd;
	int tpid_ns_root_fd;
	int *nr_fds;
	int *nr_epolls;
	int external_tcp;
	capability_t *tmpl_cap;
	struct pnd_siginfo_t *pnd_si;
	mutex_t *m;		/* mutex to sync fork_children threads */
};

struct pnd_siginfo_t {
	int nr_priv;
	int nr_shared;
	siginfo_t *priv_si;	/* signals from the per-thread signal queue */
	siginfo_t *shared_si;	/* signals from the process-wide signal queue */
};

typedef struct {
	int sk;			/* temp socket in netns of dst ppid */
	int tsock;		/* new tsock used by worker and child template process */
	int memfd;		/* temp memfd helps to isolate parasite args area */
	struct sockaddr_un saddr;
	int sk_len;		/* len of unix socket addr */
} tsock_channel_t;

struct parasite_ctl;

extern struct udata udat;
extern struct parasite_ctl **ctl_arr;

extern int init_tpid_data(int tpid);
extern int init_template_process(int pid_idx);
extern int fork_children(int dst_nspid, tsock_channel_t tsock_ch[]);
extern int setup_alarm_handler(void);
extern int raise_task_cap(int pid_idx);
extern int stop_one_task(int tpid);
extern int dump_pending_signals(int pid_idx);
extern int infect_one_task(int pid_idx);
extern int resume_task(int pid_idx);
extern int isolate_tasks(int dst_ppid, tsock_channel_t tsock_ch[]);

#endif
