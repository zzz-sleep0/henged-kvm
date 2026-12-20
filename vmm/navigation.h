// SPDX-License-Identifier: GPL-2.0-only
static void reset_password(struct menu *m);

static void takeover(struct menu *m, const struct view *v, const struct profile *live)
{
	const char *actions[] = {v->owner ? "登录接管" : "登录不可用 · 串口未共享",
				 "强制关机", "导入为可信客体", "取消"};
	int pos = 0;
	title("接管未知虚拟机");
	heading_line(v->owner ? "仅连接已有会话，不会重新启动。" : "外部实例，未找到本地串口。");
	int action = choose_panel(actions, 4, &pos, true);
	if (!action || action == 4)
		return;
	if (action == 2 && !confirm("强制关机？未写盘的数据将丢失。"))
		return;
	char name[66];
	if (action == 3) {
		if (!live || !internal_disk(live->disk) || *live->kernel ||
		    (*live->initrd && strcmp(live->initrd, "auto") && strcmp(live->initrd, "none"))) {
			notice = "缺少可复用的本地启动记录，无法导入。";
			return;
		}
		if (!line("新虚拟机名称 › ", name, sizeof(name)) ||
		    !confirm("确认信任该客体并保存配置？将引用原盘。"))
			return;
	}
	struct view now = inspect(m->next.device);
	if (!now.busy || now.owner != v->owner || now.s.seq != v->s.seq) {
		notice = "运行实例已变化，请重新选择。";
		return;
	}
	if (action == 1) {
		if (v->owner)
			serial(m, v);
		else {
			title("无法连接串口");
			heading_line("该实例没有提供本地串口。");
			heading_line("请在原终端操作。下次从菜单启动即可接管。");
			const char *ok[] = {"返回首页"};
			choose_panel(ok, 1, &pos, true);
		}
	} else if (action == 2) {
		notice = invoke(m, v, "stop", NULL) ? "关机请求失败。" : "已提交关机请求。";
	} else if (runtime_import(v->owner, name, live)) {
		notice = "导入失败，请核对名称与运行状态。";
	} else {
		record_start(name);
		notice = "配置已保存，下次可按名称启动。";
	}
}

static int home_page(struct menu *m)
{
	int cursor = 0;
	struct view v = inspect(m->next.device);
	char active[66] = {0};
	struct profile live = {0};
	bool recorded = v.busy && !runtime_read(v.owner, active, &live);
	bool known = recorded && *active;
	if (!v.busy && !v.owner && !v.error)
		migrate_disks(m);
	struct dirent **entries = NULL;
	int count = scandir("../vms", &entries, NULL, alphasort);
	int cap = count > 0 ? count : 1;
	const char **items = calloc(cap + 4, sizeof(*items));
	struct timespec *dates = calloc(cap + 4, sizeof(*dates));
	if (!items || !dates) {
		free(items);
		free(dates);
		return 0;
	}
	int n = 0;
	for (int i = 0; i < count; i++) {
		struct profile p;
		const char *name = entries[i]->d_name;
		if (profile_load(name, &p))
			continue;
		struct timespec ts = last_start(name);
		int j = n++;
		while (j &&
		       (ts.tv_sec > dates[j - 1].tv_sec ||
			(ts.tv_sec == dates[j - 1].tv_sec && ts.tv_nsec > dates[j - 1].tv_nsec))) {
			dates[j] = dates[j - 1];
			items[j] = items[j - 1];
			j--;
		}
		items[j] = name;
		dates[j] = ts;
	}
	if (v.busy) {
		memmove(items + 1, items, n * sizeof(*items));
		items[0] = known ? "管理运行中的虚拟机" : "接管未知虚拟机";
		n++;
	}
	int create = n + 1;
	if (!v.busy)
		items[n++] = "＋ 新建虚拟机";
	items[n++] = "退出 Hosted";
	title("虚拟机");
	heading_print("%s后端  %s\033[0m\n",
		      v.error ? "\033[91m" : !v.loaded ? "\033[93m" : "\033[92m", v.error ? "状态不可用" : !v.loaded ? "离线" :
		      status_is(&v.s, "kgsl", "1") ? "就绪 · KGSL" : "就绪 · 未声明 KGSL");
	heading_print("%s活跃虚拟机  %s\033[0m\n",
		      v.busy ? (known ? "\033[92m" : "\033[93m") : "", v.error ? "无法查询" : !v.busy ? "无" :
		      known ? active : "未知");
	if (v.busy) {
		show_state(&v);
		if (recorded) {
			heading_print("磁盘  %s · %s\n", strrchr(live.disk, '/') ?
				      strrchr(live.disk, '/') + 1 : live.disk, live.rw ? "读写" : "只读");
			heading_print("网络  %s   GPU  %s\n", *live.dns ? live.dns : "关闭",
				      live.vdrm ? "KGSL + VDRM" : live.kgsl ? "KGSL" : "关闭");
		}
	}
	heading_line("\n最近启动");
	if (notice) {
		heading_line(notice);
		notice = NULL;
	}
	char(*cards)[128] = calloc(n, sizeof(*cards));
	const char **labels = calloc(n, sizeof(*labels));
	if (cards && labels)
		for (int i = 0; i < n; i++) {
			labels[i] = items[i];
			struct profile info;
			if (known && i && !strcmp(items[i], active)) {
				snprintf(cards[i], 128, "%s   ·   运行中", active);
				labels[i] = cards[i];
				continue;
			}
			if (i < create - 1 && !(v.busy && i == 0) &&
			    !profile_load(items[i], &info)) {
				int cpus = 1;
				for (char *p = info.pins; *p; p++)
					if (*p == ',')
						cpus++;
				snprintf(cards[i], 128, "%s   ·   %d CPU   %u MiB", items[i], cpus,
					 info.ram);
				labels[i] = cards[i];
			}
		}
	int pick = select_row(cards && labels ? labels : items, n, &cursor);
	free(cards);
	free(labels);
	int rc = -1;
	char name[66];
	if (pick == n)
		rc = 0;
	else if (v.busy && pick == 1 && !known)
		takeover(m, &v, recorded ? &live : NULL);
	else if (v.busy && known && (pick == 1 || (pick && !strcmp(items[pick - 1], active)))) {
		if (load_vm(m, active))
			strcpy(m->vm, active);
		rc = 1;
	} else if (pick && v.busy)
		notice = "请先关闭当前实例再切换虚拟机。";
	else if (pick == create) {
		title("新建虚拟机");
		if (line("新虚拟机名称 › ", name, sizeof(name)) && create_disk(m, name, true))
			rc = 1;
		else
			pause_menu();
	} else if (pick) {
		if (load_vm(m, items[pick - 1]))
			notice = "无法打开配置。";
		else {
			rc = 1;
		}
	}
	for (int i = 0; i < count; i++)
		free(entries[i]);
	free(entries);
	free(items);
	free(dates);
	return rc;
}
static void copy_menu(struct menu *dst, const struct menu *src)
{
	*dst = *src;
#define REBASE(field, buf)                                                                         \
	if (src->next.field == src->buf)                                                           \
	dst->next.field = dst->buf
	REBASE(disk, disk);
	REBASE(dns, server);
	REBASE(kernel, kernel);
	REBASE(initrd, initrd);
	REBASE(append, append);
#undef REBASE
}

static bool leave_page(struct menu *m, struct menu *entry)
{
	struct profile a = {0}, b = {0};
	int ra = snapshot_vm(entry, &a), rb = snapshot_vm(m, &b);
	if (ra == rb && a.ram == b.ram && a.rw == b.rw && a.kgsl == b.kgsl && a.vdrm == b.vdrm &&
	    !strcmp(a.disk, b.disk) &&
	    !strcmp(a.pins, b.pins) && !strcmp(a.dns, b.dns) && !strcmp(a.kernel, b.kernel) &&
	    !strcmp(a.initrd, b.initrd) && !strcmp(a.append, b.append))
		return true;
	home_key = false;
	int n = dialog(*m->vm ? "保存配置更改？" : "另存为命名虚拟机？", true);
	if (n == 2)
		return false;
	if (n == 1) {
		copy_menu(m, entry);
		return true;
	}
	char name[66];
	if (*m->vm)
		strcpy(name, m->vm);
	else if (!line("虚拟机名称 › ", name, sizeof(name)))
		return false;
	if (save_vm(m, name, *m->vm != 0)) {
		puts("保存失败，请检查名称、磁盘和关机状态。");
		hold = true;
		pause_menu();
		return false;
	}
	strcpy(m->vm, name);
	notice = "配置已保存。";
	return true;
}

static void configure_page(struct menu *m, bool disk)
{
	struct menu entry;
	copy_menu(&entry, m);
	while (!done) {
		back = false;
		hold = true;
		if (disk)
			disks(m);
		else
			settings(m);
		if (back || home_key) {
			bool home = home_key;
			if (leave_page(m, &entry)) {
				home_key = home;
				return;
			}
			home_key = false;
		} else
			pause_menu();
		if (home_key) {
			if (leave_page(m, &entry)) {
				home_key = true;
				return;
			}
			home_key = false;
		}
	}
}

static int navigate(struct menu *m)
{
	enter_menu_screen();
	while (!done) {
		home_key = false;
		hold = true;
		initial_settings(m);
		int open = home_page(m);
		if (!open)
			break;
		if (open < 0)
			continue;
		int cursor = 0;
		while (!done && !home_key) {
			struct view v = inspect(m->next.device);
			title(*m->vm ? m->vm : v.busy ? "运行中" : "默认虚拟机");
			if (v.busy)
				show_state(&v);
			else
				config_summary(m, false);
			if (notice) {
				heading_line(notice);
				notice = NULL;
			}
			const char *items[] = {v.busy ? "电源管理" : "启动虚拟机",
					       "连接串口",
					       "硬件与启动",
					       "磁盘管理",
					       "修改登录密码",
					       "状态与维护",
					       "删除虚拟机配置"};
			int n = select_row(items, *m->vm && !v.busy ? 7 : 6, &cursor);
			if (!n)
				break;
			hold = true;
			struct view now = inspect(m->next.device);
			if (now.busy != v.busy) {
				notice = "运行状态已变化，请重新选择。";
				continue;
			}
			switch (n) {
			case 1:
				if (v.busy)
					power(m, &v);
				else
					start(m, &v);
				break;
			case 2:
				serial(m, &v);
				break;
			case 3:
			case 4:
				configure_page(m, n == 4);
				continue;
			case 5:
				reset_password(m);
				break;
			case 6:
				monitor(m, &v);
				break;
			case 7:
				if (!confirm("仅删除虚拟机配置，保留磁盘？"))
					continue;
				if (profile_remove(m->vm))
					puts("删除失败。");
				else {
					home_key = true;
					notice = "已删除配置。";
				}
			}
			pause_menu();
		}
	}
	leave_menu_screen();
	return 0;
}

static bool hidden_input(const char *prompt, char *buf, size_t size)
{
	size_t n = 0;
	fputs(prompt, stdout);
	while (!done && !home_key) {
		int c = key();
		if (c == 27)
			return false;
		if (c == '\n' || c == '\r') {
			putchar('\n');
			buf[n] = 0;
			return true;
		}
		if (c == 8 || c == 127) {
			if (n)
				do {
					--n;
				} while (n && ((unsigned char)buf[n] & 192) == 128);
		} else if (c >= 32 && c < 256) {
			if (n + 1 >= size) {
				tcflush(0, TCIFLUSH);
				return false;
			}
			buf[n++] = c;
		}
	}
	return false;
}

static void reset_password(struct menu *m)
{
	title("修改登录密码");
	struct view v = inspect(m->next.device);
	char selected[128], user[66], a[256] = {}, b[256] = {};
	const char *path = m->next.disk;
	if (!path) {
		int n = selected_disk(selected);
		if (n < 0)
			return;
		path = n ? selected : m->next.writable ? ROOT_DISK : "../rootfs.squashfs";
	}
	if (v.busy || v.owner || v.error) {
		puts("请先正常关机。");
		return;
	}
	struct stat st;
	if ((strcmp(path, ROOT_DISK) &&
	     (strncmp(path, "../disks/", 9) || !disk_name_valid(path + 9))) ||
	    (m->next.disk && !m->direct_rw) || !private_dir("..") ||
	    (mkdir("../disks", 0700) && errno != EEXIST) || !private_dir("../disks") ||
	    lstat(path, &st) || !same_image(path, &st) || squash_disk(path)) {
		puts("仅支持私有目录内可写的整盘 ext4。");
		return;
	}
	disk_usage(path, &st);
	puts("修改已有账户并解除密码锁定。共用此盘的虚拟机都会受影响。");
	if (!line("用户名 › ", user, sizeof(user)) || !*user || strchr(user, ':'))
		return;
	if (!hidden_input("新密码（至少 8 字节，不回显）› ", a, sizeof(a)) ||
	    !hidden_input("再次输入 › ", b, sizeof(b)))
		goto clear;
	if (strlen(a) < 8 || strcmp(a, b)) {
		puts("密码太短或两次输入不一致。");
		goto clear;
	}
	if (!confirm("确认磁盘已卸载并更新密码？"))
		goto clear;
	int lock = open("pid", O_RDWR | O_CREAT | O_NOFOLLOW, 0600), src = -1, dst = -1;
	char tmp[] = "../.password-XXXXXX";
	puts("正在校验磁盘副本，请勿中断。");
	fflush(stdout);
	if (lock < 0 || flock(lock, LOCK_EX | LOCK_NB) || (src = lock_image(path, &st)) < 0 ||
	    (dst = mkstemp(tmp)) < 0 || sparse_copy(src, dst, st.st_size, st.st_size) ||
	    fsync(dst) || !check_image(tmp, false) || change_shadow(tmp, user, a) ||
	    disk_tool(FSCK, "-fn", tmp) || fsync(dst) || !same_image(path, &st) ||
	    rename(tmp, path)) {
		if (dst >= 0)
			unlink(tmp);
		puts("未替换原盘，请检查账户、文件系统和可用空间。");
	} else
		puts("密码已更新。");
	if (dst >= 0)
		close(dst);
	if (src >= 0)
		close(src);
	if (lock >= 0)
		close(lock);
clear:
	explicit_bzero(a, sizeof(a));
	explicit_bzero(b, sizeof(b));
}
