# 2026-12-27: zl-rtsetup (asli C program) ke saath teeno RT test dobara, QEMU TCG

Pichhle teen test mein RT CPUs ka setup `/init` ki shell functions karti thi. Ab wahi kaam [`zl-rtsetup`](../../../init/rtsetup/README.md) (C, zl-init ka pehla program) karta hai. Is run se ye pakka karna tha ki nateeje wahi aate hain aur RT CPUs ko koi nuksaan nahi.

| Cheez | Value |
|---|---|
| Kernel | zl-kernel `zl/7.3.y` e2d66c4, koi kernel change nahi |
| Host / guest | x86_64 cloud VM 4 cores, QEMU 8.2 TCG, `-M virt -smp 4 -m 1024` |
| Boot | `ZL_ISOL=2-3 ZL_ISOL_DOMAIN=0 EXTRA="zl.rtsetup=1 ..."` (`isolcpus=managed_irq,2-3 nohz_full=2-3 rcu_nocbs=2-3 irqaffinity=0,1`) |

## zl-rtsetup ka output (har boot pe same)

```text
zl-rtsetup: info RT CPUs 2-3, housekeeping 0-1, cgroup /sys/fs/cgroup/zl.rt<N>
zl-rtsetup: ok   cgroup2 mount /sys/fs/cgroup
zl-rtsetup: ok   root mein +cpuset
zl-rtsetup: ok   zl.rt2: CPU 2, partition root (apna root domain)
zl-rtsetup: ok   zl.rt3: CPU 3, partition root (apna root domain)
zl-rtsetup: ok   root cgroup (normal tasks) sirf CPU 0-1 pe
zl-rtsetup: ok   unbound workqueue cpumask = 3
zl-rtsetup: ok   unbound kernel threads housekeeping pe: 18 bheje, 1 ne mana kiya (kernel khud sambhalta hai)
zl-rtsetup: ok   IRQs housekeeping (0-1) pe: 5, mana (managed ya fixed): 14
zl-rtsetup: warn 1 unbound kernel thread abhi bhi RT CPUs pe ja sakte: irq/21-GPIO Key Poweroff
zl-rtsetup: done 0 fail, 1 warn
zl-rtsetup exit: 0
```

Shell wale tareeke mein 21 kernel threads ko khud hilana pada tha aur 30 ne mana kiya. zl-rtsetup pehle workqueue cpumask badalta hai, to zyada tar kworker khud housekeeping pe aa jaate hain: sirf 18 hilane pade, 1 ne mana kiya. Bacha hua `irq/21-GPIO` (power key ka IRQ thread) warn ke roop mein dikhta hai.

## Nateeje: pehle (shell) vs ab (zl-rtsetup)

| Test | Cheez | Shell (pehle) | zl-rtsetup |
|---|---|---|---|
| DL partition | har CPU pe 2 ms / 10 ms task | 4, 5th `EBUSY` | 4, 5th `EBUSY` |
| DL partition | CPU 2 bhara, CPU 3 pe | 4 | 4 |
| DL partition | ek CPU pe pin | ok | ok |
| DL partition | partition hatane pe total_bw | wapas 0.200 | wapas 0.200 |
| Noise (29 s, idle) | CPU 2 / 3: IRQ | 3 / 30 | 28 / 0 |
| Noise (29 s, idle) | CPU 2 / 3: doosre threads | 2 / 9 | 10 / 0 |
| Noise (29 s, load) | CPU 2 / 3: IRQ | 7 / 13 | 19 / 3 |
| IRQ thread | akela, p99 | 880 us | 810 us |
| IRQ thread | DL usi CPU pe, p99 | 5,650 us | 5,490 us |
| IRQ thread | DL doosre CPU pe, p99 | 920 us | 960 us |
| Sab | kernel WARN / BUG | 0 | 0 |

Sab niyam (admission, pin, alag hisaab, alagaav) bilkul wahi. Noise ki ginti dono tareekon mein bina `domain` ke 171-533 IRQ se ghat ke das-bees ke aas paas hai; CPU 2 aur 3 ke beech jo farak hai wo run se run badalta hai (pichhli baar CPU 3 zyada tha, is baar CPU 2), jo TCG ka shor hai. Timing ke number emulator ke hain.

## Galat boot line pe error

`isolcpus=managed_irq,domain,2-3` ke saath (`ZL_ISOL_DOMAIN=1`):

```text
zl-rtsetup: info RT CPUs 2-3, housekeeping 0-1, cgroup /sys/fs/cgroup/zl.rt<N>
zl-rtsetup: ok   cgroup2 mount /sys/fs/cgroup
zl-rtsetup: ok   root mein +cpuset
zl-rtsetup: FAIL zl.rt2 partition: "root invalid (partition config conflicts with housekeeping setup)" (boot line mein isolcpus=domain to nahi?)
zl-rtsetup: FAIL zl.rt3 partition: "root invalid (partition config conflicts with housekeeping setup)" (boot line mein isolcpus=domain to nahi?)
zl-rtsetup: ok   unbound workqueue cpumask = 3
zl-rtsetup: ok   unbound kernel threads housekeeping pe: 0 bheje, 1 ne mana kiya (kernel khud sambhalta hai)
zl-rtsetup: ok   IRQs housekeeping (0-1) pe: 5, mana (managed ya fixed): 14
zl-rtsetup: warn 1 unbound kernel thread abhi bhi RT CPUs pe ja sakte: irq/21-GPIO Key Poweroff
zl-rtsetup: FAIL 2 fail, 1 warn
zl-rtsetup exit: 1
```

Exit 1, aur line batati hai kya galat hai. zl-init isi pe boot ko "RT setup fail" dikhayega.

## Chalana

```bash
L="zl.dlspec=audio1:2000:10000:10000:300,touch:500:5000:5000:100"
ZL_TEST=part  ZL_ISOL=2-3 ZL_ISOL_DOMAIN=0 EXTRA="zl.rtsetup=1 $L" ./run-qemu.sh
ZL_TEST=noise ZL_PART=root ZL_ISOL=2-3 ZL_ISOL_DOMAIN=0 EXTRA="zl.rtsetup=1" ./run-qemu.sh
ZL_TEST=irq   ZL_ISOL=2-3 ZL_ISOL_DOMAIN=0 EXTRA="zl.rtsetup=1" ./run-qemu.sh
ZL_TEST=part  ZL_ISOL=2-3 EXTRA="zl.rtsetup=1 $L" ./run-qemu.sh     # galat boot line, FAIL dikhna chahiye
```

## Raw: noise run

```text
===== [1/4] osnoise idle, 30s, cpus 2-3 =====
CPU     sec     noise_us    avail_%   max1_us       HW   NMI      IRQ   SIRQ  THREAD
2        29     29000067    0.00040      3616  3760025     0       28      0      10
3        30     30000254    0.00038      2167  3878645     0        0      0       0

===== [2/4] timerlat idle, 30s, cpus 2-3 =====
CPU     irq_n   irq_avg   irq_max    thr_n   thr_avg   thr_max
2       29611     301.1    7298.7    29611     567.1    7878.0
3       29613     247.5    4894.1    29614     479.7    6235.0
(microseconds; irq = timer IRQ handler kab chala, thr = timerlat thread kab jaaga)
hackbench kis CPU pe chal sakta:      81 0-1 

===== [3/4] osnoise + hackbench load (cpus sab), 30s =====
CPU     sec     noise_us    avail_%   max1_us       HW   NMI      IRQ   SIRQ  THREAD
2        29     29000680    0.00033      3421  4305143     0       19      0       7
3        28     28000042    0.00030      4269  4096266     0        3      0       0

===== [4/4] timerlat + hackbench load (cpus sab), 30s =====
CPU     irq_n   irq_avg   irq_max    thr_n   thr_avg   thr_max
2       27218     302.4    6350.8    27218     542.3    8571.2
3       27328     270.4    7706.4    27328     528.4   17753.5
(microseconds; irq = timer IRQ handler kab chala, thr = timerlat thread kab jaaga)
load band (bache hackbench: 0)
load ke baad:
unbound kernel threads jo RT CPUs (2-3) pe ja sakte: 1
   1 irq/21-GPIO(0-3) 
unbound workqueue cpumask: 3
kernel WARN/BUG: 0
local timer IRQs (end):     11:     352749     290578      58665      58847  GIC-0   27 Level     arch_timer

===== done =====
```

## Raw: IRQ thread run

```text
===== [1/5] IRQ thread akela, CPU 2, 15s =====
irq: cpu 2, FIFO 50, period 1000 us, 15 s
RESULT irq wakes=14955 lat_avg=483 lat_p99=810 lat_max=2562 us, >1ms=41, >period=41

===== [2/5] IRQ thread + lambe DL (2 ms budget, 1.9 ms kaam) CPU 2 pe, 15s =====
irq: cpu 2, FIFO 50, period 1000 us, 15 s
RESULT irq wakes=9437 lat_avg=1030 lat_p99=5490 lat_max=6486 us, >1ms=1541, >period=1541
-- DL tasks (CPU 2):
l1       2000/10000/10000/1900     859   1655    840      8152      9970      9997     21073     0
l2       2000/10000/10000/1900     852   1693    847      7291     10000      9999     22028     0
RESULT misses=3348 overruns(SIGXCPU)=1707

===== [3/5] IRQ thread + chhote DL tukde (0.5 ms / 2.5 ms, wahi bandwidth) CPU 2 pe, 15s =====
[   64.715117] sched: DL replenish lagged too much
irq: cpu 2, FIFO 50, period 1000 us, 15 s
RESULT irq wakes=8747 lat_avg=1272 lat_p99=3760 lat_max=10605 us, >1ms=5068, >period=5068
-- DL tasks (CPU 2):
s1       500/2500/2500/475    3209   6706   3590       612      2490      2499     18112     0
s2       500/2500/2500/475    2919   6715   3880       744      2500      2499     20150     0
RESULT misses=13421 overruns(SIGXCPU)=5783

===== [4/5] IRQ thread CPU 3 pe, lambe DL CPU 2 pe (alag CPU), 15s =====
irq: cpu 3, FIFO 50, period 1000 us, 15 s
RESULT irq wakes=14873 lat_avg=517 lat_p99=960 lat_max=7165 us, >1ms=111, >period=111
-- DL tasks (CPU 2):
l1       2000/10000/10000/1900     866   1357    833      5153      9980      9997     22070     0
l2       2000/10000/10000/1900     860   1660    839      1821     10000      9999     21856     0
RESULT misses=3017 overruns(SIGXCPU)=1714

===== [5/5] IRQ thread + lambe DL, IRQ thread ko DL bana ke (0.2 ms / 1 ms), CPU 2 =====
task     run/dl/per/work      jobs   miss   skip   lat_avg   lat_p99   lat_max  resp_max moves
irqdl    200/1000/1000/20     9951   6704   5051       511       900       997     37594     0
(us; lat = activation se thread chalne tak, resp = activation se job khatam tak, moves = CPU badla)
RESULT misses=6704 overruns(SIGXCPU)=1724
-- DL tasks (CPU 2):
l1       2000/10000/10000/1900     857   1649    841      4360      9960      9989     50779     0
l2       2000/10000/10000/1900     855   1565    844      5923      9960      9998     36213     0
RESULT misses=3214 overruns(SIGXCPU)=1698

kernel WARN/BUG: 0

===== done =====
```
