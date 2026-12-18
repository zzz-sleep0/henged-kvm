// SPDX-License-Identifier: GPL-2.0-only
#include <openssl/evp.h>
static bool internal_disk(const char *path)
{
	return path && (!strcmp(path, ROOT_DISK) || !strcmp(path, "../rootfs.squashfs") ||
			(!strncmp(path, "../disks/", 9) && disk_name_valid(path + 9)));
}
static void record_start(const char *name)
{
	if (!*name)
		return;
	char path[128];
	snprintf(path, sizeof(path), "../vms/.boot-%.64s", name);
	int fd = open(path, O_CREAT | O_WRONLY | O_NOFOLLOW | O_NONBLOCK, 0600);
	if (fd >= 0) {
		futimens(fd, NULL);
		close(fd);
	}
}
static struct timespec last_start(const char *name)
{
	char path[128];
	struct stat st;
	snprintf(path, sizeof(path), "../vms/.boot-%.64s", name);
	return lstat(path, &st) ? (struct timespec){0} : st.st_mtim;
}

/* One-time adoption keeps legacy disks in place, without duplicating data. */
static void migrate_disks(struct menu *m)
{
	if (!access("../vms/.adopted", F_OK))
		return;
	struct profile dummy;
	profile_load("Arch", &dummy);
	struct menu vm = *m;
	if (ext4_available() && !profile_references(ROOT_DISK)) {
		vm.next.disk = ROOT_DISK;
		vm.direct_rw = true;
		save_vm(&vm, "Arch", false);
	}
	DIR *d = opendir("../disks");
	if (d) {
		struct dirent *e;
		while ((e = readdir(d))) {
			if (!disk_name_valid(e->d_name))
				continue;
			char path[128];
			strcpy(path, "../disks/");
			strcat(path, e->d_name);
			if (profile_references(path))
				continue;
			vm.next.disk = path;
			vm.direct_rw = !squash_disk(path);
			save_vm(&vm, e->d_name, false);
		}
		closedir(d);
	}
	int fd = open("../vms/.adopted", O_CREAT | O_EXCL | O_WRONLY, 0600);
	if (fd >= 0)
		close(fd);
}

static int download(const char *suffix, int out)
{
	char url[512];
	if (snprintf(url, sizeof(url), "https://images.linuxcontainers.org%s", suffix) >=
	    (int)sizeof(url))
		return 1;
	if (ftruncate(out, 0) || lseek(out, 0, SEEK_SET) < 0)
		return 1;
	pid_t pid = fork();
	if (!pid) {
		if (dup2(out, 1) < 0)
			_exit(1);
		execlp("curl", "curl", "-q", "-fsSL", "--proto", "=https", "--connect-timeout",
		       "15", "--max-time", "900", url, NULL);
		_exit(127);
	}
	int status;
	if (pid < 0 || waitpid(pid, &status, 0) != pid || !WIFEXITED(status) || WEXITSTATUS(status))
		return 1;
	return lseek(out, 0, SEEK_SET) < 0;
}

static bool lxc_image(int out)
{
	char linebuf[1024], path[512], expected[65] = {}, file[256];
	char labels[256][100], dirs[256][256];
	const char *items[256];
	int n = 0, pos = 0;
	title("LXC Images   /   ARM64");
	puts("正在获取发行版列表…");
	fflush(stdout);
	if (download("/meta/1.0/index-system", out))
		return false;
	FILE *f = fdopen(dup(out), "r");
	if (!f)
		return false;
	while (n < 256 && fgets(linebuf, sizeof(linebuf), f)) {
		char os[40], release[40];
		if (sscanf(linebuf,
			   "%39[a-zA-Z0-9._-];%39[a-zA-Z0-9._-];arm64;default;%*[^;];%255[/"
			   "a-zA-Z0-9._:-]",
			   os, release, dirs[n]) != 3 ||
		    strncmp(dirs[n], "/images/", 8) || strstr(dirs[n], ".."))
			continue;
		snprintf(labels[n], sizeof(labels[n]), "%s   %s", os, release);
		items[n] = labels[n];
		n++;
	}
	fclose(f);
	if (!n)
		return false;
	int pick = select_row(items, n, &pos);
	if (!pick)
		return false;
	snprintf(path, sizeof(path), "%sSHA256SUMS", dirs[pick - 1]);
	if (download(path, out))
		return false;
	f = fdopen(dup(out), "r");
	if (!f)
		return false;
	while (fgets(linebuf, sizeof(linebuf), f)) {
		if (sscanf(linebuf, "%64[0-9a-f] %255s", expected, file) == 2 &&
		    !strcmp(file, "rootfs.tar.xz"))
			break;
		expected[0] = 0;
	}
	fclose(f);
	if (strlen(expected) != 64)
		return false;
	puts("正在下载并校验 rootfs.tar.xz…");
	fflush(stdout);
	snprintf(path, sizeof(path), "%srootfs.tar.xz", dirs[pick - 1]);
	if (download(path, out))
		return false;
	EVP_MD_CTX *ctx = EVP_MD_CTX_new();
	unsigned char buf[65536], digest[32];
	ssize_t len = 0;
	bool ok = ctx && EVP_DigestInit_ex(ctx, EVP_sha256(), NULL);
	while (ok && (len = read(out, buf, sizeof(buf))) > 0)
		ok = EVP_DigestUpdate(ctx, buf, len);
	ok = ok && !len && EVP_DigestFinal_ex(ctx, digest, NULL);
	EVP_MD_CTX_free(ctx);
	if (!ok)
		return false;
	for (int i = 0; i < 32; i++)
		sprintf(file + 2 * i, "%02x", digest[i]);
	return !strcmp(file, expected);
}

static void offer_delete(const char *src, int fd, const struct stat *before)
{
	char real[4096], base[4096];
	if (!realpath(src, real) || !realpath("..", base))
		return;
	size_t n = strlen(base);
	if (!strncmp(real, base, n) && (real[n] == '/' || !real[n]))
		return;
	if (!strncmp(real, "/data/adb/", 10) || profile_references(src))
		return;
	printf("\n原文件  %s\n", src);
	char warning[4200];

	snprintf(warning,sizeof(warning),"导入完成，删除外部原文件？\n%s",strlen(src)>180?strrchr(src,'/')+1:src);
	if (!confirm(warning))
		return;
	struct stat now;
	if (lstat(src, &now) || now.st_dev != before->st_dev || now.st_ino != before->st_ino ||
	    check_import(fd, before) || profile_references(src) || unlink(src)) {
		puts("原文件已变化、被引用或无法删除，已保留。");
		hold = true;
		pause_menu();
	}
}

static bool create_disk(struct menu *m, const char *name, bool create)
{
	char path[4096], size[16], disk[128], temp[] = "../disks/.lxc-XXXXXX";
	char *list[] = {"list"};
	struct profile old;
	if (!disk_name_valid(name) || (create && !profile_load(name, &old))) {
		puts("名称无效或已使用。");
		return false;
	}
	if (disk_command(1, list))
		return false;
	snprintf(disk, sizeof(disk), "../disks/%s", name);
	if (!access(disk, F_OK)) {
		puts("磁盘重名，请更换名称。");
		return false;
	}
	int mode = 0, type = 0, source = 0;
	const char *sources[] = {"从 LXC Images 下载", "从文件导入"};
	const char *types[] = {"rootfs 压缩包", "ext4 磁盘镜像"};
	for (;;) {
		title("创建虚拟磁盘");
		source = select_row(sources, 2, &mode);
		if (!source)
			return false;
		if (source == 1)
			break;
		int file_cursor = 0;
		type = select_row(types, 2, &file_cursor);
		if (type)
			break;
		if (home_key || done)
			return false;
	}
	bool online = source == 1, raw = type == 2, ok = false;
	int fd = -1;
	struct stat st;
	if (!online) {
		if (!line("源文件绝对路径 › ", path, sizeof(path)) || path[0] != '/')
			return false;
		fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
		if (fd < 0 || fstat(fd, &st) || !S_ISREG(st.st_mode) || !st.st_size) {
			puts("无法读取源文件。");
			goto out;
		}
		unsigned char magic[2];
		if (raw && (pread(fd, magic, 2, 1080) != 2 || magic[0] != 0x53 ||
			    magic[1] != 0xef || squash_disk(path))) {
			puts("需要整盘 ext4 文件。");
			goto out;
		}
	}
	if (!raw && (!line("磁盘容量 MiB（回车 4096）› ", size, sizeof(size))))
		goto out;
	if (!raw && !*size)
		strcpy(size, "4096");
	if (!raw && (size[strspn(size, "0123456789")] || strtol(size, NULL, 10) < 64 ||
		     strtol(size, NULL, 10) > 131072)) {
		puts("容量范围为 64–131072 MiB。");
		goto out;
	}
	if (online) {
		fd = mkstemp(temp);
		if (fd < 0 || !lxc_image(fd) || !realpath(temp, path)) {
			puts("LXC 下载取消或校验失败，请检查 curl 和网络。");
			goto out;
		}
	}
	puts("正在写入模块私有磁盘…");
	fflush(stdout);
	char *args[] = {raw ? "import" : "rootfs", (char *)name, path, size};
	if (disk_command(raw ? 3 : 4, args))
		goto out;
	m->next.disk = strcpy(m->disk, disk);
	m->direct_rw = m->next.writable = true;
	if (create) {
		m->next.initrd = "none";
		if (save_vm(m, name, false)) {
			puts("配置创建失败，已保留导入的磁盘及原文件。");
			goto out;
		}
		strcpy(m->vm, name);
	}
	ok = true;
	if (!online)
		offer_delete(path, fd, &st);
out:
	if (fd >= 0) {
		close(fd);
		if (online)
			unlink(temp);
	}
	return ok;
}
