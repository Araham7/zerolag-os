/* zl_btd.c: zl-btd. Ek poll loop: mgmt socket (kernel ke events: controller aaya/gaya, settings
 * badle, device mile, scan shuru/khatam) aur control socket. RT CPUs pe nahi.
 */
#define _GNU_SOURCE
#include "zl_bt.h"
#include "../../../init/zl-init/zl_service.h"
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

/* kernel ke include/net/bluetooth/{bluetooth,hci_sock,mgmt}.h se (userspace header nahi hota) */
#define AF_BT 31
#define BTPROTO_HCI 1
#define HCI_DEV_NONE 0xffff
#define HCI_CHANNEL_CONTROL 3
struct sockaddr_hci { unsigned short hci_family, hci_dev, hci_channel; };
enum { OP_INDEX_LIST = 0x0003, OP_INFO = 0x0004, OP_POWERED = 0x0005, OP_DISCOVERABLE = 0x0006, OP_CONNECTABLE = 0x0007,
       OP_NAME = 0x000F, OP_START_DISC = 0x0023, OP_STOP_DISC = 0x0024, OP_CONFIRM_NAME = 0x0025 };
enum { EV_CMD_COMPLETE = 0x0001, EV_CMD_STATUS = 0x0002, EV_INDEX_ADDED = 0x0004, EV_INDEX_REMOVED = 0x0005, EV_NEW_SETTINGS = 0x0006,
       EV_NAME_CHANGED = 0x0008, EV_DEVICE_FOUND = 0x0012, EV_DISCOVERING = 0x0013 };
#define S_POWERED (1u << 0)
#define S_CONNECTABLE (1u << 1)
#define S_DISCOVERABLE (1u << 3)
#define S_BREDR (1u << 7)
#define S_LE (1u << 9)
#define DISC_BREDR 0x01
#define MAX_DEV 32

struct dev { uint8_t addr[6], type; int8_t rssi; uint32_t cls; char name[64]; uint64_t seen_ms; };
static struct {
	int mgmt, ctl, have; uint16_t idx;
	uint8_t addr[6]; uint32_t settings, supported; char name[249]; int scanning;
	struct dev d[MAX_DEV]; int nd; unsigned scans, found, names;
	char want_name[249]; int want_power;
	const char *sock, *status;
} B;
static volatile sig_atomic_t g_stop;
static void on_sig(int s) { (void)s; g_stop = 1; }
static uint64_t now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000 + (uint64_t)t.tv_nsec / 1000000; }
static void zlog(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void zlog(const char *fmt, ...) { va_list ap; va_start(ap, fmt); fprintf(stderr, "zl-btd: "); vfprintf(stderr, fmt, ap); fputc('\n', stderr); va_end(ap); }
static const char *mac(const uint8_t *a, char *b) { snprintf(b, 18, "%02x:%02x:%02x:%02x:%02x:%02x", a[5], a[4], a[3], a[2], a[1], a[0]); return b; }   /* bdaddr ulta (LE) */

static int mgmt_send(uint16_t op, uint16_t idx, const void *p, uint16_t len)
{
	uint8_t b[512]; if (len > sizeof b - 6) return -EINVAL;
	b[0] = (uint8_t)op; b[1] = (uint8_t)(op >> 8); b[2] = (uint8_t)idx; b[3] = (uint8_t)(idx >> 8); b[4] = (uint8_t)len; b[5] = (uint8_t)(len >> 8);
	if (len) memcpy(b + 6, p, len);
	return send(B.mgmt, b, (size_t)len + 6, 0) < 0 ? -errno : 0;
}
static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t le32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

/* jawab ka intezaar karte hue baaki events bhi sambhalo (ek hi socket) */
static void handle(const uint8_t *b, int n);
static int last_op, last_status, last_done; static uint8_t last_rp[512]; static int last_rl;
static int mgmt_call(uint16_t op, uint16_t idx, const void *p, uint16_t len, uint8_t *rp, int *rl)
{
	int e = mgmt_send(op, idx, p, len); if (e) return e;
	last_op = op; last_done = 0;
	uint64_t end = now_ms() + 3000;
	while (!last_done && now_ms() < end) {
		struct pollfd pf = { B.mgmt, POLLIN, 0 };
		if (poll(&pf, 1, 100) <= 0) continue;
		uint8_t buf[1024]; ssize_t r = recv(B.mgmt, buf, sizeof buf, 0);
		if (r >= 6) handle(buf, (int)r);
	}
	last_op = 0;
	if (!last_done) return -ETIMEDOUT;
	if (rp && rl) { memcpy(rp, last_rp, (size_t)last_rl); *rl = last_rl; }
	return last_status ? -EIO : 0;
}

static void read_info(void)
{
	uint8_t rp[512]; int rl = 0;
	if (mgmt_call(OP_INFO, B.idx, NULL, 0, rp, &rl) || rl < 6 + 1 + 2 + 4 + 4 + 3 + 249) return;
	memcpy(B.addr, rp, 6); B.supported = le32(rp + 9); B.settings = le32(rp + 13);
	memcpy(B.name, rp + 20, 248); B.name[248] = 0;
	char a[18]; zlog("hci%u: %s, naam \"%s\", %s", B.idx, mac(B.addr, a), B.name, (B.settings & S_POWERED) ? "on" : "off");
}
static void set_name(const char *nm)
{
	uint8_t p[249 + 11]; memset(p, 0, sizeof p);
	snprintf((char *)p, 249, "%s", nm); snprintf((char *)p + 249, 11, "%.10s", nm);
	if (!mgmt_call(OP_NAME, B.idx, p, sizeof p, NULL, NULL)) snprintf(B.name, sizeof B.name, "%s", nm);
}
static int set_mode(uint16_t op, int on, uint16_t timeout)
{
	uint8_t p[3] = { (uint8_t)!!on, (uint8_t)timeout, (uint8_t)(timeout >> 8) };
	uint8_t rp[16]; int rl = 0;
	int e = mgmt_call(op, B.idx, p, op == OP_DISCOVERABLE ? 3 : 1, rp, &rl);
	if (!e && rl >= 4) B.settings = le32(rp);
	return e;
}
static void adopt(uint16_t idx)
{
	B.have = 1; B.idx = idx; B.nd = 0; B.scanning = 0;
	read_info();
	if (B.want_name[0]) set_name(B.want_name);
	if (B.want_power) { set_mode(OP_CONNECTABLE, 1, 0); set_mode(OP_POWERED, 1, 0); }
}

static struct dev *dev_get(const uint8_t *a)
{
	for (int i = 0; i < B.nd; i++) if (!memcmp(B.d[i].addr, a, 6)) return &B.d[i];
	if (B.nd >= MAX_DEV) return NULL;
	struct dev *d = &B.d[B.nd++]; memset(d, 0, sizeof *d); memcpy(d->addr, a, 6); return d;
}

static void handle(const uint8_t *b, int n)
{
	uint16_t ev = le16(b), idx = le16(b + 2), len = le16(b + 4);
	const uint8_t *p = b + 6;
	if (6 + len > n) return;
	if (ev == EV_CMD_COMPLETE || ev == EV_CMD_STATUS) {
		if (len >= 3 && le16(p) == last_op) {
			last_status = p[2]; last_done = 1;
			last_rl = ev == EV_CMD_COMPLETE ? len - 3 : 0; if (last_rl > (int)sizeof last_rp) last_rl = sizeof last_rp;
			memcpy(last_rp, p + 3, (size_t)last_rl);
		}
		return;
	}
	if (ev == EV_INDEX_ADDED && !B.have) { zlog("hci%u: controller aaya", idx); adopt(idx); return; }
	if (!B.have || idx != B.idx) return;
	if (ev == EV_INDEX_REMOVED) { zlog("hci%u: controller gaya", idx); B.have = 0; B.settings = 0; B.nd = 0; B.scanning = 0; return; }
	if (ev == EV_NEW_SETTINGS && len >= 4) B.settings = le32(p);
	else if (ev == EV_NAME_CHANGED && len >= 248) { memcpy(B.name, p, 248); B.name[248] = 0; }
	else if (ev == EV_DISCOVERING && len >= 2) {
		B.scanning = p[1];
		if (!p[1]) zlog("scan khatam: %d devices", B.nd);
	} else if (ev == EV_DEVICE_FOUND && len >= 14) {
		const uint8_t *a = p; uint8_t type = p[6]; int8_t rssi = (int8_t)p[7]; uint32_t fl = le32(p + 8); uint16_t el = le16(p + 12);
		if (14 + el > len) return;
		struct dev *d = dev_get(a); if (!d) return;
		int fresh = !d->seen_ms; d->type = type; d->rssi = rssi; d->seen_ms = now_ms();
		for (int i = 0; i + 1 < el; ) {                    /* EIR: 0x09/0x08 naam, 0x0d class */
			int l = p[14 + i], t = p[15 + i];
			if (!l || i + 1 + l > el) break;
			if ((t == 0x09 || t == 0x08) && l - 1 < (int)sizeof d->name) { memcpy(d->name, p + 16 + i, (size_t)(l - 1)); d->name[l - 1] = 0; if (t == 0x09) B.names++; }
			if (t == 0x0d && l == 4) d->cls = (uint32_t)p[16 + i] | (uint32_t)p[17 + i] << 8 | (uint32_t)p[18 + i] << 16;
			i += 1 + l;
		}
		if (fresh) { B.found++; char ab[18]; zlog("device mila: %s (rssi %d)", mac(a, ab), rssi); }
		if (fl & 1) {                                       /* kernel pooch raha: naam pata hai? nahi to wo poochega */
			uint8_t c[8]; memcpy(c, a, 7); c[7] = d->name[0] ? 1 : 0;
			mgmt_send(OP_CONFIRM_NAME, B.idx, c, 8);
		}
	}
}

static int status_text(char *o, size_t cap)
{
	char a[18]; size_t w;
	if (!B.have) return snprintf(o, cap, "controller none\n");
	w = (size_t)snprintf(o, cap, "controller hci%u addr %s powered %d connectable %d discoverable %d bredr %d le %d scanning %d name %s devices %d scans %u found %u names %u\n",
		B.idx, mac(B.addr, a), !!(B.settings & S_POWERED), !!(B.settings & S_CONNECTABLE), !!(B.settings & S_DISCOVERABLE),
		!!(B.settings & S_BREDR), !!(B.settings & S_LE), B.scanning, B.name, B.nd, B.scans, B.found, B.names);
	for (int i = 0; i < B.nd && w < cap; i++)
		w += (size_t)snprintf(o + w, cap - w, "device %s rssi %d class %06x name %s\n", mac(B.d[i].addr, a), B.d[i].rssi, B.d[i].cls, B.d[i].name[0] ? B.d[i].name : "-");
	return (int)w;
}
static void write_status(void)
{
	char b[8192]; status_text(b, sizeof b);
	char tmp[256]; snprintf(tmp, sizeof tmp, "%s.tmp", B.status);
	FILE *f = fopen(tmp, "we"); if (!f) return; fputs(b, f); fclose(f); rename(tmp, B.status);
}

static void control(int c)
{
	char m[300], r[8192]; struct pollfd pf = { c, POLLIN, 0 };
	if (poll(&pf, 1, 200) <= 0) return;
	ssize_t l = recv(c, m, sizeof m - 1, 0); if (l <= 0) return; m[l] = 0;
	char verb[16] = ""; int off = 0; sscanf(m, "%15s %n", verb, &off);
	const char *arg = off ? m + off : "";
	struct ucred cr; socklen_t cl = sizeof cr;
	int root = !getsockopt(c, SOL_SOCKET, SO_PEERCRED, &cr, &cl) && cr.uid == 0;
	if (!strcmp(verb, "STATUS") || !strcmp(verb, "DEVICES")) status_text(r, sizeof r);
	else if (strcmp(verb, "POWER") && strcmp(verb, "NAME") && strcmp(verb, "DISCOVERABLE") && strcmp(verb, "SCAN") && strcmp(verb, "SCAN_STOP"))
		snprintf(r, sizeof r, "ERR why=bad (STATUS | DEVICES | POWER on|off | NAME x | DISCOVERABLE on|off | SCAN | SCAN_STOP)");
	else if (!root) snprintf(r, sizeof r, "ERR why=denied");
	else if (!B.have) snprintf(r, sizeof r, "ERR why=no_controller");
	else if (!strcmp(verb, "POWER")) {
		int on = !strcmp(arg, "on"); B.want_power = on;
		int e = on ? (set_mode(OP_CONNECTABLE, 1, 0), set_mode(OP_POWERED, 1, 0)) : set_mode(OP_POWERED, 0, 0);
		snprintf(r, sizeof r, e ? "ERR why=io" : "OK");
	} else if (!strcmp(verb, "NAME")) {
		if (!arg[0] || strlen(arg) > 248) snprintf(r, sizeof r, "ERR why=bad reason=naam");
		else { snprintf(B.want_name, sizeof B.want_name, "%s", arg); set_name(arg); snprintf(r, sizeof r, "OK"); }
	} else if (!strcmp(verb, "DISCOVERABLE")) {
		int on = !strcmp(arg, "on");
		int e = (B.settings & S_POWERED) ? set_mode(OP_DISCOVERABLE, on, 0) : -ENETDOWN;
		snprintf(r, sizeof r, e == -ENETDOWN ? "ERR why=powered_off" : e ? "ERR why=io" : "OK");
	} else if (!strcmp(verb, "SCAN")) {
		uint8_t t = DISC_BREDR;
		int e = (B.settings & S_POWERED) ? mgmt_call(OP_START_DISC, B.idx, &t, 1, NULL, NULL) : -ENETDOWN;
		if (!e) { B.scans++; B.scanning = 1; }
		snprintf(r, sizeof r, e == -ENETDOWN ? "ERR why=powered_off" : e ? "ERR why=io" : "OK");
	} else {
		uint8_t t = DISC_BREDR; int e = mgmt_call(OP_STOP_DISC, B.idx, &t, 1, NULL, NULL);
		snprintf(r, sizeof r, e ? "ERR why=not_scanning" : "OK");
	}
	send(c, r, strlen(r), MSG_NOSIGNAL);
}

int zl_bt_cmd(const char *sock, const char *cmd, char *out, size_t cap)
{
	if (cap) out[0] = 0;
	int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0); if (fd < 0) return -errno;
	struct sockaddr_un a = { .sun_family = AF_UNIX }; snprintf(a.sun_path, sizeof a.sun_path, "%s", sock ? sock : ZL_BT_SOCK);
	if (connect(fd, (struct sockaddr *)&a, sizeof a) || send(fd, cmd, strlen(cmd), MSG_NOSIGNAL) < 0) { int e = -errno; close(fd); return e; }
	struct pollfd pf = { fd, POLLIN, 0 };
	if (poll(&pf, 1, 5000) <= 0) { close(fd); return -ETIMEDOUT; }
	ssize_t n = recv(fd, out, cap ? cap - 1 : 0, 0); close(fd);
	if (n < 0) return -errno;
	out[n] = 0;
	if (!strncmp(out, "ERR", 3)) return strstr(out, "denied") ? -EPERM : strstr(out, "no_controller") ? -ENODEV : -EINVAL;
	return 0;
}

int zl_btd_main(int argc, char **argv)
{
	memset(&B, 0, sizeof B); B.sock = ZL_BT_SOCK; B.status = ZL_BT_STATUS; B.ctl = -1;
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--power")) B.want_power = 1;
		else if (i + 1 < argc && !strcmp(argv[i], "--name")) snprintf(B.want_name, sizeof B.want_name, "%s", argv[++i]);
		else if (i + 1 < argc && !strcmp(argv[i], "--sock")) B.sock = argv[++i];
		else if (i + 1 < argc && !strcmp(argv[i], "--status")) B.status = argv[++i];
		else { fprintf(stderr, "zl-btd [--power] [--name NAAM] [--sock P] [--status P]\n"); return 2; }
	}
	signal(SIGPIPE, SIG_IGN);
	struct sigaction sa = { .sa_handler = on_sig }; sigaction(SIGTERM, &sa, NULL); sigaction(SIGINT, &sa, NULL);
	B.mgmt = socket(AF_BT, SOCK_RAW | SOCK_CLOEXEC | SOCK_NONBLOCK, BTPROTO_HCI);
	struct sockaddr_hci ha = { AF_BT, HCI_DEV_NONE, HCI_CHANNEL_CONTROL };
	if (B.mgmt < 0 || bind(B.mgmt, (struct sockaddr *)&ha, sizeof ha)) { zlog("Bluetooth mgmt socket: %s (kernel mein CONFIG_BT?)", strerror(errno)); return 1; }
	struct sockaddr_un a = { .sun_family = AF_UNIX }; snprintf(a.sun_path, sizeof a.sun_path, "%s", B.sock);
	unlink(B.sock);
	B.ctl = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
	if (B.ctl < 0 || bind(B.ctl, (struct sockaddr *)&a, sizeof a) || listen(B.ctl, 8)) { zlog("%s: %s", B.sock, strerror(errno)); return 1; }
	chmod(B.sock, 0666);
	uint8_t rp[64]; int rl = 0;
	if (!mgmt_call(OP_INDEX_LIST, HCI_DEV_NONE, NULL, 0, rp, &rl) && rl >= 2 && le16(rp) > 0) adopt(le16(rp + 2));
	else zlog("abhi koi Bluetooth controller nahi, aane ka intezaar");
	write_status();
	zl_service_ready();
	int wd = zl_service_watchdog_ms(); uint64_t next = now_ms() + 500;
	while (!g_stop) {
		struct pollfd pf[2] = { { B.mgmt, POLLIN, 0 }, { B.ctl, POLLIN, 0 } };
		poll(pf, 2, 100);
		if (pf[0].revents & POLLIN) { uint8_t buf[1024]; ssize_t r; while ((r = recv(B.mgmt, buf, sizeof buf, 0)) >= 6) handle(buf, (int)r); }
		if (pf[1].revents & POLLIN) { int c; while ((c = accept4(B.ctl, NULL, NULL, SOCK_CLOEXEC)) >= 0) { control(c); close(c); } }
		if (wd) zl_service_alive();
		if (now_ms() >= next) { write_status(); next = now_ms() + 500; }
	}
	close(B.ctl); unlink(B.sock); unlink(B.status); close(B.mgmt);
	zlog("band");
	return 0;
}
