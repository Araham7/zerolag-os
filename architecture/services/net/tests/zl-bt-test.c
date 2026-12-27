/* zl-bt-test: zl-btd ka test, nakli Bluetooth controller (/dev/vhci, test kernel ka CONFIG_BT_HCIVHCI)
 * pe. Test khud controller ka "firmware" hai: kernel ke HCI commands ka jawab deta hai, aur scan
 * (Inquiry) pe do nakli devices (zl-headset, zl-watch) dikhata hai. Root chahiye.
 * "require": /dev/vhci na ho to FAIL (QEMU), warna SKIP (PC). Exit code = FAIL ki ginti.
 */
#define _GNU_SOURCE
#pragma GCC diagnostic ignored "-Wunused-result"
#include "zl_bt.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static const char *SOCK = "/tmp/zl-bt.sock", *ST = "/tmp/zl-bt.status";
static int fails; static pid_t btd;
#define CHECK(c, ...) do { if (!(c)) { printf("    FAIL: " __VA_ARGS__); printf("  (line %d)\n", __LINE__); return 1; } } while (0)
static void result(const char *name, int bad) { printf("%s %s\n", bad ? "FAIL" : "PASS", name); fails += bad; fflush(stdout); }
static void msleep(int ms) { struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L }; nanosleep(&ts, NULL); }

/* ================= nakli controller (vhci) ================= */
static int vfd = -1; static pthread_t vth; static volatile int vstop; static uint64_t inq_done_at, inq_res_at[2];
static uint64_t mono_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000 + (uint64_t)t.tv_nsec / 1000000; }
static struct { unsigned cmds, inquiries, names_req, resets, unknown; uint8_t scan_enable; char local_name[249]; uint16_t last_unknown; } V;
static const uint8_t ADDR[6] = { 0x01, 0x00, 0x00, 0x4c, 0x5a, 0x00 };          /* 00:5a:4c:00:00:01 (ulta) */
static const struct { uint8_t a[6]; const char *name; uint8_t cls[3]; } DEVS[2] = {
	{ { 0x11, 0x00, 0x00, 0x4c, 0x5a, 0x00 }, "zl-headset", { 0x04, 0x04, 0x24 } },   /* audio: headset */
	{ { 0x22, 0x00, 0x00, 0x4c, 0x5a, 0x00 }, "zl-watch", { 0x04, 0x07, 0x00 } },     /* wearable: watch */
};
static void ev(uint8_t code, const void *p, int len) { uint8_t b[260]; b[0] = 0x04; b[1] = code; b[2] = (uint8_t)len; memcpy(b + 3, p, (size_t)len); write(vfd, b, (size_t)len + 3); }
static void cc(uint16_t op, const void *rp, int len)                /* Command Complete: ncmd, opcode, status + params */
{
	uint8_t b[256]; b[0] = 1; b[1] = (uint8_t)op; b[2] = (uint8_t)(op >> 8);
	if (len > 252) len = 252;
	memcpy(b + 3, rp, (size_t)len); ev(0x0e, b, len + 3);
}
static void cs(uint16_t op, uint8_t status) { uint8_t b[4] = { status, 1, (uint8_t)op, (uint8_t)(op >> 8) }; ev(0x0f, b, 4); }
static void command(uint16_t op, const uint8_t *p, int plen)
{
	uint8_t r[252]; memset(r, 0, sizeof r);           /* r[0] = status 0 */
	V.cmds++;
	switch (op) {
	case 0x0c03: V.resets++; cc(op, r, 1); return;                                       /* Reset */
	case 0x1001: r[1] = 0x06; r[4] = 0x06; r[5] = 0xf1; r[6] = 0x05; cc(op, r, 9); return;   /* Local Version: 4.0, Linux Foundation */
	case 0x1002: cc(op, r, 65); return;                                                  /* Supported Commands: koi optional nahi */
	case 0x1003: cc(op, r, 9); return;                                                   /* Features: sirf basic BR/EDR */
	case 0x1009: memcpy(r + 1, ADDR, 6); cc(op, r, 7); return;                           /* BD_ADDR */
	case 0x1005: r[1] = 0xfd; r[2] = 0x03; r[3] = 64; r[4] = 8; r[6] = 8; cc(op, r, 8); return;   /* Buffer Size: ACL 1021 x 8 */
	case 0x0c23: cc(op, r, 4); return;                                                   /* Class of Device */
	case 0x0c14: memcpy(r + 1, V.local_name[0] ? V.local_name : "zl-vhci", strlen(V.local_name[0] ? V.local_name : "zl-vhci")); cc(op, r, 249); return;
	case 0x0c25: r[1] = 0x60; cc(op, r, 3); return;                                      /* Voice Setting */
	case 0x0c38: r[1] = 1; cc(op, r, 2); return;                                         /* Num IAC */
	case 0x0c39: r[1] = 1; r[2] = 0x33; r[3] = 0x8b; r[4] = 0x9e; cc(op, r, 5); return;  /* IAC LAP: GIAC */
	case 0x0c13: if (plen >= 1) { memcpy(V.local_name, p, plen < 248 ? (size_t)plen : 248); V.local_name[248] = 0; } cc(op, r, 1); return;
	case 0x0c1a: if (plen >= 1) V.scan_enable = p[0]; cc(op, r, 1); return;              /* Write Scan Enable */
	case 0x0c19: r[1] = V.scan_enable; cc(op, r, 2); return;
	case 0x0401: {                                                                          /* Inquiry */
		V.inquiries++; cs(op, 0);
		/* asli controller jaisa: devices thodi der mein milte hain (kernel tab tak scan "chalu" maan leta), phir Complete */
		uint64_t t = mono_ms(); inq_res_at[0] = t + 150; inq_res_at[1] = t + 300; inq_done_at = t + 800;
		return;
	}
	case 0x0402: cc(op, r, 1); return;                                                   /* Inquiry Cancel */
	case 0x0419: {                                                                          /* Remote Name Request */
		V.names_req++; cs(op, 0);
		uint8_t e[255]; memset(e, 0, sizeof e); memcpy(e + 1, p, 6);
		for (int i = 0; i < 2; i++) if (!memcmp(p, DEVS[i].a, 6)) snprintf((char *)e + 7, 248, "%s", DEVS[i].name);
		ev(0x07, e, 255);
		return;
	}
	case 0x041a: memcpy(r + 1, p, 6); cc(op, r, 7); return;                              /* Remote Name Cancel */
	default: V.unknown++; V.last_unknown = op; cc(op, r, 252); return;                  /* baaki: OK, khali jawab */
	}
}
static void *vhci_run(void *a)
{
	(void)a; uint8_t b[1100];
	while (!vstop) {
		struct pollfd pf = { vfd, POLLIN, 0 };
		int pr = poll(&pf, 1, 50);
		for (int i = 0; i < 2; i++) if (inq_res_at[i] && mono_ms() >= inq_res_at[i]) {
			inq_res_at[i] = 0;
			uint8_t e[15] = { 1 }; memcpy(e + 1, DEVS[i].a, 6); e[7] = 1; memcpy(e + 10, DEVS[i].cls, 3); e[13] = 0x00; e[14] = 0x80;
			ev(0x02, e, 15);                                                                /* Inquiry Result */
		}
		if (inq_done_at && mono_ms() >= inq_done_at) { inq_done_at = 0; uint8_t done = 0; ev(0x01, &done, 1); }   /* Inquiry Complete */
		if (pr <= 0) continue;
		ssize_t n = read(vfd, b, sizeof b);
		if (n <= 0) break;
		if (b[0] == 0x01 && n >= 4) command((uint16_t)(b[1] | b[2] << 8), b + 4, b[3]);
	}
	return NULL;
}
static int vhci_up(void)
{
	memset(&V, 0, sizeof V);
	vfd = open("/dev/vhci", O_RDWR | O_CLOEXEC);
	if (vfd < 0) return -errno;
	uint8_t c[2] = { 0xff, 0x00 }; if (write(vfd, c, 2) != 2) return -errno;   /* naya primary controller */
	uint8_t r[8]; struct pollfd pf = { vfd, POLLIN, 0 };
	if (poll(&pf, 1, 2000) <= 0 || read(vfd, r, sizeof r) < 4 || r[0] != 0xff) return -EIO;
	vstop = 0; pthread_create(&vth, NULL, vhci_run, NULL);
	return r[2] | r[3] << 8;                         /* hciN */
}
static void vhci_down(void) { vstop = 1; pthread_join(vth, NULL); close(vfd); vfd = -1; }

/* ================= zl-btd ================= */
static int stop(pid_t *p, int sig) { if (!*p) return -1; kill(*p, sig); int st; waitpid(*p, &st, 0); *p = 0; return WIFEXITED(st) ? WEXITSTATUS(st) : -1; }
static int has(const char *s) { char b[8192]; return !zl_bt_cmd(SOCK, "STATUS", b, sizeof b) && strstr(b, s); }
static int wait_for(const char *s, int ms) { for (int i = 0; i < ms / 50; i++) { if (has(s)) return 1; msleep(50); } return 0; }
static void first_line(char *o, size_t cap) { char b[8192] = ""; zl_bt_cmd(SOCK, "STATUS", b, sizeof b); char *e = strchr(b, '\n'); size_t l = e ? (size_t)(e - b) : strlen(b); if (l >= cap) l = cap - 1; memcpy(o, b, l); o[l] = 0; }

static int t_none(void)
{
	int ok = wait_for("controller none", 2000);
	printf("    controller nahi: \"controller none\" %s\n", ok ? "haan" : "nahi");
	CHECK(ok, "none\n");
	return 0;
}
static int t_appear(int idx)
{
	char key[64]; snprintf(key, sizeof key, "controller hci%d addr 00:5a:4c:00:00:01", idx);
	int ok = wait_for(key, 8000);
	char l[512]; first_line(l, sizeof l);
	printf("    nakli controller hci%d: %s\n    kernel ke %u HCI commands ka jawab diya (anjaan %u)\n", idx, l, V.cmds, V.unknown);
	CHECK(ok, "controller nahi dikha\n");
	return 0;
}
static int t_power(void)
{
	char r[256]; int e = zl_bt_cmd(SOCK, "POWER on", r, sizeof r);
	int ok = wait_for("powered 1", 8000);
	printf("    POWER on: %s, powered %s, connectable %s, page scan (controller pe) %s\n", e ? r : "OK", ok ? "1" : "0", has("connectable 1") ? "1" : "0",
	       V.scan_enable & 2 ? "on" : "off");
	CHECK(!e && ok && has("connectable 1") && (V.scan_enable & 2), "power\n");
	return 0;
}
static int t_name(void)
{
	char r[256]; int e = zl_bt_cmd(SOCK, "NAME ZeroLag phone", r, sizeof r);
	int ok = 0; for (int i = 0; i < 40 && !ok; i++) { ok = !strcmp(V.local_name, "ZeroLag phone"); msleep(50); }
	printf("    NAME: %s; controller ne naam likha: \"%s\"; halat mein %s\n", e ? r : "OK", V.local_name, has("name ZeroLag phone") ? "haan" : "nahi");
	CHECK(!e && ok && has("name ZeroLag phone"), "name\n");
	return 0;
}
static int t_discoverable(void)
{
	char r[256]; int e = zl_bt_cmd(SOCK, "DISCOVERABLE on", r, sizeof r);
	int ok = 0; for (int i = 0; i < 60 && !ok; i++) { ok = (V.scan_enable & 3) == 3 && has("discoverable 1"); msleep(50); }
	printf("    DISCOVERABLE on: %s; inquiry + page scan %s\n", e ? r : "OK", ok ? "on" : "off");
	CHECK(!e && ok, "discoverable\n");
	return 0;
}
static int t_scan(void)
{
	char r[8192]; int e = zl_bt_cmd(SOCK, "SCAN", r, sizeof r);
	int ok = wait_for("name zl-watch", 15000) && wait_for("name zl-headset", 3000) && wait_for("scanning 0", 15000);
	zl_bt_cmd(SOCK, "DEVICES", r, sizeof r);
	char *d = strstr(r, "device ");
	char l[512]; first_line(l, sizeof l);
	printf("    SCAN: %s; controller ne %u inquiry, %u naam poochhe\n    %s\n%s", e ? "?" : "OK", V.inquiries, V.names_req, l, d ? d : "    (koi device nahi)\n");
	CHECK(!e && ok && V.inquiries >= 1 && has("devices 2") && has("class 240404"), "scan\n");
	return 0;
}
static int t_perm(void)
{
	pid_t p = fork();
	if (!p) { if (setuid(5555)) _exit(99); char r[8192]; int a = zl_bt_cmd(SOCK, "STATUS", r, sizeof r), b = zl_bt_cmd(SOCK, "POWER off", r, sizeof r); _exit(a == 0 && b == -EPERM ? 0 : 1); }
	int st; waitpid(p, &st, 0);
	printf("    uid 5555: STATUS OK aur POWER mana: %s\n", WIFEXITED(st) && !WEXITSTATUS(st) ? "haan" : "nahi");
	CHECK(WIFEXITED(st) && !WEXITSTATUS(st), "perm\n");
	return 0;
}
static int t_off(void)
{
	char r[256]; int e = zl_bt_cmd(SOCK, "POWER off", r, sizeof r);
	int ok = wait_for("powered 0", 8000);
	char r2[256]; int e2 = zl_bt_cmd(SOCK, "SCAN", r2, sizeof r2);
	printf("    POWER off: %s, powered 0 %s; band pe SCAN: %s\n", e ? r : "OK", ok ? "haan" : "nahi", e2 ? r2 : "?");
	CHECK(!e && ok && e2 && strstr(r2, "powered_off"), "off\n");
	return 0;
}
static int t_gone(void)
{
	vhci_down();
	int gone = wait_for("controller none", 5000);
	int idx = vhci_up();
	char key[48]; snprintf(key, sizeof key, "controller hci%d", idx);
	int back = idx >= 0 && wait_for(key, 8000) && wait_for("powered 1", 8000) && wait_for("name ZeroLag phone", 3000);
	printf("    controller hata: zl-btd \"none\" %s; naya controller hci%d: wapas, aur zl-btd ne apne aap power + naam lagaya %s\n", gone ? "haan" : "nahi", idx, back ? "haan" : "nahi");
	CHECK(gone && back, "gone\n");
	return 0;
}
static int t_term(void)
{
	int ex = stop(&btd, SIGTERM);
	printf("    SIGTERM: exit %d, socket hata %s\n", ex, access(SOCK, F_OK) ? "haan" : "nahi");
	CHECK(ex == 0 && access(SOCK, F_OK), "term\n");
	return 0;
}

int main(int argc, char **argv)
{
	setvbuf(stdout, NULL, _IOLBF, 0); signal(SIGPIPE, SIG_IGN);
	int require = argc > 1 && !strcmp(argv[1], "require");
	if (geteuid() || access("/dev/vhci", R_OK | W_OK)) {
		printf("SKIP 1-10: /dev/vhci nahi: test kernel (CONFIG_BT_HCIVHCI) aur root chahiye\n");
		if (require) fails++;
		printf("%s: %d fail\n", fails ? "FAIL" : "PASS", fails); return fails;
	}
	unlink(ST);
	if (!(btd = fork())) { char *av[] = { "zl-btd", "--sock", (char *)SOCK, "--status", (char *)ST, NULL }; _exit(zl_btd_main(5, av)); }
	for (int i = 0; i < 300 && access(ST, F_OK); i++) msleep(10);
	result("1 controller nahi: none, intezaar", t_none());
	int idx = vhci_up();
	if (idx < 0) { printf("    vhci: %s\n", strerror(-idx)); fails++; }
	result("2 nakli controller aaya: pata, naam", t_appear(idx));
	result("3 POWER on: powered, connectable", t_power());
	result("4 NAME: controller tak naam", t_name());
	result("5 DISCOVERABLE: inquiry + page scan", t_discoverable());
	result("6 SCAN: do devices, unke naam aur class", t_scan());
	result("7 ijazat: STATUS sab, badlaav sirf root", t_perm());
	result("8 POWER off: band, band pe SCAN mana", t_off());
	zl_bt_cmd(SOCK, "POWER on", (char[256]){0}, 256);
	result("9 controller gaya aur aaya: power + naam khud wapas", t_gone());
	result("10 SIGTERM", t_term());
	if (vfd >= 0) vhci_down();
	printf("%s: %d fail\n", fails ? "FAIL" : "PASS", fails);
	return fails;
}
