// SPDX-License-Identifier: GPL-2.0-only
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#include "profile.h"

#define VMS "../vms/"

static bool valid(const char *name)
{
	return *name && *name != '.' && strlen(name) <= 64 &&
	       !name[strspn(name,
			    "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-")];
}

static int directory(void)
{
	struct stat st;
	if (stat("..", &st) || st.st_uid != geteuid() || (st.st_mode & 022) ||
	    (mkdir(VMS, 0700) && errno != EEXIST) || lstat("../vms", &st) || !S_ISDIR(st.st_mode) ||
	    st.st_uid != geteuid() || (st.st_mode & 077))
		return -1;
	return open(VMS, O_DIRECTORY | O_RDONLY | O_CLOEXEC);
}

static int read_spec(int dir, const char *name, struct profile *p)
{
	int fd = openat(dir, name, O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
	if (fd < 0)
		return 1;
	FILE *f = fdopen(fd, "r");
	if (!f) {
		close(fd);
		return 1;
	}
	char header[80], tail;
	int rc = 1;
	if (!fgets(header, sizeof(header), f) ||
	    sscanf(header, "hosted-v1 %u %u%c", &p->ram, &p->rw, &tail) != 3 || tail != '\n' ||
	    p->rw > 1)
		goto done;
#define FIELD(k)                                                                                   \
	{                                                                                          \
		p->k, sizeof(p->k)                                                                 \
	}
	struct {
		char *s;
		size_t n;
	} fields[] = {FIELD(disk),   FIELD(pins),   FIELD(dns),
		      FIELD(kernel), FIELD(initrd), FIELD(append)};
#undef FIELD
	for (size_t i = 0; i < sizeof(fields) / sizeof(*fields); i++) {
		char buf[4098];
		if (!fgets(buf, sizeof(buf), f))
			goto done;
		size_t n = strcspn(buf, "\r\n");
		if (buf[n] != '\n' || n >= fields[i].n)
			goto done;
		buf[n] = 0;
		strcpy(fields[i].s, buf);
	}
	rc = !*p->disk || !*p->pins || fgetc(f) != EOF || ferror(f);
done:
	fclose(f);
	return rc;
}

static int scan(const char *path)
{
	int dir = directory();
	if (dir < 0)
		return 1;
	DIR *d = fdopendir(dir);
	if (!d) {
		close(dir);
		return 1;
	}
	struct dirent *e;
	int rc = 0;
	struct stat target, disk;
	if (path && stat(path, &target))
		rc = 1;
	while (!rc && (e = readdir(d))) {
		if (!valid(e->d_name))
			continue;
		struct profile p;
		if (read_spec(dir, e->d_name, &p)) {
			fprintf(stderr, "无法读取虚拟机 %s\n", e->d_name);
			if (path)
				rc = 1;
		} else if (!path) {
			printf("  %s  ·  CPU %s  ·  %u MiB  ·  %s %s\n", e->d_name, p.pins, p.ram,
			       p.disk, p.rw ? "读写" : "只读");
		} else if (!stat(p.disk, &disk) && disk.st_dev == target.st_dev &&
			   disk.st_ino == target.st_ino) {
			fprintf(stderr, "磁盘被虚拟机 %s 引用。\n", e->d_name);
			rc = 1;
		}
	}
	closedir(d);
	return rc;
}

bool profile_references(const char *path)
{
	return scan(path) != 0;
}
int profile_list(void)
{
	return scan(NULL);
}

int profile_load(const char *name, struct profile *p)
{
	int dir = directory();
	if (dir < 0)
		return 1;
	int rc = !valid(name) || read_spec(dir, name, p);
	close(dir);
	return rc;
}

static int update(const char *name, const struct profile *p, bool replace)
{
	if (!valid(name))
		return 1;
	int dir = directory(), lock = open("pid", O_RDWR | O_CREAT | O_NOFOLLOW, 0600);
	int rc = 1;
	if (dir < 0 || lock < 0 || flock(lock, LOCK_EX | LOCK_NB))
		goto done;
	if (!p) {
		rc = unlinkat(dir, name, 0);
	} else {
		struct stat st;
		if (lstat(p->disk, &st) || !S_ISREG(st.st_mode) || !st.st_size)
			goto done;
		char tmp[] = VMS ".save-XXXXXX";
		int fd = mkstemp(tmp);
		if (fd < 0)
			goto done;
		if (dprintf(fd, "hosted-v1 %u %u\n%s\n%s\n%s\n%s\n%s\n%s\n", p->ram, p->rw, p->disk,
			    p->pins, p->dns, p->kernel, p->initrd, p->append) > 0 &&
		    !fsync(fd))
			rc = replace ? renameat(AT_FDCWD, tmp, dir, name)
				     : linkat(AT_FDCWD, tmp, dir, name, 0);
		close(fd);
		unlink(tmp);
	}
	if (!rc)
		rc = fsync(dir);
done:
	if (dir >= 0)
		close(dir);
	if (lock >= 0)
		close(lock);
	return rc;
}

int profile_save(const char *name, const struct profile *p, bool replace)
{
	return update(name, p, replace);
}

int profile_remove(const char *name)
{
	return update(name, NULL, false);
}
