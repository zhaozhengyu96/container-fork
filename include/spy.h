#ifndef __SPY_H__
#define __SPY_H__

struct udata {
	int ns_root_fd;		/* root fd of dst ppid */
	int netns_fd;		/* netns fd for dst ppid */
	int addr_ip[4];		/* container IP for dst ppid */
	int tpid_netns_fd;
	int tpid_addr_ip[4];
	int host_netns_fd;
	int tpid_ns_root_fd;
	int *nr_fds;
	int external_tcp;
};

struct parasite_ctl;

extern struct udata udat;
extern struct parasite_ctl **ctl_arr;

extern void init_tpid_data(int tpid);
extern int init_template_process(int src_nspid, int pid_idx);
extern int setup_alarm_handler(void);
extern void infect_one_task(int tpid, int pid_idx);
extern void resume_task(struct parasite_ctl *ctl);
extern int do_fork(int tpid, int dst_ppid);
extern int post_fork(int dst_ppid);

#endif
