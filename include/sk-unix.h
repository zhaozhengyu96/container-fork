//copy from images/sk-unix.pb-c.h
#ifndef __CR_SK_UNIX_H__
#define __CR_SK_UNIX_H__

#include <stdbool.h>

#include "sk-opts.h"

struct file_perms_entry {
	uint32_t mode;
	uint32_t uid;
	uint32_t gid;
};

struct unix_sk_entry {
	uint32_t type;
	uint32_t state;
	uint32_t uflags;
	uint32_t backlog;
	struct sk_opts_entry opts;
	struct file_perms_entry file_perms;

	bool has_ns_id;
	uint32_t ns_id;

	bool has_mnt_id;
	int32_t mnt_id;

	bool has_shutdown;
	enum sk_shut_down shutdown;
};

#endif /* __CR_SK_UNIX_H__ */
