// SPDX-License-Identifier: GPL-2.0-only
/* Attach to the running VMM's FIFO and console log. Only the guest echoes. */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>

#include "machine.h"

static volatile sig_atomic_t interrupted;

static void interrupt(int sig)
{
	interrupted = sig;
}

static int output(const char *s, size_t len)
{
	while (len) {
		ssize_t n = write(STDOUT_FILENO, s, len);

		if (n < 0 && errno == EINTR && !interrupted)
			continue;
		if (n <= 0)
			return -1;
		s += n;
		len -= n;
	}
	return 0;
}

/* Reattach at the current prompt without replaying old terminal queries. */
static int prompt(int log)
{
	char buf[1024];
	off_t end = lseek(log, 0, SEEK_END);
	size_t n, start;

	if (end < 0)
		return -1;
	n = end > (off_t)sizeof(buf) ? sizeof(buf) : (size_t)end;
	if (pread(log, buf, n, end - n) != (ssize_t)n)
		return -1;
	start = n;
	while (start && buf[start - 1] != '\n')
		start--;
	if (memchr(buf + start, '\033', n - start))
		return 0;
	return output(buf + start, n - start);
}

struct escape {
	bool bol;
	size_t matched;
};

/* Reserve .exit followed by Enter at the beginning of a line. Hold only
 * its possible prefix. A mismatch must forward every original byte.
 */
static int input(struct escape *e, char *out, const char *in, size_t count,
		 size_t *used)
{
	static const char word[] = ".exit";
	size_t i;

	*used = 0;
	for (i = 0; i < count; i++) {
		char c = in[i];
		bool enter = c == '\r' || c == '\n';

		if (c == 0x1d) /* Ctrl-] */
			return 1;
		if (e->bol && e->matched < sizeof(word) - 1 && c == word[e->matched]) {
			e->matched++;
			continue;
		}
		if (e->matched) {
			if (enter && e->matched == sizeof(word) - 1)
				return 1;
			if (c == '\b' || c == 127) {
				e->matched--;
				continue;
			}
			memcpy(out + *used, word, e->matched);
			*used += e->matched;
			e->matched = 0;
		}
		out[(*used)++] = c;
		e->bol = enter || c == 0x03 || c == 0x15;
	}
	return 0;
}

static int relay(int keys, int log, int watch)
{
	struct escape e = { .bol = true };
	struct pollfd p[] = {
		{ STDIN_FILENO, POLLIN, 0 }, { watch, POLLIN, 0 }, { keys, 0, 0 }
	};
	char buf[4096], pending[512 + sizeof(".exit")];
	size_t used = 0;
	bool detach = false;

	if (prompt(log))
		return -1;
	while (!interrupted) {
		ssize_t n;
		int rc;

		/* Each write fits PIPE_BUF. Pause input under backpressure,
		 * while continuing to drain guest output and watch for EOF.
		 */
		p[0].fd = used ? -1 : STDIN_FILENO;
		p[2].events = used ? POLLOUT : 0;
		rc = poll(p, 3, 500);
		if (rc < 0 && errno == EINTR)
			continue;
		if (rc < 0)
			return -1;
		if (p[1].revents || !rc || p[2].revents & POLLERR) {
			if (p[1].revents && read(watch, buf, sizeof(buf)) < 0 &&
			    errno != EAGAIN)
				return -1;
			do {
				n = read(log, buf, sizeof(buf));
				if (n < 0 || output(buf, n))
					return -1;
			} while (n && !interrupted);
		}
		if (p[2].revents & (POLLERR | POLLHUP | POLLNVAL))
			break;
		if (p[0].revents) {
			n = read(STDIN_FILENO, buf, 512);
			if (n < 0 && (errno == EINTR || errno == EAGAIN))
				continue;
			if (n <= 0)
				return n < 0 ? -1 : 0;
			detach = input(&e, pending, buf, n, &used);
		}
		if (used) {
			n = write(keys, pending, used);
			if (n < 0 && (errno == EINTR || errno == EAGAIN))
				continue;
			if (n != (ssize_t)used)
				return -1;
			used = 0;
		}
		if (detach)
			break;
	}
	return 0;
}

int console_attach(void)
{
	static const int signals[] = { SIGHUP, SIGTERM, SIGINT, SIGQUIT, SIGPIPE, SIGTSTP };
	struct sigaction sa = { .sa_handler = interrupt };
	struct termios saved, raw;
	struct stat st;
	int keys, log, watch, rc, error;
	bool tty = isatty(STDIN_FILENO);

	keys = open("keys", O_WRONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC);
	if (keys < 0 || fstat(keys, &st))
		return -1;
	if (!S_ISFIFO(st.st_mode)) {
		errno = EINVAL;
		return -1;
	}
	log = open("console", O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	if (log < 0)
		return -1;
	watch = inotify_init1(IN_CLOEXEC | IN_NONBLOCK);
	if (watch < 0 || inotify_add_watch(watch, "console", IN_MODIFY | IN_CLOSE_WRITE) < 0)
		return -1;
	sigemptyset(&sa.sa_mask);
	for (size_t i = 0; i < sizeof(signals) / sizeof(signals[0]); i++)
		if (sigaction(signals[i], &sa, NULL))
			return -1;
	if (tty) {
		if (tcgetattr(STDIN_FILENO, &saved))
			return -1;
		raw = saved;
		cfmakeraw(&raw);
		raw.c_cc[VMIN] = 1;
		raw.c_cc[VTIME] = 0;
		if (tcsetattr(STDIN_FILENO, TCSANOW, &raw))
			return -1;
	}
	rc = relay(keys, log, watch);
	error = errno;
	if (tty && tcsetattr(STDIN_FILENO, TCSANOW, &saved))
		return -1;
	if (interrupted)
		return 0;
	errno = error;
	return rc;
}
