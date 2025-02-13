/*
 * This file is partially copied from https://github.com/checkpoint-restore/criu
 * SPDX-License-Identifier: GPL-2.0
 *
 * This file may have been modified by Bytedance Ltd. and/or its affiliates
 * ("Bytedance's Modifications"). All Bytedance's Modifications are Copyright
 * (2023-2025) Bytedance Ltd. and/or its affiliates.
 */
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

struct pstree_ctx tmpl_ctx = {
	.flags = DUMP_THREAD | DUMP_PIDFD | DUMP_CRED,
	.nr_pids = 0,
	.nr_tids = 0,
};

int get_ppid(int pid)
{
	struct pid_info *p;

	hlist_for_each_entry(p, &tmpl_ctx.hash[pid % PID_HASH_SIZE], hash) {
		if (p->pid == pid)
			return p->ppid;
	}

	return -1;
}

struct pid_info *get_pid_info(int pid)
{
	struct pid_info *p;

	hlist_for_each_entry(p, &tmpl_ctx.hash[pid % PID_HASH_SIZE], hash) {
		if (p->pid == pid)
			return p;
	}

	return NULL;
}

int get_thread_nr(int pid)
{
	return get_pid_info(pid)->nr_thread;
}

void show_pids(void)
{
	int i;
	struct pid_info *p;

	if (!show_debug_info())
		return;

	for (i = 0; i < PID_HASH_SIZE; i++) {
		if (hlist_empty(&tmpl_ctx.hash[i]))
			continue;

		hlist_for_each_entry(p, &tmpl_ctx.hash[i], hash) {
			pr_debug("pid = %d, ppid = %d\n", p->pid, get_ppid(p->pid));
		}
	}
}

static inline int *add_one_elem(int *ptr, int val, int *used, int *capacity)
{
#define BATCH 32
	if (*used == 0) {
		/* first allocate */
		*capacity = BATCH;
		ptr = xmalloc(*capacity * sizeof(int));
		if (!ptr)
			return NULL;
	} else if (*used == *capacity) {
		/* expand */
		*capacity += BATCH;
		if (xrealloc_safe(&ptr, *capacity * sizeof(int)))
			return NULL;
	}

	ptr[(*used)++] = val;
	return ptr;
}


/*
 * Get child pids from /proc/pid/task/tid/children,
 * and get threads from /proc/pid/task.
 */
static int find_children(struct pid_info *parent, struct pstree_ctx *ctx)
{
	char path[PROC_PATH_MAX];
	DIR *dir;
	struct dirent *dirent;
	int pid = parent->pid;
	int *ptr1, *ptr2;
	int c1, c2;
	int nr1 = 0;
	int nr2 = 0;

	sprintf(path, "/proc/%d/task", pid);

	dir = opendir(path);
	if (!dir) {
		pr_perror("Open dir error");
		return -1;
	}

	while ((dirent = readdir(dir)) != NULL) {
		FILE *fp;
		int child_pid;
		int tid;

		if (dirent->d_name[0] == '.')
			continue;

		/* collect thread */
		if (ctx->flags & DUMP_THREAD) {
			tid = atoi(dirent->d_name);
			ptr1 = add_one_elem(ptr1, tid, &nr1, &c1);
			if (!ptr1) {
				pr_err("store tid failed\n");
				return -1;
			}
		}

		sprintf(path, "/proc/%d/task/%s/children", pid, dirent->d_name);
		fp = fopen(path, "r");
		if (fp == NULL) {
			pr_perror("fopen %s fail", path);
			return -1;
		}

		/* collect child process */
		while (fscanf(fp, "%d", &child_pid) != EOF) {
			ptr2 = add_one_elem(ptr2, child_pid, &nr2, &c2);
			if (!ptr2) {
				pr_err("store child pid failed\n");
				return -1;
			}
		}
		fclose(fp);
	}

	if (ctx->flags & DUMP_THREAD) {
		parent->threads = ptr1;
		parent->nr_thread = nr1;
		ctx->nr_tids += nr1;
	}

	parent->children = ptr2;
	parent->nr_child = nr2;
	closedir(dir);
	return 0;
}

static inline int parse_cred_id(char *str)
{
	char *last;
	int val;

	last = strrchr(str, '\t');
	if (!last || sscanf(last, "%d", &val) != 1) {
		pr_perror("Unable to parse: %s", str);
		return -1;
	}

	return val;
}

static int parse_virt_cred(int pid, struct pid_info *p)
{
	FILE *f;
	char buf[PROC_STR_MAX];

	sprintf(buf, "/proc/%d/status", pid);
	f = fopen(buf, "r");
	if (!f) {
		pr_perror("Unable to open proc status file");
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

int collect_pstree(int pid, int ppid, struct pstree_ctx *ctx)
{
	struct pid_info *p;
	int i;

	p = xmalloc(sizeof(*p));
	p->pid = pid;
	p->ppid = ppid;
	hlist_add_head(&p->hash, &ctx->hash[pid % PID_HASH_SIZE]);
	ctx->nr_pids++;

	if (ctx->flags & DUMP_PIDFD) {
		p->pidfd = syscall(SYS_pidfd_open, p->pid, 0);
		if (p->pidfd < 0) {
			pr_perror("Can't get pidfd %d", p->pid);
			return -1;
		}
	}

	if (ctx->flags & DUMP_CRED) {
		if (parse_virt_cred(p->pid, p)) {
			pr_err("parse_virt_cred failed for pid:%d\n", p->pid);
			return -1;
		}
	}

	if (find_children(p, ctx)) {
		pr_err("find_children failed for pid:%d\n", p->pid);
		return -1;
	}

	for (i = 0; i < p->nr_child; i++) {
		if (collect_pstree(p->children[i], pid, ctx)) {
			pr_err("collect_pstree for children of pid(%d) failed\n", pid);
			return -1;
		}
	}

	return 0;
}

/*
 * sort pids by BFS
 */
static int build_pid_array(int pid, struct pstree_ctx *ctx)
{
	struct pid_info *p;
	int *pid_array;
	int i = 0;
	int last = 0;

	pid_array = xmalloc(ctx->nr_pids * sizeof(int));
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

		if (last == ctx->nr_pids - 1)
			break;

		p = get_pid_info(pid_array[++last]);
		if (!p) {
			pr_err("get_pid_info failed\n");
			return -1;
		}
	}

	ctx->pid_array = pid_array;
	return 0;
}

/*
 * Return 1 for changed;
 * Return 0 for not changed;
 * Return -1 for error;
 */
int pstree_changed(int pid)
{
	int i;
	struct pid_info *p, *tmp;
	struct pstree_ctx ctx = {
		.flags = DUMP_THREAD,
		.nr_pids = 0,
		.nr_tids = 0,
	};

	init_pid_hash(&ctx);
	if (collect_pstree(pid, -1, &ctx)) {
		pr_err("collect_pstree failed\n");
		return -1;
	}

	if (ctx.nr_tids != tmpl_ctx.nr_tids)
		return 1;

	for (i = 0; i < PID_HASH_SIZE; i++) {
		hlist_for_each_entry(p, &ctx.hash[i], hash) {
			tmp = get_pid_info(p->pid);
			if (!tmp || tmp->nr_thread != p->nr_thread)
				return 1;
			if (memcmp(tmp->threads, p->threads, sizeof(int) * p->nr_thread))
				return 1;
		}
	}

	return 0;
}

/*
 * The vpid means the pid in container. For now, process number
 * in container is very small ( < 10), it's fine to traverse hash
 * table.
 */
int get_host_pid(int vpid, struct pstree_ctx *ctx)
{
	int i;
	struct pid_info *p;

	for (i = 0; i < PID_HASH_SIZE; i++) {
		hlist_for_each_entry(p, &ctx->hash[i], hash) {
			if (p->vpid == vpid)
				return p->pid;
		}
	}

	return -1;
}

/*
 * everyone should call me before using other pstree functions.
 */
int init_pstree(int pid)
{
	init_pid_hash(&tmpl_ctx);

	if (collect_pstree(pid, -1, &tmpl_ctx)) {
		pr_err("collect_pstree failed\n");
		return -1;
	}

	if (build_pid_array(pid, &tmpl_ctx)) {
		pr_err("build_pid_array failed\n");
		return -1;
	}

	return 0;
}
