#include <stdio.h>
#include <assert.h>
#include <string.h>
#include <dirent.h>
#include <unistd.h>
#include <sys/syscall.h>
#include <sys/stat.h>
#include <stdlib.h>
#include <limits.h>

#include "syscall.h"
#include "pstree.h"
#include "pr.h"
#include "common/xmalloc.h"
#include "util.h"

static struct hlist_head pid_hash[PID_HASH_SIZE];
int nr_pids;
int *pid_array;


static void init_pid_hash(void)
{
	int i;

	for (i = 0; i < PID_HASH_SIZE; i++)
		INIT_HLIST_HEAD(&pid_hash[i]);
}

int get_ppid(int pid)
{
	struct pid_info *p;

	hlist_for_each_entry(p, &pid_hash[pid % PID_HASH_SIZE], hash) {
		if (p->pid == pid)
			return p->ppid;
	}

	return -1;
}

struct pid_info *get_pid_info(int pid)
{
	struct pid_info *p;

	hlist_for_each_entry(p, &pid_hash[pid % PID_HASH_SIZE], hash) {
		if (p->pid == pid)
			return p;
	}

	return NULL;
}

void dump_pids(void)
{
	int i;
	struct pid_info *p;

	for (i = 0; i < PID_HASH_SIZE; i++) {
		if (hlist_empty(&pid_hash[i]))
			continue;

		hlist_for_each_entry(p, &pid_hash[i], hash) {
			pr_debug("pid = %d, ppid = %d\n", p->pid, get_ppid(p->pid));
		}
	}
}

/*
 * Get child pids from /proc/pid/task/tid/children
 */
static int find_children(struct pid_info *parent)
{
	char path[64];
	DIR *dir;
	struct dirent *dirent;
	int child_pid;
	int pid = parent->pid;
	int *array = NULL;
	int batch = 32;
	int capacity;
	int nr = 0;

	sprintf(path, "/proc/%d/task", pid);

	dir = opendir(path);
	if (!dir) {
		pr_err("Open dir error.");
		return -1;
	}

	while ((dirent = readdir(dir)) != NULL) {
		FILE *fp;
		int *tmp;

		if (dirent->d_name[0] == '.')
			continue;

		sprintf(path, "/proc/%d/task/%s/children", pid, dirent->d_name);
		fp = fopen(path, "r");
		if (fp == NULL) {
			pr_err("fopen %s fail\n", path);
			return -1;
		}

		while (fscanf(fp, "%d", &child_pid) != EOF) {
			if (nr == 0) {
				capacity = batch;
				array = xmalloc(capacity * sizeof(int));
			} else if (nr == capacity) {
				capacity += batch;
				tmp = realloc(array, capacity * sizeof(int));
				if (!tmp) {
					xfree(array);
					closedir(dir);
					pr_err("alloc tmp failed\n");
					return -1;
				}
				array = tmp;
			}

			array[nr++] = child_pid;
		}
		fclose(fp);
	}

	parent->children = array;
	parent->nr_child = nr;
	closedir(dir);

	return 0;
}

static int find_threads(struct pid_info *self)
{
	char path[64];
	DIR *dir;
	struct dirent *dirent;
	int *array = NULL;
	int batch = 32;
	int capacity;
	int nr = 0;

	sprintf(path, "/proc/%d/task", self->pid);
	dir = opendir(path);
	if (!dir) {
		pr_err("Open dir %s error...", path);
		return -1;
	}

	while ((dirent = readdir(dir))) {
		int *tmp;
		int th;

		/* We expect numbers only here */
		if (dirent->d_name[0] == '.')
			continue;

		/* exclude self */
		th = atoi(dirent->d_name);
		if (th == self->pid)
			continue;

		if (nr == 0) {
			capacity = batch;
			array = xmalloc(capacity * sizeof(int));
		} else if (nr == capacity) {
			capacity += batch;
			tmp = realloc(array, capacity * sizeof(int));
			if (!tmp) {
				xfree(array);
				closedir(dir);
				pr_err("alloc tmp failed\n");
				return -1;
			}
			array = tmp;
		}

		array[nr++] = th;
	}

	self->threads = array;
	self->nr_thread = nr;
	closedir(dir);

	return 0;
}

static inline int parse_cred_id(char *str)
{
	char *last;
	int val;

	last = strrchr(str, '\t');
	if (!last || sscanf(last, "%d", &val) != 1) {
		pr_err("Unable to parse: %s\n", str);
		return -1;
	}

	return val;
}

static int parse_virt_cred(int pid, struct pid_info *p)
{
	FILE *f;
	char buf[256];

	sprintf(buf, "/proc/%d/status", pid);
	f = fopen(buf, "r");
	if (!f) {
		pr_err("Unable to open proc status file\n");
		return -1;
	}

	while (fgets(buf, sizeof(buf), f)) {
		if (!strncmp(buf, "NStgid:", 7)) {
			p->vtgid = parse_cred_id(buf);
			continue;
		}

		if (!strncmp(buf, "NSpid:", 6)) {
			p->vpid = parse_cred_id(buf);
			continue;
		}

		if (!strncmp(buf, "NSpgid:", 7)) {
			p->vpgid = parse_cred_id(buf);
			continue;
		}

		if (!strncmp(buf, "NSsid:", 6)) {
			p->vsid = parse_cred_id(buf);
			/* the last one */
			break;
		}
	}

	fclose(f);
	return 0;
}

static int collect_pstree(int pid, int ppid)
{
	struct pid_info *p;
	int i;

	p = xmalloc(sizeof(*p));
	p->pid = pid;
	p->ppid = ppid;
	p->pidfd = syscall(SYS_pidfd_open, pid, 0);
	if (p->pidfd < 0) {
		pr_err("Can't get pidfd %d\n", pid);
		return -1;
	}

	if (parse_virt_cred(pid, p)) {
		pr_err("parse_virt_cred failed for pid:%d\n", pid);
		return -1;
	}
	hlist_add_head(&p->hash, &pid_hash[pid % PID_HASH_SIZE]);
	nr_pids++;

	if (find_children(p)) {
		pr_err("find_children failed for pid:%d\n", p->pid);
		return -1;
	}

	if (find_threads(p)) {
		pr_err("find_threads failed for pid:%d\n", p->pid);
		return -1;
	}

	for (i = 0; i < p->nr_child; i++) {
		if (collect_pstree(p->children[i], pid)) {
			pr_err("collect_pstree for children of pid(%d) failed\n", pid);
			return -1;
		}
	}

	return 0;
}

/*
 * sort pids by BFS
 */
static int build_pid_array(int pid)
{
	struct pid_info *p;
	int c;
	int i = 0;
	int last = 0;
	int idx;

	pid_array = xmalloc(nr_pids * sizeof(int));
	if (!pid_array) {
		pr_err("malloc pid_array failed.");
		return -1;
	}

	p = get_pid_info(pid);
	if (!p) {
		pr_err("get_pid_info failed\n");
		return -1;
	}

	pid_array[i++] = pid;

	while (1) {
		int j;

		for (j = 0; j < p->nr_child; j++) {
			pid_array[i++] = p->children[j];
		}

		if (last == nr_pids - 1)
			break;

		p = get_pid_info(pid_array[++last]);
		if (!p) {
			pr_err("get_pid_info failed\n");
			return -1;
		}
	}

	return 0;
}

/*
 * everyone should call me before using other pstree functions.
 */
int init_pstree(int pid)
{
	int i;
	int j = 0;
	struct pid_info *p;

	init_pid_hash();
	if (collect_pstree(pid, -1)) {
		pr_err("collect_pstree failed\n");
		return -1;
	}
	if (build_pid_array(pid)) {
		pr_err("build_pid_array failed\n");
		return -1;
	}

	return 0;
}
