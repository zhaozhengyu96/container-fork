#include <sys/socket.h>
#include <sys/ioctl.h>
#include <linux/netlink.h>
#include <linux/rtnetlink.h>
#include <libnl3/netlink/msg.h>
#include <unistd.h>
#include <netinet/tcp.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <sys/un.h>
#include <stdlib.h>
#include <dlfcn.h>
#include <libgen.h>
#include <errno.h>
#include <sched.h>


#include "files.h"
#include "libnetlink.h"
#include "int.h"
#include "unix_diag.h"
#include "pr.h"   // for pr_info, pr_err, pr_debug
#include "common/xmalloc.h"
#include "common/list.h"
#include "files.h"
#include "sk-unix.h"
#include "common/err.h"
#include "common/bug.h"
#include "sockets.h"


#undef LOG_PREFIX
#define LOG_PREFIX "unix: "

/*
 * By-default, when dumping a unix socket, we should dump its peer
 * as well. Which in turn means, we should dump the task(s) that have
 * this peer opened.
 *
 * Sometimes, we can break this rule and dump only one end of the
 * unix sockets pair, and on restore time connect() this end back to
 * its peer.
 *
 * So, to resolve this situation we mark the peers we don't dump
 * as "external" and require the --ext-unix-sk option.
 */

#define USK_EXTERN   (1 << 0)
#define USK_SERVICE  (1 << 1)
#define USK_CALLBACK (1 << 2)
#define USK_INHERIT  (1 << 3)

#define FAKE_INO 0

//the information collected by collect_sockets
struct unix_sk_desc {
	struct socket_desc sd;
	unsigned int type;
	unsigned int state;
	unsigned int peer_ino;
	unsigned int namelen;
	unsigned int rqlen;
	unsigned int wqlen;
	char *name;

	unsigned int vfs_dev;
	unsigned int vfs_ino;

	unsigned char shutdown;
	// bool deleted;

	mode_t mode;
	uid_t uid;
	gid_t gid;

	struct list_head list;

	int fd;
	struct list_head peer_list;
	struct list_head peer_node;
};

//the information for restore
struct unix_sk_info {
	struct fd_desc d;
	struct unix_sk_entry ue;
	struct list_head list;
	unsigned int name_len;
	char *name;
	char *name_dir;
	struct unix_sk_info *peer;
	struct hlist_node hash; /* To lookup socket by ino */
	struct list_head connected; /* List of sockets, connected to me */
	struct list_head node; /* To link in peer's connected list  */

	/*
	 * These bits are set by task-owner of this unix_sk_info.
	 * Another tasks can only read them.
	 */
	uint8_t bound : 1;
	uint8_t listen : 1;
	uint8_t is_connected : 1;
};


static LIST_HEAD(unix_sockets);
static LIST_HEAD(unix_ghost_addr);

struct unix_sk_info;
static int unlink_sk(struct unix_sk_info *ui);
static int unix_resolve_name(int lfd, uint32_t id, struct unix_sk_desc *d,
			     struct unix_sk_info *ui, const struct fd_desc *p);

#define SK_HASH_SIZE 32

#ifndef SIOCUNIXFILE
#define SIOCUNIXFILE (SIOCPROTOPRIVATE + 0) /* open a socket file with O_PATH */
#endif

static inline void close_safe(int *pfd)
{
	if (*pfd > -1) {
		close(*pfd);
		*pfd = -1;
	}
}

static void show_one_unix(char *act, const struct unix_sk_desc *sk)
{
	pr_debug("\t%s: ino %u peer_ino %u family %4d type %4d state %2d name %s\n", act, sk->sd.ino, sk->peer_ino,
		 sk->sd.family, sk->type, sk->state, sk->name ?: "null");
}

static int can_dump_unix_sk(const struct unix_sk_desc *sk)
{
	/*
	 * The last case in this "if" is seqpacket socket,
	 * that is connected to cr_service. We will dump
	 * it properly below.
	 */
	if (sk->type != SOCK_STREAM && sk->type != SOCK_DGRAM && sk->type != SOCK_SEQPACKET) {
		pr_err("Unsupported type (%d) on socket %d.\n"
		       "Only stream/dgram/seqpacket are supported.\n",
		       sk->type, sk->sd.ino);
		return 0;
	}

	switch (sk->state) {
	case TCP_LISTEN:
	case TCP_ESTABLISHED:
	case TCP_CLOSE:
		break;
	default:
		pr_err("Unknown state %d for unix socket %d\n", sk->state, sk->sd.ino);
		return 0;
	}

	return 1;
}

static int dump_one_unix_fd(int lfd, struct fd_desc *p)
{
	struct unix_sk_info *ui;
	struct unix_sk_desc *sk, *peer;
	struct unix_sk_entry *ue;
	struct sk_opts_entry *skopts;
	struct file_perms_entry *perms;

	ui = container_of(p, struct unix_sk_info, d);
	ue = &ui->ue;
	skopts = &ue->opts;
	perms = &ue->file_perms;

	sk = (struct unix_sk_desc *)lookup_socket_ino(p->stat.st_ino, PF_UNIX);
	if (IS_ERR_OR_NULL(sk)) {
		pr_err("Unix socket %d not found\n", (int)p->stat.st_ino);
		goto err;
	}

	if (!can_dump_unix_sk(sk))
		goto err;

	BUG_ON(sk->sd.already_dumped);

	ui->name_len = sk->namelen;
	ui->name = sk->name;
	ue->type = sk->type;
	ue->state = sk->state;
	ue->backlog = sk->wqlen;
	ue->uflags = 0;

	if (unix_resolve_name(lfd, p->id, sk, ui, p))
		goto err;

dump:
	if (dump_socket_opts(lfd, skopts))
		goto err;
	pr_info("Dumping unix socket at %d\n", p->fd);
	show_one_unix("Dumping", sk);

	sk->sd.already_dumped = 1;

	return 0;

err:
	return -1;
}

/*
 * This function check if path ends with ending and cuts it from path.
 * Return 0 if path is cut. -1 otherwise, leaving path unchanged.
 * Example:
 *	path = "/foo/bar", ending = "bar"
 *	cut(path, ending)  -> path becomes "/foo"
 *
 * 1. Skip leading "./" in subpath.
 * 2. Respect root: ("/a/b", "b") -> "/a" but ("/a", "a") -> "/"
 * 3. Refuse to cut identical strings, e.g. ("abc", "abc") will result in -1
 * 4. Do not handle "..", "//", "./" (with exception "./" as leading symbols)
 */

int cut_path_ending(char *path, char *ending)
{
	int ending_pos;

	if (ending[0] == '.' && ending[1] == '/')
		ending = ending + 2;

	ending_pos = strlen(path) - strlen(ending);

	if (ending_pos < 1)
		return -1;

	if (strcmp(path + ending_pos, ending))
		return -1;

	if (path[ending_pos - 1] != '/')
		return -1;

	if (ending_pos == 1) {
		path[ending_pos] = 0;
		return 0;
	}

	path[ending_pos - 1] = 0;
	return 0;
}

static int unix_resolve_name(int lfd, uint32_t id, struct unix_sk_desc *d,
			     struct unix_sk_info *ui, const struct fd_desc *p)
{
	char *name = d->name;
	char path[PATH_MAX];
	char t[32];
	struct stat st;
	int fd, ret;
	int exit_code = -1;

	if (d->namelen == 0 || name[0] == '\0')
		return 0;

	fd = ioctl(lfd, SIOCUNIXFILE);
	if (fd < 0) {
		pr_perror("Unable to get a socket file descriptor with SIOCUNIXFILE ioctl");
		return -1;
	}

	if (fstat(fd, &st)) {
		pr_perror("Unable to fstat socket fd");
		goto out;
	}

	snprintf(t, sizeof(t), "/proc/self/fd/%d", lfd);
	ret = read_fd_link(t, path, sizeof(path));
	if (ret < 0)
		goto out;

	if (name[0] != '/') {
		if (cut_path_ending(path, name)) {
			pr_err("Unable too cut %s from %s\n", name, path);
			goto out;
		}

		ui->name_dir = xstrdup(path);
		if (!ui->name_dir)
			goto out;

		pr_debug("Resolved socket relative name %s to %s/%s\n", name, ui->name_dir, name);
	}

	exit_code = 0;
out:
	close(fd);
	return exit_code;
}

/*
 * Returns: < 0 on error, 0 if OK, 1 to skip the socket
 */
static int unix_process_name(struct unix_sk_desc *d, const struct unix_diag_msg *m, struct nlattr **tb)
{
	int len;
	char *name;

	len = nla_len(tb[UNIX_DIAG_NAME]);
	name = xmalloc(len + 1);
	if (!name)
		return -ENOMEM;

	memcpy(name, nla_data(tb[UNIX_DIAG_NAME]), len);
	name[len] = '\0';

	if (name[0]) {
		struct unix_diag_vfs *uv;

		if (!tb[UNIX_DIAG_VFS]) {
			pr_err("Bound socket w/o inode %d\n", m->udiag_ino);
			goto skip;
		}

		uv = RTA_DATA(tb[UNIX_DIAG_VFS]);
		d->vfs_dev = uv->udiag_vfs_dev;
		d->vfs_ino = uv->udiag_vfs_ino;
	}

	d->namelen = len;
	d->name = name;
	return 0;
skip:
	xfree(name);
	return 1;
}

extern int sk_collect_one(unsigned ino, int family, struct socket_desc *d, struct ns_id *ns);
static int unix_collect_one(const struct unix_diag_msg *m, struct nlattr **tb, struct ns_id *ns)
{
	struct unix_sk_desc *d;
	int ret = 0;

	d = xzalloc(sizeof(*d));
	if (!d)
		return -1;

	d->type = m->udiag_type;
	d->state = m->udiag_state;
	INIT_LIST_HEAD(&d->list);

	INIT_LIST_HEAD(&d->peer_list);
	INIT_LIST_HEAD(&d->peer_node);
	d->fd = -1;

	if (tb[UNIX_DIAG_SHUTDOWN])
		d->shutdown = nla_get_u8(tb[UNIX_DIAG_SHUTDOWN]);
	else
		pr_err_once("No socket shutdown info\n");

	if (tb[UNIX_DIAG_PEER])
		d->peer_ino = nla_get_u32(tb[UNIX_DIAG_PEER]);

	if (tb[UNIX_DIAG_NAME]) {
		ret = unix_process_name(d, m, tb);
		if (ret < 0)
			goto err;
		else if (ret == 1)
			goto skip;
	}

	sk_collect_one(m->udiag_ino, AF_UNIX, &d->sd, ns);
	list_add_tail(&d->list, &unix_sockets);
	show_one_unix("Collected", d);

	return 0;
err:
	ret = -1;
skip:
	xfree(d->name);
	xfree(d);
	return ret;
}

int unix_receive_one(struct nlmsghdr *h, struct ns_id *ns, void *arg)
{
	struct unix_diag_msg *m = NLMSG_DATA(h);
	struct nlattr *tb[UNIX_DIAG_MAX + 1];

	nlmsg_parse(h, sizeof(struct unix_diag_msg), tb, UNIX_DIAG_MAX, NULL);

	return unix_collect_one(m, tb, ns);
}

static char *socket_d_name(struct fd_desc *d, char *buf, size_t s)
{
	if (snprintf(buf, s, "socket:[%u]", d->stat.st_ino) >= s) {
		pr_err("Not enough room for unixsk %d identifier string\n", d->stat.st_ino);
		return NULL;
	}

	return buf;
}

static int revert_unix_sk_cwd(struct unix_sk_info *ui, int *prev_cwd_fd, int *root_fd, int *ns_fd)
{
	int ret = 0;

	if (*ns_fd >= 0 && setns(*ns_fd, CLONE_NEWNS))
		ret = -1;
	if (*root_fd >= 0) {
		if (fchdir(*root_fd) || chroot("."))
			pr_perror("Can't revert root directory");
		close_safe(root_fd);
		ret = -1;
	}
	if (prev_cwd_fd && *prev_cwd_fd >= 0) {
		if (fchdir(*prev_cwd_fd))
			pr_perror("Can't revert working dir");
		else if (ui->name_dir)
			pr_debug("Reverted working dir\n");
		close(*prev_cwd_fd);
		*prev_cwd_fd = -1;
		ret = -1;
	}

	return ret;
}

static int open_unix_sk(struct fd_desc *d, int *new_fd)
{
	struct unix_sk_info *ui;
	int ret = -1;

	return ret;
}

const struct fd_ops unix_fd_ops = {
	.size = sizeof(struct unix_sk_info),
	.dump = dump_one_unix_fd,
	.open = open_unix_sk,
	.name = socket_d_name,
};

#define FD_HASH_SIZE 512
extern struct hlist_head fd_desc_hash[];
struct fd_desc *find_unix_peer(struct fd_desc *fd_desc)
{
	struct unix_sk_desc *sk;
	struct fd_desc *d;
	int i;

	sk = (struct unix_sk_desc *)lookup_socket_ino(fd_desc->stat.st_ino, AF_UNIX);
	if (sk == NULL)
		return NULL;
	for (i = 0; i < FD_HASH_SIZE; i++) {
		hlist_for_each_entry(d, &fd_desc_hash[i], hash) {
			if (d->fd_type == FD_TYPES__UNIXSK &&
			    d->stat.st_ino == sk->peer_ino)
				return d;
		}
	}
	return NULL;
}
