/*
 * Copyright 2023-2025 Bytedance Ltd. and/or its affiliates
 * SPDX-License-Identifier: GPL-2.0
 */
#include "kerndat.h"
#include "spy.h"
#include "pstree.h"
#include "sockets.h"
#include "fdtree.h"
#include "memory.h"
#include "files.h"
#include "pr.h"

#undef LOG_PREFIX
#define LOG_PREFIX	"checker: "

extern int nr_chk_err;
extern int init_memory(void);

static DECLARE_KCMP_TREE(vm_tree, KCMP_VM);
static DECLARE_KCMP_TREE(files_tree, KCMP_FILES);
static DECLARE_KCMP_TREE(sighand_tree, KCMP_SIGHAND);

static int dump_task_kobj_ids(int pid)
{
	int new;
	struct kid_elem elem;
	int id;

	elem.pid = pid;
	elem.idx = 0;   /* really 0 for all */
	elem.genid = 0;

	new = 0;
	if (!kid_generate_gen(&vm_tree, &elem, &new)) {
		pr_err("Can't make VM id for %d\n", pid);
		return -1;
	} else if (!new) {
		nr_chk_err++;
		pr_err("Share memory space among processes are not supported, "
		       "pid = %d\n", pid);
	}

	new = 0;
	if (!kid_generate_gen(&files_tree, &elem, &new)) {
		pr_err("Can't make FILES id for %d\n", pid);
		return -1;
	} else if (!new) {
		nr_chk_err++;
		pr_err("Share fd table among processes are not supported, "
		       "pid = %d\n", pid);
	}

	new = 0;
	if(!kid_generate_gen(&sighand_tree, &elem, &new)) {
		pr_err("Can't make IO id for %d\n", pid);
		return -1;
	} else if (!new) {
		nr_chk_err++;
		pr_err("Share sighand table among processes are not supported, "
		       "pid = %d\n", pid);
	}

	return 0;
}

int fd_uid_checker(struct fd_desc *d)
{
	struct stat st;
	int fd, ret = -1;

	fd = open_as_lfd(d->pid, d->fd);
	if (fd < 0) {
		pr_err("open_as_lfd failed\n");
		return -1;
	}

	if (fstat(fd, &st)) {
		pr_perror("Can't get file stat (%i)", fd);
		goto err;
	}

	if (st.st_uid) {
		pr_err("Currently only supports root users\n");
		goto err;
	}

	ret = 0;
err:
	close(fd);
	return ret;
}

int sanity_check(int tpid)
{
	struct fd_desc *d;
	int p, i;

	if (kerndat_init()) {
		pr_err("kerndat_init failed.\n");
		return -1;
	}

	if (init_tpid_data(tpid)) {
		pr_err("init_tpid_data failed.\n");
		return -1;
	}

	if (init_pstree(tpid)) {
		pr_err("init_pstree failed.\n");
		return -1;
	}

	/* stop task (but don't infect task) */
	for_each_pid_no_first(p, i) {
		if (stop_one_task(p))
			return -1;
	}

	if (pstree_changed(tpid)) {
		pr_err("template pstree changed during stopping\n");
		return -1;
	}

	if (init_memory()) {
		pr_err("init memory failed.\n");
		return -1;
	}

	if (collect_sockets(NULL)) {
		pr_err("collect_sockets failed\n");
		return -1;
	}


	fd_tree_init();
	pthread_spin_init(&memfds_lock, 0);
	for_each_pid_no_first(p, i) {
		if (build_fdtree(i))
			nr_chk_err++;
	}

	/* print unsupported fd flags */
	for_each_fd_desc(d) {
		if (dump_fd_desc(d))
			nr_chk_err++;

		if (fd_uid_checker(d))
			nr_chk_err++;
	}

	for_each_pid_no_first(p, i) {
		if (collect_mappings(i))
			return -1;
	}

	for_each_pid_no_first(p, i) {
		if (dump_task_fs(i))
			nr_chk_err++;
	}

	/* check clone flags */
	for_each_pid_no_first(p, i) {
		if (dump_task_kobj_ids(p))
			return -1;
	}

	/* TODO: check vma flags */
	return 0;
}
