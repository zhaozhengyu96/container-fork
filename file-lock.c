#include <stdlib.h>
#include <signal.h>
#include <unistd.h>
#include <sys/file.h>
#include <fcntl.h>
#include <string.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/fsuid.h>
#include <sys/sysmacros.h>

#include "files.h"
#include "file-lock.h"
#include "pstree.h"
#include "pr.h"
#include "common/xmalloc.h"
#include "spy.h"

#define BUF_SIZE 4096 /* Good enough value - can be changed */

static char buf[BUF_SIZE];

struct file_lock *alloc_file_lock(void)
{
	struct file_lock *flock;

	flock = xzalloc(sizeof(*flock));
	if (!flock)
		return NULL;

	INIT_LIST_HEAD(&flock->list);
	flock->pid = -1;
	flock->fd = -1;

	return flock;
}

int parse_flock_cmd(struct file_lock *fl)
{
	unsigned int cmd;

	if (!(fl->flag & FL_FLOCK))
		return -1;

	if (fl->type & LOCK_MAND) {
		cmd = fl->type;
	} else if (fl->type == F_RDLCK) {
		/* shared */
		cmd = LOCK_SH;
	} else if (fl->type == F_WRLCK) {
		/* exclusive */
		cmd = LOCK_EX;
	} else if (fl->type == F_UNLCK) {
		cmd = LOCK_UN;
	} else {
		pr_err("Unknown flock type!\n");
	}

	return cmd;
}

int parse_file_lock_buf(char *buf, struct file_lock *fl, bool is_blocked)
{
	int num, cmd;
	char fl_flag[10], state[15], fl_option[10];

	if (is_blocked) {
		num = sscanf(buf, "%lld: -> %s %s %s %d %x:%x:%ld %lld %s", &fl->fl_id, fl_flag, state, fl_option,
			     &fl->creator, &fl->maj, &fl->min, &fl->i_no, &fl->start, fl->end);
	} else {
		num = sscanf(buf, "%lld:%s %s %s %d %x:%x:%ld %lld %s", &fl->fl_id, fl_flag, state, fl_option,
			     &fl->creator, &fl->maj, &fl->min, &fl->i_no, &fl->start, fl->end);
	}

	if (num < 10) {
		pr_err("Invalid file lock info (%d): %s\n", num, buf);
		return -1;
	}

	if (!strcmp(fl_flag, "POSIX"))
		fl->flag = FL_POSIX;
	else if (!strcmp(fl_flag, "FLOCK"))
		fl->flag = FL_FLOCK;
	else if (!strcmp(fl_flag, "OFDLCK"))
		fl->flag = FL_OFD;
	else if (!strcmp(fl_flag, "LEASE"))
		fl->flag = FL_LEASE;
	else
		fl->flag = FL_UNKNOWN;

	if (fl->flag == FL_LEASE && !strcmp(state, "BREAKING")) {
		fl->type |= LEASE_BREAKING;
	}

	if (!strcmp(fl_option, "UNLCK")) {
		fl->type |= F_UNLCK;
	} else if (!strcmp(fl_option, "WRITE")) {
		fl->type |= F_WRLCK;
	} else if (!strcmp(fl_option, "READ")) {
		fl->type |= F_RDLCK;
	} else {
		pr_err("Unknown lock option!\n");
		return -1;
	}

	if((cmd = parse_flock_cmd(fl)) != -1)
		fl->flock_cmd = cmd;

	return 0;
}

static int restore_file_lease(struct file_lock *fl)
{
	int old_fsuid, ret;
	struct stat st;
	int fd = fl->d->rebuild_fd;

	if (fstat(fd, &st)) {
		pr_perror("Can't get file stat (%i)", fd);
		return -1;
	}

	/*
	 * An unprivileged process may take out a lease only if
	 * uid of the file matches the fsuid of the process.
	 */
	old_fsuid = setfsuid(st.st_uid);

	ret = fcntl(fd, F_SETLEASE, fl->type);
	if (ret < 0)
		pr_perror("Can't set lease");

	setfsuid(old_fsuid);
	return ret;
}

static int restore_file_lock(struct file_lock *fl)
{
	int ret = -1;
	unsigned int cmd;

	if (fl->flag & (FL_POSIX | FL_FLOCK)) {
		/* fl_posix and fl_flock type will be addressed in parasite */
		pr_debug("FILE_LOCK: find flock or posix lock\n");
	} else if (fl->flag & FL_OFD) {
		struct flock flk = {
			.l_whence = SEEK_SET, .l_start = fl->start, .l_len = fl->len, .l_pid = 0, .l_type = fl->type
		};

		pr_debug("(ofd)flag: %d, type: %d, pid: %d, fd: %d, "
			"start: %8llx, len: %8x \n",
			fl->flag, fl->type, fl->pid, fl->fd, fl->start, fl->len);

		ret = fcntl(fl->d->rebuild_fd, F_OFD_SETLK, &flk);
		if (ret < 0) {
			pr_err("Can not set ofd lock!\n");
			goto err;
		}
	} else if (fl->flag & FL_LEASE) {
		pr_debug("(lease)flag: %d, type: %d, pid: %d, fd: %d, "
			"start: %8llx, len: %8x \n",
			fl->flag, fl->type, fl->pid, fl->fd, fl->start, fl->len);
		ret = restore_file_lease(fl);
		if (ret < 0)
			goto err;
	} else {
		pr_err("Unknown file lock style!\n");
		goto err;
	}

	return 0;
err:
	return ret;
}

int restore_file_locks(void)
{
	struct file_lock *fl;

	list_for_each_entry(fl, &file_lock_list, list) {
		if (fl->d->rebuild_fd < 0)
			continue;

		if (restore_file_lock(fl)) {
			pr_err("restore_file_lock failed.\n");
			return -1;
		}
	}

	return 0;
}
