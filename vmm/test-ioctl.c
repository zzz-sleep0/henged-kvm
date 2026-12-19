// SPDX-License-Identifier: GPL-2.0-only
/* Only linked into the manager test. The fixture supplies the next snapshot. */
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/utsname.h>
#include <sys/ioctl.h>

#include <unistd.h>
#include "../abi/hosted-uapi.h"

int __real_ioctl(int fd, unsigned long cmd, ...);

int __wrap_uname(struct utsname *u)
{
	const char *release = getenv("TEST_RELEASE");
	if (!release || strlen(release) >= sizeof(u->release))
		return -1;
	memset(u, 0, sizeof(*u));
	strcpy(u->release, release);
	strcpy(u->machine, "aarch64");
	return 0;
}

int __wrap_ioctl(int fd, unsigned long cmd, ...)
{
	va_list args;
	char *arg;
	int rc;

	va_start(args, cmd);
	arg = va_arg(args, void *);
	va_end(args);
	if (cmd == TIOCGWINSZ)
		return __real_ioctl(fd, cmd, arg);
	if (cmd == HKVM_STATUS) {
		FILE *f = fopen("status", "r");

		if (!f)
			return -1;
		rc = fgets(arg, sizeof(struct hkvm_status), f) ? 0 : -1;
		fclose(f);
		return rc;
	}
	if (cmd != HKVM_COMMAND)
		return -1;
	fd = open("control", O_WRONLY);
	if (fd < 0)
		return -1;
	rc = dprintf(fd, "%s\n", arg);
	close(fd);
	return rc < 0 ? -1 : 0;
}
