/* zl_capd.c: zl-capd daemon: ijazat (capability) tokens banata, pehchanta aur waapas leta hai.
 *
 *   zl-capd [--config /etc/zl/caps.conf] [--app-sock PATH] [--verify-sock PATH]
 *           [--verify-mode 0600] [--status /run/zl/caps]
 *
 * Config (har line ek niyam, # comment):
 *   grant uid=1000 node=/hw/mic verbs=read,stream max_rate=48000 expires_s=0
 *   grant uid=1000 node=/hw/sensors/<*> max_rate=200     # aakhir mein "/" + "*" = is folder ke andar sab
 *   verifier uid=0                                         # kaun broker token check kar sakta hai
 * "grant" matlab user ne haan bola. Bina grant ke koi token nahi.
 *
 * Token = socketpair ka ek end (app ka). Pehchaan = fstat (st_dev, st_ino), jo app bana nahi sakti.
 * App ke saare copies band hue (app mari) to hamare end pe EOF: token khatam.
 */
#define _GNU_SOURCE
#include "zl_cap.h"
#include "zl_ring_proto.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>

#define MAX_GRANTS 64
#define MAX_TOKENS 256
#define MAX_CONNS  64
#define MAX_VERIFIER_UIDS 8

struct grant { int used; uid_t uid; char node[ZL_NAME_MAX + 1]; uint32_t verbs, max_rate, expires_s; };
struct token {
	int used, revoked;
	uint64_t id;
	uid_t uid;
	char node[ZL_NAME_MAX + 1];
	uint32_t verbs, max_rate;
	uint64_t expires_ns;            /* 0 = kabhi nahi */
	dev_t dev; ino_t ino;
	int my_end;                     /* socketpair ka hamara end: EOF = app ne token chhoda */
};
struct conn { int fd, verifier; uid_t uid; uint64_t t_ms; };

static struct grant grants[MAX_GRANTS];
static struct token tokens[MAX_TOKENS];
static struct conn conns[MAX_CONNS];
static uid_t verifier_uids[MAX_VERIFIER_UIDS]; static int n_verifier_uids;
static uint64_t next_id = 1;
static const char *status_path = "/run/zl/caps";

static uint64_t now_ns(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec; }
static void logm(const char *fmt, ...)
{
	va_list ap; va_start(ap, fmt);
	fprintf(stderr, "zl-capd: "); vfprintf(stderr, fmt, ap); fputc('\n', stderr);
	va_end(ap);
}

static uint32_t parse_verbs(const char *v)
{
	uint32_t r = 0;
	char buf[64]; snprintf(buf, sizeof buf, "%s", v);
	for (char *sv, *t = strtok_r(buf, ",", &sv); t; t = strtok_r(NULL, ",", &sv)) {
		if (!strcmp(t, "read")) r |= ZL_CAP_READ; else if (!strcmp(t, "stream")) r |= ZL_CAP_STREAM;
		else if (!strcmp(t, "write")) r |= ZL_CAP_WRITE; else if (!strcmp(t, "config")) r |= ZL_CAP_CONFIG;
		else return 0;
	}
	return r;
}

static int load_config(const char *path)
{
	FILE *f = fopen(path, "re");
	if (!f) { logm("config %s nahi: koi grant nahi, sirf uid 0 verifier", path); verifier_uids[n_verifier_uids++] = 0; return 0; }
	char line[256]; int ln = 0, ng = 0, bad = 0;
	while (fgets(line, sizeof line, f)) {
		ln++;
		char *h = strchr(line, '#'); if (h) *h = 0;
		char *w[8]; int nw = 0;
		for (char *sv, *t = strtok_r(line, " \t\r\n", &sv); t && nw < 8; t = strtok_r(NULL, " \t\r\n", &sv)) w[nw++] = t;
		if (!nw) continue;
		if (!strcmp(w[0], "verifier")) {
			if (nw == 2 && !strncmp(w[1], "uid=", 4) && n_verifier_uids < MAX_VERIFIER_UIDS) verifier_uids[n_verifier_uids++] = (uid_t)atoi(w[1] + 4);
			else bad++;
			continue;
		}
		if (strcmp(w[0], "grant") || ng >= MAX_GRANTS) { bad++; continue; }
		struct grant g = { .used = 1, .uid = (uid_t)-1, .verbs = ZL_CAP_READ | ZL_CAP_STREAM };
		int ok = 1;
		for (int i = 1; i < nw; i++) {
			char *eq = strchr(w[i], '='); if (!eq) { ok = 0; break; }
			*eq = 0; const char *k = w[i], *v = eq + 1;
			if (!strcmp(k, "uid")) g.uid = (uid_t)atoi(v);
			else if (!strcmp(k, "node") && v[0] == '/' && strlen(v) <= ZL_NAME_MAX) snprintf(g.node, sizeof g.node, "%s", v);
			else if (!strcmp(k, "verbs")) { g.verbs = parse_verbs(v); if (!g.verbs) ok = 0; }
			else if (!strcmp(k, "max_rate")) g.max_rate = (uint32_t)atoi(v);
			else if (!strcmp(k, "expires_s")) g.expires_s = (uint32_t)atoi(v);
			else ok = 0;
		}
		if (!ok || g.uid == (uid_t)-1 || !g.node[0]) { logm("%s:%d: galat grant, chhoda", path, ln); bad++; continue; }
		grants[ng++] = g;
	}
	fclose(f);
	if (!n_verifier_uids) verifier_uids[n_verifier_uids++] = 0;
	logm("config: %d grant, %d verifier uid, %d galat line", ng, n_verifier_uids, bad);
	return 0;
}

// node pattern: exact, ya "/x/" + "*" = "/x/" ke andar sab
static int node_match(const char *pat, const char *node)
{
	size_t l = strlen(pat);
	if (l >= 2 && pat[l - 1] == '*' && pat[l - 2] == '/') return !strncmp(pat, node, l - 1) && node[l - 1];
	return !strcmp(pat, node);
}

static void write_status(void)
{
	char tmp[256]; snprintf(tmp, sizeof tmp, "%s.tmp", status_path);
	FILE *f = fopen(tmp, "we");
	if (!f) return;
	fprintf(f, "%-6s %-6s %-24s %-8s %-10s %s\n", "TOKEN", "UID", "NODE", "MAX_RATE", "EXPIRES_MS", "STATE");
	uint64_t now = now_ns();
	for (int i = 0; i < MAX_TOKENS; i++) {
		struct token *t = &tokens[i];
		if (!t->used) continue;
		long ex = t->expires_ns ? (long)((t->expires_ns > now ? t->expires_ns - now : 0) / 1000000) : 0;
		fprintf(f, "%-6llu %-6u %-24s %-8u %-10ld %s\n", (unsigned long long)t->id, (unsigned)t->uid, t->node, t->max_rate, ex,
		        t->revoked ? "revoked" : "ok");
	}
	fclose(f);
	rename(tmp, status_path);
}

static void drop_token(struct token *t) { if (t->my_end >= 0) close(t->my_end); memset(t, 0, sizeof *t); t->my_end = -1; }

static int send_msg(int fd, struct zl_msg_builder *b, const int *fds, int nfds)
{
	long n = zl_mb_finish(b);
	return n < 0 ? (int)n : zl_msg_send(fd, b->buf, (size_t)n, fds, nfds, 1);
}

static int send_err(int fd, uint32_t req, int code, const char *fmt, ...)
{
	char r[ZL_REASON_MAX + 1]; va_list ap; va_start(ap, fmt); vsnprintf(r, sizeof r, fmt, ap); va_end(ap);
	struct zl_msg_builder b;
	zl_mb_init(&b, ZL_MSG_ERROR, req, 0);
	zl_mb_u32(&b, ZL_T_CODE, (uint32_t)code);
	if (r[0]) zl_mb_str(&b, ZL_T_REASON, r);
	return send_msg(fd, &b, NULL, 0);
}

/* har verifier ko revoke event */
static void broadcast_revoke(uid_t uid, const char *node)
{
	for (int i = 0; i < MAX_CONNS; i++) {
		if (conns[i].fd < 0 || !conns[i].verifier) continue;
		struct zl_msg_builder b;
		zl_mb_init(&b, ZL_MSG_CAP_REVOKE, 0, 0);
		zl_mb_u32(&b, ZL_T_UID, (uint32_t)uid);
		if (node && node[0]) zl_mb_str(&b, ZL_T_NODE, node);
		if (send_msg(conns[i].fd, &b, NULL, 0)) { close(conns[i].fd); conns[i].fd = -1; }
	}
}

static void on_request(struct conn *c, const struct zl_msg *m)
{
	if (!ZL_HAS(m, ZL_T_NODE)) { send_err(c->fd, m->req_id, EINVAL, "NODE chahiye"); return; }
	uint32_t verbs = ZL_HAS(m, ZL_T_VERBS) && m->verbs ? m->verbs : (ZL_CAP_READ | ZL_CAP_STREAM);
	struct grant *g = NULL;
	for (int i = 0; i < MAX_GRANTS; i++)
		if (grants[i].used && grants[i].uid == c->uid && node_match(grants[i].node, m->node) && (verbs & ~grants[i].verbs) == 0) { g = &grants[i]; break; }
	if (!g) { logm("uid %u: %s mana (grant nahi)", (unsigned)c->uid, m->node);
		send_err(c->fd, m->req_id, EPERM, "uid %u ko %s ki ijazat nahi (user ne haan nahi bola)", (unsigned)c->uid, m->node); return; }
	uint32_t rate = m->rate_hz ? m->rate_hz : g->max_rate;
	if (g->max_rate && rate > g->max_rate) { send_err(c->fd, m->req_id, ERANGE, "%s: zyada se zyada %u Hz", m->node, g->max_rate); return; }
	struct token *t = NULL;
	for (int i = 0; i < MAX_TOKENS; i++) if (!tokens[i].used) { t = &tokens[i]; break; }
	if (!t) { send_err(c->fd, m->req_id, ENOSPC, "tokens bhar gaye"); return; }
	int sp[2];
	if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sp)) { send_err(c->fd, m->req_id, errno, "socketpair"); return; }
	struct stat st;
	if (fstat(sp[1], &st)) { close(sp[0]); close(sp[1]); send_err(c->fd, m->req_id, errno, "fstat"); return; }
	memset(t, 0, sizeof *t);
	t->used = 1; t->id = next_id++; t->uid = c->uid; t->verbs = verbs; t->max_rate = rate;
	snprintf(t->node, sizeof t->node, "%s", m->node);
	t->expires_ns = g->expires_s ? now_ns() + (uint64_t)g->expires_s * 1000000000ull : 0;
	t->dev = st.st_dev; t->ino = st.st_ino; t->my_end = sp[0];
	struct zl_msg_builder b;
	zl_mb_init(&b, ZL_MSG_CAP_GRANT, m->req_id, 1);
	zl_mb_u64(&b, ZL_T_TOKEN_ID, t->id);
	zl_mb_str(&b, ZL_T_NODE, t->node);
	zl_mb_u32(&b, ZL_T_VERBS, verbs);
	zl_mb_u32(&b, ZL_T_RATE_HZ, rate);
	zl_mb_u32(&b, ZL_T_EXPIRES_MS, g->expires_s * 1000u);
	int e = send_msg(c->fd, &b, &sp[1], 1);
	close(sp[1]);                                       /* app ka end ab sirf app ke paas */
	if (e) { drop_token(t); return; }
	logm("token %llu: uid %u, %s, %u Hz%s", (unsigned long long)t->id, (unsigned)t->uid, t->node, rate, g->expires_s ? ", muddat wala" : "");
	write_status();
}

static void on_verify(struct conn *c, const struct zl_msg *m, int tfd)
{
	struct stat st;
	struct token *t = NULL;
	if (tfd >= 0 && !fstat(tfd, &st) && S_ISSOCK(st.st_mode))
		for (int i = 0; i < MAX_TOKENS; i++)
			if (tokens[i].used && tokens[i].dev == st.st_dev && tokens[i].ino == st.st_ino) { t = &tokens[i]; break; }
	uint32_t rq = m->req_id;
	if (!t) { send_err(c->fd, rq, EPERM, "token pehchana nahi (nakli ya khatam)"); return; }
	if (t->expires_ns && now_ns() >= t->expires_ns) { send_err(c->fd, rq, EKEYEXPIRED, "token ki muddat khatam"); return; }
	if (t->revoked) { send_err(c->fd, rq, EKEYREVOKED, "token waapas liya gaya"); return; }
	if (!ZL_HAS(m, ZL_T_UID) || m->uid != t->uid) { send_err(c->fd, rq, EPERM, "token kisi aur app (uid %u) ka hai", (unsigned)t->uid); return; }
	if (!ZL_HAS(m, ZL_T_NODE) || strcmp(m->node, t->node)) { send_err(c->fd, rq, EPERM, "token %s ka hai, %s ka nahi", t->node, m->node); return; }
	if (m->verbs & ~t->verbs) { send_err(c->fd, rq, EPERM, "token ye kaam nahi deta"); return; }
	if (t->max_rate && m->rate_hz > t->max_rate) { send_err(c->fd, rq, ERANGE, "token %u Hz tak", t->max_rate); return; }
	uint64_t now = now_ns();
	struct zl_msg_builder b;
	zl_mb_init(&b, ZL_MSG_CAP_OK, rq, 0);
	zl_mb_u64(&b, ZL_T_TOKEN_ID, t->id);
	zl_mb_u32(&b, ZL_T_VERBS, t->verbs);
	zl_mb_u32(&b, ZL_T_RATE_HZ, t->max_rate);
	zl_mb_u32(&b, ZL_T_EXPIRES_MS, t->expires_ns ? (uint32_t)((t->expires_ns - now) / 1000000) : 0);
	send_msg(c->fd, &b, NULL, 0);
}

static void on_revoke(struct conn *c, const struct zl_msg *m)
{
	if (c->uid != 0) { send_err(c->fd, m->req_id, EPERM, "revoke sirf root"); return; }
	if (!ZL_HAS(m, ZL_T_UID)) { send_err(c->fd, m->req_id, EINVAL, "UID chahiye"); return; }
	const char *node = ZL_HAS(m, ZL_T_NODE) ? m->node : "";
	int n = 0;
	for (int i = 0; i < MAX_GRANTS; i++)                /* naye tokens bhi na milein */
		if (grants[i].used && grants[i].uid == m->uid && (!node[0] || node_match(grants[i].node, node) || !strcmp(grants[i].node, node)))
			grants[i].used = 0;
	for (int i = 0; i < MAX_TOKENS; i++)
		if (tokens[i].used && !tokens[i].revoked && tokens[i].uid == m->uid && (!node[0] || !strcmp(tokens[i].node, node))) {
			tokens[i].revoked = 1; n++;
		}
	logm("revoke: uid %u %s: %d token", (unsigned)m->uid, node[0] ? node : "(sab)", n);
	broadcast_revoke(m->uid, node);
	struct zl_msg_builder b;
	zl_mb_init(&b, ZL_MSG_CAP_REVOKE_ACK, m->req_id, 0);
	zl_mb_u32(&b, ZL_T_CODE, (uint32_t)n);
	send_msg(c->fd, &b, NULL, 0);
	write_status();
}

static void on_conn(struct conn *c)
{
	uint8_t buf[ZL_MSG_MAX]; int fds[ZL_MSG_MAX_FDS], nf = 0;
	int r = zl_msg_recv(c->fd, buf, sizeof buf, fds, &nf);
	if (r == -EAGAIN) return;
	if (r <= 0) { close(c->fd); c->fd = -1; return; }
	struct zl_msg m;
	int e = zl_msg_parse(buf, (size_t)r, &m);
	if (!e && (int)m.n_fds != nf) e = -EBADMSG;
	int tfd = -1;
	if (!e && m.type == ZL_MSG_CAP_VERIFY && nf == 1) { tfd = fds[0]; nf = 0; }
	for (int i = 0; i < nf; i++) close(fds[i]);
	if (e) { send_err(c->fd, 0, -e, "kharab message"); close(c->fd); c->fd = -1; if (tfd >= 0) close(tfd); return; }
	switch (m.type) {
	case ZL_MSG_CAP_REQ: if (c->verifier) send_err(c->fd, m.req_id, EPROTO, "verify socket pe token nahi milta"); else on_request(c, &m); break;
	case ZL_MSG_CAP_VERIFY: if (!c->verifier) send_err(c->fd, m.req_id, EPERM, "sirf broker check kar sakta hai"); else on_verify(c, &m, tfd); break;
	case ZL_MSG_CAP_REVOKE: if (!c->verifier) send_err(c->fd, m.req_id, EPERM, "sirf verify socket se"); else on_revoke(c, &m); break;
	default: send_err(c->fd, m.req_id, EPROTO, "%s yahan nahi", zl_msg_type_name(m.type)); break;
	}
	if (tfd >= 0) close(tfd);
}

static int listen_on(const char *path, mode_t mode)
{
	int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	snprintf(a.sun_path, sizeof a.sun_path, "%s", path);
	unlink(path);
	if (fd < 0 || bind(fd, (struct sockaddr *)&a, sizeof a) || chmod(path, mode) || listen(fd, 32)) {
		logm("%s: %s", path, strerror(errno)); return -1;
	}
	return fd;
}

static void on_accept(int lfd, int verifier)
{
	for (;;) {
		int fd = accept4(lfd, NULL, NULL, SOCK_CLOEXEC | SOCK_NONBLOCK);
		if (fd < 0) return;
		struct ucred uc; socklen_t l = sizeof uc;
		int slot = -1;
		for (int i = 0; i < MAX_CONNS; i++) if (conns[i].fd < 0) { slot = i; break; }
		if (slot < 0 || getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &uc, &l)) { close(fd); continue; }
		if (verifier) {
			int ok = 0;
			for (int i = 0; i < n_verifier_uids; i++) if (verifier_uids[i] == uc.uid) ok = 1;
			if (!ok) { logm("verify socket: uid %u mana", (unsigned)uc.uid); close(fd); continue; }
		}
		conns[slot] = (struct conn){ fd, verifier, uc.uid, now_ns() / 1000000 };
	}
}

int zl_capd_main(int argc, char **argv)
{
	const char *cfg = "/etc/zl/caps.conf", *app = ZL_CAP_APP_SOCK, *ver = ZL_CAP_VERIFY_SOCK;
	mode_t vmode = 0600;
	for (int i = 1; i + 1 < argc; i += 2) {
		if (!strcmp(argv[i], "--config")) cfg = argv[i + 1];
		else if (!strcmp(argv[i], "--app-sock")) app = argv[i + 1];
		else if (!strcmp(argv[i], "--verify-sock")) ver = argv[i + 1];
		else if (!strcmp(argv[i], "--verify-mode")) vmode = (mode_t)strtol(argv[i + 1], NULL, 8);
		else if (!strcmp(argv[i], "--status")) status_path = argv[i + 1];
		else { fprintf(stderr, "zl-capd: anjaan option %s\n", argv[i]); return 2; }
	}
	signal(SIGPIPE, SIG_IGN);
	for (int i = 0; i < MAX_CONNS; i++) conns[i].fd = -1;
	for (int i = 0; i < MAX_TOKENS; i++) tokens[i].my_end = -1;
	load_config(cfg);
	int la = listen_on(app, 0666), lv = listen_on(ver, vmode);
	if (la < 0 || lv < 0) return 1;
	logm("chalu: apps %s, brokers %s", app, ver);
	write_status();
	struct pollfd pf[2 + MAX_CONNS + MAX_TOKENS];
	int who[2 + MAX_CONNS + MAX_TOKENS];
	for (;;) {
		int n = 0;
		pf[n] = (struct pollfd){ la, POLLIN, 0 }; who[n++] = -1;
		pf[n] = (struct pollfd){ lv, POLLIN, 0 }; who[n++] = -2;
		for (int i = 0; i < MAX_CONNS; i++) if (conns[i].fd >= 0) { pf[n] = (struct pollfd){ conns[i].fd, POLLIN, 0 }; who[n++] = i; }
		uint64_t now = now_ns(), soon = 0;
		for (int i = 0; i < MAX_TOKENS; i++) {
			struct token *t = &tokens[i];
			if (!t->used) continue;
			if (t->my_end >= 0) { pf[n] = (struct pollfd){ t->my_end, POLLIN, 0 }; who[n++] = 1000 + i; }
			if (t->expires_ns && !t->revoked) {
				if (now >= t->expires_ns) {            /* muddat khatam: chalte streams bhi band */
					t->revoked = 1;
					logm("token %llu (uid %u, %s): muddat khatam", (unsigned long long)t->id, (unsigned)t->uid, t->node);
					broadcast_revoke(t->uid, t->node);
					write_status();
				} else if (!soon || t->expires_ns < soon) soon = t->expires_ns;
			}
		}
		int tmo = soon ? (int)((soon - now) / 1000000) + 1 : -1;
		if (poll(pf, (nfds_t)n, tmo) < 0) { if (errno == EINTR) continue; return 1; }
		for (int k = 0; k < n; k++) {
			if (!pf[k].revents) continue;
			if (who[k] == -1) on_accept(la, 0);
			else if (who[k] == -2) on_accept(lv, 1);
			else if (who[k] >= 1000) {                  /* token ka hamara end: app ke saare copies band */
				struct token *t = &tokens[who[k] - 1000];
				if (t->used && t->my_end == pf[k].fd) {
					logm("token %llu: app ne chhoda", (unsigned long long)t->id);
					drop_token(t); write_status();
				}
			} else if (conns[who[k]].fd == pf[k].fd) on_conn(&conns[who[k]]);
		}
	}
}
