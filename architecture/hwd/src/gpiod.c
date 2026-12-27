/* gpiod.c: zl-hwd ka GPIO backend. Kernel ka GPIO character device, uAPI v2 (linux/gpio.h), bina
 * libgpiod: ek line ka request, edges ke events (kernel ka timestamp, CLOCK_MONOTONIC), get/set.
 * Chip "/dev/gpiochipN" se ya label se ("zl-sim" jaisa, gpio-sim configfs se, ya board ka asli naam).
 */
#define _GNU_SOURCE
#include "zl_hw.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/gpio.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

static int open_chip(const char *chip, char *why, size_t cap)
{
	if (chip[0] == '/') {
		int fd = open(chip, O_RDWR | O_CLOEXEC);
		if (fd < 0) { int e = -errno; snprintf(why, cap, "%s: %s", chip, strerror(errno)); return e; }
		return fd;
	}
	DIR *d = opendir("/dev");
	if (!d) { snprintf(why, cap, "/dev: %s", strerror(errno)); return -ENOENT; }
	struct dirent *de; int found = -ENOENT;
	while ((de = readdir(d))) {
		if (strncmp(de->d_name, "gpiochip", 8)) continue;
		char p[300]; snprintf(p, sizeof p, "/dev/%s", de->d_name);
		int fd = open(p, O_RDWR | O_CLOEXEC);
		if (fd < 0) continue;
		struct gpiochip_info ci; memset(&ci, 0, sizeof ci);
		if (!ioctl(fd, GPIO_GET_CHIPINFO_IOCTL, &ci) && !strcmp(ci.label, chip)) { found = fd; break; }
		close(fd);
	}
	closedir(d);
	if (found < 0) snprintf(why, cap, "label \"%s\" wali GPIO chip nahi mili", chip);
	return found;
}

int zl_gpiod_open(const struct zl_hw_node_cfg *c, int init_value, int *line_fd, char *why, size_t cap)
{
	why[0] = 0;
	int cfd = open_chip(c->chip, why, cap);
	if (cfd < 0) return cfd;
	struct gpiochip_info ci; memset(&ci, 0, sizeof ci);
	if (ioctl(cfd, GPIO_GET_CHIPINFO_IOCTL, &ci)) { int e = -errno; close(cfd); snprintf(why, cap, "chipinfo: %s", strerror(-e)); return e; }
	if (c->line >= ci.lines) { close(cfd); snprintf(why, cap, "chip %s pe sirf %u lines, %u maangi", ci.name, ci.lines, c->line); return -ERANGE; }
	struct gpio_v2_line_request rq; memset(&rq, 0, sizeof rq);
	rq.offsets[0] = c->line; rq.num_lines = 1;
	snprintf(rq.consumer, sizeof rq.consumer, "zl-hwd%s", c->path + 3);
	uint64_t fl = c->active_low ? GPIO_V2_LINE_FLAG_ACTIVE_LOW : 0;
	if (c->bias == 1) fl |= GPIO_V2_LINE_FLAG_BIAS_PULL_UP;
	else if (c->bias == 2) fl |= GPIO_V2_LINE_FLAG_BIAS_PULL_DOWN;
	else if (c->bias == 3) fl |= GPIO_V2_LINE_FLAG_BIAS_DISABLED;
	int na = 0;
	if (c->output) {
		fl |= GPIO_V2_LINE_FLAG_OUTPUT;
		rq.config.attrs[na].attr.id = GPIO_V2_LINE_ATTR_ID_OUTPUT_VALUES;
		rq.config.attrs[na].attr.values = init_value ? 1 : 0;
		rq.config.attrs[na].mask = 1; na++;
	} else {
		fl |= GPIO_V2_LINE_FLAG_INPUT;
		if (c->edge & 1) fl |= GPIO_V2_LINE_FLAG_EDGE_RISING;
		if (c->edge & 2) fl |= GPIO_V2_LINE_FLAG_EDGE_FALLING;
		if (c->debounce_us) {
			rq.config.attrs[na].attr.id = GPIO_V2_LINE_ATTR_ID_DEBOUNCE;
			rq.config.attrs[na].attr.debounce_period_us = c->debounce_us;
			rq.config.attrs[na].mask = 1; na++;
		}
		rq.event_buffer_size = 64;          /* kernel ki queue; bhar jaaye to seqno mein gap dikhta hai */
	}
	rq.config.flags = fl; rq.config.num_attrs = (uint32_t)na;
	int r = ioctl(cfd, GPIO_V2_GET_LINE_IOCTL, &rq);
	int e = r ? -errno : 0;
	close(cfd);
	if (e) { snprintf(why, cap, "chip %s line %u: %s", ci.name, c->line, strerror(-e)); return e; }
	*line_fd = rq.fd;
	return 0;
}

int zl_gpiod_get(int fd, int *value)
{
	struct gpio_v2_line_values v = { .mask = 1 };
	if (ioctl(fd, GPIO_V2_LINE_GET_VALUES_IOCTL, &v)) return -errno;
	*value = (int)(v.bits & 1);
	return 0;
}

int zl_gpiod_set(int fd, int value)
{
	struct gpio_v2_line_values v = { .mask = 1, .bits = value ? 1 : 0 };
	return ioctl(fd, GPIO_V2_LINE_SET_VALUES_IOCTL, &v) ? -errno : 0;
}

int zl_gpiod_read(int fd, struct zl_gpio_ev *ev, int max)
{
	struct gpio_v2_line_event k[16];
	if (max > 16) max = 16;
	ssize_t n = read(fd, k, sizeof k[0] * (size_t)max);
	if (n < 0) return -errno;
	int c = (int)(n / (ssize_t)sizeof k[0]);
	for (int i = 0; i < c; i++) {
		ev[i].ts_ns = k[i].timestamp_ns;     /* default CLOCK_MONOTONIC, zl_now_ns jaisa */
		ev[i].edge = k[i].id == GPIO_V2_LINE_EVENT_RISING_EDGE ? ZL_GPIO_RISING : ZL_GPIO_FALLING;
		ev[i].value = ev[i].edge == ZL_GPIO_RISING;
		ev[i].line_seqno = k[i].line_seqno;
	}
	return c;
}

#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
int zl_hw_set(const char *sock, const char *node, int value, char *why, size_t cap)
{
	why[0] = 0;
	int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
	if (fd < 0) return -errno;
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	snprintf(a.sun_path, sizeof a.sun_path, "%s", sock ? sock : ZL_HW_SET_SOCK);
	if (connect(fd, (struct sockaddr *)&a, sizeof a)) { int e = -errno; close(fd); return e; }
	char m[128]; int l = snprintf(m, sizeof m, "SET node=%s value=%d", node, value);
	if (send(fd, m, (size_t)l, MSG_NOSIGNAL) < 0) { int e = -errno; close(fd); return e; }
	struct pollfd pf = { fd, POLLIN, 0 };
	if (poll(&pf, 1, 2000) <= 0) { close(fd); return -ETIMEDOUT; }
	char r[160]; ssize_t n = recv(fd, r, sizeof r - 1, 0);
	close(fd);
	if (n <= 0) return -ECONNRESET;
	r[n] = 0;
	snprintf(why, cap, "%s", r);
	if (!strncmp(r, "OK", 2)) return 0;
	return strstr(r, "why=denied") ? -EPERM : strstr(r, "why=no_node") ? -ENOENT : strstr(r, "why=not_output") ? -EINVAL : -EIO;
}
