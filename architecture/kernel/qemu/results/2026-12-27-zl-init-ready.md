# 2026-12-27: zl-init, service "ready" ke baad budget + memory lock, QEMU TCG

[Services wale test](2026-12-27-zl-init-services.md) mein pata chala tha ki budget `exec` se pehle lagta hai, to program ka load hona bhi pehle period ke budget mein ginta hai, aur strict mode (`overrun = "kill"`) mein service shuru hote hi mar jaati hai. Ab manifest mein `after_ready = true` ho to:

```mermaid
sequenceDiagram
    participant I as zl-init
    participant S as service
    participant K as kernel
    I->>S: fork + exec (normal scheduler, cgroup, CPU, ZL_READY_FD, ZL_MEMORY_LOCK)
    Note over S: taiyaari: load, buffers, threads
    S->>S: zl_service_ready(): mlockall
    S->>I: "ready TID" (pipe)
    I->>K: sched_setattr(TID, DEADLINE)
    K-->>I: ok ya EBUSY (refused, service band)
    Note over I: ready_timeout_ms tak ready nahi = service band, restart niyam
```

Service ki taraf sirf ek header: [`zl_service.h`](../../../init/zl-init/zl_service.h) (`zl_service_ready()`). Budget us thread pe lagta hai jo ready bhejta hai.

| Cheez | Value |
|---|---|
| Kernel | zl-kernel `zl/7.3.y` e2d66c4, koi kernel change nahi |
| Boot | `ZL_INIT=1 ZL_TEST=svc ZL_ISOL=2-3 ZL_ISOL_DOMAIN=0 EXTRA="zl.svcdir=/etc/zl/test-services" ./run-qemu.sh` |
| Test services | pichhle 9 + 3 naye ([`../test-services/`](../test-services/) 15, 16, 17) |

## Nateeja

| Service | Setting | Kya hua |
|---|---|---|
| `test-slowd` | 300 ms taiyaari, DL 3 / 10 ms, `overrun = "kill"`, `after_ready`, `lock = true`, `max_mb = 64` | 751 ms mein ready, tab DL laga (`policy 6`, CPU 2), **0 overrun**, test ke ant tak (~15 s) chalti rahi, `VmLck` 976 kB |
| `test-oldstartd` | wahi taiyaari, purana tareeka (budget exec se pehle), `kill` | shuru hote hi `SIGXCPU` (overrun #1), `failed` |
| `test-noreadyd` | kabhi ready nahi, `ready_timeout_ms = 1000` | 1 s baad zl-init ne band ki, `failed` |
| baaki 9 | pichhle test jaise | wahi nateeje: order, CPU 3 pe 0.75 ke baad `test-big2d` refused, `test-overd` 3 overrun, kill -9 pe restart, cycle blocked |

0 WARN / BUG.

Ek baat: pehle `test-slowd` ko CPU 3 pe 1 ms aur 1.5 ms budget (0.1 ms kaam) diya tha. Wahan ready ke baad wo startup se to nahi mari, lekin 0.5-3.5 s baad kabhi kabhi `SIGXCPU` aaya. TCG mein host jab vCPU ko rokta hai to guest ka samay aage badh jaata hai aur wo chalte task ke budget mein jud jaata hai; tight budget pe ye overrun dikhta hai. 3 ms budget pe 0 overrun. Asli phone pe kitna headroom chahiye, wahan naapna hai. Isliye abhi bhi default `overrun = "throttle"` hi rakha hai.

## Manifest mein naya

```toml
[budget]
after_ready = true        # budget zl_service_ready() ke baad
ready_timeout_ms = 3000   # itne mein ready nahi = band

[memory]
lock = true               # service ready se pehle mlockall kare (zl-init VmLck check karta hai)
max_mb = 64               # RLIMIT_AS
```

## Halat: /run/zl/services (aakhri)

```text
SERVICE            STATE       PID  CPU POLICY    BUDGET(us)       RESTARTS OVERRUNS  EXIT MLOCK_KB
test-audiod        running     215    3 deadline  2000/10000/10000        1        0   137        0
test-slowd         running     115    2 deadline  3000/10000/10000        0        0     0      976
test-noreadyd      failed        0    2 deadline  500/10000/10000         0        0   137        0
test-oldstartd     failed        0    2 deadline  1000/10000/10000        0        1   152        0
test-touchd        running     118    3 deadline  500/5000/5000           0        0     0        0
test-big1d         running     119    3 deadline  4000/10000/10000        0        0     0        0
test-big2d         refused       0    3 deadline  4000/10000/10000        0        0     0        0
test-overd         failed        0    2 deadline  1000/10000/10000        2        3   152        0
test-uid           running     122    - other     -                       0        0     0        0
test-cycle-a       blocked       0    - other     -                       0        0     0        0
test-cycle-b       blocked       0    - other     -                       0        0     0        0
test-irqd          running     123    2 fifo      prio 50                 0        0     0        0
```

## Raw: zl-init boot log

```text
[   6.399] zl-init: PID 1 shuru (ZeroLag OS)
[   6.426] zl-init: filesystems mount: /proc /sys /dev /dev/pts /dev/shm /run /tmp debugfs tracefs
[   6.438] zl-init: cmdline: zl.rt=2-3 zl.hk=0,1 zl.run=/init zl.respawn=0
[   7.093] zl-init: RT setup ok (zl-rtsetup exit 0, 651 ms)
[   7.115] zl-init: services: 12 manifest padhe (/etc/zl/test-services)
[   7.212] zl-init: test-audiod: chali, pid 112 CPU 3, deadline budget ok
[   7.247] zl-init: test-slowd: chali, pid 115, ready ka intezaar (3000 ms tak), tab tak normal scheduler
[   7.328] zl-init: test-noreadyd: chali, pid 116, ready ka intezaar (1000 ms tak), tab tak normal scheduler
[   7.432] zl-init: test-oldstartd: chali, pid 117 CPU 2, deadline budget ok
[   7.580] zl-init: test-touchd: chali, pid 118 CPU 3, deadline budget ok
[   7.646] zl-init: test-big1d: chali, pid 119 CPU 3, deadline budget ok
[   7.687] zl-init: test-big2d: kernel ne DL budget 4000/10000 us mana kiya (CPU 3 bhara): service nahi chali
[   7.889] zl-init: test-overd: chali, pid 121 CPU 2, deadline budget ok
[   7.926] zl-init: test-uid: chali, pid 122, other
[   7.964] zl-init: test-irqd: chali, pid 123 CPU 2, fifo
[   7.968] zl-init: test-cycle-a: shuru nahi hui: 'after' wali service nahi mili ya ek doosre ka intezaar (cycle)
[   7.969] zl-init: test-cycle-b: shuru nahi hui: 'after' wali service nahi mili ya ek doosre ka intezaar (cycle)
[   7.993] zl-init: main program: /init (pid 124), boot ka kaam 7.992 s mein
[   8.001] zl-init: test-slowd: ready 751 ms mein, thread 115 pe deadline budget laga, memory lock ok
[   8.015] zl-init: test-oldstartd: deadline budget se zyada maanga (SIGXCPU), overrun #1
[   8.027] zl-init: test-overd: deadline budget se zyada maanga (SIGXCPU), overrun #1
[   8.033] zl-init: test-overd: dobara chala rahe (1/2)
[   8.276] zl-init: test-overd: chali, pid 126 CPU 2, deadline budget ok
[   8.318] zl-init: test-overd: deadline budget se zyada maanga (SIGXCPU), overrun #2
[   8.319] zl-init: test-overd: dobara chala rahe (2/2)
[   8.538] zl-init: test-overd: chali, pid 132 CPU 2, deadline budget ok
[   8.560] zl-init: test-overd: deadline budget se zyada maanga (SIGXCPU), overrun #3
[   8.563] zl-init: test-overd: 2 restart ho chuke, ab band
[   8.567] zl-init: test-noreadyd: 1000 ms mein ready nahi aaya: service band (restart niyam lagega)
[   8.582] zl-init: test-noreadyd: signal 9 se band
[  15.745] zl-init: test-audiod: signal 9 se band
[  15.746] zl-init: test-audiod: dobara chala rahe (1/3)
[  15.933] zl-init: test-audiod: chali, pid 215 CPU 3, deadline budget ok
[  23.166] zl-init: main program khatam: exit 0 (run 1)
[  23.168] zl-init: respawn khatam, ab tak 8 processes saaf kiye
[  23.169] zl-init: power off: sab processes ko SIGTERM, phir SIGKILL, sync
```

## Raw: scheduler aur CPU (kernel se)

```text
===== [2/4] har chalti service ka scheduler aur CPU (kernel se) =====
test-audiod: pid 112, policy 6 , VmLck 0 kB, cpus 3, cgroup 0::/zl.rt3
test-touchd: pid 118, policy 6 , VmLck 0 kB, cpus 3, cgroup 0::/zl.rt3
test-big1d: pid 119, policy 6 , VmLck 0 kB, cpus 3, cgroup 0::/zl.rt3
test-slowd: pid 115, policy 6 , VmLck 976 kB, cpus 2, cgroup 0::/zl.rt2
test-irqd: pid 123, policy 1 , VmLck 0 kB, cpus 2, cgroup 0::/zl.rt2
test-uid: pid 122, policy 0 , VmLck 0 kB, cpus 0-1, cgroup 0::/

===== [3/4] test-audiod ko kill -9: zl-init dobara chalaye? =====
```
