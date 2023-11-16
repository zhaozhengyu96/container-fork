#include <compel/plugins/std/error.h>
#include <errno.h>

int std_errno = 0;

/*  Borrow code from glibc/stdio-common/errlist-data-gen.c */
const char *const _std_errlist[] =
{
#define N_(s) s
#define _S(n, str)         [n] = str,
#include "errlist.h"
#undef _S
#undef N_
};

#define IS_SYSCALL_ERROR(e)	((unsigned long)(e) > -4096UL)

const char *_std_err_unknown = "Unknown error";

const char *std_strerror(void)
{
	const char *r;
	long error = 0;

	if (IS_SYSCALL_ERROR(std_errno))
		error = -std_errno;

	if (error < 0 || error >= sizeof(_std_errlist) / sizeof(*_std_errlist))
		return _std_err_unknown;

	r = _std_errlist[error];
	if (!r)
		return _std_err_unknown;

	return r;
}
