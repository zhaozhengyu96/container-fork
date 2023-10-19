/*
 * Borrow code from kcmp-ids.c, excluding kcmp_epoll.
 */
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/vfs.h>
#include <dirent.h>
#include <unistd.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <errno.h>
#include <fcntl.h>

#include "common/compiler.h"
#include "pr.h"
#include "common/xmalloc.h"
#include "common/bug.h"
#include "rbtree.h"
#include "fdtree.h"
#include "pstree.h"
#include "files.h"
#include "spy.h"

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

struct kid_entry {
	struct rb_node node;

	struct rb_root subtree_root;
	struct rb_node subtree_node;

	uint32_t subid; /* subid is always unique */
	struct kid_elem elem;
} __aligned(sizeof(long));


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
			return this->subid;
		} else {
			pr_perror("kcmp failed: pid (%d %d) type %u idx (%u %u) err=%s", this->elem.pid, elem->pid,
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

uint32_t kid_generate_gen(struct kid_tree *tree, struct kid_elem *elem, int *new_id)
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

static uint32_t kid_lookup_sub(struct kid_tree *tree, struct kid_entry *e, struct kid_elem *elem)
{
	struct rb_node *node = e->subtree_root.rb_node;
	struct rb_node **new = &e->subtree_root.rb_node;

	BUG_ON(!node);

	while (node) {
		struct kid_entry *this = rb_entry(node, struct kid_entry, subtree_node);
		int ret = syscall(SYS_kcmp, this->elem.pid, elem->pid, tree->kcmp_type, this->elem.idx, elem->idx);

		if (ret == 1)
			node = node->rb_left, new = &((*new)->rb_left);
		else if (ret == 2)
			node = node->rb_right, new = &((*new)->rb_right);
		else if (ret == 0) {
			return this->subid;
		} else {
			pr_perror("kcmp failed: pid (%d %d) type %u idx (%u %u) err=%s", this->elem.pid, elem->pid,
				  tree->kcmp_type, this->elem.idx, elem->idx, strerror(errno));
			return 0;
		}
	}

	return 0;
}

static uint32_t kid_lookup(struct kid_tree *tree, struct kid_elem *elem)
{
	struct rb_node *node = tree->root.rb_node;
	struct rb_node **new = &tree->root.rb_node;

	while (node) {
		struct kid_entry *this = rb_entry(node, struct kid_entry, node);

		if (elem->genid < this->elem.genid)
			node = node->rb_left, new = &((*new)->rb_left);
		else if (elem->genid > this->elem.genid)
			node = node->rb_right, new = &((*new)->rb_right);
		else
			return kid_lookup_sub(tree, this, elem);
	}

	return 0;
}

static struct kid_elem *kid_lookup_epoll_tfd_sub(struct kid_tree *tree, struct kid_entry *e, struct kid_elem *elem,
						 kcmp_epoll_slot_t *slot)
{
	struct rb_node *node = e->subtree_root.rb_node;
	struct rb_node **new = &e->subtree_root.rb_node;

	BUG_ON(!node);

	while (node) {
		struct kid_entry *this = rb_entry(node, struct kid_entry, subtree_node);
		int ret = syscall(SYS_kcmp, this->elem.pid, elem->pid, KCMP_EPOLL_TFD, this->elem.idx, slot);

		if (ret == 1)
			node = node->rb_left, new = &((*new)->rb_left);
		else if (ret == 2)
			node = node->rb_right, new = &((*new)->rb_right);
		else if (ret == 0)
			return &this->elem;
		else {
			pr_perror("kcmp-epoll failed: pid (%d %d) type %u idx (%u %u)", this->elem.pid, elem->pid,
				  KCMP_EPOLL_TFD, this->elem.idx, elem->idx);
			return NULL;
		}
	}

	return NULL;
}

struct kid_elem *kid_lookup_epoll_tfd(struct kid_tree *tree, struct kid_elem *elem, kcmp_epoll_slot_t *slot)
{
	struct rb_node *node = tree->root.rb_node;
	struct rb_node **new = &tree->root.rb_node;

	while (node) {
		struct kid_entry *this = rb_entry(node, struct kid_entry, node);

		if (elem->genid < this->elem.genid)
			node = node->rb_left, new = &((*new)->rb_left);
		else if (elem->genid > this->elem.genid)
			node = node->rb_right, new = &((*new)->rb_right);
		else
			return kid_lookup_epoll_tfd_sub(tree, this, elem, slot);
	}

	return NULL;
}

/*
 * This is the beginning of fd_tree.
 * This module has a similar effect to file-ids.c.
 */
struct kid_tree fd_trees[FD_TYPES__MAX];
pthread_spinlock_t fd_tree_locks[FD_TYPES__MAX];

/*
 * fd_tree_join() - join fd to one fd tree.
 *
 * Return: NULL if fail, else on success return following:
 * 1. the new struct fd_desc *d if is a new id;
 * 2. the existing struct fd_desc* d if it's dupped.
 *
 * In other words, it always return the master of dupped fds.
 */
struct fd_desc *fd_tree_join(pid_t pid, int fd, int pid_idx)
{
	struct fd_desc *d, *master;
	struct fd_info *slave;
	struct kid_elem e;
	int is_new_id = 0;
	uint32_t id;
	int ret = 0;
	int fd_type;

        /* eager initialization to make code clean and reduce contention */
	slave = xmalloc(sizeof(struct fd_info));
	if (!slave)
		return NULL;
	slave->pid = pid;
	slave->fd = fd;
	slave->pid_idx = pid_idx;

        d = create_fd_desc(pid, fd, pid_idx);
	if (!d)
                return NULL;

	fd_type = d->fd_type;
	e.pid = pid;
	e.idx = fd;
	e.genid = make_gen_id((uint32_t)d->stat.st_dev, (uint32_t)d->stat.st_ino);

	pthread_spin_lock(&fd_tree_locks[fd_type]);
	id = kid_generate_gen(&fd_trees[fd_type], &e, &is_new_id);
	if (!id) {
		pthread_spin_unlock(&fd_tree_locks[fd_type]);
		return NULL;
	}

	if (is_new_id) {
		d->id = id;
                hlist_add_head(&d->hash, &fd_desc_hash[fd_type][id % FD_HASH_SIZE]);
		master = d;
	} else {
		master = lookup_fd_desc(fd_type, id);
		hlist_add_head(&slave->node, &master->shared_list);
	}
	pthread_spin_unlock(&fd_tree_locks[fd_type]);

	if (is_new_id) {
		xfree(slave);
	} else {
		xfree(d);
	}

	return master;
}

static inline int dir_dots(const struct dirent *de)
{
	return !strcmp(de->d_name, ".") || !strcmp(de->d_name, "..");
}

int build_fdtree(int pid_idx)
{
	char buf[128];
	struct dirent *de;
	DIR *fd_dir;
	int nr_fd = 0;
	int fd, dfd;
	int pid;
	int ret;
	struct fd_desc *d;

	pid = get_pid_by_idx(pid_idx);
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
		nr_fd++;
		fd = atoi(de->d_name);
		d = fd_tree_join(pid, fd, pid_idx);
		if (!d) {
			pr_err("fd_tree_join failed, pid:%d, fd:%d\n", pid, fd);
			if (checker) {
				nr_chk_err++;
				continue;
			}

			return -1;
		}
	}

	closedir(fd_dir);
	udat.nr_fds[pid_idx] = nr_fd;

	return 0;
}

int fd_tree_init()
{
	int i;

	for (i = 0; i < FD_TYPES__MAX; i++) {
		pthread_spin_init(&fd_tree_locks[i], 0);
		kcmp_tree_init(&fd_trees[i], KCMP_FILE);
	}

	return 0;
}

void show_fdtree(void)
{
	struct fd_desc *d;
	struct fd_info *f;

	if (!show_debug_info())
		return;

	for_each_fd_desc(d) {
		if (d->peer != NULL && is_pipe_file(d) && !(d->flags & O_WRONLY))
			pr_debug("pipe peer: %d,%d,r %d,%d,w\n", d->pid,
				 d->fd, d->peer->pid, d->peer->fd);
		if (d->peer != NULL &&  d->fd_type == FD_TYPES__UNIXSK)
			pr_debug("unix peer: %d,%d %d,%d\n", d->pid,
				 d->fd, d->peer->pid, d->peer->fd);
		if (d->peer != NULL &&  d->fd_type == FD_TYPES__INETSK)
			pr_debug("inet peer: %d,%d %d,%d\n", d->pid,
				 d->fd, d->peer->pid, d->peer->fd);

		if (hlist_empty(&d->shared_list))
			continue;

		pr_debug("shared fd list: %d,%d ", d->pid, d->fd);
		hlist_for_each_entry(f, &d->shared_list, node) {
			pr_debug("%d,%d ", f->pid, f->fd);
		}
		pr_debug("\n");
	}
}
