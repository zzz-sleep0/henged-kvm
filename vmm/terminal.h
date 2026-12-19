// SPDX-License-Identifier: GPL-2.0-only
#include <poll.h>
#include <termios.h>
#include <sys/ioctl.h>
#include <dirent.h>

static bool screen, home_key, back;
#define CLEAR_FRAME "\033[0m\033[H\033[2J"
#define SKY "\033[0;30;48;5;153m"
static char heading[16384];
static size_t heading_len;

#include <stdarg.h>
static void __attribute__((format(printf, 1, 2))) heading_print(const char *format, ...)
{
	va_list args;
	va_start(args, format);
	if (!screen)
		vprintf(format, args);
	else {
		size_t left = sizeof(heading) - heading_len;
		int n = vsnprintf(heading + heading_len, left, format, args);
		if (n > 0 && (size_t)n < left) {
			fputs(heading + heading_len, stdout);
			heading_len += n;
		} else
			heading[heading_len] = 0;
	}
	va_end(args);
}
static void heading_line(const char *text) { heading_print("%s\n", text); }
static void new_frame(void)
{
	heading[0] = 0;
	heading_len = 0;
	printf(CLEAR_FRAME);
}

static int rows(void)
{
	struct winsize w;
	return !ioctl(0, TIOCGWINSZ, &w) && w.ws_row ? w.ws_row : 24;
}

enum { UP = 256, DOWN, LEFT, RIGHT };
static int key(void)
{
	struct termios old, t;
	if (tcgetattr(0, &old)) {
		done = true;
		return 27;
	}
	t = old;
	t.c_lflag &= ~(ICANON | ECHO | ISIG);
	t.c_cc[VMIN] = 1;
	t.c_cc[VTIME] = 0;
	fflush(stdout);
	if (tcsetattr(0, TCSANOW, &t)) {
		done = true;
		return 27;
	}
	int c = getchar();
	struct pollfd fd = {.fd = 0, .events = POLLIN};
	if (c == 27 && poll(&fd, 1, 90) > 0) {
		int prefix = getchar();
		if ((prefix == '[' || prefix == 'O') && poll(&fd, 1, 90) > 0) {
			int d = getchar();
			c = d == 'A'   ? UP
			    : d == 'B' ? DOWN
			    : d == 'C' ? RIGHT
			    : d == 'D' ? LEFT
				       : 0;
		}
	}
	tcsetattr(0, TCSANOW, &old);
	if (c == EOF)
		done = true;
	if (c == 3)
		home_key = true;
	return c;
}

#define EDGE "\033[0;38;5;110m"
#define TEXT "\033[0;38;5;153m"

/* Termux uses UTF-8 even when the static binary runs in the C locale. */
static void panel_text(const char *s, int cells)
{
	while (*s && *s != '\n') {
		if (*s == '\033' && s[1] == '[') {
			const char *end = s + 2 + strspn(s + 2, "0123456789;");
			if (*end == 'm') {
				fwrite(s, 1, end + 1 - s, stdout);
				s = end + 1;
				continue;
			}
		}
		unsigned char c = *s;
		int width = c >= 0xe3 ? 2 : 1;
		if (cells < width)
			break;
		cells -= width;
		if (c < 32 || c == 127) {
			putchar('?');
			s++;
			continue;
		}
		do putchar(*s++); while ((*s & 192) == 128);
	}
}

static void border(int y, int x, int width, bool top)
{
	printf(EDGE "\033[%d;%dH%s", y, x, top ? "╭" : "╰");
	for (int i = 2; i < width; i++)
		printf("─");
	printf("%s", top ? "╮" : "╯");
}

static void draw_panel(const char *const *items, int count, int pos, bool compact)
{
	struct winsize ws = {0};
	ioctl(0, TIOCGWINSZ, &ws);
	int cols = ws.ws_col ? ws.ws_col : 80;
	int height = rows(), width = cols > 42 ? cols - 4 : cols;
	int max_width = compact ? 48 : 86;
	if (width > max_width) width = max_width;
	if (width < 10) width = 10;
	int headers = 0;
	for (const char *s = heading; *s; s++)
		headers += *s == '\n';
	if (heading_len && heading[heading_len - 1] != '\n') headers++;
	if (headers > height - 6) headers = height > 6 ? height - 6 : 0;
	int limit = height - headers - 4;
	if (limit < 1) limit = 1;
	if (limit > count) limit = count;
	int first = pos < limit ? 0 : pos - limit + 1;
	int lines = headers + limit + 4;
	int x = cols > width ? (cols - width) / 2 + 1 : 1;
	int y = height > lines ? (height - lines) / 2 + 1 : 1;
	printf(CLEAR_FRAME "\033[?7l");
	border(y, x, width, true);
	const char *s = heading;
	for (int i = 0; i < lines - 2; i++) {
		int row = y + i + 1;
		printf(EDGE "\033[%d;%dH│\033[%d;%dH│\033[%d;%dH", row, x, row,
		       x + width - 1, row, x + 1);
		if (i < headers) {
			if (!i && !strncmp(s, "HOSTED  ", 8))
				printf(SKY "%*s\033[%d;%dH", width - 2, "", row, x + 2);
			else
				printf(" " TEXT);
			panel_text(s, width - 4);
			s += strcspn(s, "\n");
			if (*s) s++;
		} else if (i < headers + limit) {
			int j = first + i - headers;
			if (j == pos)
				printf(SKY "%*s\033[%d;%dH › ", width - 2, "", row, x + 1);
			else
				printf(TEXT "   ");
			panel_text(items[j], width - 6);
		} else if (i == headers + limit + 1) {
			char help[128];
			snprintf(help, sizeof(help), "%s  %d/%d",
				 width >= 55 ? "↑↓ 选择  Enter 确定  Esc 返回  Ctrl+C 首页" :
				 width >= 35 ? "↑↓ 选择  Enter 进入  Esc 返回" : "↑↓  Enter  Esc",
				 pos + 1, count);
			printf(" " EDGE);
			panel_text(help, width - 4);
		}
	}
	border(y + lines - 1, x, width, false);
	printf("\033[0m\033[?7h");
}

static int choose_panel(const char *const *items, int count, int *pos, bool compact)
{
	if (*pos >= count)
		*pos = 0;
	printf("\033[?25l");
	for (;;) {
		draw_panel(items, count, *pos, compact);
		int c = key();
		if (c == UP || c == DOWN)
			*pos = (*pos + (c == UP ? -1 : 1) + count) % count;
		else if (c == '\n' || c == '\r' || c == 27 || home_key || done) {
			new_frame();
			printf("\033[?25h");
			if (c == 27 || home_key || done) {
				hold = false;
				return 0;
			}
			heading_print("\033[36m› %s\033[0m\n", items[*pos]);
			return *pos + 1;
		}
	}
}

static int select_row(const char *const *items, int count, int *pos)
{
	return choose_panel(items, count, pos, false);
}

static int dialog(const char *message, bool save)
{
	int pos = save ? 0 : 1, count = save ? 3 : 2;
	const char *labels[] = {save ? "保存" : "确认", save ? "放弃" : "取消", "取消"};
	struct winsize ws = {0};
	ioctl(0, TIOCGWINSZ, &ws);
	int cols = ws.ws_col ? ws.ws_col : 40;
	int width = cols > 52 ? 48 : cols > 29 ? cols - 4 : cols;
	int lines = 1, cells = 0;
	for (const unsigned char *p = (const unsigned char *)message; *p; p++) {
		if ((*p & 192) == 128)
			continue;
		if (*p == '\n') {
			lines++;
			cells = 0;
			continue;
		}
		int w = *p < 128 ? 1 : 2;
		if (cells && cells + w > width - 4) {
			lines++;
			cells = 0;
		}
		cells += w;
	}
	int x = (cols - width) / 2 + 1, y = (rows() - lines - 3) / 2 + 1;
	if (y < 1)
		y = 1;
	printf("\033[?25l\033[?7l");
	for (;;) {
		int r = y;
		printf(CLEAR_FRAME SKY "\033[%d;%dH╭", r++, x);
		for (int i = 2; i < width; i++)
			printf("─");
		printf("╮");
		const unsigned char *p = (const unsigned char *)message;
		do {
			printf("\033[%d;%dH│%*s│\033[%d;%dH", r, x, width - 2, "", r, x + 2);
			r++;
			int used = 0;
			while (*p && *p != '\n') {
				int w = *p < 128 ? 1 : 2;
				if (used + w > width - 4 && used)
					break;
				used += w;
				do
					putchar(*p++);
				while ((*p & 192) == 128);
			}
			if (*p == '\n')
				p++;
		} while (*p);
		int pad = (width - count * 7) / 2;
		printf("\033[%d;%dH│%*s│\033[%d;%dH", r, x, width - 2, "", r,
		       x + (pad > 0 ? pad : 1));
		for (int i = 0; i < count; i++)
			printf("%s %s " SKY " ", pos == i ? "\033[1;97;48;5;25m" : SKY,
			       labels[i]);
		printf("\033[%d;%dH╰", r + 1, x);
		for (int i = 2; i < width; i++)
			printf("─");
		printf("╯\033[0m");
		int c = key();
		if (c == LEFT || c == RIGHT)
			pos = (pos + (c == LEFT ? -1 : 1) + count) % count;
		else if (c == '\n' || c == '\r' || c == 27 || home_key || done) {
			printf("\033[?7h\033[?25h");
			new_frame();
			return c == 27 || home_key || done ? count - 1 : pos;
		}
	}
}

static bool edit(const char *prompt, char *buf, size_t size)
{
	size_t n = 0;
	fputs(prompt, stdout);
	for (;;) {
		int c = key();
		if (home_key || done || c == 27) {
			hold = false;
			return false;
		}
		if (c == '\n' || c == '\r') {
			buf[n] = 0;
			putchar('\n');
			return true;
		}
		if (c == 127 || c == 8) {
			if (n) {
				do {
					n--;
				} while (n && ((unsigned char)buf[n] & 192) == 128);
				printf("\r\033[K%s%.*s", prompt, (int)n, buf);
			}
		} else if (c >= 32 && c < 256) {
			if (n + 1 >= size) {
				puts("输入过长");
				tcflush(0, TCIFLUSH);
				return false;
			}
			buf[n++] = c;
			putchar(c);
		}
	}
}

static void enter_menu_screen(void)
{
	printf("\033[?1049h");
	fflush(stdout);
}

static void leave_menu_screen(void)
{
	printf("\033[0m\033[?25h\033[?1049l");
	fflush(stdout);
}
