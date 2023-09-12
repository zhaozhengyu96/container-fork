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
#include "infect.h"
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
DECLARE_KCMP_TREE(fd_tree, KCMP_FILE);

/*
 * fd_tree_join() - join fd to global fd tree.
 *
 * Return: 0 if success.
 *	-ENOMEM if memory alloc failed
 */
int fd_tree_join(pid_t pid, int fd, int pid_idx)
{
	struct stat s;
	struct kid_elem e;
	int is_new_id = 0;
	uint32_t id;
	char path[128];
	int ret;

	sprintf(path, "/proc/%d/fd/%d", pid, fd);
	if (stat(path, &s)) {
		pr_err("pid=%d fstat fd=%d failed\n", pid, fd);
		return -1;
	}

	e.pid = pid;
	e.idx = fd;
	e.genid = make_gen_id((uint32_t)s.st_dev, (uint32_t)s.st_ino);

	id = kid_generate_gen(&fd_tree, &e, &is_new_id);
	if (!id)
		return -ENOMEM;

	if (is_new_id) {
		ret = add_new_fd(pid, fd, id, &s, path, pid_idx);
	} else {
		ret = add_shared_fd(pid, fd, id, pid_idx);
	}

	/* FIXME: return error after fixing injected fd confliction */
	return 0;
}

/*
 * fd_tree_add() - add fd to global fd tree.
 *
 * There is no kid element in fdtree, so we can not use fd_tree_remove()
 * for this fd.
 */
int fd_tree_add(pid_t pid, int fd, int pid_idx)
{
	char path[128];
	struct stat s;
	uint32_t id;

	sprintf(path, "/proc/%d/fd/%d", pid, fd);
	if (stat(path, &s)) {
		pr_err("pid=%d fstat fd=%d failed\n", pid, fd);
		return -1;
	}

	id = fd_tree.subid++;
	BUG_ON(!id);
	if (add_new_fd(pid, fd, id, &s, path, pid_idx))
		return -1;

	return id;
}

/*
 * NOTICE: sock or logfd may not on fdtree,
 * failure to remove is accepted behavior.
 */
void fd_tree_remove(pid_t pid, int fd)
{
	struct hlist_node *tmp;
	struct kid_elem e;
	struct fd_desc *d;
	struct fd_info *f;
	char path[128];
	struct stat s;
	uint32_t id;

	sprintf(path, "/proc/%d/fd/%d", pid, fd);
	if (stat(path, &s)) {
		pr_err("pid=%d fstat fd=%d failed\n", pid, fd);
		return;
	}

	e.pid = pid;
	e.idx = fd;
	e.genid = make_gen_id((uint32_t)s.st_dev, (uint32_t)s.st_ino);

	id = kid_lookup(&fd_tree, &e);
	if (!id)
		return;

	d = lookup_fd_desc(id);
	if (!d)
		return;

	if (d->pid == pid && d->fd == fd) {
		hlist_del(&d->hash);
		return;
	}

	hlist_for_each_entry_safe(f, tmp, &d->shared_list, node) {
		if (f->pid == pid && f->fd == fd) {
			hlist_del(&f->node);
			return;
		}
	}
}

static inline int dir_dots(const struct dirent *de)
{
	return !strcmp(de->d_name, ".") || !strcmp(de->d_name, "..");
}

static int build_fdtree(int pid, int pid_idx)
{
	char buf[128];
	struct dirent *de;
	DIR *fd_dir;
	int nr_fd = 0;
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
		nr_fd++;
		ret = fd_tree_join(pid, atoi(de->d_name), pid_idx);
		if (ret) {
			pr_err("fd_tree_join for pid:%d failed\n", pid);
			if (checker) {
				nr_chk_err++;
				continue;
			}

			return ret;
		}
	}

	closedir(fd_dir);
	udat.nr_fds[pid_idx] = nr_fd;

	return 0;
}

static void fdtree_dump(void)
{
	struct fd_desc *d;
	struct fd_info *f;

	if (!can_dump_msg())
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

int fdtree_init(void)
{
	int p;
	int i;

	udat.nr_fds = xmalloc(nr_pids * sizeof(int));
	if (!udat.nr_fds) {
		pr_err("malloc udat.nr_fds failed.\n");
		return -1;
	}
	for_each_pid_no_first(p, i) {
		if (build_fdtree(p, i)) {
			pr_err("build_fdtree failed.\n");
			return -1;
		}

	}

	fdtree_dump();
	return 0;
}

void cleanup_injected_fd(void)
{
	int p, i;

	for_each_pid_no_first(p, i) {
		int sock;
		int logfd;

		sock = compel_get_remote_tsock(ctl_arr[i]);
		logfd = compel_get_remote_logfd(ctl_arr[i]);
		fd_tree_remove(p, sock);
		fd_tree_remove(p, logfd);
	}
}

