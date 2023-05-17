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
//#include "log.h"
#include "pr.h" // for pr_info, pr_err, pr_debug needed by xmalloc.h
#include "common/xmalloc.h"
#include "common/bug.h"
#include "rbtree.h"
#include "fdtree.h"
#include "pstree.h"
#include "files.h"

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


#define FD_HASH_SIZE 512

struct hlist_head fd_desc_hash[FD_HASH_SIZE];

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
struct kid_tree fd_tree = {
	.root = RB_ROOT,
	.kcmp_type = KCMP_FILE,
	.subid = 1,
};

#define fdinfo_field(str, field) !strncmp(str, field ":", sizeof(field))
static int parse_fdinfo(pid_t pid, int fd, struct fd_desc *d)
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

	while (fgets(buf, sizeof(buf), f) != NULL) {
		if (fdinfo_field(buf, "pos")) {
			if (sscanf(buf, "%*s %lli", &val) != 1)
				return -1;
			d->pos = val;
		}
		if (fdinfo_field(buf, "flags")) {
			if (sscanf(buf, "%*s %lli", &val) != 1)
				return -1;
			d->flags = val;
		}
	}

	fclose(f);
	return 0;
}

static inline uint32_t make_gen_id(uint32_t st_dev, uint32_t st_ino)
{
	return st_dev ^ st_ino;
}

static struct fd_desc *lookup_fd_desc(int id)
{
	struct fd_desc *d;

	hlist_for_each_entry(d, &fd_desc_hash[id % FD_HASH_SIZE], hash) {
		if (d->id == id)
			return d;
	}

	return NULL;
}

static struct fd_desc *find_pipe_peer(struct fd_desc *fd_desc)
{
	struct fd_desc *d;
	int i;

	for (i = 0; i < FD_HASH_SIZE; i++) {
		hlist_for_each_entry(d, &fd_desc_hash[i], hash) {
			if (d->stat.st_dev == fd_desc->stat.st_dev &&
			    d->stat.st_ino == fd_desc->stat.st_ino &&
			    d->id != fd_desc ->id)
				return d;
		}
	}
}

static struct fd_desc *alloc_fd_desc(int type)
{
	struct fd_desc *d;
	int size = sizeof(*d);

	switch(type) {
		case FD_TYPES__REG:
			break;
		case FD_TYPES__PIPE:
			// size = sizeof(struct pipe_info);
			break;
		case FD_TYPES__INETSK:
			break;
		case FD_TYPES__UNIXSK:
			break;
		case FD_TYPES__EVENTFD:
			break;
		case FD_TYPES__EVENTPOLL:
			break;
		case FD_TYPES__PACKETSK:
			break;
		case FD_TYPES__MEMFD:
			break;
		default:
			break;
	}

	d = xmalloc(size);
	return d;
}

static int fd_tree_alloc(pid_t pid, int fd)
{
	struct stat s;
	struct statfs fsbuf;
	struct kid_elem e;
	int is_new_id = 0;
	uint32_t id;
	char path[128];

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
		struct fd_desc *d;
		int fd_type;

		/* get fs_type first */
		if (statfs(path, &fsbuf)) {
			pr_err("pid=%d statfs fd=%d failed\n", pid, fd);
			return -1;
		}

		fd_type = get_fd_type(&s, path, fsbuf.f_type);
		if (fd_type < 0) {
			pr_err("invalid fd type %d\n", fd_type);
			// return -1;
		}

		/* allocate memory based on fd type */
		d = alloc_fd_desc(fd_type);
		if (parse_fdinfo(pid, fd, d)) {
			pr_err("pid=%d get fd=%d fdinfo failed\n", pid, fd);
			return -1;
		}

		d->pid = pid;
		d->fd = fd;
		d->id = id;
		d->stat = s;
		d->fs_type = fsbuf.f_type;
		d->fd_type = fd_type;
		/*
		 * FIXME: d->fd_flags
		 * fill_fd_params() use O_CLOEXEC flag in fd_opts->fd_flags.
		 * We should rewrite it in pstree-fork.
		 */
		d->flags &= ~O_CLOEXEC;

		d->peer = NULL;
		if (is_pipe_file(d)) {
			struct fd_desc *p = find_pipe_peer(d);
			if (p) {
				p->peer = d;
				d->peer = p;
			}
		}

		hlist_add_head(&d->hash, &fd_desc_hash[id % FD_HASH_SIZE]);
	} else {
		/* add to shared list */
		struct fd_info *f = xmalloc(sizeof(*f));
		struct fd_desc *d = lookup_fd_desc(id);

		f->pid = pid;
		f->fd = fd;
		hlist_add_head(&f->node, &d->shared_list);
	}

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
	struct fd_desc *d;
	struct fd_info *f;
	int i;

	for (i = 0; i < FD_HASH_SIZE; i++) {
		hlist_for_each_entry(d, &fd_desc_hash[i], hash) {
			if (d->peer != NULL && is_pipe_file(d) && !(d->flags & O_WRONLY))
				pr_debug("pipe peer: %d,%d,r %d,%d,w\n", d->pid,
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
}

void fdtree_init(void)
{
	int p;

	for_each_pid(p) {
		build_fdtree(p);
	}

	fdtree_dump();
}
