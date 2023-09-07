#include <sys/sysmacros.h>
#include <sys/sendfile.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/mman.h>
#include <stdbool.h>
#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>

#include "pr.h"
#include "common/list.h"
#include "common/bug.h"
#include "kerndat.h"
#include "memory.h"
#include "fdtree.h"
#include "pstree.h"
#include "files.h"
#include "spy.h"
#include "int.h"
#include "common/xmalloc.h"

struct vm_area_list *vml_array;

struct vma_file_info {
	int dev_maj;
	int dev_min;
	unsigned long ino;
	struct vma_area *vma;
};

#define VMA_DUMP_MASK (VMA_AREA_MEMFD | VMA_FILE_SHARED | VMA_AREA_SHM)

#define SHM_FLAGS (O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK)

#define DEVZERO (makedev(1, 5))

static inline int is_anon_shmem_map(dev_t dev)
{
	return kdat.shmem_dev == dev;
}

static struct vma_area *alloc_vma_area(void)
{
	struct vma_area *p;

	p = calloc(1, sizeof(*p));
	if (p)
		p->e.fd = -1;

	return p;
}

static void __parse_vmflags(char *buf, u32 *flags, u64 *madv, int *io_pf)
{
	char *tok;

	if (!buf[0])
		return;

	tok = strtok(buf, " \n");
	if (!tok)
		return;

#define _vmflag_match(_t, _s) (_t[0] == _s[0] && _t[1] == _s[1])

	do {
		/* mmap() block */
		if (_vmflag_match(tok, "gd"))
			*flags |= MAP_GROWSDOWN;
		else if (_vmflag_match(tok, "lo"))
			*flags |= MAP_LOCKED;
		else if (_vmflag_match(tok, "nr"))
			*flags |= MAP_NORESERVE;
		else if (_vmflag_match(tok, "ht"))
			*flags |= MAP_HUGETLB;

		/* madvise() block */
		if (_vmflag_match(tok, "sr"))
			*madv |= (1ul << MADV_SEQUENTIAL);
		else if (_vmflag_match(tok, "rr"))
			*madv |= (1ul << MADV_RANDOM);
		else if (_vmflag_match(tok, "dc"))
			*madv |= (1ul << MADV_DONTFORK);
		else if (_vmflag_match(tok, "dd"))
			*madv |= (1ul << MADV_DONTDUMP);
		else if (_vmflag_match(tok, "mg"))
			*madv |= (1ul << MADV_MERGEABLE);
		else if (_vmflag_match(tok, "hg"))
			*madv |= (1ul << MADV_HUGEPAGE);
		else if (_vmflag_match(tok, "nh"))
			*madv |= (1ul << MADV_NOHUGEPAGE);

		/* vmsplice doesn't work for VM_IO and VM_PFNMAP mappings. */
		if (_vmflag_match(tok, "io") || _vmflag_match(tok, "pf"))
			*io_pf = 1;

		/*
		 * Anything else is just ignored.
		 */
	} while ((tok = strtok(NULL, " \n")));

#undef _vmflag_match
}

static void parse_vma_vmflags(char *buf, struct vma_area *vma_area)
{
	int io_pf = 0;

	__parse_vmflags(buf, &vma_area->e.flags, &vma_area->madv, &io_pf);

	/*
	 * vmsplice doesn't work for VM_IO and VM_PFNMAP mappings, the
	 * only exception is VVAR area that mapped by the kernel as
	 * VM_IO | VM_PFNMAP | VM_DONTEXPAND | VM_DONTDUMP
	 */
	if (io_pf && !(vma_area->e.status & VMA_AREA_VVAR) &&
	    !(vma_area->e.status & VMA_FILE_SHARED))
		vma_area->e.status |= VMA_UNSUPP;
}

static int vma_get_mapfile_flags(struct vma_area *vma, DIR *mfd, char *path)
{
	struct stat stat;

	if (fstatat(dirfd(mfd), path, &stat, AT_SYMLINK_NOFOLLOW) < 0) {
		if (errno == ENOENT) {
			/* Just mapping w/o map_files link */
			return 0;
		}
		pr_perror("Failed fstatat on map 0x%llx", vma->e.start);
		return -1;
	}

	switch (stat.st_mode & 0600) {
	case 0200:
		vma->e.fdflags = O_WRONLY;
		break;
	case 0400:
		vma->e.fdflags = O_RDONLY;
		break;
	case 0600:
		vma->e.fdflags = O_RDWR;
		break;
	}
	return 0;

}

static int vma_stat(struct vma_area *vma, int fd)
{
	vma->vmst = xmalloc(sizeof(struct stat));
	if (!vma->vmst) {
		pr_err("malloc vmst failed.");
		return -1;
	}

	if (fstat(fd, vma->vmst) < 0) {
		pr_perror("Failed fstat on map 0x%lx", vma->e.start);
		return -1;
	}

	return 0;
}

static int vma_get_mapfile(const char *fname, struct vma_area *vma, DIR *mfd,
			   struct vma_file_info *vfi, int *vm_file_fd)
{
	char path[32];
	int flags;

	snprintf(path, sizeof(path), "%lx-%lx", vma->e.start, vma->e.end);
	if (vma_get_mapfile_flags(vma, mfd, path))
		return -1;

	/*
	 * Note that we "open" it in dumper process space
	 * so later we might refer to it via /proc/self/fd/vm_file_fd
	 * if needed.
	 */
	flags = O_PATH;
	if (vfi->dev_maj == 0)
		/*
		 * Opening with O_PATH omits calling kernel ->open
		 * method, thus for some special files their type
		 * detection might be broken. Thus we open those with
		 * the O_RDONLY to potentially get ENXIO and check
		 * it below.
		 */
		flags = O_RDONLY;

	*vm_file_fd = openat(dirfd(mfd), path, flags);
	if (*vm_file_fd < 0) {
		if (errno == ENOENT)
			/* Just mapping w/o map_files link */
			return 0;

		if (errno == ENXIO) {
			struct stat buf;

			if (fstatat(dirfd(mfd), path, &buf, 0))
				return -1;

			if (S_ISSOCK(buf.st_mode)) {
				pr_info("Found socket mapping 0x%lx\n", vma->e.start);
				vma->vm_socket_id = buf.st_ino;
				vma->e.status |= VMA_AREA_SOCKET | VMA_AREA_REGULAR;
				return 0;
			}

			pr_err("Unknown shit %o (%s)\n", buf.st_mode, fname);
			return -1;
		}

		pr_perror("Can't open map_files");
		return -1;
	}

	return vma_stat(vma, *vm_file_fd);
}

static int handle_vma(pid_t pid, struct vma_area *vma_area, const char *file_path,
		      DIR *map_files_dir, struct vma_file_info *vfi)
{
	struct stat *st_buf;
	int vm_file_fd = -1;
	int ret = -1;

	if (vma_get_mapfile(file_path, vma_area, map_files_dir, vfi, &vm_file_fd)) {
		pr_perror("Can't open %d's mapfile link 0x%lx", pid, vma_area->e.start);
		return -1;
	}

	if (vm_file_fd < 0)
		return 0;

	st_buf = vma_area->vmst;

	if (S_ISREG(st_buf->st_mode))
		/* regular file mapping -- supported */;
	else if (S_ISCHR(st_buf->st_mode) && (st_buf->st_rdev == DEVZERO))
		/* devzero mapping -- also makes sense */;
	else {
		pr_err("Can't handle non-regular mapping on %d's map 0x%lx\n",
		       pid, vma_area->e.start);
		goto err;
	}

	if (is_anon_shmem_map(st_buf->st_dev)) {
		if (!strncmp(file_path, "/SYSV", 5)) {
			pr_err("SYSVIPC is not supported, path: %s\n", file_path);
			goto err;
		}
		vma_area->e.status |= VMA_AREA_MEMFD;
	} else {
		if (vma_area->e.flags & MAP_PRIVATE) {
			vma_area->e.status |= VMA_FILE_PRIVATE;
		} else {
			vma_area->e.status |= VMA_FILE_SHARED;
			strcpy(vma_area->e.path, file_path);
		}
	}

	ret = 0;
err:
	if (vm_file_fd > -1)
		close(vm_file_fd);
	return ret;
}

/* check the @line starts with "%lx-%lx" format */
static bool __is_vma_range_fmt(char *line)
{
#define ____is_vma_addr_char(__c) (((__c) <= '9' && (__c) >= '0') || ((__c) <= 'f' && (__c) >= 'a'))

	while (*line && ____is_vma_addr_char(*line))
		line++;

	if (*line++ != '-')
		return false;

	while (*line && ____is_vma_addr_char(*line))
		line++;

	if (*line++ != ' ')
		return false;

	return true;
#undef ____is_vma_addr_char
}

int parse_smaps(pid_t pid, struct vm_area_list *vm_area_list)
{
#define STR_SIZE 256
	struct vma_area *vma_area = NULL;
	unsigned long start, end, pgoff;
	DIR *map_files_dir = NULL;
	struct vma_file_info vfi;
	char str[STR_SIZE];
	char backup[STR_SIZE];
	char r, w, x, s;
	char path[32];
	int ret = -1;
	FILE *f;
	int dfd;

	sprintf(path, "/proc/%d/smaps", pid);
	f = fopen(path, "r");
	if (!f) {
		pr_perror("Failed to open smaps");
		return -1;
	}

	sprintf(path, "/proc/%d/map_files", pid);
	dfd = open(path, O_RDONLY);
	if (dfd < 0) {
		pr_perror("Failed to open path %s", path);
		goto err;
	}

	map_files_dir = fdopendir(dfd);
	if (!map_files_dir) {
		pr_perror("Failed to open dir %s, fd=%d", path, dfd);
		close(dfd);
		goto err;
	}

	while (1) {
		int num, path_off;
		bool eof;

		if (!fgets(str, STR_SIZE, f)) {
			if (!feof(f))
				goto err;
			eof = true;
		} else {
			str[strcspn(str, "\n")] = '\0';
			strcpy(backup, str);
			eof = false;
		}

		if (!eof && !__is_vma_range_fmt(str)) {
			if (!strncmp(str, "Nonlinear", 9)) {
				BUG_ON(!vma_area);
				pr_err("Nonlinear mapping found\n");
				/*
				 * VMA is already on list and will be
				 * freed later as list get destroyed.
				 */
				vma_area = NULL;
				goto err;
			} else if (!strncmp(str, "VmFlags: ", 9)) {
				/* VmFlags: rd wr sh mr mw me ms sd */
				BUG_ON(!vma_area);
				parse_vma_vmflags(&backup[9], vma_area);
				continue;
			} else
				continue;
		}

		if (vma_area) {
			if (vma_area->e.status & VMA_DUMP_MASK) {
				list_add_tail(&vma_area->list, &vm_area_list->h);
				vm_area_list->nr++;
				if (vma_area->e.status & VMA_AREA_MEMFD)
					vm_area_list->nr_memfd++;
			} else
				xfree(vma_area);
		}

		if (eof)
			break;

		vma_area = alloc_vma_area();
		if (!vma_area)
			goto err;

		vma_area->pid = pid;

		num = sscanf(str, "%lx-%lx %c%c%c%c %lx %x:%x %lu %n",
			     &start, &end, &r, &w, &x, &s, &pgoff,
			     &vfi.dev_maj, &vfi.dev_min, &vfi.ino,
			     &path_off);

		if (num < 10) {
			pr_err("Can't parse: %s, tpid = %d\n", str, pid);
			goto err;
		}

		vma_area->e.start = start;
		vma_area->e.end = end;
		vma_area->e.pgoff = pgoff;
		vma_area->e.prot = PROT_NONE;

		if (r == 'r')
			vma_area->e.prot |= PROT_READ;
		if (w == 'w')
			vma_area->e.prot |= PROT_WRITE;
		if (x == 'x')
			vma_area->e.prot |= PROT_EXEC;

		if (s == 's')
			vma_area->e.flags = MAP_SHARED;
		else if (s == 'p')
			vma_area->e.flags = MAP_PRIVATE;
		else {
			pr_err("Unexpected VMA met (%c)\n", s);
			goto err;
		}

		if (handle_vma(pid, vma_area, str + path_off, map_files_dir, &vfi))
			goto err;
	}

	ret = 0;

err:
	fclose(f);

	if (map_files_dir)
		closedir(map_files_dir);

	return ret;
}

void dump_mappings(void)
{
	struct vma_area *vma;
	int i;
	int p;

	if (!can_dump_msg())
		return;

	for_each_pid_no_first(p, i) {
		pr_info("process %d has %d vmas to rebuild\n", p, vml_array[i].nr);
		list_for_each_entry(vma, &vml_array[i].h, list) {
			pr_info("start=0x%llx, end=0x%llx, prot=%d, fd=%d, status=0x%x\n",
				vma->e.start, vma->e.end, vma->e.prot, vma->e.fd, vma->e.status);
		}
	}
}

static int open_shmem(struct vma_area *vma_area)
{
	struct stat *st_buf = vma_area->vmst;
	int shmem_fd, map_fd;
	char shmem_path[64];
	char map_path[64];

	sprintf(shmem_path, "./dev/shm/shared_anon_%d+%d",
		st_buf->st_dev, st_buf->st_ino);

	/* already created by other vma_area */
	if (!faccessat(udat.ns_root_fd, shmem_path, F_OK, 0))
		return 0;

	shmem_fd = openat(udat.ns_root_fd, shmem_path,
			  SHM_FLAGS | O_CREAT | O_EXCL | O_RDWR, 0777);
	if (shmem_fd < 0) {
		pr_perror("Can't create shmem file %s\n", vma_area->e.path);
		goto errout;
	}

	snprintf(map_path, sizeof(map_path), "/proc/%d/map_files/%lx-%lx",
		 vma_area->pid, vma_area->e.start, vma_area->e.end);
	map_fd = open(map_path, O_RDONLY);
	if (map_fd < 0) {
		pr_perror("Can't open map file %s\n", map_path);
		return -1;
	}

	if (ftruncate(shmem_fd, st_buf->st_size)) {
		pr_perror("Can't truncate shmem file %s\n", vma_area->e.path);
		goto errout;
	}

	if (sendfile(shmem_fd, map_fd, NULL, st_buf->st_size) < 0) {
		pr_perror("Can't transfer shmem data to file %s\n", vma_area->e.path);
		goto errout;
	}

	close(map_fd);
	close(shmem_fd);
	return 0;
errout:
	close(map_fd);
	if (shmem_fd >= 0) {
		close(shmem_fd);
		unlinkat(udat.ns_root_fd, vma_area->e.path, 0);
	}
	return -1;
}

int open_mappings(int pid_idx)
{
	struct vma_area *vma;
	int ret = 0;

	list_for_each_entry(vma, &vml_array[pid_idx].h, list) {
		if (!(vma->e.status & VMA_AREA_SHM))
			continue;
		ret |= open_shmem(vma);
	}

	return ret;
}

int collect_mappings(int tpid, int pid_idx)
{
	int ret;

	INIT_LIST_HEAD(&vml_array[pid_idx].h);
	vml_array[pid_idx].nr = 0;
	vml_array[pid_idx].nr_memfd = 0;
	ret = parse_smaps(tpid, &vml_array[pid_idx]);

	return ret;
}

static int __parse_anon_shmem(struct vma_area *vma_area, int pid)
{
       struct stat *st_buf;

       st_buf = vma_area->vmst;
       vma_area->fd_desc = find_memfd(pid, st_buf->st_dev, st_buf->st_ino);
       if (vma_area->fd_desc != NULL) {
               /*
                * Th parasite will use this path to open a new
                * fd with fdflags, so "self" is forked process.
                */
               sprintf(vma_area->e.path, "/proc/self/fd/%d", vma_area->fd_desc->fd);
       } else if (vma_area->e.flags & MAP_SHARED) {
               vma_area->e.fdflags |= SHM_FLAGS;
               sprintf(vma_area->e.path, "/dev/shm/shared_anon_%d+%d",
                       st_buf->st_dev, st_buf->st_ino);

               vma_area->e.status &= ~VMA_AREA_MEMFD;
               vma_area->e.status |= VMA_AREA_SHM;
       } else {
               pr_err("unsupported anon shmem\n");
               vma_area->e.status &= ~VMA_AREA_MEMFD;
               return -1;
       }

       return 0;
}

int parse_anon_shmems(void)
{
       struct vma_area *vma;
       int ret = 0;
       int p, i;

       for_each_pid_no_first(p, i) {
               list_for_each_entry(vma, &vml_array[i].h, list) {
                       if (!(vma->e.status & VMA_AREA_MEMFD))
                               continue;
                       ret |= __parse_anon_shmem(vma, p);
               }
       }

       return ret;
}

static int __dump_shmem_fd(struct vma_area *vma_area, int pid, int pid_idx)
{
	struct fd_desc *d;
	int id;

	id = fd_tree_add(pid, vma_area->e.fd, pid_idx);
	if (id < 0) {
		pr_err("Add pid %d fd %d to fdtree failed\n");
		return -1;
	}

	udat.nr_fds[pid_idx] += 1;

	d = lookup_fd_desc(id);
	if (d == NULL) {
		pr_err("Can't find fd_desc\n");
		return -1;
	}

	return dump_fd_desc(d);
}

int dump_shmem_fds(void)
{
	struct vma_area *vma;
	int ret = 0;
	int p, i;

	for_each_pid_no_first(p, i) {
		list_for_each_entry(vma, &vml_array[i].h, list) {
			if (vma->e.status & VMA_AREA_MEMFD)
				ret |= __dump_shmem_fd(vma, p, i);
		}
	}

	return ret;
}
