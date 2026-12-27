# 2026-12-27: cpuset partition ke saath CPU 2-3 ka noise, aur background kaam ko CPU 0-1 pe bhejna, QEMU TCG

**Timing (timerlat) ke number emulator ke hain.** IRQ aur doosre threads ki ginti (osnoise ke `IRQ`, `THREAD` column) TCG mein bhi kaam ki hai, kyunki ye batati hai ki RT CPU pe kaun aaya.

| Cheez | Value |
|---|---|
| Kernel | zl-kernel `zl/7.3.y` e2d66c4, `defconfig` + `zl-base.config`, koi kernel change nahi |
| Host / guest | x86_64 cloud VM 4 cores, QEMU 8.2 TCG, `-M virt -smp 4 -m 1024` |
| Boot line | `isolcpus=managed_irq,2-3 nohz_full=2-3 rcu_nocbs=2-3 irqaffinity=0,1` (bina `domain`) |
| Partition | `zl-rt2` (CPU 2), `zl-rt3` (CPU 3), dono `root` ([pichhla test](2026-12-27-cpuset-partition.md)) |

## Sawaal

[Partition wale test](2026-12-27-cpuset-partition.md) mein boot line se `isolcpus` ka `domain` hatana pada. `domain` ka ek kaam ye bhi tha ki kernel ke apne background kaam (unbound kernel threads, unbound workqueue) RT CPUs pe na jaayein. To kya ab CPU 2-3 pe shor wapas aata hai?

## Jo mila

**1. Bina fix: shor wapas aaya.** Partition ke baad bhi 51 kernel threads ki allowed list 0-3 thi (kswapd, kcompactd, `events_unbound` wale kworker, `rcuop`/`rcuog`, `writeback`, waghera), aur unbound workqueue ka cpumask `f` (CPU 0-3). cpuset partition user tasks ko hi rokta hai, kernel threads ko nahi.

**2. Fix (`zl.hkfix=1`, sirf boot script, kernel code nahi):**

- `/sys/devices/virtual/workqueue/cpumask` = housekeeping (`3` = CPU 0-1)
- har unbound kernel thread (allowed list mein ek se zyada CPU): `taskset -pc 0,1`. 21 chale gaye; baaki kernel khud nahi badalne deta, lekin workqueue cpumask badalte hi wo bhi 0-1 pe aa gaye
- har IRQ ka `smp_affinity_list` = housekeeping (managed IRQs mana karte hain, wo theek hai)

Fix ke baad sirf 1 thread bacha: `irq/21-GPIO` (GPIO ka IRQ thread, jo QEMU mein lagbhag kabhi nahi chalta; iski affinity IRQ ke agli baar aane pe badalti hai).

**3. User load cpuset se door raha.** hackbench ko `taskset` se nahi baandha, phir bhi uske saare 81 process sirf CPU 0-1 pe chal sakte the. Yaani boot line ke `domain` ki jagah cpuset partition ye kaam karta hai.

### osnoise: ~29 s mein CPU 2-3 ko kisne roka

| Run | CPU | `isolcpus=domain` ([pehle](2026-12-27-rt-cores-noise.md)) | partition, bina fix | partition + fix |
|---|---|---|---|---|
| idle, IRQ | 2 | 5 | 171 | **3** |
| idle, IRQ | 3 | 6 | 533 | **30** |
| idle, THREAD | 2 | 2 | 58 | **2** |
| idle, THREAD | 3 | 4 | 155 | **9** |
| load, IRQ | 2 | 4 | 124 | **7** |
| load, IRQ | 3 | 2 | 505 | **13** |
| load, THREAD | 2 | 2 | 59 | **3** |
| load, THREAD | 3 | 2 | 182 | **3** |

(Pehle wale run mein load `taskset` se CPU 0-1 pe baandha tha; partition wale runs mein load khula tha aur cpuset ne use 0-1 pe rakha. nohz_full tick tabhi band karta hai jab CPU pe ek hi task ho, isliye kernel threads aate hi IRQ bhi badhte hain.)

Fix ke saath CPU 2-3 lagbhag utne hi shant jitne `isolcpus=domain` ke saath the. CPU 3 idle mein 30 IRQ / 9 thread thode zyada hain; ye ek run ka farak hai ya bacha hua GPIO thread, ye TCG mein tay nahi hota.

### RT kaam ko dikkat to nahi? (DL partition test fix ke saath)

`ZL_TEST=part ZL_ISOL=2-3 ZL_ISOL_DOMAIN=0 EXTRA="zl.hkfix=1 ..."` dobara chalaya. Sab niyam wahi:

- har CPU ka alag hisaab (CPU 2, 3 pe `total_bw` 0.050), har CPU pe 2 ms / 10 ms ke 4 task, 5th `EBUSY`
- CPU 2 bhara (0.850) tab CPU 3 pe 4 mile
- affinity {2} pe DL ok, `moves` 0
- partition hatane pe hisaab wapas 0.200
- 0 WARN / BUG

Audio task (2 ms budget, 0.3 ms kaam): CPU 3 pe idle mein 0 miss, aur CPU 2 pe shor (busy loop + budget se zyada maangne wala DL task) ke waqt bhi CPU 3 pe **0 miss** (pichhle run mein 26 the). CPU 2 pe idle mein 9 miss / 1997 (pichhle run mein 0). Touch ke miss pehle jaise TCG overhead. Run se run ka ye farak TCG ka hai; asli number KVM/phone pe.

## zl-init ke liye

Boot pe ye kram:

```mermaid
flowchart TB
    A["boot line: isolcpus=managed_irq,RT<br/>nohz_full, rcu_nocbs, irqaffinity=HK"] --> B["zl-init: har RT CPU ka<br/>cpuset partition root"]
    B --> C["check: cpuset.cpus.partition = root"]
    C --> D["workqueue cpumask = HK"]
    D --> E["unbound kernel threads -> HK<br/>(taskset)"]
    E --> F["IRQ smp_affinity_list -> HK"]
    F --> G["check: RT CPUs pe koi<br/>unbound kernel thread nahi"]
    G --> H["RT services start<br/>(DL / FIFO, apne CPU ke cgroup mein)"]
```

Naye kernel threads (jaise naya kworker) workqueue cpumask se khud HK pe banenge. Driver load hone pe naye IRQ aate hain, to zl-hwd ko driver load ke baad IRQ affinity dobara lagani hai.

## Chalana

```bash
ZL_TEST=noise ZL_PART=root ZL_ISOL=2-3 ZL_ISOL_DOMAIN=0 ./run-qemu.sh                      # bina fix
ZL_TEST=noise ZL_PART=root ZL_ISOL=2-3 ZL_ISOL_DOMAIN=0 EXTRA="zl.hkfix=1" ./run-qemu.sh   # fix ke saath
ZL_TEST=part ZL_ISOL=2-3 ZL_ISOL_DOMAIN=0 EXTRA="zl.hkfix=1" ./run-qemu.sh                 # DL test fix ke saath
```

## Aage

1. KVM/phone pe yahi teen run (timerlat ke asli number).
2. `irq/21-GPIO` jaisa bacha thread: phone pe `kt_report` ki list dekh ke tay karna.
3. Ek DL task + RT (FIFO) IRQ thread saath, ek hi CPU pe (audio driver ka IRQ thread FIFO pe, consumer DL pe).

## Raw output: noise, partition, bina fix

```text
cmdline: console=ttyAMA0 zl.test=noise zl.dur=30 zl.cpus=2-3 zl.part=root isolcpus=managed_irq,2-3 nohz_full=2-3 rcu_nocbs=2-3 irqaffinity=0,1 
isolated:   nohz_full: 2-3
test cpus: 2-3

===== [0/4] har RT CPU ka root partition =====
zl-rt2: cpus=2 partition=root
zl-rt3: cpus=3 partition=root
root cgroup: cpus.effective=0-1 cpus.isolated=
unbound kernel threads jo RT CPUs (2-3) pe ja sakte: 51
   1 irq/21-GPIO(0-3) 1 kauditd(0-3) 1 kcompactd(0-3) 1 kdevtmpfs(0-3) 1 ksmd(0-3) 1 kswapd(0-3) 1 kworker/R-acpi_thermal_pm(0-3) 1 kworker/R-ata_sff(0-3) 1 kworker/R-bio_complete(0-3) 1 kworker/R-blkcg_punt_bio(0-3) 1 kworker/R-devfreq_wq(0-3) 1 kworker/R-edac-poller(0-3) 1 kworker/R-inet_frag_wq(0-3) 1 kworker/R-ipv6_addrconf(0-3) 1 kworker/R-kblockd(0-3) 1 kworker/R-kintegrityd(0-3) 1 kworker/R
unbound workqueue cpumask: f
load cpus (hackbench): sab, cpuset ke hisaab se
local timer IRQs (start):   11:      29014      26019       1567       1749  GIC-0   27 Level     arch_timer

===== [1/4] osnoise idle, 30s, cpus 2-3 =====
CPU     sec     noise_us    avail_%   max1_us       HW   NMI      IRQ   SIRQ  THREAD
2        29     29000032    0.00034      2729  4301278     0      171      0      58
3        29     29000021    0.00029      3858  4272022     0      533      0     155

===== [2/4] timerlat idle, 30s, cpus 2-3 =====
CPU     irq_n   irq_avg   irq_max    thr_n   thr_avg   thr_max
2       29968     211.3    1776.9    29967     434.9    2119.8
3       29964     272.5    2021.6    29963     511.1    2288.3
(microseconds; irq = timer IRQ handler kab chala, thr = timerlat thread kab jaaga)
hackbench kis CPU pe chal sakta:      81 0-1 

===== [3/4] osnoise + hackbench load (cpus sab), 30s =====
CPU     sec     noise_us    avail_%   max1_us       HW   NMI      IRQ   SIRQ  THREAD
2        29     29000007    0.00038      6341  4452953     0      124      0      59
3        29     29000091    0.00039      4204  4460028     0      505      0     182

===== [4/4] timerlat + hackbench load (cpus sab), 30s =====
CPU     irq_n   irq_avg   irq_max    thr_n   thr_avg   thr_max
2       28044     264.3    6232.1    28045     482.5    6643.8
3       28166     251.5    5969.5    28166     489.7   12613.2
(microseconds; irq = timer IRQ handler kab chala, thr = timerlat thread kab jaaga)
load band (bache hackbench: 0)
load ke baad:
unbound kernel threads jo RT CPUs (2-3) pe ja sakte: 50
   1 irq/21-GPIO(0-3) 1 kauditd(0-3) 1 kcompactd(0-3) 1 kdevtmpfs(0-3) 1 ksmd(0-3) 1 kswapd(0-3) 1 kworker/R-acpi_thermal_pm(0-3) 1 kworker/R-ata_sff(0-3) 1 kworker/R-bio_complete(0-3) 1 kworker/R-blkcg_punt_bio(0-3) 1 kworker/R-devfreq_wq(0-3) 1 kworker/R-edac-poller(0-3) 1 kworker/R-inet_frag_wq(0-3) 1 kworker/R-ipv6_addrconf(0-3) 1 kworker/R-kblockd(0-3) 1 kworker/R-kintegrityd(0-3) 1 kworker/R
unbound workqueue cpumask: f
kernel WARN/BUG: 0
local timer IRQs (end):     11:     356828     293954      60011      61215  GIC-0   27 Level     arch_timer

===== done =====
```

## Raw output: noise, partition + fix

```text
cmdline: console=ttyAMA0 zl.test=noise zl.dur=30 zl.cpus=2-3 zl.part=root isolcpus=managed_irq,2-3 nohz_full=2-3 rcu_nocbs=2-3 irqaffinity=0,1 zl.hkfix=1
isolated:   nohz_full: 2-3
test cpus: 2-3

===== [0/4] har RT CPU ka root partition =====
zl-rt2: cpus=2 partition=root
zl-rt3: cpus=3 partition=root
root cgroup: cpus.effective=0-1 cpus.isolated=
hk_fix: workqueue cpumask=3, kthreads housekeeping pe bheje: 21, mana: 29
unbound kernel threads jo RT CPUs (2-3) pe ja sakte: 1
   1 irq/21-GPIO(0-3) 
unbound workqueue cpumask: 3
load cpus (hackbench): sab, cpuset ke hisaab se
local timer IRQs (start):   11:      40700      37389       1673       1575  GIC-0   27 Level     arch_timer

===== [1/4] osnoise idle, 30s, cpus 2-3 =====
CPU     sec     noise_us    avail_%   max1_us       HW   NMI      IRQ   SIRQ  THREAD
2        29     28999976    0.00035      2271  4175048     0        3      0       2
3        29     29000091    0.00033      4026  4170204     0       30      0       9

===== [2/4] timerlat idle, 30s, cpus 2-3 =====
CPU     irq_n   irq_avg   irq_max    thr_n   thr_avg   thr_max
2       29945     202.2    2480.1    29945     412.6    2722.2
3       29944     216.5    1299.7    29943     441.4    1682.1
(microseconds; irq = timer IRQ handler kab chala, thr = timerlat thread kab jaaga)
hackbench kis CPU pe chal sakta:      81 0-1 

===== [3/4] osnoise + hackbench load (cpus sab), 30s =====
CPU     sec     noise_us    avail_%   max1_us       HW   NMI      IRQ   SIRQ  THREAD
2        29     28999984    0.00036      5175  4431187     0        7      0       3
3        29     28999983    0.00032      5208  4438538     0       13      0       3

===== [4/4] timerlat + hackbench load (cpus sab), 30s =====
CPU     irq_n   irq_avg   irq_max    thr_n   thr_avg   thr_max
2       28880     208.8    6797.9    28880     390.5    7180.1
3       28865     197.5    6685.1    28864     366.3    7053.7
(microseconds; irq = timer IRQ handler kab chala, thr = timerlat thread kab jaaga)
load band (bache hackbench: 0)
load ke baad:
unbound kernel threads jo RT CPUs (2-3) pe ja sakte: 1
   1 irq/21-GPIO(0-3) 
unbound workqueue cpumask: 3
kernel WARN/BUG: 0
local timer IRQs (end):     11:     354357     291568      60664      60649  GIC-0   27 Level     arch_timer

===== done =====
```

## Raw output: DL partition test + fix

```text
cmdline: console=ttyAMA0 zl.test=part zl.dur=20 zl.cpus=2-3 isolcpus=managed_irq,2-3 nohz_full=2-3 rcu_nocbs=2-3 irqaffinity=0,1 zl.hkfix=1 zl.dlspec=audio1:2000:10000:10000:300,touch:500:5000:5000:100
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
hk_fix: workqueue cpumask=3, kthreads housekeeping pe bheje: 21, mana: 30, IRQs bheje: 5
unbound kernel threads jo RT CPUs (2-3) pe ja sakte: 1
   1 irq/21-GPIO(0-3) 
unbound workqueue cpumask: 3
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
[   47.064156] sched: DL replenish lagged too much
RESULT admitted=4, next=Device or resource busy, sum bw=0.800 of 1 CPUs
-- CPU 2 ke 4 task:
h1       2000/10000/10000/100    1495      8      5      1366      9070      9461     27643     0
h2       2000/10000/10000/100    1495      6      6         9        10      7285      7480     0
h3       2000/10000/10000/100    1495      6      6        11        10      7305      7750     0
h4       2000/10000/10000/100    1480     22     20        18       230      1103     82076     0
RESULT misses=42 overruns(SIGXCPU)=6

===== [4/6] ek CPU pe pin (CPU 2, root domain bhi sirf 2) =====
RESULT pin: affinity {2} -> DL: ok

===== [5/6] dono CPU pe tasks saath, 20s: CPU 2 aur 3 idle =====
-- CPU 2
task     run/dl/per/work      jobs   miss   skip   lat_avg   lat_p99   lat_max  resp_max moves
audio1   2000/10000/10000/300    1997      9      3        59       430      9866     14451     0
touch    500/5000/5000/100    3488   1022    511       429      4990      4999     30393     0
(us; lat = activation se thread chalne tak, resp = activation se job khatam tak, moves = CPU badla)
RESULT misses=1031 overruns(SIGXCPU)=469
-- CPU 3
task     run/dl/per/work      jobs   miss   skip   lat_avg   lat_p99   lat_max  resp_max moves
audio1   2000/10000/10000/300    2000      0      0       186      1080      1954      2648     0
touch    500/5000/5000/100    3420   1132    579       293      4980      4996     25255     0
(us; lat = activation se thread chalne tak, resp = activation se job khatam tak, moves = CPU badla)
RESULT misses=1132 overruns(SIGXCPU)=554

===== [6/6] CPU 2 pe shor (CFS hog + budget se zyada maangne wala DL task), CPU 3 pe wahi tasks, 20s =====
-- CPU 2
task     run/dl/per/work      jobs   miss   skip   lat_avg   lat_p99   lat_max  resp_max moves
over     1000/10000/10000/1500     988   1999   1011      3021     10000      9999     30810     0
(us; lat = activation se thread chalne tak, resp = activation se job khatam tak, moves = CPU badla)
RESULT misses=1999 overruns(SIGXCPU)=1018
-- CPU 3
task     run/dl/per/work      jobs   miss   skip   lat_avg   lat_p99   lat_max  resp_max moves
audio1   2000/10000/10000/300    2000      0      0       113       780      7057      7722     0
touch    500/5000/5000/100    2562   2976   1438      1577      5000      4999     16462     0
(us; lat = activation se thread chalne tak, resp = activation se job khatam tak, moves = CPU badla)
RESULT misses=2976 overruns(SIGXCPU)=1667

===== partition hatana: DL hisaab wapas pehle jaisa? =====
  dl_rq[0]: total_bw=0.200
  dl_rq[1]: total_bw=0.200
  dl_rq[2]: total_bw=0.200
  dl_rq[3]: total_bw=0.200

kernel WARN/BUG: 0

===== done =====
```
