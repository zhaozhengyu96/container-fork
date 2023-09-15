#include "kerndat.h"
#include "spy.h"
#include "pstree.h"
#include "sockets.h"
#include "fdtree.h"
#include "files.h"
#include "pr.h"

#undef LOG_PREFIX
#define LOG_PREFIX	"checker: "

extern int nr_chk_err;
extern int init_memory(void);

int sanity_check(int tpid)
{
	struct fd_desc *d;
	int p, i;

	if (kerndat_init()) {
		pr_err("kerndat_init failed.\n");
		return -1;
	}

	/* TODO: stop task (but don't infect task) */

	if (init_tpid_data(tpid)) {
		pr_err("init_tpid_data failed.\n");
		return -1;
	}

	if (init_pstree(tpid)) {
		pr_err("init_pstree failed.\n");
		return -1;
	}

	if (init_memory()) {
		pr_err("init memory failed.\n");
		return -1;
	}

	if (collect_sockets()) {
		pr_err("collect_sockets failed\n");
		return -1;
	}

	/* print unsupported fd type */
	if (fdtree_init()) {
		pr_err("fdtree_init failed.\n");
		return -1;
	}

	/* print unsupported fd flags */
	for_each_fd_desc(d) {
		if (dump_fd_desc(d))
			nr_chk_err++;
	}

	for_each_pid_no_first(p, i) {
		if (dump_task_fs(p, i))
			nr_chk_err++;
	}

	/* TODO: check clone flags */
	/* TODO: check vma flags */
	return 0;
}
