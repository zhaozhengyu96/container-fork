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

/* The structure to store pid information */
struct pid_info {
	int pid;
	int ppid;
	struct hlist_node hash;
	int used;
	int capacity;
	int *children;
};


struct pid_info *alloc_pid_info(void)
{
	struct pid_info *p;

	p = malloc(sizeof(*p));
	p->used = 0;
	p->capacity = 16;
	p->children = malloc(16 * sizeof(int));

	return p;
}

int expand_capacity(struct pid_info *p)
{
	int *tmp;

	tmp = malloc((p->capacity + 16) * sizeof(int));
	memcpy(tmp, p->children, p->capacity * sizeof(int));

	free(p->children);
	p->capacity += 16;
	p->children = tmp;

	return 0;
}

void init_pid_hash(void)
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
void find_children(struct pid_info *parent)
{
	// FIXME: too small, change to int?
	char buff[1024];
	char path[64];
	DIR *dir;
	struct dirent *dirent;
	int pid = parent->pid;

	sprintf(path, "/proc/%d/task", pid);

	if ((dir = opendir(path)) == NULL) {
		printf("Open dir error...");
		exit(1);
	}

	while ((dirent = readdir(dir)) != NULL) {
		FILE *fp;
		char *tmp;

		if (strcmp(dirent->d_name, ".") == 0 || strcmp(dirent->d_name, "..") == 0) 
			continue;

		sprintf(path, "/proc/%d/task/%s/children", pid, dirent->d_name);
		fp = fopen(path, "r");
		if (fp == NULL) {
			printf("fopen %s fail\n", path);
			exit(0);
		}

		// FIXME: use while
		memset(buff, '\0', sizeof(buff));
		fgets(buff, sizeof(buff), fp);
		fclose(fp);

		tmp = strtok(buff, " ");
		while (tmp != NULL) {
			if (parent->used == parent->capacity)
				expand_capacity(parent);
			parent->children[parent->used++] = atoi(tmp);
			tmp = strtok(NULL, " ");
		}
	}

	closedir(dir);
}

void collect_pstree(int pid, int ppid)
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
