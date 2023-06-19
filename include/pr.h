#include <stdio.h>
#include <errno.h>
#include <string.h>
#define pr_info 	printf
#define pr_debug 	printf
#define pr_warn 	printf
#define pr_err 		printf
#define pr_err_once 	printf
#define pr_perror(fmt, ...) pr_err(fmt ": %s\n", ##__VA_ARGS__, strerror(errno))
