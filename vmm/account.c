// SPDX-License-Identifier: GPL-2.0-only
#define _GNU_SOURCE
#include <crypt.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#include "image.h"

/* Only used in the disposable extraction worker. Never run guest binaries. */
static int password(char hash[CRYPT_OUTPUT_SIZE])
{
	struct termios old, quiet;
	sigset_t mask, previous;
	char a[256] = {}, b[256] = {}, salt[CRYPT_GENSALT_OUTPUT_SIZE];
	struct crypt_data data = {};
	int rc = 1;
	if (tcgetattr(0, &old))
		return 1;
	quiet = old;
	quiet.c_lflag &= ~(ECHO | ECHONL);
	sigfillset(&mask);
	if (sigprocmask(SIG_BLOCK, &mask, &previous))
		return 1;
	if (!tcsetattr(0, TCSAFLUSH, &quiet)) {
		fputs("新密码（不回显，至少 8 字节）› ", stderr);
		if (fgets(a, sizeof(a), stdin) && strchr(a, '\n')) {
			fputs("\n再次输入 › ", stderr);
			if (fgets(b, sizeof(b), stdin) && !strcmp(a, b) && strlen(a) >= 9) {
				a[strlen(a) - 1] = 0;
				if (crypt_gensalt_rn("$6$", 100000, NULL, 0, salt, sizeof(salt)) &&
				    crypt_r(a, salt, &data) && !strncmp(data.output, "$6$", 3)) {
					strcpy(hash, data.output);
					rc = 0;
				}
			}
		}
		if (tcsetattr(0, TCSAFLUSH, &old))
			rc = 1;
		fputc('\n', stderr);
	}
	explicit_bzero(a, sizeof(a));
	explicit_bzero(b, sizeof(b));
	explicit_bzero(&data, sizeof(data));
	sigprocmask(SIG_SETMASK, &previous, NULL);
	return rc;
}

/* Keep original inode, ownership and permissions, including CentOS mode 000. */
static FILE *database(int dir, const char *name)
{
	int fd = openat(dir, name, O_RDWR | O_NOFOLLOW | O_NONBLOCK);
	struct stat st;
	if (fd < 0)
		return NULL;
	if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_nlink != 1 || st.st_size > 4194304) {
		close(fd);
		errno = EINVAL;
		return NULL;
	}
	return fdopen(fd, "r+");
}

static int scan(FILE *f, const char *name, unsigned *next)
{
	char row[8192];
	int count = 0;
	while (fgets(row, sizeof(row), f)) {
		unsigned id;
		if (!strchr(row, '\n') || sscanf(row, "%*[^:]:%*[^:]:%u:", &id) != 1)
			return -1;
		if (id >= *next && id < 60000)
			*next = id + 1;
		if (!strncmp(row, name, strlen(name)) && row[strlen(name)] == ':')
			count++;
	}
	return ferror(f) ? -1 : count;
}

static int shadow(FILE *f, const char *user, const char *hash, bool create)
{
	char row[8192], *buf = NULL;
	size_t size = 0;
	FILE *out = open_memstream(&buf, &size);
	if (!out)
		return 1;
	int found = 0;
	long today = time(NULL) / 86400;
	while (fgets(row, sizeof(row), f)) {
		if (!strchr(row, '\n'))
			return 1;
		if (strncmp(row, user, strlen(user)) || row[strlen(user)] != ':') {
			fputs(row, out);
			continue;
		}
		char *tail = strchr(row + strlen(user) + 1, ':');
		if (!tail || !(tail = strchr(tail + 1, ':')) || ++found > 1)
			return 1;
		fprintf(out, "%s:%s:%ld%s", user, hash, today, tail);
	}
	if (create)
		fprintf(out, "%s:%s:%ld:0:99999:7:::\n", user, hash, today);
	if (ferror(out) || fclose(out) || ferror(f) || found != !create || fseek(f, 0, SEEK_SET))
		return 1;
	int rc = fwrite(buf, 1, size, f) != size || fflush(f) || ftruncate(fileno(f), size);
	free(buf);
	return rc;
}

int rootfs_account(void)
{
	char user[35], hash[CRYPT_OUTPUT_SIZE];
	fputs("用户名（已有用户重设密码，新用户无管理员权限）› ", stderr);
	if (!isatty(0) || !fgets(user, sizeof(user), stdin) || !strchr(user, '\n'))
		return 1;
	user[strcspn(user, "\n")] = 0;
	if (!*user || strlen(user) > 32 || strchr("-0123456789", user[0]) ||
	    user[strspn(user, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-")])
		return 1;
	int etc = open("etc", O_DIRECTORY | O_NOFOLLOW | O_RDONLY);
	FILE *pw = database(etc, "passwd"), *sp = database(etc, "shadow");
	unsigned id = 1000;
	if (!pw || !sp)
		return 1;
	int exists = scan(pw, user, &id);
	if (exists < 0 || exists > 1 || (!exists && !strcmp(user, "root")))
		return 1;
	fprintf(stderr, "%s %s\n", exists ? "重设密码并解除密码锁定" : "创建普通用户", user);
	if (password(hash))
		return 1;
	if (!exists) {
		FILE *gr = database(etc, "group");
		FILE *gs = database(etc, "gshadow");
		if ((!gs && errno != ENOENT) || !gr || scan(gr, user, &id) || id >= 60000)
			return 1;
		if (mkdir("home", 0755) && errno != EEXIST)
			return 1;
		int home = open("home", O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
		if (home < 0 || mkdirat(home, user, 0700) ||
		    fchownat(home, user, id, id, AT_SYMLINK_NOFOLLOW))
			return 1;
		if (fprintf(pw, "%s:x:%u:%u::/home/%s:/bin/sh\n", user, id, id, user) < 0 ||
		    fprintf(gr, "%s:x:%u:\n", user, id) < 0 || fflush(gr) || fflush(pw))
			return 1;
		if (gs &&
		    (fseek(gs, 0, SEEK_END) || fprintf(gs, "%s:!::\n", user) < 0 || fflush(gs)))
			return 1;
	}
	return shadow(sp, user, hash, !exists);
}

#include <ext2fs/ext2fs.h>
#include <sys/mman.h>

/* Edit only a disposable, checked copy. No guest binaries or host mounts. */
int change_shadow(const char *path, const char *user, const char *secret)
{
	struct crypt_data data = {};
	char salt[CRYPT_GENSALT_OUTPUT_SIZE];
	ext2_filsys fs = NULL;
	ext2_file_t file = NULL;
	struct ext2_inode inode;
	ext2_ino_t ino;
	int rc = 1;
	unsigned n = 0;
	char *buf = NULL;
	int fd = memfd_create("hosted-account", MFD_CLOEXEC);
	FILE *tmp = fd < 0 ? NULL : fdopen(fd, "w+");
	if (!tmp || !crypt_gensalt_rn("$6$", 100000, NULL, 0, salt, sizeof(salt)) ||
	    !crypt_r(secret, salt, &data) || strncmp(data.output, "$6$", 3) ||
	    ext2fs_open(path, EXT2_FLAG_RW | EXT2_FLAG_64BITS, 0, 0, unix_io_manager, &fs) ||
	    ext2fs_read_bitmaps(fs) ||
	    ext2fs_namei(fs, EXT2_ROOT_INO, EXT2_ROOT_INO, "/etc/shadow", &ino) ||
	    ext2fs_read_inode(fs, ino, &inode) || !LINUX_S_ISREG(inode.i_mode) ||
	    inode.i_links_count != 1 || !inode.i_size || EXT2_I_SIZE(&inode) > 4194304 ||
	    ext2fs_file_open(fs, ino, EXT2_FILE_WRITE, &file))
		goto out;
	unsigned cap = inode.i_size + CRYPT_OUTPUT_SIZE + 32;
	buf = malloc(cap);
	if (!buf || ext2fs_file_read(file, buf, inode.i_size, &n) || n != inode.i_size ||
	    fwrite(buf, 1, n, tmp) != n || fseek(tmp, 0, SEEK_SET) ||
	    shadow(tmp, user, data.output, false) || fseek(tmp, 0, SEEK_SET))
		goto out;
	size_t len = fread(buf, 1, cap, tmp);
	if (!len || len == cap || ferror(tmp) || ext2fs_file_llseek(file, 0, SEEK_SET, NULL) ||
	    ext2fs_file_write(file, buf, len, &n) || n != len || ext2fs_file_set_size(file, len))
		goto out;
	rc = 0;
out:
	if (file && ext2fs_file_close(file))
		rc = 1;
	if (fs && ext2fs_close(fs))
		rc = 1;
	if (tmp)
		fclose(tmp);
	else if (fd >= 0)
		close(fd);
	explicit_bzero(&data, sizeof(data));
	free(buf);
	return rc;
}
