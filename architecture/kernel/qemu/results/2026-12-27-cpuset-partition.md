# 2026-12-27: CPU 2 aur CPU 3 ka alag DL hisaab (cgroup v2 cpuset partition), QEMU TCG

**Timing ke number emulator ke hain, zl-kernel ke nahi.** Is run se ye pakka hota hai ki har RT CPU ka apna root domain ban sakta hai, har CPU ka DL admission alag hota hai, aur DL task ek CPU pe pin ho sakta hai. Ye niyam timing pe nirbhar nahi, isliye TCG mein bhi sahi hain.

| Cheez | Value |
|---|---|
| Kernel | zl-kernel `zl/7.3.y` e2d66c4 (7.3.11 + backports), `defconfig` + `zl-base.config`, koi kernel change nahi |
| Host | x86_64 cloud VM, 4 cores, QEMU 8.2 TCG (`-cpu max`, multi-thread) |
| Guest | `-M virt -smp 4 -m 1024`, busybox initramfs, test program [`../zl-dltest.c`](../zl-dltest.c) |
| Test | `zl.test=part` ([`../init`](../init)), tasks har CPU pe: audio1 2 ms / 10 ms (0.3 ms kaam), touch 0.5 ms / 5 ms (0.1 ms kaam) |

## Kya banaya

Pichhle test mein ([SCHED_DEADLINE result](2026-12-27-sched-deadline.md)) CPU 2-3 ek hi root domain mein the: DL task ki affinity 2-3 dono ki honi padti thi, aur ek CPU pe pin mana tha. Ab har RT CPU ka apna cgroup v2 cpuset partition:

```mermaid
flowchart TB
    R["/sys/fs/cgroup (root)<br/>cpus.effective = 0-1<br/>housekeeping"]
    R --> P2["zl-rt2<br/>cpuset.cpus = 2<br/>partition = root"]
    R --> P3["zl-rt3<br/>cpuset.cpus = 3<br/>partition = root"]
    P2 --> D2["root domain {2}<br/>apna DL hisaab<br/>max ~0.95"]
    P3 --> D3["root domain {3}<br/>apna DL hisaab<br/>max ~0.95"]
    R --> D01["root domain {0,1}<br/>normal system"]
```

```bash
# sahi tareeka: isolcpus mein "domain" mat do, partition boot ke baad banta hai
ZL_TEST=part ZL_ISOL=2-3 ZL_ISOL_DOMAIN=0 ./run-qemu.sh
```

`/init` kya karta hai: cgroup2 mount, `+cpuset`, har RT CPU ke liye `zl-rt<N>` banata hai (`cpuset.cpus = N`, `cpuset.cpus.partition = root`), har test process ko pehle us cgroup mein daalta hai, phir `zl-dltest` chalata hai. Har CPU ka DL hisaab `/sys/kernel/debug/sched/debug` ke `dl_rq[N] dl_bw->total_bw` se padhta hai (us CPU ke root domain mein kitni DL bandwidth li ja chuki, 1.0 = ek poora CPU).

## Teen tarah se chalaya

| Run | Boot line | Partition | Nateeja |
|---|---|---|---|
| R1 | `isolcpus=managed_irq,domain,2-3` ... | `root` | **nahi bana**: `root invalid (partition config conflicts with housekeeping setup)`. DL wahi purana: ek CPU pe `EPERM` |
| R2 | `isolcpus=managed_irq,2-3` ... (bina `domain`) | `root` | **ban gaya**, har CPU ka alag hisaab (neeche) |
| R3 | `isolcpus=managed_irq,2-3` ... | `isolated` | ban gaya, lekin 2 aur 3 ek hi hisaab mein (`total_bw` dono pe 0.100), ek CPU pe DL `EPERM` |

Baaki boot line teeno mein same: `nohz_full=2-3 rcu_nocbs=2-3 irqaffinity=0,1`.

Matlab:

1. **Boot line ka `isolcpus=domain` aur cpuset `root` partition saath nahi chalte.** Kernel boot wale isolated CPUs ko partition root mein lene se mana karta hai. To RT CPUs ka "domain" wala alagaav boot line se hatana hai aur boot ke baad zl-init se cpuset partition banana hai.
2. **`isolated` partition DL ke liye kaam ka nahi.** `isolated` CPUs sab ek default root domain mein jaate hain (bilkul `isolcpus=domain` jaisa), to unka DL hisaab saanjha hai. Har CPU ka apna DL hisaab sirf `root` partition se milta hai.

## R2 mein jo pakka hua

1. **Har CPU ka apna root domain.** Partition se pehle sab 4 CPU ek domain mein (`total_bw = 0.200` = 4 fair_server x 0.05). Partition ke baad CPU 0-1 pe 0.100, CPU 2 pe 0.050, CPU 3 pe 0.050. Root cgroup ke `cpus.effective` = 0-1.
2. **Admission har CPU pe alag.** 2 ms / 10 ms (0.2) ke task: CPU 2 pe 4 mile, 5th `EBUSY`; CPU 3 pe bhi 4. Hisaab: 1.0 - 0.05 (fair_server) = 0.95, to 4 x 0.2 = 0.8 milta hai, 5 x 0.2 = 1.0 nahi.
3. **Ek CPU bhara ho to doosre pe asar nahi.** CPU 2 pe 4 task chalte hue: CPU 2 ka `total_bw` 0.850, CPU 3 ka 0.050. CPU 2 pe naya task `EBUSY` (0 mile), CPU 3 pe 4 mile.
4. **Ek CPU pe pin ho gaya.** Affinity sirf {2}, root domain bhi {2}: `SCHED_DEADLINE` ok. Pehle ye `EPERM` tha.
5. **Task CPU nahi badalte.** Har DL task ke `moves` = 0 (pichhle test mein 2-3 ke beech 1,000+ baar CPU badalta tha).
6. **Partition hatane pe hisaab wapas.** `member` + `rmdir` ke baad sab CPU pe phir 0.200. Koi bandwidth leak nahi.
7. Koi WARN, BUG, lockup nahi (teeno run). Hotplug wala purana cpuset WARN is test mein nahi dikha (yahan CPU hotplug hota hi nahi). Ek baar `sched: DL replenish lagged too much` aaya, jo TCG ke slow timer se hai.

## Timing (TCG, sirf andaaza)

| Run (20 s) | CPU | audio1 miss / jobs | touch miss / periods | moves |
|---|---|---|---|---|
| dono idle | 2 | 0 / 2000 | 3364 / ~4000 | 0 |
| dono idle | 3 | 0 / 2000 | 279 / ~4000 | 0 |
| CPU 2 pe CFS hog + overrun DL task | 3 | 26 / 1991 | 1398 / ~4000 | 0 |

Audio (2 ms budget, 0.3 ms kaam) dono CPU pe idle mein 0 miss. Pichhle test mein 2-3 saanjhe the aur audio ke ~26 miss aaye the; ab ek CPU pe ek audio task, CPU badalna band.

Touch (0.5 ms budget pe 0.1 ms kaam) ke miss TCG ka overhead hai, jaisa pichhle test mein bhi tha. CPU 2 aur CPU 3 ke beech touch miss ka farak (3364 vs 279) bhi TCG ka shor hai: same kaam, same kernel.

CPU 2 pe shor (busy loop + budget se zyada maangne wala DL task) ke waqt CPU 3 ke miss badhe. Kernel ke hisaab mein CPU 3 pe kuch nahi badla (alag root domain, `moves` 0). TCG mein har vCPU host ka ek thread hai: idle vCPU host CPU chhod deta hai, busy vCPU nahi, to host ke 4 cores pe doosre vCPU ko kam samay milta hai. **Ye cross-CPU asar kernel ka hai ya emulator ka, ye TCG nahi bata sakta;** KVM ya phone pe yahi test chala ke dekhna hai (target: CPU 3 pe 0 miss, chahe CPU 2 pe kuch bhi chale).

## zl-init aur zl-admit ke liye

- Boot line: `isolcpus=managed_irq,<RT>` (bina `domain`) + `nohz_full`, `rcu_nocbs`, `irqaffinity` wahi.
- zl-init boot pe har RT CPU ka `zl.rt<N>` cgroup banaye: `cpuset.cpus = N`, `cpuset.cpus.partition = root`, aur file padh ke check kare ki `root` hi likha hai (`root invalid (...)` aaye to boot fail dikhaye).
- DL service ko us CPU ke cgroup mein daal ke, affinity {N} pe `sched_setattr`.
- zl-admit ka hisaab ab per-CPU: har RT CPU pe ~0.95 (1.0 - fair_server 0.05), aur ek CPU ka bacha hua budget doosre CPU ke task ko nahi milta.

## Aage

1. KVM/phone pe yahi `zl.test=part` run: CPU 2 pe shor ke waqt CPU 3 ke audio pe 0 miss aata hai ya nahi.
2. `isolcpus=domain` hataane ke baad boot se partition banne tak ke beech, aur `root` partition mein unbound kthreads/workqueue RT CPU pe aate hain ya nahi: osnoise test (`zl.test=noise`) partition ke saath.
3. Ek DL task + RT (FIFO) IRQ thread saath: audio driver ka IRQ thread FIFO pe, consumer DL pe, ek hi CPU pe.

## Raw output: R2 (`ZL_TEST=part ZL_ISOL=2-3 ZL_ISOL_DOMAIN=0 ZL_DUR=20`)

```text
cmdline: console=ttyAMA0 zl.test=part zl.dur=20 zl.cpus=2-3 isolcpus=managed_irq,2-3 nohz_full=2-3 rcu_nocbs=2-3 irqaffinity=0,1 zl.dlspec=audio1:2000:10000:10000:300,touch:500:5000:5000:100
isolated:   nohz_full: 2-3
test cpus: 2-3
partition type: root, RT CPUs: 2 3 , housekeeping: 0,1
dl tasks (har CPU pe): audio1:2000:10000:10000:300 touch:500:5000:5000:100

===== [0/6] DL hisaab partition se pehle =====
  dl_rq[0]: total_bw=0.200
  dl_rq[1]: total_bw=0.200
  dl_rq[2]: total_bw=0.200
  dl_rq[3]: total_bw=0.200

===== [1/6] partition banana =====
zl-rt2: cpus=2 partition=root
zl-rt3: cpus=3 partition=root
root cgroup: cpus.effective=0-1 cpus.isolated=
DL hisaab partition ke baad:
  dl_rq[0]: total_bw=0.100
  dl_rq[1]: total_bw=0.100
  dl_rq[2]: total_bw=0.050
  dl_rq[3]: total_bw=0.050

===== [2/6] admission har CPU pe alag: 2 ms / 10 ms tasks =====
-- CPU 2 (zl-rt2)
admit: cpus 2 (1), task 2000/10000 us (bw 0.200), limit 1000000/1000000 = 100% per CPU
admit: fair_server in CPUs pe 0.050 leta hai -> hisaab se 4 task milne chahiye (fair_server ke bina 5)
RESULT admitted=4, next=Device or resource busy, sum bw=0.800 of 1 CPUs
-- CPU 3 (zl-rt3)
admit: cpus 3 (1), task 2000/10000 us (bw 0.200), limit 1000000/1000000 = 100% per CPU
admit: fair_server in CPUs pe 0.050 leta hai -> hisaab se 4 task milne chahiye (fair_server ke bina 5)
RESULT admitted=4, next=Device or resource busy, sum bw=0.800 of 1 CPUs

===== [3/6] CPU 2 pe 4 task chal rahe, tab CPU 2 aur 3 pe admission =====
DL hisaab (CPU 2 pe 4 x 0.2 chal rahe):
  dl_rq[0]: total_bw=0.100
  dl_rq[1]: total_bw=0.100
  dl_rq[2]: total_bw=0.850
  dl_rq[3]: total_bw=0.050
-- CPU 2 (bhara hua)
admit: cpus 2 (1), task 2000/10000 us (bw 0.200), limit 1000000/1000000 = 100% per CPU
admit: fair_server in CPUs pe 0.050 leta hai -> hisaab se 4 task milne chahiye (fair_server ke bina 5)
RESULT admitted=0, next=Device or resource busy, sum bw=0.000 of 1 CPUs
-- CPU 3 (khaali)
admit: cpus 3 (1), task 2000/10000 us (bw 0.200), limit 1000000/1000000 = 100% per CPU
admit: fair_server in CPUs pe 0.050 leta hai -> hisaab se 4 task milne chahiye (fair_server ke bina 5)
[   16.022322] sched: DL replenish lagged too much
RESULT admitted=4, next=Device or resource busy, sum bw=0.800 of 1 CPUs
-- CPU 2 ke 4 task:
h1       2000/10000/10000/100    1493      7      6      6499      8940      9494     28071     0
h2       2000/10000/10000/100    1498      2      2         3        10      4690      4915     0
h3       2000/10000/10000/100    1498      2      1      3523      4870      5639     13728     0
h4       2000/10000/10000/100    1500      1      1        38       420      6570      6914     0
RESULT misses=12 overruns(SIGXCPU)=1

===== [4/6] ek CPU pe pin (CPU 2, root domain bhi sirf 2) =====
RESULT pin: affinity {2} -> DL: ok

===== [5/6] dono CPU pe tasks saath, 20s: CPU 2 aur 3 idle =====
-- CPU 2
task     run/dl/per/work      jobs   miss   skip   lat_avg   lat_p99   lat_max  resp_max moves
audio1   2000/10000/10000/300    2000      0      0        66       810      2726      3857     0
touch    500/5000/5000/100    2228   3364   1772      2192      4990      4999     34897     0
(us; lat = activation se thread chalne tak, resp = activation se job khatam tak, moves = CPU badla)
RESULT misses=3364 overruns(SIGXCPU)=2050
-- CPU 3
task     run/dl/per/work      jobs   miss   skip   lat_avg   lat_p99   lat_max  resp_max moves
audio1   2000/10000/10000/300    2000      0      0       123       570      1883      4307     0
touch    500/5000/5000/100    3895    279    104      4234      4910      4991     30001     0
(us; lat = activation se thread chalne tak, resp = activation se job khatam tak, moves = CPU badla)
RESULT misses=279 overruns(SIGXCPU)=104

===== [6/6] CPU 2 pe shor (CFS hog + budget se zyada maangne wala DL task), CPU 3 pe wahi tasks, 20s =====
-- CPU 2
task     run/dl/per/work      jobs   miss   skip   lat_avg   lat_p99   lat_max  resp_max moves
over     1000/10000/10000/1500     995   1998   1003      5186     10000      9999     30589     0
(us; lat = activation se thread chalne tak, resp = activation se job khatam tak, moves = CPU badla)
RESULT misses=1998 overruns(SIGXCPU)=1009
-- CPU 3
task     run/dl/per/work      jobs   miss   skip   lat_avg   lat_p99   lat_max  resp_max moves
audio1   2000/10000/10000/300    1991     26      9      3410      9360      9937     49099     0
touch    500/5000/5000/100    3343   1398    655      2317      4990      4999    100081     0
(us; lat = activation se thread chalne tak, resp = activation se job khatam tak, moves = CPU badla)
RESULT misses=1424 overruns(SIGXCPU)=662

===== partition hatana: DL hisaab wapas pehle jaisa? =====
  dl_rq[0]: total_bw=0.200
  dl_rq[1]: total_bw=0.200
  dl_rq[2]: total_bw=0.200
  dl_rq[3]: total_bw=0.200

kernel WARN/BUG: 0

===== done =====
```

## Raw output: R1 (`isolcpus=domain` ke saath, partition invalid), shuru ka hissa

```text
cmdline: console=ttyAMA0 zl.test=part zl.dur=20 zl.cpus=2-3 isolcpus=managed_irq,domain,2-3 nohz_full=2-3 rcu_nocbs=2-3 irqaffinity=0,1 zl.dlspec=audio1:2000:10000:10000:300,touch:500:5000:5000:100
isolated: 2-3  nohz_full: 2-3
test cpus: 2-3
partition type: root, RT CPUs: 2 3 , housekeeping: 0,1
dl tasks (har CPU pe): audio1:2000:10000:10000:300 touch:500:5000:5000:100

===== [0/6] DL hisaab partition se pehle =====
  dl_rq[0]: total_bw=0.100
  dl_rq[1]: total_bw=0.100
  dl_rq[2]: total_bw=0.100
  dl_rq[3]: total_bw=0.100

===== [1/6] partition banana =====
zl-rt2: cpus=2 partition=root invalid (partition config conflicts with housekeeping setup)
zl-rt3: cpus=3 partition=root invalid (partition config conflicts with housekeeping setup)
root cgroup: cpus.effective=0-3 cpus.isolated=2-3
DL hisaab partition ke baad:
  dl_rq[0]: total_bw=0.100
  dl_rq[1]: total_bw=0.100
  dl_rq[2]: total_bw=0.100
  dl_rq[3]: total_bw=0.100

===== [2/6] admission har CPU pe alag: 2 ms / 10 ms tasks =====
-- CPU 2 (zl-rt2)
admit: cpus 2 (1), task 2000/10000 us (bw 0.200), limit 1000000/1000000 = 100% per CPU
admit: fair_server in CPUs pe 0.050 leta hai -> hisaab se 4 task milne chahiye (fair_server ke bina 5)
RESULT admitted=0, next=Operation not permitted, sum bw=0.000 of 1 CPUs
-- CPU 3 (zl-rt3)
admit: cpus 3 (1), task 2000/10000 us (bw 0.200), limit 1000000/1000000 = 100% per CPU
admit: fair_server in CPUs pe 0.050 leta hai -> hisaab se 4 task milne chahiye (fair_server ke bina 5)
RESULT admitted=0, next=Operation not permitted, sum bw=0.000 of 1 CPUs

```

## Raw output: R3 (`isolated` partition), shuru ka hissa

```text
cmdline: console=ttyAMA0 zl.test=part zl.dur=10 zl.cpus=2-3 zl.part=isolated isolcpus=managed_irq,2-3 nohz_full=2-3 rcu_nocbs=2-3 irqaffinity=0,1 zl.dlspec=audio1:2000:10000:10000:300,touch:500:5000:5000:100
isolated:   nohz_full: 2-3
test cpus: 2-3
partition type: isolated, RT CPUs: 2 3 , housekeeping: 0,1
dl tasks (har CPU pe): audio1:2000:10000:10000:300 touch:500:5000:5000:100

===== [0/6] DL hisaab partition se pehle =====
  dl_rq[0]: total_bw=0.200
  dl_rq[1]: total_bw=0.200
  dl_rq[2]: total_bw=0.200
  dl_rq[3]: total_bw=0.200

===== [1/6] partition banana =====
zl-rt2: cpus=2 partition=isolated
zl-rt3: cpus=3 partition=isolated
root cgroup: cpus.effective=0-1 cpus.isolated=2-3
DL hisaab partition ke baad:
  dl_rq[0]: total_bw=0.100
  dl_rq[1]: total_bw=0.100
  dl_rq[2]: total_bw=0.100
  dl_rq[3]: total_bw=0.100

===== [2/6] admission har CPU pe alag: 2 ms / 10 ms tasks =====
-- CPU 2 (zl-rt2)
admit: cpus 2 (1), task 2000/10000 us (bw 0.200), limit 1000000/1000000 = 100% per CPU
admit: fair_server in CPUs pe 0.050 leta hai -> hisaab se 4 task milne chahiye (fair_server ke bina 5)
RESULT admitted=0, next=Operation not permitted, sum bw=0.000 of 1 CPUs
-- CPU 3 (zl-rt3)
admit: cpus 3 (1), task 2000/10000 us (bw 0.200), limit 1000000/1000000 = 100% per CPU
admit: fair_server in CPUs pe 0.050 leta hai -> hisaab se 4 task milne chahiye (fair_server ke bina 5)
RESULT admitted=0, next=Operation not permitted, sum bw=0.000 of 1 CPUs

===== [3/6] CPU 2 pe 4 task chal rahe, tab CPU 2 aur 3 pe admission =====
DL hisaab (CPU 2 pe 4 x 0.2 chal rahe):
  dl_rq[0]: total_bw=0.100
  dl_rq[1]: total_bw=0.100
  dl_rq[2]: total_bw=0.100
  dl_rq[3]: total_bw=0.100
-- CPU 2 (bhara hua)
admit: cpus 2 (1), task 2000/10000 us (bw 0.200), limit 1000000/1000000 = 100% per CPU
admit: fair_server in CPUs pe 0.050 leta hai -> hisaab se 4 task milne chahiye (fair_server ke bina 5)
RESULT admitted=0, next=Operation not permitted, sum bw=0.000 of 1 CPUs
-- CPU 3 (khaali)
admit: cpus 3 (1), task 2000/10000 us (bw 0.200), limit 1000000/1000000 = 100% per CPU
admit: fair_server in CPUs pe 0.050 leta hai -> hisaab se 4 task milne chahiye (fair_server ke bina 5)
RESULT admitted=0, next=Operation not permitted, sum bw=0.000 of 1 CPUs
-- CPU 2 ke 4 task:
RESULT misses=0 overruns(SIGXCPU)=0

===== [4/6] ek CPU pe pin (CPU 2, root domain bhi sirf 2) =====
RESULT pin: affinity {2} -> DL: Operation not permitted
RESULT pin: affinity root domain -> DL: Operation not permitted

```
