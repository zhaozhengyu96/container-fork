/*
 * This file is partially copied from https://github.com/checkpoint-restore/criu
 * SPDX-License-Identifier: GPL-2.0
 *
 * This file may have been modified by Bytedance Ltd. and/or its affiliates
 * ("Bytedance's Modifications"). All Bytedance's Modifications are Copyright
 * (2023-2025) Bytedance Ltd. and/or its affiliates.
 */
/* copy from images/sk-unix.pb-c.h */
#ifndef __CR_SK_UNIX_H__
#define __CR_SK_UNIX_H__

#include <stdbool.h>

#include "sk-opts.h"
#include "sockets.h"

/* the information collected by collect_sockets */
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
	bool deleted;

	mode_t mode;
	uid_t uid;
	gid_t gid;

	struct list_head list;

	int fd;
	struct list_head peer_list;
	struct list_head peer_node;

	uint32_t backlog;

	struct sk_opts_entry opts;

	bool has_ns_id;
	uint32_t ns_id;

	bool has_mnt_id;
	int32_t mnt_id;
};

/* the information for restore */
struct unix_sk_info {
	struct fd_desc d;
	struct unix_sk_desc *usk;
	struct list_head list;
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
	int uds_path_fd; /* To connect ghost socket with /proc/pid/fd/xxx */
};


#endif /* __CR_SK_UNIX_H__ */
