// SPDX-License-Identifier: GPL-2.0-only
/* Line-oriented controls for Termux. Only the hvc0 client needs a raw TTY. */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include "../abi/hosted-io.h"
#include "../abi/hosted-memory.h"
#include "manager.h"
#include "machine.h"
#include "image.h"
#include "lifecycle.h"
#include "net.h"

#define MIN_MIB 160U /* loader/ko-hosted/populate.h */
#define MAX_MIB (HOSTED_MAX_PAGES >> (20 - HOSTED_PAGE_SHIFT))

struct menu {
	struct launch next;
	char server[HOSTED_DNS_SIZE];
	bool bad_dns, direct_rw;
	char disk[4096], kernel[4096], initrd[4096], append[HKVM_APPEND_MAX];
};

struct view {
	struct snapshot s;
	int error;
	bool loaded, busy;
	long owner;
};

static bool module_install;
static bool tty, color, done, hold;
static const char *notice;

static void feedback(const char *message)
{
	notice = message;
	hold = false;
}

static void title(const char *name)
{
	if (color)
		printf("\033[2J\033[H\033[1;36m%s\033[0m\n", name);
	else
		printf("\n%s\n", name);
}

/* Don't read ahead across the handoff to the console. Reject a long line
 * as a unit so its suffix cannot become the next menu command. */
static bool line(const char *prompt, char *buf, size_t size)
{
	size_t n = 0;
	bool valid = true;

	if (done) return false;
	fputs(prompt, stdout);
	fflush(stdout);
	for (;;) {
		int c = getchar();
		if (c == EOF) {
			done = true;
			return false;
		}
		if (c == '\n') break;
		if (c == '\r') continue;
		if (n + 1 >= size || c < 32 || c == 127)
			valid = false;
		else
			buf[n++] = c;
	}
	buf[n] = 0;
	if (!n && valid) hold = false;
	if (!valid) puts("输入过长或含控制字符，已取消。");
	return valid;
}

static int choice(const char *prompt)
{
	char buf[16];
	if (!line(prompt, buf, sizeof(buf))) return done ? 0 : -1;
	if (!*buf) return 10;
	if (!strcmp(buf, "0")) hold = false;
	if (!buf[1] && buf[0] >= '0' && buf[0] <= '9')
		return buf[0] - '0';
	return -1;
}

static void pause_menu(void)
{
	char ignored[32];
	if (tty && hold) line("\n按回车返回 ", ignored, sizeof(ignored));
}

static bool confirm(const char *message)
{
	puts(message);
	return choice("1 确认    0 取消  › ") == 1;
}

/* The module is global. Check the local manager's lifetime lock, not just
 * a pid left over on disk or the presence of a global device node. */
static long local_owner(void)
{
	char buf[32], *end;
	long pid = 0;
	int fd = open("pid", O_RDONLY | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
	if (fd < 0) return 0;
	if (flock(fd, LOCK_SH | LOCK_NB) && errno == EWOULDBLOCK) {
		ssize_t n = read(fd, buf, sizeof(buf)-1);
		if (n > 0) {
			buf[n] = 0;
			pid = strtol(buf, &end, 10);
			if (pid < 1 || (*end && *end != '\n')) pid = 0;
		}
	}
	close(fd);
	return pid;
}

static struct view inspect(const char *device)
{
	struct view v = {0};
	int fd = open(device, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
	if (fd < 0) {
		if (errno != ENOENT || strcmp(device, HIO_DEVICE))
			v.error = errno;
	} else {
		if (read_snapshot(fd, &v.s))
			v.error = errno;
		else {
			v.loaded = true;
			v.busy = status_is(&v.s, "state", "running") ||
				 status_is(&v.s, "state", "queued") ||
				 status_is(&v.s, "state", "uploading");
		}
		close(fd);
	}
	v.owner = local_owner();
	return v;
}

static void show_field(const struct snapshot *s, const char *label, const char *key)
{
	const char *val = status_value(s, key);
	if (val)
		printf("%s%.*s", label, (int)strcspn(val, " \n"), val);
}

static void show_state(const struct view *v)
{
	if (v->error) {
		printf("状态不可用  %s\n", strerror(v->error));
	} else if (!v->loaded) {
		puts(v->owner ? "状态  后端切换中" : "状态  已关机");
	} else if (v->busy) {
		if (!v->owner) puts("状态  其他实例占用后端");
		else printf("状态  %s  ·  PID %ld\n",
			    status_is(&v->s, "vcpu", "running") ? "运行中" : "准备中", v->owner);
		show_field(&v->s, "当前  vCPU ", "cpus");
		show_field(&v->s, "  内存 ", "ram_mib");
		if (status_value(&v->s, "ram_mib")) printf(" MiB");
		putchar('\n');
		show_field(&v->s, "绑核  ", "pin");
		putchar('\n');
	} else {
		puts(v->owner ? "状态  后端切换中" : "状态  模块已加载");
		show_field(&v->s, "VM  ", "vm");
		show_field(&v->s, "  操作 ", "op");
		putchar('\n');
	}
}

static void pins(const struct hkvm_config *cfg)
{
	for (unsigned i = 0; i < cfg->count; i++)
		printf("%s%u", i ? "," : "", cfg->host_cpu[i]);
}

static void show_config(const struct menu *m)
{
	const struct launch *o = &m->next;
	printf("下次  %u vCPU  ·  %u MiB\n", o->cfg.count, o->cfg.ram_mib);
	printf("绑核  ");
	pins(&o->cfg);
	char selected[128];
	if (o->disk) printf("\n磁盘  %s · %s\n", o->disk, m->direct_rw ? "原盘写入" : "只读");
	else if (selected_disk(selected) == 1) printf("\n磁盘  %s · 持久写入\n", selected);
	else printf("\n磁盘  %s\n", o->writable ? "ext4 持久写入" : "SquashFS 临时写入");
	printf("内核  %s\n", o->kernel ? o->kernel : "配套 Hosted Image");
	printf("启动  %s\n", !o->initrd ? "自动检测，缺省使用内置 /init" :
		!strcmp(o->initrd, "auto") ? "要求磁盘 initramfs" :
		!strcmp(o->initrd, "none") ? "内置 /init" : o->initrd);
	if (o->append) printf("参数  %s\n", o->append);
#ifdef HOSTED_SLIRP
	if (m->bad_dns) puts("网络  net.dns 无效，请先设置");
	else if (o->dns) printf("网络  DHCP  ·  DNS %s\n", o->dns);
	else puts("网络  关闭");
#else
	puts("网络  当前版本未编译网络支持");
#endif
}

static void defaults(struct menu *m)
{
	struct launch *o = &m->next;
	o->disk = o->kernel = o->initrd = o->append = NULL;
	o->cfg = (struct hkvm_config){ .ram_mib = HOSTED_DEFAULT_MIB };
	topology(&o->cfg, NULL);
	o->writable = access("persistent", F_OK) == 0;
#ifdef HOSTED_SLIRP
	int net = default_network(m->server);
	m->bad_dns = net < 0;
	o->dns = net > 0 ? m->server : NULL;
#endif
}

static void module_defaults(struct menu *m)
{
	FILE *f = fopen("../config", "r");
	char pins[96], dns[16], disk[16];
	struct hkvm_config cfg = {0};
	if (!f) return;
	int n = fscanf(f, "config %u %u %95s %15s %15s", &cfg.count, &cfg.ram_mib, pins, dns, disk);
	fclose(f);
	if (n != 5 || !topology(&cfg, strcmp(pins, "-") ? pins : NULL)) return;
	m->next.cfg = cfg;
	m->next.writable = !strcmp(disk, "ext4");
#ifdef HOSTED_SLIRP
	strcpy(m->server, dns);
	m->next.dns = strcmp(dns, "-") ? m->server : NULL;
	m->bad_dns = false;
#endif
}

/* Android can have sparse online CPU IDs. The kernel checks again at start. */
static bool online(const struct hkvm_config *cfg, bool print)
{
	char buf[512], *p = buf;
	bool found[HKVM_MAX_CPUS] = {};
	FILE *f = fopen("/sys/devices/system/cpu/online", "r");
	if (!f) return true;
	bool ok = fgets(buf, sizeof(buf), f) && strchr(buf, '\n');
	fclose(f);
	if (!ok) return true;
	if (print) printf("宿主在线 CPU  %s", buf);
	while (*p && *p != '\n') {
		if (*p < '0' || *p > '9') return true;
		unsigned long lo = strtoul(p, &p, 10), hi = lo;
		if (*p == '-') hi = strtoul(p + 1, &p, 10);
		for (unsigned i = 0; i < cfg->count; i++)
			if (cfg->host_cpu[i] >= lo && cfg->host_cpu[i] <= hi)
				found[i] = true;
		if (*p != ',') break;
		p++;
	}
	for (unsigned i = 0; i < cfg->count; i++)
		if (!found[i]) return false;
	return true;
}

static void compute(struct menu *m)
{
	struct hkvm_config cfg = m->next.cfg;
	char buf[128] = {0};
	title("CPU 与内存");
	printf("下次启动生效，退出菜单恢复默认\n%u vCPU  ·  %u MiB  ·  ", cfg.count, cfg.ram_mib);
	pins(&cfg);
	putchar('\n');
	online(&cfg, true);
	puts("\n1  核数，默认从 CPU 0 依次分配\n2  自定义绑核，按顺序分配\n3  内存大小\n0  返回");
	int n = choice("选择 › ");
	if (n == 0 || n == 10) return;
	if (n == 2) {
		puts("例  6,2,4  表示 3 核，可用空格分隔");
		if (!line("宿主 CPU 列表 › ", buf, sizeof(buf)) || !*buf) return;
		char *out = buf, *end = buf + strlen(buf);
		for (char *p = buf; p < end; p++) {
			if (end - p >= 3 && !memcmp(p, "，", 3)) {
				*out++ = ',';
				p += 2;
			} else if (*p != ' ') {
				*out++ = *p;
			} else if (out != buf && out[-1] != ',') {
				while (p[1] == ' ') p++;
				if (p[1] && p[1] != ',' && strncmp(p + 1, "，", 3))
					*out++ = ',';
			}
		}
		*out = 0;
		cfg.count = 0;
		if (!topology(&cfg, buf)) {
			puts("请填写 1 到 8 个不重复的 CPU 编号。");
			return;
		}
	} else if (n == 1 || n == 3) {
		const char *prompt = n == 1 ? "vCPU 数量 (1–8) › " : "内存 (160–2048 MiB) › ";
		if (!line(prompt, buf, sizeof(buf)) || !*buf) return;
		unsigned long val = strtoul(buf, NULL, 10);
		if (buf[strspn(buf, "0123456789")] ||
		    (n == 1 ? !val || val > HKVM_MAX_CPUS : val < MIN_MIB || val > MAX_MIB)) {
			puts("超出范围，请按提示输入整数。");
			return;
		}
		if (n == 1) {
			cfg.count = val;
			topology(&cfg, NULL);
		} else cfg.ram_mib = val;
	} else {
		puts("请选择菜单中的编号。");
		return;
	}
	if (n != 3 && !online(&cfg, false)) {
		puts("所选 CPU 未全部在线，已保留原设置。");
		return;
	}
	m->next.cfg = cfg;
	feedback("已更新下次启动参数。");
}

static bool ext4_available(void)
{
	struct stat st;
	return !lstat("../rootfs.ext4", &st) && S_ISREG(st.st_mode) &&
		st.st_size > 0 && !(st.st_size % 512);
}

#define ROOT_DISK "../rootfs.ext4"
#define BACKUP ROOT_DISK ".bak"
#define FSCK "/system/bin/e2fsck"
enum disk_action { GROW, SAVE, RESTORE, DELETE_BACKUP };

static int disk_tool(const char *tool, const char *flag, const char *image)
{
	int status;
	fflush(stdout);
	pid_t child = fork();
	if (!child) {
		execl(tool, tool, flag, image, (char *)NULL);
		perror(tool);
		_exit(127);
	}
	if (child < 0) return -1;
	while (waitpid(child, &status, 0) < 0)
		if (errno != EINTR) return -1;
	return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

static bool check_image(const char *path, bool grow)
{
	int rc = disk_tool(FSCK, "-fp", path);
	/* Journal replay may return 1 (corrected). Require a clean second pass. */
	if (rc == 1) rc = disk_tool(FSCK, "-fp", path);
	if (rc) printf("e2fsck 检查失败 (%d)\n", rc);
	else if (grow && (rc = disk_tool("/system/bin/resize2fs", "-p", path)))
		printf("resize2fs 扩容失败 (%d)\n", rc);
	else if ((rc = disk_tool(FSCK, "-fn", path)))
		printf("e2fsck 复检失败 (%d)\n", rc);
	return rc == 0;
}

static bool private_dir(const char *path)
{
	struct stat st;
	return !stat(path, &st) && !st.st_uid && !(st.st_mode & 022);
}

static bool same_image(const char *path, const struct stat *old)
{
	struct stat st;
	if (lstat(path, &st)) return !old && errno == ENOENT;
	return old && st.st_dev == old->st_dev && st.st_ino == old->st_ino &&
		st.st_size == old->st_size && st.st_nlink == 1 && !st.st_uid &&
		S_ISREG(st.st_mode) && !(st.st_mode & 022) &&
		st.st_ctim.tv_sec == old->st_ctim.tv_sec &&
		st.st_ctim.tv_nsec == old->st_ctim.tv_nsec;
}

static int lock_image(const char *path, const struct stat *expected)
{
	int fd = open(path, O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC);
	struct stat st;
	if (fd >= 0 && !flock(fd, LOCK_EX | LOCK_NB) && !fstat(fd, &st) &&
	    st.st_dev == expected->st_dev && st.st_ino == expected->st_ino &&
	    same_image(path, expected)) return fd;
	if (fd >= 0) close(fd);
	return -1;
}

/* Also sparsify old fully allocated images, including zeroes inside extents. */
static int sparse_copy(int src, int dst, off_t length, off_t size)
{
	static const char zero[4096];
	char buf[65536];
	if (ftruncate(dst, size)) return -1;
	for (off_t pos = 0; pos < length;) {
		size_t count = length - pos > (off_t)sizeof(buf) ? sizeof(buf) : (size_t)(length - pos);
		ssize_t n = pread(src, buf, count, pos);
		if (n != (ssize_t)count) {
			if (n >= 0) errno = EIO;
			return -1;
		}
		size_t start = 0;
		for (size_t i = 0; i < count;) {
			size_t chunk = count - i < sizeof(zero) ? count - i : sizeof(zero);
			bool hole = !memcmp(buf + i, zero, chunk);
			i += chunk;
			if (!hole && i < count) continue;
			size_t bytes = i - start - (hole ? chunk : 0);
			if (bytes && pwrite(dst, buf + start, bytes, pos + start) != (ssize_t)bytes)
				return -1;
			start = i;
		}
		pos += n;
	}
	return fsync(dst);
}

static void disk_usage(const char *label, const struct stat *st)
{
	printf("%s  %.2f GiB  实占 %.1f MiB\n", label, st->st_size / 1073741824.0,
	       st->st_blocks / 2048.0);
}

int manage_disk(const char *device, bool grow)
{
	enum disk_action action = grow ? GROW : SAVE;
	int result = 1;
	struct view v = inspect(device);
	struct stat st, bak, current;
	char input[16], tmp[] = ROOT_DISK ".grow.XXXXXX", saved[80];
	int lock = -1, src = -1, old = -1, dst = -1, dir = -1;

	if (!ext4_available() || lstat(ROOT_DISK, &st)) {
		puts("需要已有的 ../rootfs.ext4 普通镜像。");
		return 1;
	}
	bool exists = !lstat(BACKUP, &bak);
	if ((!exists && errno != ENOENT) || (exists && !S_ISREG(bak.st_mode))) {
		puts("备份路径异常。");
		return 1;
	}
	disk_usage("持久盘", &st);
	if (exists) disk_usage("备份", &bak);
	else puts("暂无备份。");
	if (v.error || v.busy || v.owner) {
		puts("请先正常关机，确认虚拟机已停止。");
		return 1;
	}
	off_t size = st.st_size;
	if (action == GROW) {
		if (!line("目标总容量（整数 GiB，0 取消）› ", input, sizeof(input)) ||
		    !*input || !strcmp(input, "0")) return 1;
		unsigned long gib = strtoul(input, NULL, 10);
		if (input[strspn(input, "0123456789")] || gib > 0x7fffffffUL ||
		    (off_t)(gib << 30) <= st.st_size) {
			puts("请输入大于当前容量的整数，只支持扩容。");
			return 1;
		}
		size = (off_t)gib << 30;
		printf("将稀疏扩至 %lu GiB，保留原盘备份。\n", gib);
	} else {
		puts("1  创建或更新备份\n2  从备份恢复\n3  删除备份\n0  返回");
		int n = choice("选择 › ");
		if (n < 1 || n > 3) return 1;
		action = (enum disk_action)n;
		if (action != SAVE && !exists) {
			puts("没有可用备份。");
			return 1;
		}
		if (action == RESTORE) {
			size = bak.st_size;
			puts("将覆盖当前盘，丢弃备份后的所有修改。备份保留。");
		}
	}
	if (exists && (action == GROW || action == SAVE))
		puts("成功后会替换上一份备份。");
	if (action == DELETE_BACKUP) {
		if (!confirm("确认已启动验证且不再需要回退？永久删除唯一备份？")) return 1;
	} else if (!confirm("确认已正常关机且镜像未挂载？")) return 1;
	if (geteuid() || !private_dir(".") || !private_dir("..")) {
		puts("需要 root 私有目录。");
		return 1;
	}
	dir = open("..", O_DIRECTORY | O_RDONLY | O_CLOEXEC);
	lock = open("pid", O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (dir < 0 || lock < 0 || flock(lock, LOCK_EX | LOCK_NB) ||
	    (src = lock_image(ROOT_DISK, &st)) < 0 ||
	    (exists && (old = lock_image(BACKUP, &bak)) < 0) ||
	    !same_image(BACKUP, exists ? &bak : NULL)) {
		puts("镜像或实例已变化、被占用或权限异常。");
		goto out;
	}
	v = inspect(device);
	if (v.error || v.busy) {
		puts("虚拟机状态已变化，请关机后重试。");
		goto out;
	}
	if (action == DELETE_BACKUP) {
		if (unlink(BACKUP)) goto error;
		puts("已删除备份。");
		goto sync;
	}
	dst = mkstemp(tmp);
	if (dst < 0) goto error;
	puts("正在稀疏复制和校验，请勿中断。");
	fflush(stdout);
	bool restore = action == RESTORE;
	if (sparse_copy(restore ? old : src, dst, restore ? size : st.st_size, size))
		goto error;
	if (action != SAVE && !check_image(tmp, action == GROW)) {
		puts("原盘和备份均未替换。");
		goto out;
	}
	if (fsync(dst) || fstat(dst, &current)) goto error;
	if (current.st_size != size || !same_image(ROOT_DISK, &st) ||
	    !same_image(BACKUP, exists ? &bak : NULL)) {
		puts("镜像已变化，取消操作。");
		goto out;
	}
	if (action == GROW) {
		/* Retain both rollback points until the new disk is durable. */
		snprintf(saved, sizeof(saved), BACKUP ".%s", strrchr(tmp, '.') + 1);
		if (link(ROOT_DISK, saved)) goto error;
		if (fsync(dir) || rename(tmp, ROOT_DISK)) {
			perror("替换失败，保留原盘");
			unlink(saved);
			goto out;
		}
		tmp[0] = 0;
		if (fsync(dir) || rename(saved, BACKUP)) {
			printf("新盘已替换，备份未轮换，原盘保留在 %s\n", saved);
			goto out;
		}
		puts("持久盘已扩容，原盘备份为 " BACKUP);
	} else {
		if (rename(tmp, restore ? ROOT_DISK : BACKUP)) goto error;
		tmp[0] = 0;
		puts(restore ? "已恢复持久盘，备份保留。" : "已备份至 " BACKUP);
	}
	disk_usage(action == SAVE ? "备份" : "持久盘", &current);
sync:
	if (fsync(dir)) perror("目录同步失败，请核对镜像");
	else result = 0;
	goto out;
error:
	perror("磁盘操作失败");
out:
	if (dst >= 0) {
		close(dst);
		if (*tmp) unlink(tmp);
	}
	if (src >= 0) close(src);
	if (old >= 0) close(old);
	if (lock >= 0) close(lock);
	if (dir >= 0) close(dir);
	return result;
}

static void library_menu(struct menu *m)
{
	char name[66], path[4096];
	char *args[] = {"list", name, path};
	if (disk_command(1,args)) return;
	puts("1  导入 raw / QCOW2 副本    2  选为终端启动盘    3  回到默认盘    4  删除副本    0  返回");
	int n = choice("选择 › ");
	if (n < 1 || n > 4) return;
	if (n != 3 && !line("磁盘名称（英文、数字、点、横线或下划线）› ", name, sizeof(name))) return;
	switch (n) {
	case 1:
		if (!line("源镜像绝对路径 › ", path, sizeof(path)) || path[0] != '/') return;
		args[0] = "import";
		break;
	case 2: args[0] = "use"; break;
	case 3: args[0] = "default"; break;
	case 4:
		if (!confirm("永久删除此副本？已选中的启动盘不能删除。")) return;
		args[0] = "delete";
		args[2] = "confirm";
		break;
	}
	if (disk_command(n==3 ? 1 : n==2 ? 2 : 3,args)) return;
	if (n == 1 && confirm("将新副本设为终端启动盘？")) {
		args[0] = "use";
		if (disk_command(2,args)) return;
		n = 2;
	}
	if (n == 2 || n == 3) m->next.disk = NULL;
	feedback("磁盘操作完成。");
}

static bool boot_path(char path[4096])
{
	struct stat st;
	if (!line("文件绝对路径（回车取消）› ", path, 4096) || !*path) return false;
	if (*path != '/' || stat(path, &st) || !S_ISREG(st.st_mode) ||
	    !st.st_size || access(path, R_OK)) {
		puts("请输入可读、非空的普通文件绝对路径。");
		return false;
	}
	return true;
}

static void linux_boot(struct menu *m)
{
	struct launch *o = &m->next;
	char buf[4096];
	title("Linux 直接启动");
	show_config(m);
	puts("\n1  配套内核      2  指定匹配的 Image\n"
	     "3  自动检测      4  强制从磁盘读取 initramfs\n"
	     "5  内置 /init    6  指定外部 initramfs\n"
	     "7  追加内核参数  8  清空追加参数\n0  返回");
	switch (choice("选择 › ")) {
	case 1: o->kernel = NULL; break;
	case 2:
		puts("仅接受与当前运行包一致的 Hosted Image，启动时核对。");
		if (!boot_path(buf)) return;
		o->kernel = strcpy(m->kernel, buf);
		break;
	case 3: o->initrd = NULL; break;
	case 4: o->initrd = "auto"; break;
	case 5: o->initrd = "none"; break;
	case 6:
		puts("外部文件上限 128 MiB。请用 7 指定根设备。");
		if (!boot_path(buf)) return;
		o->initrd = strcpy(m->initrd, buf);
		break;
	case 7:
		puts("例如 root=/dev/vda1 rw。自定义时需包含根设备，勿填写密码。");
		if (!line("追加参数 › ", buf, sizeof(m->append)) || !*buf) return;
		o->append = strcpy(m->append, buf);
		break;
	case 8: o->append = NULL; break;
	default: return;
	}
	feedback("已更新本次菜单的 Linux 启动配置。");
}

static void disk_path(struct menu *m)
{
	char path[4096];
	puts("1  直接使用只读文件\n2  直接读写原盘\n3  恢复磁盘库或默认盘\n0  返回");
	int n = choice("选择 › ");
	if (n == 3) { m->next.disk = NULL; return; }
	if (n != 1 && n != 2) return;
	puts("普通 QCOW2 请在 4 → 7 导入。直连支持 raw 和 Hosted 线性 QCOW2。");
	if (!boot_path(path)) return;
	int fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK | O_NOFOLLOW);
	struct stat st;
	uint64_t bytes, base;
	if (fd < 0) { perror(path); return; }
	if (fstat(fd, &st) || !S_ISREG(st.st_mode) ||
	    (bytes = st.st_size, image_offset(fd, &bytes, &base))) {
		close(fd);
		puts("无法直接读取磁盘，请先导入副本。");
		return;
	}
	close(fd);
	if (n == 2 && !confirm("将直接修改原盘，请确认磁盘已卸载且没有其他使用者。")) return;
	m->direct_rw = n == 2;
	m->next.disk = strcpy(m->disk, path);
	feedback("本次菜单将优先使用指定磁盘。");
}

static void devices(struct menu *m)
{
	title("磁盘与网络");
	show_config(m);
	puts("\n启动设置仅在本次菜单有效。扩容会永久修改持久盘。");
	puts("1  临时盘  关机丢弃写入\n2  持久盘  写入已有 ext4");
#ifdef HOSTED_SLIRP
	puts("3  开启网络或修改 DNS\n4  关闭网卡");
#endif
	puts("5  扩容默认 ext4 盘\n6  默认盘备份管理\n7  磁盘库 · raw / QCOW2 导入、选择、删除\n8  Linux 启动 · 内核、initramfs、参数\n9  指定磁盘路径 · 直连\n0  返回");
	int choice_id = choice("选择 › ");
	char selected[128];
	if ((choice_id == 1 || choice_id == 2 || choice_id == 5 || choice_id == 6) &&
	    selected_disk(selected)) {
		puts("请先在磁盘库中选 3 返回默认盘，再操作默认镜像。");
		return;
	}
	switch (choice_id) {
	case 0: case 10: return;
	case 7: library_menu(m); return;
	case 8: linux_boot(m); return;
	case 9: disk_path(m); return;
	case 5: manage_disk(m->next.device, true); return;
	case 6: manage_disk(m->next.device, false); return;
	case 1: m->next.disk = NULL; m->next.writable = false; break;
	case 2:
		if (!ext4_available()) {
			puts("需要已有的 ../rootfs.ext4 普通镜像。");
			return;
		}
		m->next.disk = NULL;
		m->next.writable = true;
		break;
#ifdef HOSTED_SLIRP
	case 3: {
		struct in_addr addr;
		char buf[HOSTED_DNS_SIZE];
		puts("VirtIO 网卡  ·  DHCP  ·  MTU 1500");
		if (!line("DNS 服务器 IPv4 › ", buf, sizeof(buf)) || !*buf) return;
		if (inet_pton(AF_INET, buf, &addr) != 1) {
			puts("IPv4 地址无效，已保留原设置。");
			return;
		}
		strcpy(m->server, buf);
		m->next.dns = m->server;
		m->bad_dns = false;
		break;
	}
	case 4:
		m->next.dns = NULL;
		m->bad_dns = false;
		break;
#endif
	default: puts("请选择菜单中的编号。"); return;
	}
	feedback("已更新下次启动设备。");
}

/* Keep terminal handling, the VM lock and module teardown in the operation
 * that owns them. There is no shell, path lookup or command interpolation. */
static int invoke(struct menu *m, const struct view *v, const char *action, const char *text)
{
	fflush(NULL);
	pid_t child = fork();
	if (child < 0) {
		perror("fork");
		return -1;
	}
	if (!child) {
		if (v && v->owner && local_owner() != v->owner) {
			fputs("运行实例已变化，请刷新。\n", stderr);
			exit(1);
		}
		if (!strcmp(action, "load") || !strcmp(action, "owned")) {
			execl("/system/bin/sh", "sh", "/data/adb/modules/hosted_linux/ctl.sh", action, NULL);
			perror("ctl.sh");
			exit(1);
		}
		if (!strcmp(action, "verify")) check_bundle();
		else if (!strcmp(action, "init")) init_bundle();
		else if (!strcmp(action, "log")) menu_log(text);
		else if (!strcmp(action, "send")) console_send(text);
		else if (!strcmp(action, "console")) {
			if (console_attach()) {
				perror("console");
				exit(1);
			}
		} else {
			struct launch o = m->next;
			o.input = "input";
			char selected[128];
			if (o.disk) o.writable = m->direct_rw;
			else if (!strcmp(action, "run")) {
				int which = selected_disk(selected);
				if (which < 0) exit(1);
				if (which) { o.disk = selected; o.writable = true; }
				else o.disk = o.writable ? "../rootfs.ext4" : "../rootfs.squashfs";
			}
			exit(hosted_action(&o, action, v ? &v->s : NULL));
		}
		exit(0);
	}
	int status;
	while (waitpid(child, &status, 0) < 0)
		if (errno != EINTR) {
			perror("waitpid");
			return -1;
		}
	if (WIFEXITED(status) && !WEXITSTATUS(status)) return 0;
	puts("操作未完成，请查看上方提示或日志。");
	return -1;
}

static bool check_files(struct menu *m)
{
	struct stat st;
	bool init = lstat("checksums", &st) && errno == ENOENT;
	if (init) {
		if (access("SHA256SUMS", R_OK) || access("../rootfs.squashfs", R_OK)) {
			puts("请在 machine 目录运行。首次校验需要\nSHA256SUMS 和 ../rootfs.squashfs。");
			return false;
		}
		if (!confirm("首次使用，先核验运行包和宿主版本。\n确认信任 ../rootfs.squashfs 并记录哈希？"))
			return false;
	}
	if (invoke(m, NULL, init ? "init" : "verify", NULL))
		return false;
	puts("运行包、宿主版本与底盘校验通过。");
	return true;
}

static bool managed(const struct view *v)
{
	if (v->loaded && v->busy && v->owner) return true;
	puts(v->busy ? "此实例不属于当前目录，请切换目录。" : "当前目录没有运行中的虚拟机。");
	return false;
}

static void serial(struct menu *m, const struct view *v, bool send)
{
	if (!managed(v)) return;
	if (send) {
		char buf[HIO_CONSOLE_MAX + 1];
		puts("直接发送到当前串口。勿在这里输入口令。");
		if (line("发送一行，留空取消 › ", buf, sizeof(buf)) && *buf &&
		    !invoke(m, v, "send", buf))
			puts("已发送，回到串口或日志查看输出。");
	} else if (!tty) {
		puts("进入串口需要交互终端，也可使用 hosted console。");
	} else {
		puts("进入 hvc0，单独输入 .exit 回到菜单。");
		if (!invoke(m, v, "console", NULL)) {
			putchar('\n');
			feedback("已离开串口。");
		}
	}
}

static void start(struct menu *m, const struct view *v)
{
	if ((v->loaded && (!module_install || v->busy)) || v->owner || v->error || strcmp(m->next.device, HIO_DEVICE)) {
		puts("启动需要空闲的 /dev/hkvm。");
		if (v->busy && v->owner) puts("本机正在运行，用 2 进入串口。");
		return;
	}
	title("启动虚拟机");
	show_config(m);
	if (!online(&m->next.cfg, false)) {
		puts("有 CPU 未在线，请在 3 中重新选择。");
		return;
	}
	char selected[128];
	int library = m->next.disk ? 0 : selected_disk(selected);
	if (library < 0 || m->bad_dns || (!m->next.disk && !library && m->next.writable && !ext4_available())) {
		puts("请在 4 中检查磁盘和网络。");
		return;
	}
	puts("\n只运行可信客体，EL1 不提供硬件隔离。");
	puts("1  后台启动\n2  启动并进入串口\n0  返回");
	int n = choice("选择 › ");
	if (n != 1 && n != 2) return;
	if (n == 2 && !tty) {
		puts("请在交互终端进入串口。");
		return;
	}
	if (module_install) {
		if (!v->loaded && (!confirm("手动加载 Hosted 内核模块？") ||
		    invoke(m, NULL, "load", NULL))) return;
		if (invoke(m, NULL, "owned", NULL)) return;
	} else if (!library && !m->next.disk && access("checksums", F_OK) && !check_files(m)) return;
	puts("正在校验并启动…");
	if (invoke(m, NULL, module_install ? (library ? "start-library" : "start-loaded") : "start", NULL)) return;
	if (n == 2) {
		struct view live = inspect(m->next.device);
		serial(m, &live, false);
	} else {
		feedback("启动已开始，用 2 进入串口。");
	}
}

static void monitor(struct menu *m, const struct view *v)
{
	title("状态与日志");
	show_state(v);
	if (v->loaded) {
		show_field(&v->s, "执行  ", "vcpu");
		show_field(&v->s, "  活跃掩码 ", "running_mask");
		putchar('\n');
		show_field(&v->s, "调用  ", "calls");
		show_field(&v->s, "  拒绝 ", "refused");
		putchar('\n');
		show_field(&v->s, "中断  ", "host_irqs");
		show_field(&v->s, "  退出 ", "exit_reason");
		putchar('\n');
	}
	puts("\n1  串口日志    console\n2  设备日志    vmm.log\n3  原始状态    HKVM_STATUS\n0  返回");
	switch (choice("选择 › ")) {
	case 1: invoke(m, NULL, "log", "console"); break;
	case 2: invoke(m, NULL, "log", "vmm.log"); break;
	case 3:
		if (v->loaded) fputs(v->s.line, stdout);
		else puts("当前没有可读的后端状态。");
		return;
	default: return;
	}
	putchar('\n');
}

static void power(struct menu *m, const struct view *v)
{
	title("电源操作");
	puts("1  正常关机  进入串口操作\n2  重置虚拟机\n3  强制停止\n0  返回");
	int n = choice("选择 › ");
	if (n < 1 || n > 3 || !managed(v)) return;
	if (n == 1) {
		puts("登录客体后执行 systemctl poweroff。");
		serial(m, v, false);
		return;
	}
	puts("会丢失尚未写盘的数据。");
	if (!confirm(n == 2 ? "重置当前虚拟机？" : "强制停止当前虚拟机？")) return;
	if (!invoke(m, v, n == 2 ? "reset" : "stop", NULL))
		puts(n == 2 ? "已提交重置请求。" : "虚拟机已停止。");
}

static void advanced(struct menu *m, const struct view *v)
{
	title("高级与帮助");
	puts("1  命令行用法\n2  恢复本次菜单的初始设置");
	puts("\n以下操作需要手动加载的空闲模块。");
	puts("3  启动预演  prepare\n4  前台运行  run\n5  释放预演资源  release\n0  返回");
	int n = choice("选择 › ");
	if (n == 1) {
		hosted_usage();
		puts("\n串口中单独输入 .exit 返回菜单。\n启动设置只在本次菜单生效。\n修改设备不会热插拔，需关机后再启动。");
		return;
	}
	if (n == 2) {
		defaults(m);
		feedback("已重新读取默认设置。");
		return;
	}
	if (n < 3 || n > 5) return;
	if (!v->loaded || v->busy || v->owner) {
		puts("需要空闲的手动加载模块。普通启动请用 1。");
		return;
	}
	if (n == 5) {
		if (status_is(&v->s, "vm", "empty")) puts("没有预演资源需要释放。");
		else if (confirm("释放当前后端的虚拟机资源？"))
			invoke(m, v, "release", NULL);
		return;
	}
	if (!status_is(&v->s, "vm", "empty")) {
		puts("后端已准备，重新配置前请先释放。");
		return;
	}
	char selected[128];
	if (!online(&m->next.cfg, false) ||
	    (n == 4 && (m->bad_dns || (!m->next.disk && !selected_disk(selected) &&
	     m->next.writable && !ext4_available())))) {
		puts("请检查 CPU、磁盘和网络配置。");
		return;
	}
	show_config(m);
	if (n == 4)
		puts("前台模式直接连接标准输入输出。\n请在客体内关机，.exit 不适用于前台模式。");
	if (confirm(n == 3 ? "用 input 预演启动？" : "使用当前参数前台运行？"))
		invoke(m, v, n == 3 ? "prepare" : "run", NULL);
}

int hosted_menu(const char *device)
{
	struct menu m = { .next.device = device };
	const char *term = getenv("TERM");

	tty = isatty(STDIN_FILENO);
	color = tty && isatty(STDOUT_FILENO) && term && strcmp(term, "dumb") && !getenv("NO_COLOR");
	setvbuf(stdin, NULL, _IONBF, 0);
	defaults(&m);
	char cwd[256];
	module_install = getcwd(cwd, sizeof(cwd)) && !strcmp(cwd, "/data/adb/hosted/machine");
	if (module_install) module_defaults(&m);
	while (!done) {
		struct view v = inspect(device);
		title("Hosted Linux  /  虚拟机");
		show_state(&v);
		putchar('\n');
		show_config(&m);
		puts("\n1  启动          2  进入串口\n3  CPU 与内存    4  磁盘与网络 · Linux 启动\n5  状态与日志    6  发送一行\n7  校验运行包    8  电源操作\n9  高级与帮助    0  退出菜单");
		putchar('\n');
		if (notice) {
			puts(notice);
			notice = NULL;
		}
		puts("回车刷新，退出菜单不关机。");
		hold = true;
		int n = choice("选择 › ");
		if (n == 0) break;
		if (n == 10) continue;
		v = inspect(device);
		switch (n) {
		case 1: start(&m, &v); break;
		case 2: serial(&m, &v, false); break;
		case 3: compute(&m); break;
		case 4: devices(&m); break;
		case 5: monitor(&m, &v); break;
		case 6: serial(&m, &v, true); break;
		case 7: check_files(&m); break;
		case 8: power(&m, &v); break;
		case 9: advanced(&m, &v); break;
		default: puts("请输入菜单中的数字。"); break;
		}
		pause_menu();
	}
	puts("已退出菜单。");
	return 0;
}
