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
#include "buffer.h"
#include "display.h"
#include "machine.h"
#include "image.h"
#include "profile.h"
#include "lifecycle.h"
#include "net.h"

#define MIN_MIB 160U /* loader/ko-hosted/populate.h */
#define MAX_MIB (HOSTED_MAX_PAGES >> (20 - HOSTED_PAGE_SHIFT))

struct menu {
	struct launch next;
	char server[HOSTED_DNS_SIZE];
	bool bad_dns, direct_rw, vdrm;
	char vm[66];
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
#include "terminal.h"

static void feedback(const char *message)
{
	notice = message;
	hold = false;
}

static void title(const char *name)
{
	if (screen) {
		new_frame();
		heading_print("HOSTED  ·  %s\n\n", name);
	} else if (color)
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
	if (screen) return edit(prompt,buf,size);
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

static int read_choice(const char *prompt, bool allow_ten)
{
	char buf[16];
	if (!line(prompt, buf, sizeof(buf))) return done ? 0 : -1;
	if (!*buf) return -2;
	if (!strcmp(buf, "0")) hold = false;
	if (allow_ten && !strcmp(buf, "10")) return 10;
	if (!buf[1] && buf[0] >= '0' && buf[0] <= '9')
		return buf[0] - '0';
	return -1;
}

static int choice(const char *prompt) { return read_choice(prompt, false); }

static void pause_menu(void)
{
	char ignored[32];
	if (screen) { if (hold && !home_key && !done) {printf("\n按任意键返回");key();} return; }
	if (tty && hold) line("\n按回车返回 ", ignored, sizeof(ignored));
}

static bool confirm(const char *message)
{
	if(screen) return dialog(message,false)==0;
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
		heading_print("%s%.*s", label, (int)strcspn(val, " \n"), val);
}

static void show_state(const struct view *v)
{
	if (v->error) {
		heading_print("状态不可用  %s\n", strerror(v->error));
	} else if (!v->loaded) {
		heading_line(v->owner ? "状态  后端切换中" : "状态  已关机");
	} else if (v->busy) {
		if (!v->owner) heading_line("状态  其他实例占用后端");
		else heading_print("状态  %s  ·  PID %ld\n",
			    status_is(&v->s, "vcpu", "running") ? "运行中" : "准备中", v->owner);
		show_field(&v->s, "当前  vCPU ", "cpus");
		show_field(&v->s, "  内存 ", "ram_mib");
		if (status_value(&v->s, "ram_mib")) heading_print(" MiB");
		heading_line("");
		show_field(&v->s, "绑核  ", "pin");
		heading_line("");
	} else {
		heading_line(v->owner ? "状态  后端切换中" : "状态  模块已加载");
		show_field(&v->s, "VM  ", "vm");
		show_field(&v->s, "  操作 ", "op");
		heading_line("");
	}
}

static void pins(const struct hkvm_config *cfg)
{
	for (unsigned i = 0; i < cfg->count; i++)
		heading_print("%s%u", i ? "," : "", cfg->host_cpu[i]);
}

static void config_summary(const struct menu *m, bool details)
{
	const struct launch *o = &m->next;
	if (!*m->vm) heading_line("虚拟机  默认配置");
	else heading_print("虚拟机  %s（下次启动）\n",m->vm);
	heading_print("下次  %u vCPU  ·  %u MiB\n", o->cfg.count, o->cfg.ram_mib);
	heading_print("绑核  ");
	pins(&o->cfg);
	char selected[128];
	if (o->disk) heading_print("\n磁盘  %s · %s\n", o->disk, m->direct_rw ? "原盘写入" : "只读");
	else if (selected_disk(selected) == 1) heading_print("\n磁盘  %s · %s\n", selected, squash_disk(selected)?"只读":"持久写入");
	else heading_print("\n磁盘  %s\n", o->writable ? "ext4 持久写入" : "SquashFS 临时写入");
	if (o->kgsl)
		heading_line("GPU   KGSL · 使用宿主 GPU");
	if (m->vdrm)
		heading_line("显示  VDRM · 键盘 / 鼠标 / 触控");
	if (details || o->kernel)
		heading_print("内核  %s\n", o->kernel ? o->kernel : "配套 Hosted Image");
	if (details || o->initrd)
		heading_print("启动  %s\n", !o->initrd ? "自动检测，缺省使用内置 /init" :
			!strcmp(o->initrd, "auto") ? "要求磁盘 initramfs" :
			!strcmp(o->initrd, "none") ? "内置 /init" : o->initrd);
	if (o->append) heading_print("参数  %s\n", o->append);
#ifdef HOSTED_SLIRP
	if (m->bad_dns) heading_line("网络  net.dns 无效，请先设置");
	else if (o->dns) heading_print("网络  DHCP  ·  DNS %s\n", o->dns);
	else heading_line("网络  关闭");
#else
	heading_line("网络  当前版本未编译网络支持");
#endif
}

static void show_config(const struct menu *m)
{
	config_summary(m, true);
}

static void defaults(struct menu *m)
{
	struct launch *o = &m->next;
	m->vm[0] = 0;
	o->disk = o->kernel = o->initrd = o->append = NULL;
	o->cfg = (struct hkvm_config){ .ram_mib = HOSTED_DEFAULT_MIB };
	topology(&o->cfg, NULL);
	o->kgsl = false;
	m->vdrm = false;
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
	if (print) heading_print("宿主在线 CPU  %s", buf);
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

static void linux_boot(struct menu *m);

static void settings(struct menu *m)
{
	struct hkvm_config cfg = m->next.cfg;
	char buf[128] = {0};
	title("启动配置");
	show_config(m);
	online(&cfg, true);
	static int settings_cursor;
	const char *settings_rows[] = {"处理器数量", "绑定宿主 CPU", "内存容量",
				       "联网与 DNS", "关闭网络",     "启动固件与参数",
				       m->next.kgsl ? "关闭 GPU 加速" : "启用 GPU 加速（KGSL 实验）",
				       m->vdrm ? "关闭 VDRM 显示与输入" : "启用 VDRM 显示与输入"};
	struct view backend = inspect(m->next.device);
	bool missing_gpu = backend.loaded && !status_is(&backend.s, "kgsl", "1");
	if (missing_gpu && !m->next.kgsl)
		settings_rows[6] = "GPU 加速 · 后端未声明支持";
	if (missing_gpu && !m->vdrm)
		settings_rows[7] = "VDRM 显示 · 需要 KGSL";
	int rows = 7;
#ifdef HOSTED_GRALLOC
	rows++;
#else
	if (m->vdrm)
		rows++;
#endif
	int n;
	if (screen) {
#ifdef HOSTED_SLIRP
		n = select_row(settings_rows, rows, &settings_cursor);
#else
		settings_rows[3] = settings_rows[5];
		settings_rows[4] = settings_rows[6];
		settings_rows[5] = settings_rows[7];
		n = select_row(settings_rows, rows - 2, &settings_cursor);
		if (n >= 4)
			n += 2;
#endif
		if (!n)
			back = true;
	} else {
		puts("\n1  核数        2  绑核        3  内存");
#ifdef HOSTED_SLIRP
	puts("4  联网与 DNS  5  关闭网络");
#endif
	puts("6  内核、initramfs 与启动参数");
	printf("7  %s\n", settings_rows[6]);
	if (rows == 8)
		printf("8  %s\n", settings_rows[7]);
	puts("0  返回");
	n = choice("选择 › ");
	}
	if (missing_gpu && ((n == 7 && !m->next.kgsl) || (n == 8 && !m->vdrm))) {
		puts("请更新支持 KGSL 的配套模块。");
		return;
	}
	switch (n) {
	case 0: case -2: return;
	case 6: linux_boot(m); return;
	case 8:
		if (m->vdrm) {
			m->vdrm = false;
			feedback("已关闭显示与输入，保留 KGSL 加速。");
			return;
		}
#ifdef HOSTED_GRALLOC
		if (confirm("启用 VDRM 显示、输入与宿主 GPU？\n仅限可信客体，需配套固件和 VDRM 应用。")) {
			m->vdrm = m->next.kgsl = true;
			feedback("下次启动后打开 VDRM 即可连接。");
		}
#endif
		return;
	case 7:
		if (!m->next.kgsl &&
		    !confirm("允许可信客体向宿主 GPU 提交命令？\n实验功能，可能影响 Android。")) {
			hold = false;
			return;
		}
		m->next.kgsl = !m->next.kgsl;
		if (!m->next.kgsl) m->vdrm = false;
		feedback(m->next.kgsl ? "下次启动使用 KGSL。" : "下次启动关闭 GPU 加速。");
		return;
#ifdef HOSTED_SLIRP
	case 4: {
		struct in_addr addr;
		char dns[HOSTED_DNS_SIZE];
		puts("VirtIO 网卡  ·  DHCP  ·  MTU 1500");
		if (!line("DNS 服务器 IPv4 › ", dns, sizeof(dns)) || !*dns) return;
		if (inet_pton(AF_INET, dns, &addr) != 1) {
			puts("IPv4 地址无效，已保留原设置。");
			return;
		}
		strcpy(m->server, dns);
		m->next.dns = m->server;
		m->bad_dns = false;
		feedback("网络设置已更新。");
		return;
	}
	case 5:
		m->next.dns = NULL;
		m->bad_dns = false;
		feedback("网络设置已更新。");
		return;
#endif
	}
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
	heading_print("%s  %.2f GiB  实占 %.1f MiB\n", label, st->st_size / 1073741824.0,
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
	else heading_line("暂无备份。");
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
		static int backup_cursor;
		const char *backup_rows[] = {"更新备份", "恢复备份", "删除备份"};
		int n;
		if (screen) {
			n = select_row(backup_rows, 3, &backup_cursor);
		} else {
			puts("1  创建或更新备份\n2  从备份恢复\n3  删除备份\n0  返回");
			n = choice("选择 › ");
		}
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

static void vm_disk(struct menu *m, const char *name)
{
	if (name) {
		char *args[] = { "validate", (char *)name };
		if (disk_command(2, args)) return;
		snprintf(m->disk, sizeof(m->disk), "../disks/%s", name);
		m->direct_rw = !squash_disk(m->disk);
	} else {
		strcpy(m->disk, m->next.writable ? "../rootfs.ext4" : "../rootfs.squashfs");
		m->direct_rw = m->next.writable;
	}
	m->next.disk = m->disk;
	feedback("已选择当前虚拟机的启动盘。");
}

static int save_vm(struct menu *, const char *, bool);
#include "import.h"

static bool choose_disk(char name[66])
{
	struct dirent **entries = NULL;
	int count = scandir("../disks", &entries, NULL, alphasort);
	if (count < 0)
		return false;
	const char **items = calloc(count + 1, sizeof(*items));
	int n = 0, cursor = 0, pick = 0;
	for (int i = 0; items && i < count; i++) {
		const char *key = entries[i]->d_name;
		char path[128];
		struct stat st;
		if (!disk_name_valid(key))
			continue;
		strcpy(path, "../disks/");
		strcat(path, key);
		if (!lstat(path, &st) && S_ISREG(st.st_mode))
			items[n++] = key;
	}
	title("选择磁盘");
	if (n)
		pick = select_row(items, n, &cursor);
	else
		puts("磁盘库为空。");
	if (pick)
		strcpy(name, items[pick - 1]);
	for (int i = 0; i < count; i++)
		free(entries[i]);
	free(entries);
	free(items);
	return pick != 0;
}

static void library_action(struct menu *m, int n)
{
	char name[66], path[4096];
	char size[16];
	char *args[] = {"list", name, path, size};
	if (n == 6) {
		char src[4096], selected[128];
		if (!line("库中磁盘名或绝对路径（回车用当前盘）› ", src, sizeof(src)))
			return;
		if (!*src) {
			int lib = m->next.disk ? 0 : selected_disk(selected);
			if (lib < 0)
				return;
			const char *disk = m->next.disk	      ? m->next.disk
					   : lib	      ? selected
					   : m->next.writable ? "../rootfs.ext4"
							      : "../rootfs.squashfs";
			if (!realpath(disk, src)) {
				perror(disk);
				return;
			}
		}
		if (!line("新 tar 文件绝对路径 › ", path, sizeof(path)) || path[0] != '/')
			return;
		args[0] = "export";
		args[1] = src;
		if (!disk_command(3, args))
			feedback("rootfs.tar 导出完成。");
		return;
	}
	if (screen && (n == 2 || n == 4)) {
		if (!choose_disk(name))
			return;
	} else if (n != 3 &&
		   !line("磁盘名称（英文、数字、点、横线或下划线）› ", name, sizeof(name)))
		return;
	if ((screen || *m->vm) && (n == 2 || n == 3)) { vm_disk(m, n == 2 ? name : NULL); return; }
	switch (n) {
	case 5:
		puts("仅使用可信 ARM64 rootfs，需预留解包及磁盘空间。");
		if (!line("rootfs tar 压缩包绝对路径 › ", path, sizeof(path)) || path[0] != '/' ||
		    !line("稀疏 ext4 容量 MiB（64–131072）› ", size, sizeof(size)))
			return;
		if (screen) {
			int mode = 0;
			const char *modes[] = {"保留原账户", "添加用户或设置初始密码"};
			int pick = select_row(modes, 2, &mode);
			if (!pick)
				return;
			args[0] = pick == 2 ? "rootfs-account" : "rootfs";
		} else {
			puts("1 添加用户或重设密码  2 保留原账户  0 取消");
			int pick = choice("选择 › ");
			if (pick != 1 && pick != 2)
				return;
			args[0] = pick == 1 ? "rootfs-account" : "rootfs";
		}
		break;
	case 1:
		if (!line("源镜像绝对路径 › ", path, sizeof(path)) || path[0] != '/')
			return;
		args[0] = "import";
		break;
	case 2:
		args[0] = "use";
		break;
	case 3:
		args[0] = "default";
		break;
	case 4: {
		struct stat disk, active;
		char selected[128];
		if (!disk_name_valid(name)) {
			puts("请输入磁盘库中的名称。");
			return;
		}
		snprintf(path, sizeof(path), "../disks/%s", name);
		if (lstat(path, &disk) || !S_ISREG(disk.st_mode)) {
			puts("磁盘库中没有这块磁盘。");
			return;
		}
		if ((m->next.disk && !stat(m->next.disk, &active) && active.st_dev == disk.st_dev &&
		     active.st_ino == disk.st_ino) ||
		    (selected_disk(selected) == 1 && !strcmp(selected, path))) {
			puts("启动盘不能删除。请先在对应配置中切换启动盘，命名虚拟机还需"
			     "保存。");
			return;
		}
		if (profile_references(path))
			return;
		disk_usage(name, &disk);
		char warning[256];
		snprintf(warning,sizeof(warning),"磁盘 %s  %.2f GiB\n永久删除全部数据？不可恢复。",name,disk.st_size/1073741824.0);
		if (!confirm(warning))
			return;
		args[0] = "delete";
		args[2] = "confirm";
		if (!disk_command(3, args))
			feedback("已删除磁盘。");
		return;
	}
	}
	if (disk_command(n == 5 ? 4 : n == 3 ? 1 : n == 2 ? 2 : 3, args))
		return;
	if ((n == 1 || n == 5) && confirm("将新副本设为当前启动盘？")) {
		if (screen || *m->vm) { vm_disk(m, name); return; }
		args[0] = "use";
		if (disk_command(2, args))
			return;
		n = 2;
	}
	if (n == 2 || n == 3)
		m->next.disk = NULL;
	feedback("磁盘操作完成。");
}

static void linux_boot(struct menu *m)
{
	struct launch *o = &m->next;
	char buf[4096];
	title("启动固件与参数");
	show_config(m);
	static int linux_cursor;
	const char *linux_rows[] = {"模块配套内核与内置 /init", "自动检测 initramfs",
				    "磁盘 initramfs", "追加启动参数", "清空启动参数"};
	int option;
	if (screen) {
		int choice = select_row(linux_rows, 5, &linux_cursor);
		if (!choice)
			return;
		option = (int[]){0, 5, 3, 4, 7, 8}[choice];
		o->kernel = NULL;
	} else {
		puts("\n1 配套内核   3 自动检测   4 磁盘 initramfs\n5 内置 /init   7 追加内核参数  "
		     " 8 清空追加参数\n0 返回");
		option = choice("选择 › ");
	}
	switch (option) {
	case 1:
		o->kernel = NULL;
		break;
	case 3:
		o->initrd = NULL;
		break;
	case 4:
		o->initrd = "auto";
		break;
	case 5:
		o->initrd = "none";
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

static void disks(struct menu *m)
{
	title("磁盘");
	char *list[] = {"list"};
	if (disk_command_print(1, list, heading_print)) {
		back = true;
		return;
	}
	if (m->next.disk)
		printf("下次启动  %s\n", m->next.disk);
	static int disk_cursor;
	const char *disk_rows[] = {"创建虚拟磁盘", "切换启动盘",   "导出 rootfs",
				   "删除磁盘",	   "扩容原持久盘", "备份与恢复"};
	int n;
	if (screen) {
		int action = select_row(disk_rows, 6, &disk_cursor);
		if (action == 1) {
			char name[66];
			if (line("新磁盘名称 › ", name, sizeof(name)) &&
			    create_disk(m, name, false))
				feedback("已导入并选择磁盘。");
			return;
		}
		if (action == 2) {
			library_action(m, 2);
			return;
		}
		n = (int[]){0, 0, 0, 8, 10, 5, 6}[action];
		if (!n)
			back = true;
	} else {
		puts("\n1  临时盘          2  持久盘\n"
		     "3  导入磁盘        4  从 rootfs 建盘\n"
		     "5  扩容默认盘      6  默认盘备份与恢复\n"
		     "7  切换启动盘      8  导出 rootfs\n"
		     "10 删除磁盘\n0  返回");
		n = read_choice("选择 › ", true);
	}
	switch (n) {
	case 0: case -2: return;
	case 3: library_action(m, 1); return;
	case 4: library_action(m, 5); return;
	case 5: case 6: {
		char selected[128];
		if (m->next.disk ? strcmp(m->next.disk, ROOT_DISK) : selected_disk(selected)) {
			puts("扩容和备份仅适用于默认持久盘，请先切回默认盘。");
			return;
		}
		manage_disk(m->next.device, n == 5);
		return;
	}
	case 7: {
		static int library_cursor;
		const char *library_rows[] = {"选择磁盘", "取消选盘"};
		if (screen) {
			n = select_row(library_rows, 2, &library_cursor);
		} else {
			puts("1  选为启动盘    2  取消选盘    0  返回");
			n = choice("选择 › ");
		}
		if (n >= 1 && n <= 2)
			library_action(m, n + 1);
		return;
	}
	case 8: library_action(m, 6); return;

	case 10: library_action(m, 4); return;
	case 1: case 2: {
		if (n == 2 && !ext4_available()) {
			puts("需要已有的 ../rootfs.ext4 普通镜像。");
			return;
		}
		char selected[128];
		if (screen || *m->vm) { m->next.writable = n == 2; vm_disk(m, NULL); return; }
		if (selected_disk(selected)) {
			if (!confirm("取消磁盘库选盘并切换到默认盘？副本将保留。")) return;
			char *args[] = { "default" };
			if (disk_command(1, args)) return;
		}
		m->next.disk = NULL;
		m->next.writable = n == 2;
		feedback("已更新下次启动盘。");
		return;
	}
	default: puts("请选择菜单中的编号。");
	}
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
		else if (!strcmp(action, "console")) {
			if (console_attach()) {
				perror("console");
				exit(1);
			}
		} else {
			struct launch o = m->next;
			o.vm_name = m->vm;
			struct buffer_table buffers = {0};
			if (m->vdrm && (!strncmp(action, "start", 5) || !strcmp(action, "run"))) {
				buffers.app_uid = viewer_uid();
				o.buffers = &buffers;
			}
			o.input = "input";
			char selected[128];
			if (o.disk) o.writable = m->direct_rw;
			else if (!strcmp(action, "run")) {
				int which = selected_disk(selected);
				if (which < 0) exit(1);
				if (which) { o.disk = selected; o.writable = !squash_disk(selected); }
				else o.disk = o.writable ? "../rootfs.ext4" : "../rootfs.squashfs";
			}
			int rc = hosted_action(&o, action, v ? &v->s : NULL);
			display_close(buffers.display);
			buffer_close(&buffers);
			exit(rc);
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

static void serial(struct menu *m, const struct view *v)
{
	if (!managed(v)) return;
	if (!tty) {
		puts("进入串口需要交互终端，也可使用 hosted console。");
	} else {
		/* Only the primary terminal buffer keeps scrollback in Termux. */
		if (screen)
			leave_menu_screen();
		puts("进入 hvc0，单独输入 .exit 回到菜单。");
		int rc = invoke(m, v, "console", NULL);
		putchar('\n');
		if (screen)
			enter_menu_screen();
		if (!rc)
			feedback("已离开串口。");
		else if (screen)
			feedback("串口连接失败，请上滑查看终端提示。");
	}
}

static void start(struct menu *m, const struct view *v)
{
	if ((v->loaded && (!module_install || v->busy)) || v->owner || v->error || strcmp(m->next.device, HIO_DEVICE)) {
		puts("启动需要空闲的 /dev/hkvm。");
		if (v->busy && v->owner) puts("本机正在运行，请选择连接串口。");
		return;
	}
	if (m->next.kgsl && v->loaded && !status_is(&v->s, "kgsl", "1")) {
		puts("后端未声明 KGSL 支持，请更新配套模块或关闭 GPU 加速。");
		return;
	}
#ifndef HOSTED_GRALLOC
	if (m->vdrm) {
		puts("本版 VMM 未内置显示服务，请关闭 VDRM 显示与输入。");
		return;
	}
#endif
	title("启动虚拟机");
	show_config(m);
	if (!online(&m->next.cfg, false)) {
		puts("有 CPU 未在线，请在硬件与启动中重新选择。");
		return;
	}
	char selected[128];
	int library = m->next.disk ? 0 : selected_disk(selected);
	if (library < 0 || m->bad_dns || (!m->next.disk && !library && m->next.writable && !ext4_available())) {
		puts("请检查网络配置和启动盘。");
		return;
	}
	heading_line("\n只运行可信客体，EL1 不提供硬件隔离。");
	static int start_cursor;
	const char *start_rows[] = {"后台启动", "启动并连接串口"};
	int n;
	if (screen) {
		n = select_row(start_rows, 2, &start_cursor);
	} else {
		puts("1  后台启动\n2  启动并进入串口\n0  返回");
		n = choice("选择 › ");
	}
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
	record_start(m->vm);
	if (n == 2) {
		struct view live = inspect(m->next.device);
		serial(m, &live);
	} else {
		feedback("启动已开始，请选择连接串口。");
	}
}

static void advanced(struct menu *m, const struct view *v);

static void monitor(struct menu *m, const struct view *v)
{
	title("状态与维护");
	show_state(v);
	if (v->loaded) {
		show_field(&v->s, "执行  ", "vcpu");
		show_field(&v->s, "  活跃掩码 ", "running_mask");
		heading_line("");
		show_field(&v->s, "调用  ", "calls");
		show_field(&v->s, "  拒绝 ", "refused");
		heading_line("");
		show_field(&v->s, "中断  ", "host_irqs");
		show_field(&v->s, "  退出 ", "exit_reason");
		heading_line("");
	}
	static int monitor_cursor;
	const char *monitor_rows[] = {"串口日志", "设备日志", "原始状态", "校验运行包", "高级操作"};
	int option;
	if (screen) {
		option = select_row(monitor_rows, 5, &monitor_cursor);
	} else {
		puts("\n1  串口日志    console\n2  设备日志    vmm.log\n3  原始状态    "
		     "HKVM_STATUS\n4  校验运行包\n5  高级操作与帮助\n0  返回");
		option = choice("选择 › ");
	}
	switch (option) {
	case 4: check_files(m); return;
	case 5: advanced(m, v); return;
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
	static int power_cursor;
	const char *power_rows[] = {"连接串口关机", "重置虚拟机", "强制停止"};
	int n;
	if (screen) {
		n = select_row(power_rows, 3, &power_cursor);
	} else {
		puts("1  正常关机  进入串口操作\n2  重置虚拟机\n3  强制停止\n0  返回");
		n = choice("选择 › ");
	}
	if (n < 1 || n > 3 || !managed(v)) return;
	if (n == 1) {
		puts("登录客体后执行 systemctl poweroff。");
		serial(m, v);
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
	static int advanced_cursor;
	const char *advanced_rows[] = {"命令行用法", "启动预演", "前台运行", "释放预演资源"};
	int n;
	if (screen) {
		n = select_row(advanced_rows, 4, &advanced_cursor);
	} else {
		puts("1  命令行用法");
		puts("\n以下操作需要手动加载的空闲模块。");
		puts("2  启动预演  prepare\n3  前台运行  run\n4  释放预演资源  release\n0  返回");
		n = choice("选择 › ");
	}
	if (n == 1) {
		hosted_usage();
		puts("\n串口中单独输入 .exit 返回菜单。\n离开配置页时请保存更改。\n修改设备不会热插拔，需关机后再启动。");
		return;
	}
	if (n < 2 || n > 4) return;
	if (!v->loaded || v->busy || v->owner) {
		puts("需要空闲的手动加载模块。普通启动请用 1。");
		return;
	}
	if (n == 4) {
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
	    (n == 3 && (m->bad_dns || (!m->next.disk && !selected_disk(selected) &&
	     m->next.writable && !ext4_available())))) {
		puts("请检查 CPU、磁盘和网络配置。");
		return;
	}
	show_config(m);
	if (n == 3)
		puts("前台模式直接连接标准输入输出。\n请在客体内关机，.exit 不适用于前台模式。");
	if (confirm(n == 2 ? "用 input 预演启动？" : "使用当前参数前台运行？"))
		invoke(m, v, n == 2 ? "prepare" : "run", NULL);
}

static int snapshot_vm(struct menu *m, struct profile *out)
{
	struct launch *o = &m->next;
	struct profile p = {.ram = o->cfg.ram_mib, .kgsl = o->kgsl, .vdrm = m->vdrm};
	char selected[128];
	int library = o->disk ? 0 : selected_disk(selected);
	if (library < 0 || m->bad_dns)
		return 1;
	p.rw = o->disk ? m->direct_rw : (library ? !squash_disk(selected) : o->writable);
	strcpy(p.disk, o->disk	 ? o->disk
		       : library ? selected
		       : p.rw	 ? "../rootfs.ext4"
				 : "../rootfs.squashfs");
	for (unsigned i = 0; i < o->cfg.count; i++)
		sprintf(p.pins + strlen(p.pins), "%s%u", i ? "," : "", o->cfg.host_cpu[i]);
	if (o->dns)
		strcpy(p.dns, o->dns);
	if (o->kernel)
		strcpy(p.kernel, o->kernel);
	if (o->initrd)
		strcpy(p.initrd, o->initrd);
	if (o->append)
		strcpy(p.append, o->append);
	*out = p;
	return 0;
}
static int save_vm(struct menu *m, const char *name, bool replace)
{
	struct profile p;
	return snapshot_vm(m, &p) || profile_save(name, &p, replace);
}

static int load_vm(struct menu *m, const char *name)
{
	struct profile p;
	struct hkvm_config cfg = {0};
	struct in_addr addr;
	if (profile_load(name, &p) || !internal_disk(p.disk) || p.ram < MIN_MIB || p.ram > MAX_MIB ||
	    !topology(&cfg, p.pins) || (*p.dns && inet_pton(AF_INET, p.dns, &addr) != 1))
		return 1;
#ifndef HOSTED_SLIRP
	if (*p.dns) {
		puts("此配置需要带网络支持的 VMM。");
		return 1;
	}
#endif
	cfg.ram_mib = p.ram;
	m->next.cfg = cfg;
	m->next.disk = strcpy(m->disk, p.disk);
	m->next.writable = m->direct_rw = p.rw;
	m->next.kgsl = p.kgsl;
	m->vdrm = p.vdrm;
	m->next.dns = *p.dns ? strcpy(m->server, p.dns) : NULL;
	m->bad_dns = false;
	m->next.kernel = NULL;
	m->next.initrd = !*p.initrd ? NULL : !strcmp(p.initrd,"auto") ? "auto" : "none";
	m->next.append = *p.append ? strcpy(m->append, p.append) : NULL;
	strcpy(m->vm, name);
	return 0;
}

static bool vm_menu(struct menu *m, bool picker)
{
	char name[66];
	bool update = !picker && *m->vm;
	int n = 3;
	if (picker) {
		title("Hosted Linux · 选择虚拟机");
		if (profile_list())
			puts("请检查虚拟机目录权限。");
		puts("1  默认虚拟机    2  打开虚拟机\n"
		     "3  新建虚拟机    4  删除配置（保留磁盘）\n"
		     "0  退出菜单\n"
		     "新建沿用默认设置，同盘共享写入。进入后按 4 更换磁盘。");
		n = choice("选择 › ");
		if (!n) done = true;
		if (n < 1 || n > 4) return false;
		if (n == 1) return true;
	}
	if (update)
		strcpy(name, m->vm);
	else if (!line("虚拟机名称（英文、数字、点、横线或下划线）› ", name, sizeof(name)))
		return false;
	if (n == 4) {
		if (confirm("仅删除该虚拟机配置，保留所有磁盘？"))
			puts(profile_remove(name) ? "删除失败，请先关机并检查名称。" : "已删除虚拟机配置。");
		return false;
	}
	if (n == 3) {
		show_config(m);
		if (!confirm(update ? "确认更新当前虚拟机配置？" : "确认按以上设置创建？"))
			return false;
		if (save_vm(m, name, update)) {
			puts("保存失败，请检查名称、磁盘、重名及关机状态。");
			return false;
		}
	}
	if (load_vm(m, name)) {
		puts("无法读取虚拟机配置。");
		return false;
	}
	feedback("已选择虚拟机。用 1 启动，修改后用 5 保存。");
	return true;
}

static void ensure_backend(struct menu *m)
{
	if (module_install && !strcmp(m->next.device, HIO_DEVICE) &&
	    access(HIO_DEVICE, F_OK) && errno == ENOENT &&
	    invoke(m, NULL, "load", NULL) && access(HIO_DEVICE, F_OK))
		notice = "加载模块失败，仍可离线管理配置。";
}

static void initial_settings(struct menu *m)
{
	char cwd[256];
	module_install = getcwd(cwd, sizeof(cwd)) && !strcmp(cwd, "/data/adb/hosted/machine");
	defaults(m);
	if (module_install)
		module_defaults(m);
}

int vm_command(const char *action, const char *name)
{
	struct menu m = {.next.device = HIO_DEVICE};
	initial_settings(&m);
	if (!strcmp(action, "create")) {
		if (save_vm(&m, name, false)) {
			puts("无法创建，请先关机、选择磁盘并使用新名称。");
			return 1;
		}
		return 0;
	}
	if (load_vm(&m, name)) {
		puts("无法读取虚拟机配置。");
		return 1;
	}
	show_config(&m);
	if (!strcmp(action, "show"))
		return 0;
	if (strcmp(action, "start") || !online(&m.next.cfg, false))
		return 1;
	ensure_backend(&m);
	if (module_install && invoke(&m, NULL, "owned", NULL))
		return 1;
	int rc=invoke(&m,NULL,module_install?"start-loaded":"start",NULL);
	if(!rc)record_start(name);
	return rc;
}

#include "navigation.h"

int hosted_menu(const char *device)
{
	struct menu m = { .next.device = device };
	const char *term = getenv("TERM");

	tty = isatty(STDIN_FILENO);
	color = tty && isatty(STDOUT_FILENO) && term && strcmp(term, "dumb") && !getenv("NO_COLOR");
	setvbuf(stdin, NULL, _IONBF, 0);
	initial_settings(&m);
	ensure_backend(&m);
	screen = tty && isatty(1) && (!term || strcmp(term, "dumb"));
	if (screen)
		return navigate(&m);
	bool picker = !inspect(device).busy;
	while (!done) {
		struct view v = inspect(device);
		if (picker && !v.busy) {
			hold = true;
			picker = !vm_menu(&m, true);
			if (picker && !done) pause_menu();
			continue;
		}
		picker = false;
		title("Hosted Linux");
		show_state(&v);
		bool running = v.busy;
		if (!running) {
			putchar('\n');
			config_summary(&m, false);
		}
		puts(running ? "\n1  电源操作    2  进入串口" : "\n1  启动        2  进入串口");
		puts("3  启动配置    4  磁盘\n5  保存配置    6  状态与维护\n7  切换虚拟机\n0  退出菜单\n");
		if (notice) {
			puts(notice);
			notice = NULL;
		}
		puts("回车刷新，退出菜单不关机。");
		hold = true;
		int n = choice("选择 › ");
		if (n == 0) break;
		if (n == -2) continue;
		v = inspect(device);
		switch (n) {
		case 1:
			if (running != v.busy) puts("状态已变化，请重新选择。");
			else if (running) power(&m, &v);
			else start(&m, &v);
			break;
		case 2: serial(&m, &v); break;
		case 3: settings(&m); break;
		case 4: disks(&m); break;
		case 5: vm_menu(&m, false); break;
		case 7:
			if (v.busy) puts("请先关闭运行中的虚拟机。");
			else if (confirm("返回虚拟机列表？未保存的设置将丢失。")) {
				initial_settings(&m);
				picker = true;
				hold = false;
			}
			break;
		case 6: monitor(&m, &v); break;
		default: puts("请输入菜单中的数字。"); break;
		}
		pause_menu();
	}
	puts("已退出菜单。");
	return 0;
}
