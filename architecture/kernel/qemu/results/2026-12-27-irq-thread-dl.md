# 2026-12-27: audio IRQ thread (SCHED_FIFO) aur DL task ek hi RT CPU pe, QEMU TCG

**Latency ke number emulator ke hain.** TCG mein IRQ thread akela bhi ~0.5 ms der se jaagta hai (asli phone pe ye 10-50 us hona chahiye). Isliye yahan sirf farak dekho: DL task saath hone pe kitna badla, aur alag CPU pe kuch badla ya nahi.

| Cheez | Value |
|---|---|
| Kernel | zl-kernel `zl/7.3.y` e2d66c4, `defconfig` + `zl-base.config`, koi kernel change nahi |
| Host / guest | x86_64 cloud VM 4 cores, QEMU 8.2 TCG, `-M virt -smp 4 -m 1024` |
| Boot | `ZL_TEST=irq ZL_ISOL=2-3 ZL_ISOL_DOMAIN=0 ZL_DUR=15 EXTRA="zl.hkfix=1" ./run-qemu.sh` |
| Setup | har RT CPU ka `root` cpuset partition + `zl.hkfix=1` ([pichhla test](2026-12-27-partition-noise.md)) |
| Program | `zl-dltest irq DUR CPU 1000 50`: SCHED_FIFO 50 thread, har 1 ms pe absolute timer se jaagta hai, der naapta hai ([`../zl-dltest.c`](../zl-dltest.c)) |

## Sawaal

Phone pe audio chip ka IRQ ek kernel thread (`irq/NN-...`, SCHED_FIFO 50) mein chalta hai, aur audio ka consumer ek SCHED_DEADLINE task hoga. Linux mein **DL class FIFO se upar hai**: jab tak usi CPU pe koi DL task apna budget chala raha hai, FIFO IRQ thread ruka rehta hai. To IRQ thread kitna late hota hai?

```mermaid
flowchart LR
    T["1 ms timer<br/>(audio period)"] --> F["FIFO 50 thread<br/>(IRQ thread jaisa)"]
    D["DL tasks<br/>2 x 2 ms / 10 ms"] -->|"DL > FIFO:<br/>pehle DL chalega"| C["ek hi CPU"]
    F --> C
```

## Nateeja (15 s har hissa, FIFO thread ki wake latency, us)

| Run | wakes (15,000 hone chahiye) | avg | p99 | max | 1 ms se zyada late |
|---|---|---|---|---|---|
| [1] IRQ thread akela, CPU 2 | 14,918 | 497 | 880 | 5,532 | 70 |
| [2] + lambe DL tukde CPU 2 pe (2 x 2 ms budget / 10 ms) | 10,345 | 970 | **5,650** | **13,975** | **1,477** |
| [3] + chhote DL tukde CPU 2 pe (2 x 0.5 ms / 2.5 ms, wahi bandwidth) | 7,532 | 1,330 | 3,660 | 9,125 | 5,406 |
| [4] IRQ thread CPU 3 pe, lambe DL CPU 2 pe | 14,909 | 495 | 920 | 5,054 | 73 |

1. **Ek hi CPU pe DL task IRQ thread ko rokta hai.** [2] mein p99 880 se 5,650 us, ~10% wakes 1 ms se zyada late, aur 4,500 periods poore chhoot gaye. Ye theory jaisa hi hai: DL ka ek job jitna lamba, IRQ thread utna ruk sakta hai.
2. **Alag CPU pe bilkul asar nahi.** [4] ke number [1] jaise hi (497/880 vs 495/920). Root partition ka alagaav yahan bhi saaf.
3. **Chhote DL tukde:** theory mein IRQ thread ki sabse lambi der DL ke ek tukde (0.5 ms) tak ghat jaani chahiye. TCG mein p99 aur max ghate (5,650 se 3,660, 13,975 se 9,125), lekin average aur "1 ms se late" badh gaye, kyunki TCG mein har DL activation ka overhead bahut bada hai aur 0.475 ms kaam 0.5 ms budget mein poora nahi hota (lagatar overrun). **Ye wala sawaal TCG tay nahi kar sakta,** KVM/phone pe dobara.
4. **IRQ consumer ko hi DL bana ke (0.2 ms / 1 ms)** ([5] neeche raw mein): TCG mein 0.2 ms budget mein 20 us kaam bhi overhead ki wajah se nahi hota (8,771 miss), jaisa pichhle touch test mein. Ye bhi KVM/phone pe.
5. 0 WARN / BUG. RT CPUs ke partition aur hk fix wahi rahe, kernel code nahi badla.

## Design ke liye matlab

- **Audio IRQ thread aur bhaari DL kaam alag RT CPU pe.** Jaise phone pe CPU 6: audio/touch ke IRQ threads (FIFO) + halke kaam, CPU 7: bhaari DL kaam (frame deadline, sensor fusion). Ye TCG mein bhi saaf dikha.
- Agar ek hi CPU pe dono rakhne pade, to us CPU ke DL tasks ka **runtime chhota** rakho (lambi job ki jagah chhote tukde): IRQ thread ki sabse lambi der lagbhag ek DL job ke runtime jitni hoti hai. zl-admitd ko IRQ wale CPU pe max runtime ki seema rakhni chahiye. Asli fayda phone pe naap ke tay karna.
- IRQ thread ko CPU pe pin karna: driver load ke baad `/proc/irq/N/smp_affinity_list` (IRQ ke saath uska thread bhi wahi CPU leta hai). Ye zl-hwd ka kaam.

## Aage

1. KVM/phone pe yahi `zl.test=irq` run: asli wake latency, aur chhote DL tukdon ka fayda.
2. Asli IRQ thread ke saath: QEMU ke virtio ya timer IRQ ko RT CPU pe le ja ke uske `irq/NN` thread ki der naapna.

## Raw output

```text
cmdline: console=ttyAMA0 zl.test=irq zl.dur=15 zl.cpus=2-3 isolcpus=managed_irq,2-3 nohz_full=2-3 rcu_nocbs=2-3 irqaffinity=0,1 zl.hkfix=1
isolated:   nohz_full: 2-3
test cpus: 2-3

===== [0/5] har RT CPU ka root partition =====
zl-rt2: cpus=2 partition=root
zl-rt3: cpus=3 partition=root
root cgroup: cpus.effective=0-1 cpus.isolated=
hk_fix: workqueue cpumask=3, kthreads housekeeping pe bheje: 21, mana: 30, IRQs bheje: 5
unbound kernel threads jo RT CPUs (2-3) pe ja sakte: 1
   1 irq/21-GPIO(0-3) 
unbound workqueue cpumask: 3

===== [1/5] IRQ thread akela, CPU 2, 15s =====
irq: cpu 2, FIFO 50, period 1000 us, 15 s
RESULT irq wakes=14918 lat_avg=497 lat_p99=880 lat_max=5532 us, >1ms=70, >period=70

===== [2/5] IRQ thread + lambe DL (2 ms budget, 1.9 ms kaam) CPU 2 pe, 15s =====
irq: cpu 2, FIFO 50, period 1000 us, 15 s
RESULT irq wakes=10345 lat_avg=970 lat_p99=5650 lat_max=13975 us, >1ms=1477, >period=1477
-- DL tasks (CPU 2):
l1       2000/10000/10000/1900     861   1658    837      8666      9980      9999     32919     0
l2       2000/10000/10000/1900     862   1687    836      8012     10000      9995     30174     0
RESULT misses=3345 overruns(SIGXCPU)=1708

===== [3/5] IRQ thread + chhote DL tukde (0.5 ms / 2.5 ms, wahi bandwidth) CPU 2 pe, 15s =====
[   78.299176] sched: DL replenish lagged too much
irq: cpu 2, FIFO 50, period 1000 us, 15 s
RESULT irq wakes=7532 lat_avg=1330 lat_p99=3660 lat_max=9125 us, >1ms=5406, >period=5406
-- DL tasks (CPU 2):
s1       500/2500/2500/475    2939   6752   3861      1038      2490      2499     30740     0
s2       500/2500/2500/475    3116   6562   3683      1583      2490      2499     28123     0
RESULT misses=13314 overruns(SIGXCPU)=5864

===== [4/5] IRQ thread CPU 3 pe, lambe DL CPU 2 pe (alag CPU), 15s =====
irq: cpu 3, FIFO 50, period 1000 us, 15 s
RESULT irq wakes=14909 lat_avg=495 lat_p99=920 lat_max=5054 us, >1ms=73, >period=73
-- DL tasks (CPU 2):
l1       2000/10000/10000/1900     858   1581    841      7192      9980      9998     21100     0
l2       2000/10000/10000/1900     874   1678    824      8888     10000      9999     20985     0
RESULT misses=3259 overruns(SIGXCPU)=1711

===== [5/5] IRQ thread + lambe DL, IRQ thread ko DL bana ke (0.2 ms / 1 ms), CPU 2 =====
task     run/dl/per/work      jobs   miss   skip   lat_avg   lat_p99   lat_max  resp_max moves
irqdl    200/1000/1000/20     9538   8771   5465       596      1000       999     38188     0
(us; lat = activation se thread chalne tak, resp = activation se job khatam tak, moves = CPU badla)
RESULT misses=8771 overruns(SIGXCPU)=1359
-- DL tasks (CPU 2):
l1       2000/10000/10000/1900     855   1403    845      4210      9960      9998     34021     0
l2       2000/10000/10000/1900     856   1672    844      2639      9990      9994     30419     0
RESULT misses=3075 overruns(SIGXCPU)=1725

kernel WARN/BUG: 0

===== done =====
```
