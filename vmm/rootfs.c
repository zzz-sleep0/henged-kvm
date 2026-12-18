// SPDX-License-Identifier: GPL-2.0-only
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include "image.h"
#include <archive.h>
#include <archive_entry.h>
#include <ext2fs/ext2fs.h>
#include <sqfs/compressor.h>
#include <sqfs/data_reader.h>
#include <sqfs/dir_reader.h>
#include <sqfs/id_table.h>
#include <sqfs/inode.h>
#include <sqfs/io.h>
#include <sqfs/super.h>

static int finish(pid_t pid);

/* Run in a disposable worker. Never mount guest filesystems on Android. */
static int unpack(int fd)
{
	struct archive *a = archive_read_new();
	struct archive_entry *e;
	int flags = ARCHIVE_EXTRACT_OWNER | ARCHIVE_EXTRACT_PERM | ARCHIVE_EXTRACT_TIME |
		    ARCHIVE_EXTRACT_SECURE_SYMLINKS | ARCHIVE_EXTRACT_SECURE_NODOTDOT |
		    ARCHIVE_EXTRACT_SECURE_NOABSOLUTEPATHS | ARCHIVE_EXTRACT_SPARSE;
	if (!a || archive_read_support_format_tar(a) || archive_read_support_filter_gzip(a) ||
	    archive_read_support_filter_xz(a) || archive_read_support_filter_zstd(a) ||
	    archive_read_support_filter_bzip2(a) || archive_read_open_fd(a, fd, 65536))
		return 1;
	int rc, count = 0;
	while ((rc = archive_read_next_header(a, &e)) == ARCHIVE_OK) {
		if (archive_read_extract(a, e, flags) != ARCHIVE_OK) {
			fprintf(stderr, "%s: %s\n", archive_entry_pathname(e),
				archive_error_string(a));
			return 1;
		}
		count++;
	}
	return !count || rc != ARCHIVE_EOF || archive_read_free(a) != ARCHIVE_OK;
}

static int populate(int disk, int archive, const char *dir, bool account)
{
	pid_t child = fork();
	if (!child) {
		if (chmod(dir, 0755))
			_exit(1);
		umask(0);
		if (chdir(dir) || unpack(archive)) _exit(1);
		if (account && rootfs_account()) {
			fprintf(stderr, "账户设置失败，检查用户名、两次密码及 passwd/shadow 文件。未生成磁盘。\n");
			_exit(1);
		}
		_exit(0);
	}
	if (finish(child))
		return 1;
	char name[64];
	snprintf(name, sizeof(name), "/proc/self/fd/%d", disk);
	child = fork();
	if (!child) {
		execlp("mke2fs", "mke2fs", "-q", "-F", "-t", "ext4", "-I", "256", "-b",
		       "4096", "-m", "1", "-L", "hosted-root", "-d", dir, name, NULL);
		perror("mke2fs");
		_exit(1);
	}
	/* -d populates children but leaves the formatter's root inode in place. */
	struct stat st;
	ext2_filsys fs;
	struct ext2_inode inode;
	if (finish(child) || stat(dir, &st) ||
	    ext2fs_open(name, EXT2_FLAG_RW | EXT2_FLAG_64BITS, 0, 0, unix_io_manager, &fs) ||
	    ext2fs_read_inode(fs, EXT2_ROOT_INO, &inode))
		return 1;
	inode.i_mode = S_IFDIR | (st.st_mode & 07777);
	inode.i_uid = st.st_uid;
	inode.i_gid = st.st_gid;
	ext2fs_set_i_uid_high(inode, st.st_uid >> 16);
	ext2fs_set_i_gid_high(inode, st.st_gid >> 16);
	inode.i_mtime = st.st_mtime;
	return ext2fs_write_inode(fs, EXT2_ROOT_INO, &inode) || ext2fs_close(fs);
}

struct link_name {
	uint32_t ino;
	struct link_name *next;
	char name[];
};

struct writer {
	struct archive *out;
	ext2_filsys fs;
	sqfs_data_reader_t *data;
	struct link_name *links[4096];
	char path[4096];
	unsigned char buf[65536];
	int error;
};

static int emit(struct writer *w, uint32_t ino, mode_t mode, unsigned uid, unsigned gid,
		time_t mtime, uint64_t size, const char *target, uint32_t dev, ext2_file_t file,
		sqfs_inode_generic_t *node)
{
	if (S_ISSOCK(mode))
		return 0;
	struct archive_entry *e = archive_entry_new();
	if (!e)
		return 1;
	archive_entry_set_pathname(e, w->path);
	archive_entry_set_mode(e, mode);
	archive_entry_set_uid(e, uid);
	archive_entry_set_gid(e, gid);
	archive_entry_set_mtime(e, mtime, 0);
	if (S_ISLNK(mode))
		archive_entry_set_symlink(e, target);
	if (S_ISBLK(mode) || S_ISCHR(mode))
		archive_entry_set_rdev(e, dev);
	if (!S_ISREG(mode))
		size = 0;
	else {
		struct link_name **slot = &w->links[ino % 4096];
		struct link_name *p = *slot;
		while (p && p->ino != ino)
			p = p->next;
		if (p) {
			archive_entry_set_hardlink(e, p->name);
			size = 0;
		} else {
			p = malloc(sizeof(*p) + strlen(w->path) + 1);
			if (!p)
				return 1;
			p->ino = ino;
			strcpy(p->name, w->path);
			p->next = *slot;
			*slot = p;
		}
	}
	archive_entry_set_size(e, size);
	int rc = archive_write_header(w->out, e);
	archive_entry_free(e);
	if (rc != ARCHIVE_OK)
		return 1;
	for (uint64_t off = 0; off < size;) {
		unsigned n = size - off < sizeof(w->buf) ? size - off : sizeof(w->buf), got = 0;
		if (file) {
			if (ext2fs_file_read(file, w->buf, n, &got) || got != n)
				return 1;
		} else if (sqfs_data_reader_read(w->data, node, off, w->buf, n) != (int)n)
			return 1;
		if (archive_write_data(w->out, w->buf, n) != n)
			return 1;
		off += n;
	}
	return 0;
}

static int descend(struct writer *w, const char *name, size_t len)
{
	size_t pos = strlen(w->path);
	if (!len || pos + len + 2 > sizeof(w->path) || memchr(name, '/', len) ||
	    memchr(name, 0, len) || (len == 1 && name[0] == '.') ||
	    (len == 2 && !memcmp(name, "..", 2)))
		return 1;
	w->path[pos++] = '/';
	memcpy(w->path + pos, name, len);
	w->path[pos + len] = 0;
	return 0;
}

static int visit_ext(struct writer *w, ext2_ino_t ino);

static int entry(ext2_ino_t dir, int kind, struct ext2_dir_entry *de, int offset, int blocksize,
		 char *buf, void *ctx)
{
	(void)dir;
	(void)offset;
	(void)blocksize;
	(void)buf;
	struct writer *w = ctx;
	if (kind == DIRENT_DOT_FILE || kind == DIRENT_DOT_DOT_FILE)
		return 0;
	size_t pos = strlen(w->path);
	w->error = descend(w, de->name, ext2fs_dirent_name_len(de)) || visit_ext(w, de->inode);
	w->path[pos] = 0;
	return w->error ? DIRENT_ABORT : 0;
}

static int visit_ext(struct writer *w, ext2_ino_t ino)
{
	struct ext2_inode i;
	ext2_file_t f = NULL;
	if (ext2fs_read_inode(w->fs, ino, &i))
		return 1;
	uint64_t size = EXT2_I_SIZE(&i);
	char *target = (char *)w->buf;
	if (S_ISLNK(i.i_mode)) {
		unsigned got;
		if (!size || size >= 4096)
			return 1;
		if (ext2fs_is_fast_symlink(&i))
			memcpy(target, i.i_block, size);
		else if (ext2fs_file_open(w->fs, ino, 0, &f) ||
			 ext2fs_file_read(f, target, size, &got) || got != size)
			return 1;
		target[size] = 0;
	} else if (S_ISREG(i.i_mode) && ext2fs_file_open(w->fs, ino, 0, &f))
		return 1;
	int rc = emit(w, ino, i.i_mode, inode_uid(i), inode_gid(i), i.i_mtime, size, target,
		      i.i_block[0] ? i.i_block[0] : i.i_block[1], f, NULL);
	if (f)
		ext2fs_file_close(f);
	if (!rc && S_ISDIR(i.i_mode))
		rc = ext2fs_dir_iterate2(w->fs, ino, 0, NULL, entry, w) || w->error;
	return rc;
}

static int visit_sq(struct writer *w, sqfs_tree_node_t *n)
{
	sqfs_inode_generic_t *i = n->inode;
	sqfs_u64 size = 0;
	mode_t mode = i->base.mode;
	if (S_ISREG(mode) && sqfs_inode_get_file_size(i, &size))
		return 1;
	if (S_ISLNK(mode)) {
		unsigned len = i->data.slink.target_size;
		if (!len || len >= 4096 || len > i->payload_bytes_available)
			return 1;
		memcpy(w->buf, i->extra, len);
		w->buf[len] = 0;
	}
	if (emit(w, i->base.inode_number, mode, n->uid, n->gid, i->base.mod_time, size,
		 (char *)w->buf, i->data.dev.devno, NULL, i))
		return 1;
	size_t pos = strlen(w->path);
	for (sqfs_tree_node_t *c = n->children; c; c = c->next) {
		const char *name = (char *)c->name;
		if (descend(w, name, strlen(name)) || visit_sq(w, c))
			return 1;
		w->path[pos] = 0;
	}
	return 0;
}

static int squash(struct writer *w, const char *path)
{
	sqfs_super_t sb;
	sqfs_compressor_t *cmp;
	sqfs_compressor_config_t cfg;
	sqfs_tree_node_t *root;
	sqfs_file_t *f = sqfs_open_file(path, SQFS_FILE_OPEN_READ_ONLY);
	sqfs_id_table_t *ids = sqfs_id_table_create(0);
	if (!f || !ids || sqfs_super_read(&sb, f) ||
	    sqfs_compressor_config_init(&cfg, sb.compression_id, sb.block_size,
					SQFS_COMP_FLAG_UNCOMPRESS) ||
	    sqfs_compressor_create(&cfg, &cmp) || sqfs_id_table_read(ids, f, &sb, cmp))
		return 1;
	sqfs_dir_reader_t *dir = sqfs_dir_reader_create(&sb, cmp, f, 0);
	w->data = sqfs_data_reader_create(f, sb.block_size, cmp, 0);
	return !dir || !w->data || sqfs_data_reader_load_fragment_table(w->data, &sb) ||
	       sqfs_dir_reader_get_full_hierarchy(dir, ids, NULL, 0, &root) || visit_sq(w, root);
}

static int pack(int disk, int archive)
{
	struct writer w = {.path = "."};
	struct stat st;
	char path[64], opts[64], magic[4];
	snprintf(path, sizeof(path), "/proc/self/fd/%d", disk);
	w.out = archive_write_new();
	if (fstat(disk, &st) || pread(disk, magic, 4, 0) != 4 || !w.out ||
	    archive_write_set_format_pax_restricted(w.out) || archive_write_open_fd(w.out, archive))
		return 1;
	if (!memcmp(magic, "hsqs", 4)) {
		if (squash(&w, path))
			return 1;
	} else {
		uint64_t base, size = st.st_size;
		if (root_view(disk, &size, &base))
			return 1;
		snprintf(opts, sizeof(opts), "offset=%llu", (unsigned long long)base);
		if (ext2fs_open2(path, opts, EXT2_FLAG_64BITS, 0, 0, unix_io_manager, &w.fs) ||
		    ext2fs_blocks_count(w.fs->super) > size / w.fs->blocksize ||
		    ext2fs_has_feature_journal_needs_recovery(w.fs->super) ||
		    visit_ext(&w, EXT2_ROOT_INO))
			return 1;
	}
	return archive_write_close(w.out) != ARCHIVE_OK;
}

static int finish(pid_t pid)
{
	int status;
	if (pid < 0)
		return 1;
	while (waitpid(pid, &status, 0) < 0)
		if (errno != EINTR)
			return 1;
	return !WIFEXITED(status) || WEXITSTATUS(status) != 0;
}

static int discard(const char *path, const struct stat *st, int type, struct FTW *info)
{
	(void)st;
	(void)type;
	(void)info;
	return remove(path);
}

static int convert(const char *src, const char *out, off_t capacity, bool account)
{
	char dir[] = "../disks/.unpack-XXXXXX", tmp[] = "../disks/.root-XXXXXX";
	bool exporting = !capacity;
	int rc = 1, dst = -1, in = open(src, O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
	struct stat st;
	if (in < 0 || fstat(in, &st) || !S_ISREG(st.st_mode) || !st.st_size ||
	    (exporting ? flock(in, LOCK_SH | LOCK_NB) : lock_import(in)) || (!exporting && !mkdtemp(dir))) {
		perror(src);
		goto done;
	}
	dst = exporting ? open(out, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600) : mkstemp(tmp);
	if (dst < 0 || (!exporting && ftruncate(dst, capacity))) {
		perror(out);
		goto cleanup;
	}
	pid_t pid = fork();
	if (!pid) {
		int err = exporting ? pack(in, dst) : populate(dst, in, dir, account);
		if (err)
			fprintf(stderr, "rootfs 转换失败，请检查权限、工具和空间。\n");
		_exit(err);
	}
	if (finish(pid) || fsync(dst))
		goto cleanup;
	if (!exporting && (check_import(in, &st) || link(tmp, out))) {
		perror(out);
		goto cleanup;
	}
	rc = 0;
cleanup:
	if (!exporting && nftw(dir, discard, 32, FTW_DEPTH | FTW_PHYS | FTW_MOUNT))
		perror(dir);
	if (dst >= 0) {
		close(dst);
		if (!exporting)
			unlink(tmp);
		else if (rc)
			unlink(out);
	}
done:
	if (in >= 0)
		close(in);
	return rc;
}

int rootfs_import(const char *src, const char *out, const char *size, bool account)
{
	char *end;
	long mib = strtol(size, &end, 10);
	if (*end || mib < 64 || mib > 131072 || !access(out, F_OK))
		return 1;
	return convert(src, out, (off_t)mib << 20, account);
}

int rootfs_export(const char *src, const char *out)
{
	return convert(src, out, 0, false);
}
