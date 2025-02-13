/*
 * This file is partially copied from https://github.com/checkpoint-restore/criu
 * SPDX-License-Identifier: GPL-2.0
 *
 * This file may have been modified by Bytedance Ltd. and/or its affiliates
 * ("Bytedance's Modifications"). All Bytedance's Modifications are Copyright
 * (2023-2025) Bytedance Ltd. and/or its affiliates.
 */
#ifndef __CR_PRCTL_H__
#define __CR_PRCTL_H__

/* Clone and personalize thread */
#ifndef PR_PERSONALIZED_CLONE
#define PR_PERSONALIZED_CLONE		1000
#endif

/* Isolation eventfd & epollfd during fork */
#ifndef PR_ISOLATE_FD
#define PR_ISOLATE_FD			1001
#endif

/* Change parent for process */
#ifndef PR_REPARENT
#define PR_REPARENT			1002
#endif

/* Post fork callback info */
#ifndef PR_SET_POST_FORK_CB
#define PR_SET_POST_FORK_CB		1003
#endif

#ifndef PR_GET_POST_FORK_CB
#define PR_GET_POST_FORK_CB		1004
#endif

/* Set session ID */
#ifndef PR_SET_SID
#define PR_SET_SID			1006
#endif

/* Set process group ID */
#ifndef PR_SET_PGID
#define PR_SET_PGID			1007
#endif

/* Set process capability */
#ifndef PR_SET_CAPS
#define PR_SET_CAPS			1008
#endif

/* Attach to cgroup */
#ifndef PR_ATTACH_CGROUP
#define PR_ATTACH_CGROUP		1009
#endif

#endif /* __CR_PRCTL_H__ */
