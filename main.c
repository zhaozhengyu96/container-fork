/*
 * Main routine for pstree fork
 */

#include <stdio.h>
#include <stdlib.h>
#include <getopt.h>

#include <compel/log.h>
#include "kerndat.h"
#include "sockets.h"
#include "pstree.h"
#include "memory.h"
#include "spy.h"
#include "util.h"

extern void fdtree_init(void);

/*
 * Command line options (see usage()).
 */
char *cli_flags = "hvt:d:i:";

int vflag;
int tflag;
int iflag;

static void usage(char *cmd)
{
	printf("Usage: %s [%s]\n", cmd, cli_flags);
	printf("\nOptions:\n"
		"  -h|--help		show help text\n"
		"  -v|--verbose		verbose mode, dump all debug info\n"
		"  -t|--template-pid	leading pid of template process tree\n"
		"  -d|--dst-ppid	parent pid of newly forked process tree\n"
		"  -i|--inherit-fd fd[num]:RES\n"
		"			Inherit file descriptors, treating fd NUM as being\n"
		"			already opened via an existing RES, which can be:\n"
		"			    pipe[inode]\n"
		"			    file[mnt_id:inode]\n"
		"			    path/to/file\n");
}

/*
 * Do any common initialize work
 */
static void pre_fork(int tpid, int dst_ppid)
{
	struct timeval timestamp[2];
	int index = 0;

	logtime();
	kerndat_init();
	init_tpid_data(tpid);
	init_pstree(tpid);
	collect_sockets();
	fdtree_init();
	collect_mappings();
	infect_pstree();
	init_template_pstree(tpid, dst_ppid);

	logtime();
	show_time_traces("pre_fork", timestamp, index);
}

int main (int argc, char **argv)
{
	int c;
	int tpid = 0;
	int dst_ppid = 0;

	static struct option long_options[] = {
		{"help", no_argument, 0, 'h'},
		{"verbose", no_argument, 0, 'v'},
		{"template-pid", required_argument, 0, 't'},
		{"dst-ppid", required_argument, 0, 'd'},
		{"inherit-fd", required_argument, 0, 'i'},
		{0, 0, 0, 0}
	};

	while(1) {
		/* getopt_long stores the option index here. */
		int option_index = 0;

		c = getopt_long(argc, argv, cli_flags, long_options, &option_index);

		/* Detect the end of the options. */
		if (c == -1)
			break;

		switch(c) {
			case 'h':
				usage(argv[0]);
				break;

			case 'v':
				vflag++;
				break;

			case 't':
				tpid = atoi(optarg);
				if (tpid <= 0)
					goto bad_arg;
				break;
			case 'd':
				dst_ppid = atoi(optarg);
				if (dst_ppid <= 0)
					goto bad_arg;
				break;

			case 'i':
				break;

			default:
				usage(argv[0]);
				abort();
		}
	}

	if (tpid == 0 || dst_ppid == 0) {
		printf("Both -t and -d arguments must be supplied!\n");
		return -1;
	}

	pre_fork(tpid, dst_ppid);
	do_fork(tpid, dst_ppid);
	post_fork(dst_ppid);

	return 0;

bad_arg:
	printf("invalid argument for -%c: %s\n", c, optarg);
	return -1;
}
