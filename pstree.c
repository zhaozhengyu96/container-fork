#include <stdio.h>
#include <assert.h>
#include <string.h>
#include <dirent.h>
#include <sys/stat.h>
#include <stdlib.h>
#include <limits.h>

#include <common/list.h>

#define PID_HASH_SIZE 127
static struct hlist_head pid_hash[PID_HASH_SIZE];
static int nr_pids;
int *pid_array;

/* The structure to store pid information */
struct pid_info {
	int pid;
	int ppid;
	struct hlist_node hash;
	int used;
	int capacity;
	int *children;
};

#define for_each_child(p, c)		\
	struct pid_info *(__##p) = get_pid_info(p);		\
	for (int i = 0; i < (__##p)->used && (c = (__##p)->children[i]); i++)

#define for_each_pid(p) 		\
	for (int j = 0; j < nr_pids && (p = pid_array[j]); j++)

static struct pid_info *alloc_pid_info(void)
{
	struct pid_info *p;

	p = malloc(sizeof(*p));
	p->used = 0;
	p->capacity = 16;
	p->children = malloc(16 * sizeof(int));

	return p;
}

static int expand_capacity(struct pid_info *p)
{
	int *tmp;

	tmp = malloc((p->capacity + 16) * sizeof(int));
	memcpy(tmp, p->children, p->capacity * sizeof(int));

	free(p->children);
	p->capacity += 16;
	p->children = tmp;

	return 0;
}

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
			printf("pid = %d, ppid = %d\n", p->pid, get_ppid(p->pid));
		}
	}
}

/*
 * Get child pids from /proc/pid/task/tid/children
 */
static void find_children(struct pid_info *parent)
{
	char path[64];
	DIR *dir;
	struct dirent *dirent;
	int child_pid;
	int pid = parent->pid;

	sprintf(path, "/proc/%d/task", pid);

	if ((dir = opendir(path)) == NULL) {
		printf("Open dir error...");
		exit(1);
	}

	while ((dirent = readdir(dir)) != NULL) {
		FILE *fp;

		if (strcmp(dirent->d_name, ".") == 0 || strcmp(dirent->d_name, "..") == 0) 
			continue;

		sprintf(path, "/proc/%d/task/%s/children", pid, dirent->d_name);
		fp = fopen(path, "r");
		if (fp == NULL) {
			printf("fopen %s fail\n", path);
			exit(0);
		}

		while (fscanf(fp, "%d", &child_pid) != EOF) {
			if (parent->used == parent->capacity)
				expand_capacity(parent);
			parent->children[parent->used++] = child_pid;
		}
		fclose(fp);
	}

	closedir(dir);
}

static void collect_pstree(int pid, int ppid)
{
	struct pid_info *p;

	p = alloc_pid_info();
	p->pid = pid;
	p->ppid = ppid;
	hlist_add_head(&p->hash, &pid_hash[pid % PID_HASH_SIZE]);
	nr_pids++;

	find_children(p);

	for (int i = 0; i < p->used; i++) {
		collect_pstree(p->children[i], pid);
	}
}

/*
 * sort pids by BFS
 */
static void build_pid_array(int pid)
{
	struct pid_info *p;
	int c;
	int i = 0;
	int last = 0;
	int idx;

	pid_array = malloc(nr_pids * sizeof(int));

	p = get_pid_info(pid);
	if (!p)
		return;

	pid_array[i++] = pid;

	while (1) {
		int j;

		for (j = 0; j < p->used; j++) {
			pid_array[i++] = p->children[j];
		}

		if (last == nr_pids - 1)
			break;

		p = get_pid_info(pid_array[++last]);
	}
}

/*
 * everyone should call me before using other pstree functions.
 */
void init_pstree(int pid)
{
	int i;
	int j = 0;
	struct pid_info *p;

	init_pid_hash();
	collect_pstree(pid, -1);
	build_pid_array(pid);
}

#if 0
void main(int argc, char *argv[])
{
	int pid = atoi(argv[1]);
	int idx;
	int p;

	printf("start pid = %d\n", pid);

	init_pstree(pid);
	dump_pids();

	for_each_pid(p) {
		printf("%d\n", p);
	}

	for_each_child(pid, p) {
		printf("child %d\n", p);
	}
}
#endif
