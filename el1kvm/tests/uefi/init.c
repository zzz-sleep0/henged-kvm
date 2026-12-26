// SPDX-License-Identifier: GPL-2.0
/* Freestanding Linux PID 1 and exec probe, both loaded from the ext2 root. */
#include <asm/unistd.h>
#include <linux/fcntl.h>
#include <linux/reboot.h>
#include <linux/utsname.h>

static long call(long nr, long a, long b, long c)
{
	register long x0 asm("x0") = a, x1 asm("x1") = b, x2 asm("x2") = c;
	register long x3 asm("x3") = 0, x4 asm("x4") = 0, x8 asm("x8") = nr;

	asm volatile("svc #0" : "+r"(x0) : "r"(x1), "r"(x2), "r"(x3), "r"(x4),
		     "r"(x8) : "memory", "cc");
	return x0;
}
#define SYS(name, a, b, c) call(__NR_##name, (long)(a), (long)(b), (long)(c))

static void print(const char *s)
{
	unsigned long size = 0;

	while (s[size])
		size++;
	SYS(write, 1, s, size);
}

static void __attribute__((noreturn)) finish(int status)
{
	SYS(exit_group, status, 0, 0);
	__builtin_unreachable();
}

#ifdef SH_CHILD
void _start(void)
{
	static const char expected[] = "Sparse-Henge ext2 root\n";
	char actual[sizeof(expected)];
	int file = SYS(openat, AT_FDCWD, "/etc/issue", O_RDONLY);

	if (SYS(getpid, 0, 0, 0) <= 1 || SYS(getppid, 0, 0, 0) != 1 || file < 0 ||
	    SYS(read, file, actual, sizeof(actual)) != sizeof(expected) - 1)
		finish(1);
	for (unsigned int i = 0; i < sizeof(expected) - 1; ++i)
		if (actual[i] != expected[i])
			finish(2);
	print("Sparse-Henge exec and ext2 read OK\n");
	finish(0);
}
#else
static int child(const char *const argv[])
{
	static const char *const env[] = { "PATH=/bin", 0 };
	long pid = SYS(clone, 17 /* SIGCHLD */, 0, 0);
	int status = -1;

	if (!pid) {
		SYS(execve, argv[0], argv, env);
		finish(127);
	}
	return pid < 0 || SYS(wait4, pid, &status, 0) != pid || status;
}

static int exercise(void)
{
	static const char *const verify[] = { "/bin/verify", 0 };
#ifdef SH_BUSYBOX
	static const char *const shell[] = { "/bin/busybox", "sh", "/etc/busybox.sh", 0 };
#endif
	struct new_utsname u;

	if (SYS(uname, &u, 0, 0))
		return 1;
	print("Sparse-Henge PID 1 running ");
	print(u.sysname);
	print(" ");
	print(u.release);
	print(" ");
	print(u.machine);
	print("\n");
	if (SYS(mount, "sysfs", "/sys", "sysfs") ||
	    SYS(openat, AT_FDCWD, "/sys/firmware/efi", O_RDONLY | O_DIRECTORY | O_CLOEXEC) < 0 ||
	    SYS(openat, AT_FDCWD, "/sys/block/vda/vda2", O_RDONLY | O_DIRECTORY | O_CLOEXEC) < 0)
		return 1;
	if (child(verify))
		return 1;
#ifdef SH_BUSYBOX
	if (SYS(mount, "proc", "/proc", "proc") || SYS(mount, "tmpfs", "/tmp", "tmpfs"))
		return 1;
	print("Sparse-Henge BusyBox start\n");
	if (child(shell))
		return 1;
#endif
	return 0;
}

void _start(void)
{
	if (SYS(getpid, 0, 0, 0) != 1)
		finish(126);
	if (!exercise())
		print("Sparse-Henge Linux EFI boot OK\n");
	else
		print("Sparse-Henge disk root check failed\n");
	SYS(reboot, LINUX_REBOOT_MAGIC1, LINUX_REBOOT_MAGIC2, LINUX_REBOOT_CMD_POWER_OFF);
	finish(1);
}
#endif
