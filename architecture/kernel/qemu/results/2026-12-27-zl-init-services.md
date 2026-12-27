# 2026-12-27: zl-init services (manifest se), QEMU TCG

zl-init ab `zl.svcdir` (default `/etc/zl/services`) ki `*.toml` files padh ke services chalata hai. Test ke liye 9 dummy services ([`../test-services/`](../test-services/)), sab `zl-dltest svc WORK_US` (har period itna CPU khaao).

| Cheez | Value |
|---|---|
| Kernel | zl-kernel `zl/7.3.y` e2d66c4, koi kernel change nahi |
| Boot | `ZL_INIT=1 ZL_TEST=svc ZL_ISOL=2-3 ZL_ISOL_DOMAIN=0 EXTRA="zl.svcdir=/etc/zl/test-services" ./run-qemu.sh` |
| Host / guest | x86_64 cloud VM, QEMU 8.2 TCG, `-smp 4`, RT CPUs 2-3 (zl-rtsetup), housekeeping 0-1 |

```mermaid
flowchart LR
    A["test-audiod<br/>CPU 3, DL 2/10 ms"] --> T["test-touchd<br/>CPU 3, DL 0.5/5 ms"]
    T --> B1["test-big1d<br/>CPU 3, DL 4/10 ms"]
    B1 --> B2["test-big2d<br/>CPU 3, DL 4/10 ms<br/>(1.15 > 0.95: mana)"]
    O["test-overd<br/>CPU 2, DL 1/10 ms, kaam 1.5 ms<br/>overrun = kill"]
    F["test-irqd<br/>CPU 2, FIFO 50"]
    U["test-uid<br/>normal, CPU 0-1"]
    CA["test-cycle-a"] <--> CB["test-cycle-b"]
```

## Nateeja

| Check | Kya hua |
|---|---|
| order (`after`) | audiod, touchd, big1d, big2d isi kram mein (boot log ke time 7.323 / 7.471 / 7.523 / 7.608 s) |
| RT service ka CPU aur cgroup | audiod, touchd, big1d: `policy 6` (SCHED_DEADLINE), CPU 3, cgroup `/zl.rt3`; irqd: `policy 1` (FIFO), CPU 2, `/zl.rt2` |
| normal service | test-uid: policy 0, CPU 0-1, root cgroup |
| admission | CPU 3 pe `total_bw` 0.750 (0.2 + 0.1 + 0.4 + fair_server 0.05). test-big2d (0.4 aur) ko kernel ne `EBUSY` diya: state `refused`, dobara koshish nahi |
| overrun (`overrun = "kill"`) | test-overd ne 1 ms budget mein 1.5 ms maanga: har baar `SIGXCPU`, overrun 3 gine, 2 restart ke baad `failed` (max_restarts = 2) |
| crash pe restart | test-audiod ko `kill -9`: 0.2 s mein naye pid ke saath wapas, restarts 1 |
| cycle | test-cycle-a / b ek doosre ke `after`: dono `blocked`, boot nahi ruka |
| band karna | main program exit 0, zl-init ne sab services band karke power off kiya |
| kernel | 0 WARN / BUG |

## Ek seekh: startup bhi budget mein ginta hai

Pehli koshish mein har DL service pe `SCHED_FLAG_DL_OVERRUN` laga tha. Sab DL services (audio jo 2 ms mein sirf 0.1 ms kaam karti hai, wo bhi) turant `SIGXCPU` se mar gayi. Wajah: zl-init budget `exec` se pehle lagata hai, to program ka load hona aur `mlockall` bhi pehle period ke budget mein ginte hain, aur wo budget se lamba hai (TCG mein to bahut).

Isliye ab:

- default `overrun = "throttle"`: budget khatam to kernel service ko agle period tak rok deta hai, maarta nahi. Ye hamesha safe hai.
- `overrun = "kill"` sirf un services ke liye jinka startup chhota hai, ya jo test ke liye overrun pakadna chahti hain.
- Aage ka sahi tareeka: service normal policy pe start ho, taiyaar hone pe zl-init ko bataye, phir zl-init uske pid pe DL lagaye. Tab startup budget mein nahi ginega.

## Manifest ka format

```toml
name = "zl-audiod"
exec = "/usr/lib/zl/zl-audiod --rate 48000"
class = "rt"            # rt | normal
cpu = 3                 # rt: kis RT CPU pe (cgroup zl.rt3)
after = ["zl-hwd"]

[budget]
policy = "deadline"     # deadline | fifo | other
runtime_us = 2000
deadline_us = 10000     # na do to = period_us
period_us = 10000
overrun = "throttle"    # throttle | kill
# priority = 50         # fifo ke liye

[health]
restart = "always"      # always | on-failure | never
max_restarts = 3
```

## Halat: /run/zl/services (aakhri)

```text
SERVICE            STATE       PID  CPU POLICY    BUDGET(us)       RESTARTS OVERRUNS  EXIT
test-audiod        running     178    3 deadline  2000/10000/10000        1        0   137
test-touchd        running     115    3 deadline  500/5000/5000           0        0     0
test-big1d         running     117    3 deadline  4000/10000/10000        0        0     0
test-big2d         refused       0    3 deadline  4000/10000/10000        0        0     0
test-overd         failed        0    2 deadline  1000/10000/10000        2        3   152
test-uid           running     120    - other     -                       0        0     0
test-cycle-a       blocked       0    - other     -                       0        0     0
test-cycle-b       blocked       0    - other     -                       0        0     0
test-irqd          running     121    2 fifo      prio 50                 0        0     0
```

## Raw: zl-init boot log

```text
[   6.446] zl-init: PID 1 shuru (ZeroLag OS)
[   6.481] zl-init: filesystems mount: /proc /sys /dev /dev/pts /dev/shm /run /tmp debugfs tracefs
[   6.490] zl-init: cmdline: zl.rt=2-3 zl.hk=0,1 zl.run=/init zl.respawn=0
[   7.188] zl-init: RT setup ok (zl-rtsetup exit 0, 695 ms)
[   7.214] zl-init: services: 9 manifest padhe (/etc/zl/test-services)
[   7.323] zl-init: test-audiod: chali, pid 114 CPU 3, deadline budget ok
[   7.471] zl-init: test-touchd: chali, pid 115 CPU 3, deadline budget ok
[   7.523] zl-init: test-big1d: chali, pid 117 CPU 3, deadline budget ok
[   7.608] zl-init: test-big2d: kernel ne DL budget 4000/10000 us mana kiya (CPU 3 bhara): service nahi chali
[   7.731] zl-init: test-overd: chali, pid 119 CPU 2, deadline budget ok
[   7.763] zl-init: test-uid: chali, pid 120, other
[   7.806] zl-init: test-irqd: chali, pid 121 CPU 2, fifo
[   7.809] zl-init: test-cycle-a: shuru nahi hui: 'after' wali service nahi mili ya ek doosre ka intezaar (cycle)
[   7.812] zl-init: test-cycle-b: shuru nahi hui: 'after' wali service nahi mili ya ek doosre ka intezaar (cycle)
[   7.828] zl-init: main program: /init (pid 122), boot ka kaam 7.827 s mein
[   7.886] zl-init: test-overd: deadline budget se zyada maanga (SIGXCPU), overrun #1
[   7.888] zl-init: test-overd: dobara chala rahe (1/2)
[   8.062] zl-init: test-overd: chali, pid 125 CPU 2, deadline budget ok
[   8.074] zl-init: test-overd: deadline budget se zyada maanga (SIGXCPU), overrun #2
[   8.074] zl-init: test-overd: dobara chala rahe (2/2)
[   8.322] zl-init: test-overd: chali, pid 129 CPU 2, deadline budget ok
[   8.352] zl-init: test-overd: deadline budget se zyada maanga (SIGXCPU), overrun #3
[   8.356] zl-init: test-overd: 2 restart ho chuke, ab band
[  14.589] zl-init: test-audiod: signal 9 se band
[  14.593] zl-init: test-audiod: dobara chala rahe (1/3)
[  14.779] zl-init: test-audiod: chali, pid 178 CPU 3, deadline budget ok
[  21.938] zl-init: main program khatam: exit 0 (run 1)
[  21.941] zl-init: respawn khatam, ab tak 6 processes saaf kiye
[  21.942] zl-init: power off: sab processes ko SIGTERM, phir SIGKILL, sync
```

## Raw: test script

```text
===== [1/4] boot ke baad services ki halat =====
-- /run/zl/services:
SERVICE            STATE       PID  CPU POLICY    BUDGET(us)       RESTARTS OVERRUNS  EXIT
test-audiod        running     114    3 deadline  2000/10000/10000        0        0     0
test-touchd        running     115    3 deadline  500/5000/5000           0        0     0
test-big1d         running     117    3 deadline  4000/10000/10000        0        0     0
test-big2d         refused       0    3 deadline  4000/10000/10000        0        0     0
test-overd         failed        0    2 deadline  1000/10000/10000        2        3   152
test-uid           running     120    - other     -                       0        0     0
test-cycle-a       blocked       0    - other     -                       0        0     0
test-cycle-b       blocked       0    - other     -                       0        0     0
test-irqd          running     121    2 fifo      prio 50                 0        0     0
-- DL hisaab har CPU (total_bw):
  dl_rq[0]: 0.100
  dl_rq[1]: 0.100
  dl_rq[2]: 0.050
  dl_rq[3]: 0.750

===== [2/4] har chalti service ka scheduler aur CPU (kernel se) =====
test-audiod: pid 114, policy 6, cpus 3, cgroup 0::/zl.rt3
test-touchd: pid 115, policy 6, cpus 3, cgroup 0::/zl.rt3
test-big1d: pid 117, policy 6, cpus 3, cgroup 0::/zl.rt3
test-irqd: pid 121, policy 1, cpus 2, cgroup 0::/zl.rt2
test-uid: pid 120, policy 0, cpus 0-1, cgroup 0::/

===== [3/4] test-audiod ko kill -9: zl-init dobara chalaye? =====
[  14.589] zl-init: test-audiod: signal 9 se band
[  14.593] zl-init: test-audiod: dobara chala rahe (1/3)
[  14.779] zl-init: test-audiod: chali, pid 178 CPU 3, deadline budget ok
purana pid 114, naya pid 178

===== [4/4] 5 s baad (test-overd ke overrun aur restart) =====
```
