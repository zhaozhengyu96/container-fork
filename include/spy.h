#ifndef __SPY_H__
#define __SPY_H__

struct parasite_ctl;
struct drain_args;
struct fd_opts;

void infect_pstree(void);
int drain_fds_seized(struct parasite_ctl *ctl, struct drain_args *dfds, int nr_fds,
		int off, int *lfds, struct fd_opts *opts);
int do_fork(int tpid, int dst_ppid);
void post_fork(void);

#endif
