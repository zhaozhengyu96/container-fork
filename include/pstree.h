#ifndef __PSTREE_H__
#define __PSTREE_H__

#include <common/list.h>
#define PID_HASH_SIZE 127

struct pid_info {
	int pid;
	int ppid;
	struct hlist_node hash;
	int used;
	int capacity;
	int *children;
};
extern int *pid_array;
extern int nr_pids;

#define for_each_child(p, c)		\
	struct pid_info *(__##p) = get_pid_info(p);		\
	for (int i = 0; i < (__##p)->used && (c = (__##p)->children[i]); i++)

#define for_each_pid(p) 		\
	for (int j = 0; j < nr_pids && (p = pid_array[j]); j++)

extern int get_ppid(int pid);
extern struct pid_info *get_pid_info(int pid);
extern void dump_pids(void);
extern void init_pstree(int pid);

#endif
