// SPDX-License-Identifier: GPL-2.0-only
#define _GNU_SOURCE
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

static int read_record(int dir, const char *name, struct profile *p, long owner, char *vm)
{
	int fd = openat(dir, name, O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
	if (fd < 0)
		return 1;
	struct stat st;
	if (fstat(fd, &st)) {
		close(fd);
		return 1;
	}
	if (S_ISDIR(st.st_mode)) {
		int cfg = openat(fd, "config", O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
		close(fd);
		if (cfg < 0)
			return 1;
		fd = cfg;
	}
	if (fstat(fd, &st) || !S_ISREG(st.st_mode)) {
		close(fd);
		return 1;
	}
	FILE *f = fdopen(fd, "r");
	if (!f) {
		close(fd);
		return 1;
	}
	char header[80], tail;
	int rc = 1;
	if (owner) {
		long pid;
		if (!fgets(header, sizeof(header), f) || sscanf(header, "%ld%c", &pid, &tail) != 2 ||
		    tail != '\n' || pid != owner || !fgets(vm, 66, f) || !strchr(vm, '\n'))
			goto done;
		vm[strcspn(vm, "\n")] = 0;
		if (*vm && !valid(vm))
			goto done;
	}
	if (!fgets(header, sizeof(header), f))
		goto done;
	/* Older profiles cannot enable a live device by accident. A v2
	 * record must contain the explicit token and no trailing fields. */
	p->vdrm = !strncmp(header, "hosted-v3 ", 10);
	p->kgsl = p->vdrm || !strncmp(header, "hosted-v2 ", 10);
	const char *format = p->vdrm ? "hosted-v3 %u %u kgsl vdrm%c" :
			     p->kgsl ? "hosted-v2 %u %u kgsl%c" : "hosted-v1 %u %u%c";
	if (sscanf(header, format, &p->ram, &p->rw, &tail) != 3 || tail != '\n' || p->rw > 1)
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

static int read_spec(int dir, const char *name, struct profile *p)
{
	return read_record(dir, name, p, 0, NULL);
}

static int write_spec(int fd, const struct profile *p)
{
	return dprintf(fd, "%s %u %u%s\n%s\n%s\n%s\n%s\n%s\n%s\n",
			    p->vdrm ? "hosted-v3" : p->kgsl ? "hosted-v2" : "hosted-v1", p->ram, p->rw,
			    p->vdrm ? " kgsl vdrm" : p->kgsl ? " kgsl" : "", p->disk, p->pins, p->dns,
			    p->kernel, p->initrd, p->append);
}

/* The first line stays compatible with PID-only readers. The daemon holds
 * the exclusive lock for the entire lifetime of the launch snapshot. */
int runtime_write(int fd, const char *name, const struct profile *p)
{
	return dprintf(fd, "%s\n", name ? name : "") < 0 || write_spec(fd, p) < 0;
}

int runtime_read(long owner, char name[66], struct profile *p)
{
	return owner <= 0 || read_record(AT_FDCWD, "pid", p, owner, name);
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

/* Keep optional host scheduling hints separate from the versioned guest
 * record, so old launchers can still read and edit the same VM. */
unsigned profile_uclamp(const char *name)
{
	if (!valid(name))
		return 0;
	int dir = directory();
	if (dir < 0)
		return 0;
	char path[80], buf[6];
	snprintf(path, sizeof(path), ".uclamp-%s", name);
	int fd = openat(dir, path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
	close(dir);
	if (fd < 0)
		return 0;
	struct stat st;
	ssize_t n = 0;
	if (!fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_uid == geteuid() &&
	    !(st.st_mode & 022) && st.st_size > 0 && st.st_size < (off_t)sizeof(buf))
		n = read(fd, buf, sizeof(buf));
	close(fd);
	if (n <= 0 || n != st.st_size)
		return 0;
	if (buf[n - 1] == '\n')
		n--;
	if (n < 1 || n > 4)
		return 0;
	buf[n] = 0;
	if (strspn(buf, "0123456789") != (size_t)n)
		return 0;
	unsigned value = strtoul(buf, NULL, 10);
	return value <= 1024 ? value : 0;
}

static int update(const char *name, const struct profile *p, bool replace, long owner)
{
	if (!valid(name))
		return 1;
	int dir = directory(), lock = open("pid", O_RDWR | O_CREAT | O_NOFOLLOW, 0600);
	int rc = 1;
	if (dir < 0 || lock < 0)
		goto done;
	if (owner) {
		/* Import only creates a new profile, never edits live resources. */
		char vm[66];
		struct profile live = {0};
		if (!flock(lock, LOCK_SH | LOCK_NB) || errno != EWOULDBLOCK ||
		    runtime_read(owner, vm, &live) || *vm || !p || replace)
			goto done;
	} else if (flock(lock, LOCK_EX | LOCK_NB))
		goto done;
	struct stat st;
	bool exists = !fstatat(dir, name, &st, AT_SYMLINK_NOFOLLOW);
	bool legacy = exists && S_ISREG(st.st_mode);
	int sub = -1;
	if (exists && !legacy) {
		sub = openat(dir, name, O_DIRECTORY | O_RDONLY | O_NOFOLLOW);
		if (sub < 0)
			goto done;
	}
	if (!p) {
		/* The last-start marker is independent of configuration edits. */
		if (legacy)
			rc = unlinkat(dir, name, 0);
		else if (sub >= 0 && !unlinkat(sub, "config", 0))
			rc = unlinkat(dir, name, AT_REMOVEDIR);
		if (!rc) {
			char marker[128];
			snprintf(marker, sizeof(marker), ".boot-%s", name);
			unlinkat(dir, marker, 0);
			snprintf(marker, sizeof(marker), ".uclamp-%s", name);
			unlinkat(dir, marker, 0);
		}
	} else if (exists == replace) {
		char tmp[] = VMS ".save-XXXXXX";
		if (lstat(p->disk, &st) || !S_ISREG(st.st_mode) || !st.st_size || !mkdtemp(tmp))
			goto cleanup;
		int stage = open(tmp, O_DIRECTORY | O_RDONLY | O_NOFOLLOW);
		int fd = openat(stage, "config", O_WRONLY | O_CREAT | O_EXCL, 0600);
		if (fd >= 0 &&
		    write_spec(fd, p) > 0 &&
		    !fsync(fd) && !fsync(stage)) {
			/* Exchange a legacy flat file atomically on first save. */
			if (sub >= 0)
				rc = renameat(stage, "config", sub, "config") || fsync(sub);
			else
				rc = renameat2(AT_FDCWD, tmp, dir, name,
					       legacy ? RENAME_EXCHANGE : RENAME_NOREPLACE);
		}
		if (fd >= 0)
			close(fd);
		if (stage >= 0) {
			if (rc)
				unlinkat(stage, "config", 0);
			close(stage);
		}
		if (!rc && legacy)
			unlink(tmp);
		else
			rmdir(tmp);
	}
cleanup:
	if (sub >= 0)
		close(sub);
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
	return update(name, p, replace, 0);
}

int runtime_import(long owner, const char *name, const struct profile *p)
{
	return owner <= 0 || update(name, p, false, owner);
}

int profile_remove(const char *name)
{
	return update(name, NULL, false, 0);
}
