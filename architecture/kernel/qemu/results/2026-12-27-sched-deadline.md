# 2026-12-27: SCHED_DEADLINE test (audio/touch jaise tasks), CPU 2-3, QEMU TCG

**Deadline miss aur latency ke number emulator ke hain, zl-kernel ke nahi.** x86 cloud machine pe arm64 TCG emulation, KVM nahi. Is run se ye pakka hota hai ki SCHED\_DEADLINE ke niyam (admission, affinity, overrun signal) zl-kernel pe sahi kaam karte hain aur isolated CPUs pe DL task chal sakte hain. Timing ka asli test KVM ya phone pe.

| Cheez | Value |
|---|---|
| Kernel | zl-kernel `zl/7.3.y` e2d66c4 (7.3.11 + backports), `defconfig` + `zl-base.config`, koi kernel change nahi |
| Host | x86_64 cloud VM, 4 cores, QEMU 8.2 TCG (`-cpu max`, multi-thread) |
| Guest | `-M virt -smp 4 -m 1024`, busybox initramfs |
| Test program | [`../zl-dltest.c`](../zl-dltest.c) (static arm64, initramfs mein `/usr/bin/zl-dltest`) |
| Boot | `ZL_TEST=dl ZL_ISOL=2-3 ./run-qemu.sh` (CPU 2-3 alag, housekeeping 0-1) |

## Test kya karta hai

```mermaid
flowchart LR
    A["thread: affinity 2-3"] --> B["sched_setattr<br/>SCHED_DEADLINE<br/>runtime/deadline/period"]
    B -->|"kernel: bandwidth bachi?"| Cadmission
    C -->|"haan"| D["har period: jaago,<br/>work jitna CPU,<br/>sched_yield()"]
    C -->|"nahi: EBUSY"| E["task mana"]
    D --> F["ginti: lateness,<br/>deadline miss,<br/>SIGXCPU overrun"]
```

- **lateness:** period shuru hone ke kitni der baad thread sach mein chala
- **miss:** job deadline ke baad khatam hua, ya poora period chhoot gaya (`skip`)
- **overrun:** thread ne apne runtime budget se zyada maanga, kernel ne `SIGXCPU` bheja (`SCHED_FLAG_DL_OVERRUN`)

`zl.test=dl` ke 7 hisse: [1-2] admission CPU 2-3 aur 0-1 pe, [3] ek CPU pe pin, [4] DL tasks idle, [5] hackbench load CPU 0-1 pe, [6] load + CPU 2-3 pe normal (CFS) busy loop, [7] jaan bujh ke budget se zyada kaam.

## Jo pakka hua (TCG mein bhi sahi, kyunki ye timing pe nirbhar nahi)

1. **Admission control kaam karta hai.** 2 ms / 10 ms (bw 0.2) ke task: CPU 2-3 pe 9 mile, 10th ko `EBUSY`. CPU 0-1 pe bhi 9. Hisaab: is kernel pe `sched_rt_runtime_us = 1000000` (limit 100%), lekin har CPU pe kernel ka `fair_server` (normal tasks ke liye DL server, 50 ms / 1 s = 0.05) pehle se bandwidth leta hai. 2 CPU = 2.0 - 0.1 = 1.9, to 9 x 0.2 = 1.8 milta hai, 10 x 0.2 = 2.0 nahi. Docs mein "default limit 95%" likha tha; is kernel pe asal mein 100% limit hai aur 5% fair_server ka hissa hai, nateeja wahi 95%.
2. **`isolcpus=domain` ke saath DL chalta hai.** CPU 2-3 dono ek root domain mein aate hain (housekeeping 0-1 alag). DL thread ki affinity poore 2-3 ki honi chahiye:
   - affinity sirf {2} rakh ke DL lagao: `EPERM` (mana)
   - affinity 2-3 pe DL: ok
   - DL lagne ke baad affinity {2} karo: `EBUSY` (mana)
   Matlab ek DL thread ko ek CPU pe pin nahi kar sakte; 2-3 ke beech kernel khud global EDF se baantega (`moves` column). Har CPU ka alag DL thread chahiye to har CPU ka alag root domain (cpuset partition `root`) banana padega; wo agla test hai.
3. **Overrun pakda jaata hai.** [7] mein work 1.5 ms, budget 1 ms: har period miss aaya (998/1000) aur kernel ne `SIGXCPU` bheja. zl-init ka miss counter isi pe banega.
4. **Normal tasks DL ko nahi hila paate.** [6] mein CPU 2-3 pe har CPU ka ek CFS busy loop bhi tha; audio tasks ke miss idle wale run jitne hi rahe (halka run: 5-37 vs 26, bhaari run: idle se kam), jo farak hai wo TCG ka shor hai. DL sabse upar ki class hai, aur CFS ko sirf fair_server ka 5% milta hai.
5. Koi WARN, BUG, lockup nahi. Ek baar `sched: DL replenish lagged too much` aaya (kernel ka info message jab replenish timer bahut der se chale), jo TCG ke slow timer se hai.

## Timing (TCG, sirf andaaza)

Halka run: audio 2 ms budget pe 0.3 ms kaam, touch 0.5 ms budget / 5 ms period pe 0.1 ms kaam, har hissa 20 s.

| Run | audio1 miss / jobs | audio2 miss / jobs | touch miss / periods |
|---|---|---|---|
| idle | 26 / 1990 | 26 / 1988 | 3933 / ~4000 |
| hackbench CPU 0-1 pe | 32 / 1980 | 31 / 1981 | 3826 / ~4000 |
| hackbench + CFS hog CPU 2-3 pe | 37 / 1998 | 5 / 1997 | 3404 / ~4000 |

Bhaari run (brief wale numbers: audio 2 ms budget pe 1.5 ms kaam, touch 0.3 ms / 1 ms pe 0.2 ms): audio ke ~1,850 jobs mein ~2,300 miss, touch lagbhag har period miss, har hisse mein.

Kyun: TCG mein har syscall, timer IRQ aur context switch sau microseconds tak le leta hai (pehle ke cyclictest mein bhi average ~800 us tha). Ye overhead thread ke budget mein judta hai: 0.5 ms ke touch budget mein 0.1 ms kaam bhi poora nahi hota, budget khatam, `SIGXCPU`, task agle period tak ruk jaata hai, aur ek miss se agla period bhi chhoot jaata hai. Jitna kaam budget ke paas, utne zyada miss. Isi program ko x86 cloud machine ke apne kernel pe (zl-kernel nahi) chalaya to audio (2 ms / 10 ms, 1.5 ms kaam) ke 200 jobs mein 0 miss aaye, yaani program ka hisaab sahi hai, gadbad emulator ki speed se hai.

**Asli sawaal (audio ki deadline load mein kabhi miss hoti hai ya nahi) ka jawab TCG nahi de sakta.** Ye arm64 KVM ya Poco F1 pe chalana hai: `ZL_TEST=dl ZL_ISOL=2-3 ./run-qemu.sh`, phone pe `zl.test=dl zl.cpus=6-7`.

## Aage

1. KVM/phone pe wahi run: target 0 miss, audio ka `lat_max` 100 us ke aas paas.
2. cpuset partition `root` se CPU 2 aur 3 ke alag root domain, taaki har RT CPU ka apna DL hisaab ho.
3. Ek DL task + RT (FIFO) IRQ thread saath: audio driver ka IRQ thread FIFO pe, consumer DL pe.

## Raw output: halka run

```text
cmdline: console=ttyAMA0 zl.test=dl zl.dur=20 zl.cpus=2-3 isolcpus=managed_irq,domain,2-3 nohz_full=2-3 rcu_nocbs=2-3 irqaffinity=0,1 zl.dlspec=audio1:2000:10000:10000:300,audio2:2000:10000:10000:300,touch:500:5000:5000:100
isolated: 2-3  nohz_full: 2-3
test cpus: 2-3
load cpus (hackbench): 0,1
DL limit: sched_rt_runtime_us=1000000 sched_rt_period_us=1000000
fair_server cpu0: runtime 50000000 ns / period 1000000000 ns
fair_server cpu1: runtime 50000000 ns / period 1000000000 ns
fair_server cpu2: runtime 50000000 ns / period 1000000000 ns
fair_server cpu3: runtime 50000000 ns / period 1000000000 ns
dl tasks: audio1:2000:10000:10000:300 audio2:2000:10000:10000:300 touch:500:5000:5000:100

===== [1/7] admission: 2 ms / 10 ms tasks on CPUs 2-3 =====
admit: cpus 2-3 (2), task 2000/10000 us (bw 0.200), limit 1000000/1000000 = 100% per CPU
admit: fair_server in CPUs pe 0.100 leta hai -> hisaab se 9 task milne chahiye (fair_server ke bina 10)
RESULT admitted=9, next=Device or resource busy, sum bw=1.800 of 2 CPUs

===== [2/7] admission: 2 ms / 10 ms tasks on housekeeping CPUs 0,1 =====
admit: cpus 0,1 (2), task 2000/10000 us (bw 0.200), limit 1000000/1000000 = 100% per CPU
admit: fair_server in CPUs pe 0.100 leta hai -> hisaab se 9 task milne chahiye (fair_server ke bina 10)
RESULT admitted=9, next=Device or resource busy, sum bw=1.800 of 2 CPUs

===== [3/7] ek CPU pe pin (CPU 2) =====
RESULT pin: affinity {2} -> DL: Operation not permitted
RESULT pin: affinity root domain -> DL: ok
RESULT pin: DL ke baad affinity {2}: Device or resource busy

===== [4/7] DL tasks idle, 20s, cpus 2-3 =====
task     run/dl/per/work      jobs   miss   skip   lat_avg   lat_p99   lat_max  resp_max moves
audio1   2000/10000/10000/300    1990     26     11       501      9240      9931     32158  1449
audio2   2000/10000/10000/300    1988     26     13      2296      9170      9953     35231  1290
touch    500/5000/5000/100     151   3933   3788      2424      4990      4999    490958    71
(us; lat = activation se thread chalne tak, resp = activation se job khatam tak, moves = CPU badla)
RESULT misses=3985 overruns(SIGXCPU)=1384

===== [5/7] DL tasks + hackbench load (cpus 0,1), 20s =====
task     run/dl/per/work      jobs   miss   skip   lat_avg   lat_p99   lat_max  resp_max moves
audio1   2000/10000/10000/300    1980     32     19      1955      6220      9101     19738  1498
audio2   2000/10000/10000/300    1981     31     19      2042      6190      9773     24300  1723
touch    500/5000/5000/100    1116   3826   2876      3234      4830      4969    104103   651
(us; lat = activation se thread chalne tak, resp = activation se job khatam tak, moves = CPU badla)
RESULT misses=3889 overruns(SIGXCPU)=795

===== [6/7] DL tasks + hackbench + CPU hog on 2-3 (normal tasks), 20s =====
task     run/dl/per/work      jobs   miss   skip   lat_avg   lat_p99   lat_max  resp_max moves
audio1   2000/10000/10000/300    1998     37      3       567      9720      9986     14577  1288
audio2   2000/10000/10000/300    1997      5      4       591      6770      9226     25162  1304
touch    500/5000/5000/100    1510   3404   2489      2669      4930      4983    129361   910
(us; lat = activation se thread chalne tak, resp = activation se job khatam tak, moves = CPU badla)
RESULT misses=3446 overruns(SIGXCPU)=1227
load band (bache hackbench: 0)

===== [7/7] overrun check: work 1.5 ms > runtime 1 ms (miss aane chahiye), 10s =====
task     run/dl/per/work      jobs   miss   skip   lat_avg   lat_p99   lat_max  resp_max moves
over     1000/10000/10000/1500     305    998    694      8980      9870      9995    140252   230
(us; lat = activation se thread chalne tak, resp = activation se job khatam tak, moves = CPU badla)
RESULT misses=998 overruns(SIGXCPU)=554
```

## Raw output: bhaari run (default `zl.dlspec`, `ZL_DUR=30`)

```text
cmdline: console=ttyAMA0 zl.test=dl zl.dur=30 zl.cpus=2-3 isolcpus=managed_irq,domain,2-3 nohz_full=2-3 rcu_nocbs=2-3 irqaffinity=0,1 
isolated: 2-3  nohz_full: 2-3
test cpus: 2-3
load cpus (hackbench): 0,1
DL limit: sched_rt_runtime_us=1000000 sched_rt_period_us=1000000
fair_server cpu0: runtime 50000000 ns / period 1000000000 ns
fair_server cpu1: runtime 50000000 ns / period 1000000000 ns
fair_server cpu2: runtime 50000000 ns / period 1000000000 ns
fair_server cpu3: runtime 50000000 ns / period 1000000000 ns
dl tasks: audio1:2000:10000:10000:1500 audio2:2000:10000:10000:1500 touch:300:1000:1000:200

===== [1/7] admission: 2 ms / 10 ms tasks on CPUs 2-3 =====
admit: cpus 2-3 (2), task 2000/10000 us (bw 0.200), limit 1000000/1000000 = 100% per CPU
admit: fair_server in CPUs pe 0.100 leta hai -> hisaab se 9 task milne chahiye (fair_server ke bina 10)
RESULT admitted=9, next=Device or resource busy, sum bw=1.800 of 2 CPUs

===== [2/7] admission: 2 ms / 10 ms tasks on housekeeping CPUs 0,1 =====
admit: cpus 0,1 (2), task 2000/10000 us (bw 0.200), limit 1000000/1000000 = 100% per CPU
admit: fair_server in CPUs pe 0.100 leta hai -> hisaab se 9 task milne chahiye (fair_server ke bina 10)
RESULT admitted=9, next=Device or resource busy, sum bw=1.800 of 2 CPUs

===== [3/7] ek CPU pe pin (CPU 2) =====
RESULT pin: affinity {2} -> DL: Operation not permitted
RESULT pin: affinity root domain -> DL: ok
RESULT pin: DL ke baad affinity {2}: Device or resource busy

===== [4/7] DL tasks idle, 30s, cpus 2-3 =====
task     run/dl/per/work      jobs   miss   skip   lat_avg   lat_p99   lat_max  resp_max moves
audio1   2000/10000/10000/1500    1852   2436   1146      5679      9970      9999     62231   901
audio2   2000/10000/10000/1500    1851   2263   1145      4559      9940      9999     98886   911
touch    300/1000/1000/200    3979  29921  26017       413      1000       999     85141  1968
(us; lat = activation se thread chalne tak, resp = activation se job khatam tak, moves = CPU badla)
RESULT misses=34620 overruns(SIGXCPU)=9316

===== [5/7] DL tasks + hackbench load (cpus 0,1), 30s =====
task     run/dl/per/work      jobs   miss   skip   lat_avg   lat_p99   lat_max  resp_max moves
audio1   2000/10000/10000/1500    1946   2161   1053      4465      9930      9998     52354   963
audio2   2000/10000/10000/1500    1954   2192   1044      4963      9930      9998     46656   938
touch    300/1000/1000/200    4172  29811  25815       609      1000       999     55890  2089
(us; lat = activation se thread chalne tak, resp = activation se job khatam tak, moves = CPU badla)
RESULT misses=34164 overruns(SIGXCPU)=8444

===== [6/7] DL tasks + hackbench + CPU hog on 2-3 (normal tasks), 30s =====
task     run/dl/per/work      jobs   miss   skip   lat_avg   lat_p99   lat_max  resp_max moves
audio1   2000/10000/10000/1500    2201   1685    799      4528      9920      9996     43721  1055
audio2   2000/10000/10000/1500    2111   1900    888      4776      9550      9993     64188  1001
touch    300/1000/1000/200    3919  29838  26062       445      1000       999     57223  1930
(us; lat = activation se thread chalne tak, resp = activation se job khatam tak, moves = CPU badla)
RESULT misses=33423 overruns(SIGXCPU)=7510
load band (bache hackbench: 0)

===== [7/7] overrun check: work 1.5 ms > runtime 1 ms (miss aane chahiye), 10s =====
task     run/dl/per/work      jobs   miss   skip   lat_avg   lat_p99   lat_max  resp_max moves
over     1000/10000/10000/1500     300    998    698      7582      9990      9997     99994   242
(us; lat = activation se thread chalne tak, resp = activation se job khatam tak, moves = CPU badla)
RESULT misses=998 overruns(SIGXCPU)=618
```
