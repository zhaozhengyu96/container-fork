/*
 * This file is partially copied from https://github.com/checkpoint-restore/criu
 * SPDX-License-Identifier: GPL-2.0
 *
 * This file may have been modified by Bytedance Ltd. and/or its affiliates
 * ("Bytedance's Modifications"). All Bytedance's Modifications are Copyright
 * (2023-2025) Bytedance Ltd. and/or its affiliates.
 */
#include <netinet/tcp.h>
#include <unistd.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <string.h>
#include <sched.h>
#include <netinet/in.h>

#include "criu/soccr/soccr.h"
#include "files.h"
#include "sockets.h"
#include "sk-inet.h"
#include "pr.h"

#undef LOG_PREFIX
#define LOG_PREFIX "tcp: "

static int tcp_repair_established(int fd, struct inet_sk_desc *sk)
{
	struct libsoccr_sk *socr;

	pr_debug("\tTurning repair on for socket %x\n", sk->sd.ino);
	socr = libsoccr_pause(fd);
	if (!socr)
		return -1;

	sk->priv = socr;
	return 0;
}

static int dump_tcp_conn_state(int fd, struct inet_sk_desc *sk)
{
	struct libsoccr_sk *socr = sk->priv;
	struct libsoccr_sk_data *data = &sk->data;
	int ret, aux;
	char *buf;

	ret = libsoccr_save(socr, data, sizeof(*data));
	if (ret < 0) {
		pr_err("libsoccr_save() failed with %d\n", ret);
		goto err_r;
	}
	if (ret != sizeof(*data)) {
		pr_err("This libsocr is not supported (%d vs %d)\n", ret, (int)sizeof(*data));
		goto err_r;
	}

	ret = 0;
	sk->state = data->state;

	/*
	 * TCP socket options
	 */

	if (dump_opt(fd, SOL_TCP, TCP_NODELAY, &aux))
		goto err_opt;

	if (aux) {
		sk->has_nodelay = true;
		sk->nodelay = true;
	}

	if (dump_opt(fd, SOL_TCP, TCP_CORK, &aux))
		goto err_opt;

	if (aux) {
		sk->has_cork = true;
		sk->cork = true;
	}

err_opt:
err_r:
	return ret;
}

int dump_one_tcp(int fd, struct inet_sk_desc *sk, struct sk_opts_entry *soe)
{
	int val;

	soe->has_tcp_keepcnt = true;
	if (dump_opt(fd, SOL_TCP, TCP_KEEPCNT, &soe->tcp_keepcnt)) {
		pr_perror("Can't read TCP_KEEPCNT");
		return -1;
	}

	soe->has_tcp_keepidle = true;
	if (dump_opt(fd, SOL_TCP, TCP_KEEPIDLE, &soe->tcp_keepidle)) {
		pr_perror("Can't read TCP_KEEPIDLE");
		return -1;
	}

	soe->has_tcp_keepintvl = true;
	if (dump_opt(fd, SOL_TCP, TCP_KEEPINTVL, &soe->tcp_keepintvl)) {
		pr_perror("Can't read TCP_KEEPINTVL");
		return -1;
	}

	if (!sk->dst_port)
		return 0;

	/* FIXME: only need to dump inner tcp connection */
	pr_debug("Dumping TCP connection\n");

	if (tcp_repair_established(fd, sk))
		return -1;

	if (dump_tcp_conn_state(fd, sk))
		return -1;

	libsoccr_resume(sk->priv);

	/* restore resue opts after exiting tcp repair mode */
	if (restore_reuse_opts(fd, &sk->opts))
		return -1;

	return 0;
}

static int restore_tcp_conn_state(int sk, struct libsoccr_sk *socr, struct inet_sk_info *ii)
{
	int aux;
	struct cr_img *img;
	union libsoccr_addr sa_src, sa_dst;
	struct inet_sk_desc *isk = ii->isk;

	pr_debug("Restoring TCP connection id %x ino %x\n", ii->d.id, isk->sd.ino);

	if (restore_sockaddr(&sa_src, isk->sd.family, isk->src_port, isk->src_addr, 0) < 0)
		return -1;
	if (restore_sockaddr(&sa_dst, isk->sd.family, isk->dst_port, isk->dst_addr, 0) < 0)
		return -1;

	libsoccr_set_addr(socr, 1, &sa_src, 0);
	libsoccr_set_addr(socr, 0, &sa_dst, 0);

	/*
	 * O_NONBLOCK has to be set before libsoccr_restore(),
	 * it is required to restore syn-sent sockets.
	 */
	if (restore_prepare_socket(sk))
		return -1;

	if (libsoccr_restore(socr, &isk->data, sizeof(isk->data)))
		return -1;

	if (isk->has_nodelay && isk->nodelay) {
		aux = 1;
		if (restore_opt(sk, SOL_TCP, TCP_NODELAY, &aux))
			return -1;
	}

	if (isk->has_cork && isk->cork) {
		aux = 1;
		if (restore_opt(sk, SOL_TCP, TCP_CORK, &aux))
			return -1;
	}

	return 0;
}

int restore_one_tcp(int fd, struct inet_sk_info *ii)
{
	struct libsoccr_sk *sk;

	pr_debug("Restoring TCP connection\n");

	sk = libsoccr_pause(fd);
	if (!sk)
		return -1;

	if (restore_tcp_conn_state(fd, sk, ii)) {
		libsoccr_release(sk);
		return -1;
	}

	ii->isk->priv = sk;
	return 0;
}

void show_tcp_peer(void)
{
	struct inet_sk_info *ii;
	struct fd_desc *d, *peer;

	for_each_fd_desc_of_type(d, FD_TYPES__INETSK) {
		ii = container_of(d, struct inet_sk_info, d);
		if (tcp_connection(ii->isk)) {
			peer = find_tcp_peer(ii->isk);
			pr_debug("peer of tcp connection: self %d %d; other end %d %d\n", d->pid,
				 d->fd, peer->pid, peer->fd);
		}
	}
}
