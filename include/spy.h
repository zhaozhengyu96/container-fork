#ifndef __SPY_H__
#define __SPY_H__

struct udata {
	int ns_root_fd;		/* root fd of dst ppid */
	int netns_fd;		/* netns fd for dst ppid */
	int tpid_netns_fd;
	int host_netns_fd;
	int tpid_ns_root_fd;
	int *nr_fds;
};

struct parasite_ctl;

extern struct udata udat;
extern struct parasite_ctl **ctl_arr;

extern void init_tpid_data(int tpid);
extern int setup_alarm_handler(void);
extern void infect_one_task(int tpid, int pid_idx);
extern int init_template_process(int tpid, int pid_idx, int src_nspid, int dst_nspid);
extern int do_fork(int tpid, int dst_ppid);
extern void post_fork(int dst_ppid);

#endif
