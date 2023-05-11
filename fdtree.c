/*
 * Borrow code from kcmp-ids.c, excluding kcmp_epoll.
 */
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <dirent.h>
#include <unistd.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <errno.h>
#include <fcntl.h>

#include "common/compiler.h"
//#include "log.h"
#include "pr.h" // for pr_info, pr_err, pr_debug needed by xmalloc.h
#include "common/xmalloc.h"
#include "common/bug.h"
#include "rbtree.h"
#include "fdtree.h"
#include "pstree.h"

/*
 * We track shared files by global rbtree, where each node might
 * be a root for subtree. The reason for that is the nature of data
 * we obtain from operating system.
 *
 * Basically OS provides us two ways to distinguish files
 *
 *  - information obtained from fstat call
 *  - shiny new sys_kcmp system call (which may compare the file descriptor
 *    pointers inside the kernel and provide us order info)
 *
 * So, to speedup procedure of searching for shared file descriptors
 * we use both techniques. From fstat call we get that named general file
 * IDs (genid) which are carried in the main rbtree.
 *
 * In case if two genid are the same -- we need to use a second way and
 * call for sys_kcmp. Thus, if kernel tells us that files have identical
 * genid but in real they are different from kernel point of view -- we assign
 * a second unique key (subid) to such file descriptor and put it into a subtree.
 *
 * So the tree will look like
 *
 *               (root)
 *               genid-1
 *              /    \
 *         genid-2  genid-3
 *            / \    / \
 *
 * Where each genid node might be a sub-rbtree as well
 *
 *               (genid-N)
 *               /      \
 *           subid-1   subid-2
 *            / \       / \
 *
 * Carrying two rbtree at once allow us to minimize the number
 * of sys_kcmp syscalls, also to collect and dump file descriptors
 * in one pass.
 */
enum kcmp_type {
	KCMP_FILE,
	KCMP_VM,
	KCMP_FILES,
	KCMP_FS,
	KCMP_SIGHAND,
	KCMP_IO,
	KCMP_SYSVSEM,
	KCMP_EPOLL_TFD,

	KCMP_TYPES,
};

struct kid_tree {
	struct rb_root root;
	unsigned int kcmp_type;
	unsigned long subid;
};

struct kid_elem {
	pid_t pid;
	unsigned int genid;
	unsigned int idx;
};

struct kid_entry {
	struct rb_node node;

	struct rb_root subtree_root;
	struct rb_node subtree_node;

	uint32_t subid; /* subid is always unique */
	struct kid_elem elem;
} __aligned(sizeof(long));


#define SHREAD_FID_CAPACITY 64

struct shared_fid_head shared_fid_cache[SHREAD_FID_CAPACITY];
unsigned int shared_fid_used = 0;
static unsigned int max_shared_file_kid = 0;

static void add_fid_node(struct hlist_head *head, pid_t pid, int fd)
{
	struct fid_node *fid_node = xmalloc(sizeof(struct fid_node));
	BUG_ON(fid_node == NULL);

	fid_node->pid = pid;
	fid_node->fd = fd;

	hlist_add_head(&fid_node->node, head);
}

static void fid_add(struct kid_entry *entry, struct kid_elem *elem)
{
	int is_new_fid = 0;
	int n;

	if (entry->subid > max_shared_file_kid) {
		is_new_fid = 1;
		max_shared_file_kid = entry->subid;
	} else {
		int i;

		for (i = shared_fid_used - 1; i >= 0; i--) {
			if (shared_fid_cache[i].kid == entry->subid) {
				n = i;
				break;
			}
		}
		if (i < 0)
			is_new_fid = 1;
	}
	if (is_new_fid) {
		BUG_ON(shared_fid_used >= SHREAD_FID_CAPACITY);
		n = shared_fid_used;
		shared_fid_used++;

		INIT_HLIST_HEAD(&shared_fid_cache[n].head);
		shared_fid_cache[n].kid = entry->subid;

		add_fid_node(&shared_fid_cache[n].head,
			     entry->elem.pid, entry->elem.idx);
	}
	add_fid_node(&shared_fid_cache[n].head,
		     elem->pid, elem->idx);
}

static struct kid_entry *alloc_kid_entry(struct kid_tree *tree, struct kid_elem *elem)
{
	struct kid_entry *e;

	e = xmalloc(sizeof(*e));
	if (!e)
		goto err;

	e->subid = tree->subid++;
	e->elem = *elem;

	/* Make sure no overflow here */
	BUG_ON(!e->subid);

	rb_init_node(&e->node);
	rb_init_node(&e->subtree_node);
	e->subtree_root = RB_ROOT;
	rb_link_and_balance(&e->subtree_root, &e->subtree_node, NULL, &e->subtree_root.rb_node);
err:
	return e;
}

static uint32_t kid_generate_sub(struct kid_tree *tree, struct kid_entry *e, struct kid_elem *elem, int *new_id)
{
	struct rb_node *node = e->subtree_root.rb_node;
	struct kid_entry *sub = NULL;

	struct rb_node **new = &e->subtree_root.rb_node;
	struct rb_node *parent = NULL;

	BUG_ON(!node);

	while (node) {
		struct kid_entry *this = rb_entry(node, struct kid_entry, subtree_node);
		int ret = syscall(SYS_kcmp, this->elem.pid, elem->pid, tree->kcmp_type, this->elem.idx, elem->idx);

		parent = *new;
		if (ret == 1)
			node = node->rb_left, new = &((*new)->rb_left);
		else if (ret == 2)
			node = node->rb_right, new = &((*new)->rb_right);
		else if (ret == 0) {
			fid_add(this, elem);
			return this->subid;
		} else {
			pr_perror("kcmp failed: pid (%d %d) type %u idx (%u %u) err=%s\n", this->elem.pid, elem->pid,
				  tree->kcmp_type, this->elem.idx, elem->idx, strerror(errno));
			return 0;
		}
	}

	sub = alloc_kid_entry(tree, elem);
	if (!sub)
		return 0;

	rb_link_and_balance(&e->subtree_root, &sub->subtree_node, parent, new);
	*new_id = 1;
	return sub->subid;
}


static uint32_t kid_generate_gen(struct kid_tree *tree, struct kid_elem *elem, int *new_id)
{
	struct rb_node *node = tree->root.rb_node;
	struct kid_entry *e = NULL;

	struct rb_node **new = &tree->root.rb_node;
	struct rb_node *parent = NULL;

	while (node) {
		struct kid_entry *this = rb_entry(node, struct kid_entry, node);

		parent = *new;
		if (elem->genid < this->elem.genid)
			node = node->rb_left, new = &((*new)->rb_left);
		else if (elem->genid > this->elem.genid)
			node = node->rb_right, new = &((*new)->rb_right);
		else
			return kid_generate_sub(tree, this, elem, new_id);
	}

	e = alloc_kid_entry(tree, elem);
	if (!e)
		return 0;

	rb_link_and_balance(&tree->root, &e->node, parent, new);
	*new_id = 1;
	return e->subid;
}

/*
 * This is the beginning of fd_tree.
 * This module has a similar effect to file-ids.c.
 */
struct fd_node {
	int fd;
	pid_t pid;
	struct stat stat;
	uint64_t pos;
};

struct kid_tree fd_tree = {
	.root = RB_ROOT,
	.kcmp_type = KCMP_FILE,
	.subid = 1,
};

#define fdinfo_field(str, field) !strncmp(str, field ":", sizeof(field))
static int fill_fd_node_pos(pid_t pid, int fd, struct fd_node *fd_node)
{
	unsigned long long val;
	char buf[128];
	int rc = -1;
	FILE *f;

	sprintf(buf, "/proc/%d/fdinfo/%d", pid, fd);
	f = fopen(buf, "r");
	if (!f) {
		pr_err("fopen %s failed\n", buf);
		return -1;
	}

	while (fgets(buf, sizeof(buf), f)) {
		if (!fdinfo_field(buf, "pos"))
			continue;
		if (sscanf(buf, "%*s %lli", &val) != 1)
			return -1;
		fd_node->pos = val;
		return 0;
	}
	pr_err("pid=%d fd=%d cannot find pos\n", pid, fd);
	fclose(f);
	return -1;
}

static int fill_fd_node(pid_t pid, int fd, struct fd_node *fd_node)
{
	char path[128];

	fd_node->fd = fd;
	fd_node->pid = pid;

	sprintf(path, "/proc/%d/fd/%d", pid, fd);
	if (stat(path, &fd_node->stat)) {
		pr_err("pid=%d fstat fd=%d failed\n", pid, fd);
		return -1;
	}
	if (fill_fd_node_pos(pid, fd, fd_node)) {
		pr_err("pid=%d get fd=%d offset failed\n", pid, fd);
		return -1;
	}
	return 0;
}

static uint32_t make_gen_id(uint32_t st_dev, uint32_t st_ino, uint64_t pos)
{
	/* FIXME: why make_gen_id() use fd offset for rbtree id ? */
	uint32_t pos_hi = pos >> 32;
	uint32_t pos_low = pos & 0xffffffff;
	return st_dev ^ st_ino ^ pos_hi ^ pos_low;
}

static void make_rbtree_elem(struct fd_node *f, struct kid_elem *elem)
{
	elem->pid = f->pid;
	elem->genid = make_gen_id((uint32_t)f->stat.st_dev,
				  (uint32_t)f->stat.st_ino,
				  f->pos);
	elem->idx = f->fd;
}

static int fd_tree_alloc(pid_t pid, int fd)
{
	struct fd_node fd_node;
	struct kid_elem e;
	int is_new_id = 0;
	uint32_t id;

	if (fill_fd_node(pid, fd, &fd_node))
		return -1;

	make_rbtree_elem(&fd_node, &e);
	id = kid_generate_gen(&fd_tree, &e, &is_new_id);
	if (!id)
		return -ENOMEM;
	if (!is_new_id)
		return -EEXIST;
	return id;
}

/*
 * fd_tree_join() - join fd to global fd tree.
 *
 * Return: 0 if success.
 *	-ENOMEM if memory alloc failed
 *	-EEXIST if has same fd on the tree.
 */
int fd_tree_join(pid_t pid, int fd)
{
	int rc = fd_tree_alloc(pid, fd);
	if (rc > 0)
		return 0;
	/* TODO: join id to cache */
	return rc;
}

struct fid_list *fd_tree_lookup(pid_t pid, int fd)
{
	/* TODO: borrow file-ids.c fd_id_cache */
	return NULL;
}

static inline int dir_dots(const struct dirent *de)
{
	return !strcmp(de->d_name, ".") || !strcmp(de->d_name, "..");
}

static int build_fdtree(int pid)
{
	char buf[128];
	struct dirent *de;
	DIR *fd_dir;
	int dfd;
	int ret;

	sprintf(buf, "/proc/%d/fd", pid);

	dfd = open(buf, O_RDONLY);
	if (dfd < 0)
		return -1;
	fd_dir = fdopendir(dfd);
	if (!fd_dir)
		return -1;
	while ((de = readdir(fd_dir))) {
		if (dir_dots(de))
			continue;
		ret = fd_tree_join(pid, atoi(de->d_name));
		if (ret == -ENOMEM)
			return -1;
	}
	closedir(fd_dir);
	return 0;
}

static void fdtree_dump(void)
{
	struct fid_node *pos = NULL;
	int i;

	for (i = 0; i < shared_fid_used; i++) {
		pr_debug("list %d: ", i);
		hlist_for_each_entry(pos, &shared_fid_cache[i].head, node) {
			pr_debug("%d,%d ", pos->pid, pos->fd);
		}
		pr_debug("\n");
	}
}

void fdtree_init(void)
{
	int p;

	for_each_pid(p) {
		build_fdtree(p);
	}

	fdtree_dump();
}
