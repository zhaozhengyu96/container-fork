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

extern struct udata udat;

extern void init_tpid_data(int tpid);
extern void infect_pstree(void);
extern int init_template_pstree(int tpid, int dst_nspid);
extern int do_fork(int tpid, int dst_ppid);
extern void post_fork(int dst_ppid);

#endif
