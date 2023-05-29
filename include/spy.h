#ifndef __SPY_H__
#define __SPY_H__

struct udata {
	int ns_root_fd;		/* root fd of dst ppid */
	int netns_fd;		/* netns fd for dst ppid */
	int tpid_netns_fd;
	int host_netns_fd;
	int tpid_mntns_fd;
	int *nr_fds;
};

extern struct udata udat;

struct parasite_ctl;
struct drain_args;

void init_tpid_data(int tpid);
void infect_pstree(void);
int drain_fds_seized(struct parasite_ctl *ctl, struct drain_args *dfds, int nr_fds,
		int off, int *lfds);
int do_fork(int tpid, int dst_ppid);
void post_fork(void);

#endif
