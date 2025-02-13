/*
 * This file is partially copied from https://github.com/checkpoint-restore/criu
 * SPDX-License-Identifier: GPL-2.0
 *
 * This file may have been modified by Bytedance Ltd. and/or its affiliates
 * ("Bytedance's Modifications"). All Bytedance's Modifications are Copyright
 * (2023-2025) Bytedance Ltd. and/or its affiliates.
 */
//copy from images/sk-opts.pb-c.h
#ifndef __CR_SK_OPTS_H__
#define __CR_SK_OPTS_H__

#include <stdbool.h>
#include <stdint.h>

struct sk_opts_entry {
	uint32_t so_sndbuf;
	uint32_t so_rcvbuf;
	uint64_t so_snd_tmo_sec;
	uint64_t so_snd_tmo_usec;
	uint64_t so_rcv_tmo_sec;
	uint64_t so_rcv_tmo_usec;
	bool has_reuseaddr;
	bool reuseaddr;
	bool has_so_priority;
	uint32_t so_priority;
	bool has_so_rcvlowat;
	uint32_t so_rcvlowat;
	bool has_so_mark;
	uint32_t so_mark;
	bool has_so_passcred;
	bool so_passcred;
	bool has_so_passsec;
	bool so_passsec;
	bool has_so_dontroute;
	bool so_dontroute;
	bool has_so_no_check;
	bool so_no_check;
	char *so_bound_dev;
	size_t n_so_filter;
	uint64_t *so_filter;
	bool has_so_reuseport;
	bool so_reuseport;
	bool has_so_broadcast;
	bool so_broadcast;
	bool has_so_keepalive;
	bool so_keepalive;
	bool has_tcp_keepcnt;
	uint32_t tcp_keepcnt;
	bool has_tcp_keepidle;
	uint32_t tcp_keepidle;
	bool has_tcp_keepintvl;
	uint32_t tcp_keepintvl;
	bool has_so_oobinline;
	uint32_t so_oobinline;
	bool has_so_linger;
	uint32_t so_linger;
};

enum sk_shut_down {
	SK_SHUTDOWN__NONE = 0,
	SK_SHUTDOWN__READ = 1,
	SK_SHUTDOWN__WRITE = 2,
	SK_SHUTDOWN__BOTH = 3
};
#endif /* __CR_SK_OPTS_H__ */
