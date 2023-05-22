#ifndef __SPY_H__
#define __SPY_H__

struct dst_ppid_data {
	int ns_root_fd;
	int ns_net_fd;
	int *nr_fds;
};

extern struct dst_ppid_data ddat;

struct parasite_ctl;
struct drain_args;

void infect_pstree(void);
int drain_fds_seized(struct parasite_ctl *ctl, struct drain_args *dfds, int nr_fds,
		int off, int *lfds);
int do_fork(int tpid, int dst_ppid);
void post_fork(void);

#endif
