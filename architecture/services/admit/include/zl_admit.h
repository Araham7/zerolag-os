/* zl_admit.h: zl-admitd (Layer 8) ka client API aur protocol.
 *
 * App kaam shuru karne se pehle contract maangta hai: "har period_us mein runtime_us CPU, aur ye streams".
 * zl-admitd hisaab lagata hai (har RT CPU ka DL budget, hardware rate, thermal) aur GRANT ya DENY deta hai.
 * DENY ke saath saaf wajah aur counter-offer ("1500 us de sakta hoon", "1000 Hz tak"). Contract connection
 * ke saath zinda hai: socket band = contract khatam.
 *
 * Protocol: AF_UNIX SOCK_SEQPACKET, ek message = ek line, "key=value" shabd:
 *   ADMIT name=imu-scope class=firm runtime_us=200 period_us=1000 [deadline_us=..] [stream=/hw/gyro@1000]... [tid=N]
 *     -> GRANT id=3 cpu=2 util=0.400 [applied=1] [token=/hw/mic/0]
 *     -> DENY why=cpu|hw_rate|no_node|thermal|kernel|bad|full reason="..." [offer_runtime_us=] [offer_period_us=]
 *             [offer_rate_hz= node=]
 *     (tid ke saath, zl-admitd --apply: pehle "MOVED id=3 cpu=2": process cgroup zl.rt2 mein. Library thread ke
 *      CPU 2 pe aane ka intezaar karti hai, phir "APPLY id=3" -> GRANT applied=1 ya DENY why=kernel)
 *   ADMIT ... class=soft min_runtime_us=3000  -> soft contract jise zl-admitd 3000 us tak kam kar sakta hai
 *   (zl-admitd khud bhejta hai) RENEG id=3 runtime_us=4500 period_us=10000 want_us=6000 reason="..."
 *     -> hard/firm contract ke liye tumhara soft contract kam hua, ya jagah wapas aane pe badha
 *   RELEASE id=3 -> OK | ERR
 *   LIST         -> har RT CPU ki line aur har contract ki line
 */
#ifndef ZL_ADMIT_H
#define ZL_ADMIT_H
#include <stdint.h>
#include <stddef.h>
#include <sys/types.h>

#define ZL_ADMIT_SOCK   "/run/zl/admit.sock"
#define ZL_ADMIT_STATUS "/run/zl/admit"
#define ZL_ADMIT_MSG    1024

enum zl_admit_class { ZL_CLASS_HARD = 0, ZL_CLASS_FIRM = 1, ZL_CLASS_SOFT = 2 };

struct zl_admit_req {
	const char *name;
	int      cls;
	uint32_t runtime_us, deadline_us, period_us;   /* deadline 0 = period */
	const char *streams[8];                        /* "/hw/gyro@1000" */
	int      n_streams;
	pid_t    tid;                                  /* 0 = sirf hisaab; warna request karne wala thread khud (gettid) */
	uint32_t min_runtime_us;                       /* soft: itne tak kam kiya ja sakta hai (0 = runtime, kam nahi) */
};

struct zl_admit_reneg { uint32_t id, runtime_us, period_us, want_us; char reason[96]; };

struct zl_admit_reply {
	int      granted;
	uint32_t id;
	int      cpu;
	double   util;                 /* GRANT ke baad us CPU ka total */
	int      applied;
	char     why[16];              /* DENY ki wajah ka code */
	char     reason[160];
	uint32_t offer_runtime_us, offer_period_us, offer_rate_hz;
	char     offer_node[64];
	char     token[64];            /* sensitive node: zl-capd token chahiye */
};

/* connect; fd ya -errno. fd band karna = sab contracts khatam */
int  zl_admit_connect(const char *sock);
/* 0 = jawab mila (granted ho ya na ho), -errno = baat nahi hui */
int  zl_admit_request(int fd, const struct zl_admit_req *r, struct zl_admit_reply *out);
int  zl_admit_release(int fd, uint32_t id);
/* RENEG aaya? 1 = ev bhara, 0 = nahi (timeout_ms tak ruka), -errno */
int  zl_admit_event(int fd, struct zl_admit_reneg *ev, int timeout_ms);
/* LIST ka text buf mein */
int  zl_admit_list(int fd, char *buf, size_t cap);
/* jawab ki line padho (tests/CLI ke liye) */
void zl_admit_parse_reply(const char *line, struct zl_admit_reply *out);

/* Daemons ke liye: is (bulane wale) thread ko RT banao, pehle zl-admitd se contract maang ke.
 *   contract mila + kernel pe laga (zl-admitd --apply)  -> thread SCHED_DEADLINE pe, grant ke RT CPU pe
 *   contract mila, sirf hisaab                           -> grant ke CPU pe pin + SCHED_FIFO fifo
 *   DENY ya zl-admitd nahi (ya runtime_us 0)              -> o->cpu pe pin + SCHED_FIFO fifo (pehle jaisa)
 * desc mein ek line ki halat (status file ke liye). Return: contract ka fd (khula rakho; band = contract
 * khatam) ya -1. *cpu_out = thread ka CPU (-1 = koi pin nahi). */
struct zl_admit_rt {
	const char *sock;                /* NULL = ZL_ADMIT_SOCK */
	const char *name;
	int      cls;
	uint32_t runtime_us, period_us;  /* runtime 0 = contract mat maango */
	int      cpu, fifo;              /* fallback */
};
int  zl_admit_rt_thread(const struct zl_admit_rt *o, char *desc, size_t cap, int *cpu_out);

int  zl_admitd_main(int argc, char **argv);
#endif
