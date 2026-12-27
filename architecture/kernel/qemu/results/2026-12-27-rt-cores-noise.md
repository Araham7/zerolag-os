# 2026-12-27: RT cores alag (CPU 2-3), osnoise + timerlat, QEMU TCG

**Latency aur noise_us ke number emulator ke hain, zl-kernel ke nahi.** x86 cloud machine pe arm64 TCG emulation, KVM nahi. Is run se ye pakka hota hai ki boot line sahi kaam karti hai: CPU 2-3 sach mein alag hue, unka scheduler tick band hua, aur doosre kaam unpe nahi aaye.

| Cheez | Value |
|---|---|
| Kernel | zl-kernel `zl/7.3.y` e2d66c4 (7.3.11 + backports), `defconfig` + `zl-base.config` |
| Host | x86_64 cloud VM, 4 cores, QEMU 8.2 TCG (`-cpu max`, multi-thread) |
| Guest | `-M virt -smp 4 -m 1024`, busybox initramfs |
| Test | `zl.test=noise`: osnoise aur timerlat, CPU 2-3 pe, har ek 30 s, pehle idle, phir `hackbench` load CPU 0-1 pe (`taskset`) |
| Baseline boot | `ZL_TEST=noise ZL_CPUS=2-3 ./run-qemu.sh` (koi isolation nahi) |
| Isolated boot | `ZL_TEST=noise ZL_ISOL=2-3 ./run-qemu.sh` |

Isolated boot line (script ne khud banayi):

```text
isolcpus=managed_irq,domain,2-3 nohz_full=2-3 rcu_nocbs=2-3 irqaffinity=0,1
```

Dono boots mein 0 WARNING / BUG.

## osnoise: 29-30 s mein CPU 2-3 ko kisne roka

`IRQ` = kitni baar interrupt aaya, `THREAD` = kitni baar koi doosra thread chala.

| Run | CPU | IRQ baseline | IRQ isolated | THREAD baseline | THREAD isolated |
|---|---|---|---|---|---|
| idle | 2 | 28,994 | **5** | 182 | **2** |
| idle | 3 | 28,992 | **6** | 635 | **4** |
| load CPU 0-1 pe | 2 | 24,752 | **4** | 852 | **2** |
| load CPU 0-1 pe | 3 | 24,435 | **2** | 951 | **2** |

- Baseline mein har CPU pe ~1000 IRQ/s = `HZ_1000` ka scheduler tick. Isolated mein 30 s mein sirf 2-6 IRQ: `nohz_full` ne tick band kar diya, jab CPU pe ek hi task tha.
- Baseline mein doosre threads (kworker, ksoftirqd, rcu waghera) 182-951 baar aaye; isolated mein 2-4 baar. Load CPU 0-1 pe badhne se bhi isolated CPUs pe kuch nahi badla.
- `noise_us` aur `HW` column TCG mein bekaar hain: emulator har few microsecond pe guest ka time aage khiska deta hai, jo osnoise ko "hardware noise" dikhta hai (~4.7-5.4 million baar, CPU ka ~100%). Asli hardware pe ye column hi asli number dega.

## timerlat: 1 ms timer kitni der se jaaga (microseconds)

| Run | CPU | baseline irq max | isolated irq max | baseline thread max | isolated thread max |
|---|---|---|---|---|---|
| idle | 2 | 2,411 | 720 | 2,799 | 920 |
| idle | 3 | 903 | 893 | 1,430 | 1,108 |
| load CPU 0-1 pe | 2 | 5,643 | 5,339 | 5,929 | 5,650 |
| load CPU 0-1 pe | 3 | 5,856 | 5,928 | 6,616 | 9,782 |

Yahan dono boots mein koi saaf farak nahi: average 80-340 us aur max milliseconds mein, dono taraf. Ye TCG ki wajah se hai: vCPU host ke threads hain, aur load wale vCPU host ke same 4 cores se lad rahe hain. Isolation guest ke andar ka shor hatati hai, host ka nahi. Isliye timerlat ka asli number sirf KVM ya asli board/phone pe milega.

## Raw output (isolated boot)

```text
cmdline: console=ttyAMA0 zl.test=noise zl.dur=30 zl.cpus=2-3 isolcpus=managed_irq,domain,2-3 nohz_full=2-3 rcu_nocbs=2-3 irqaffinity=0,1
isolated: 2-3  nohz_full: 2-3
===== [1/4] osnoise idle, 30s, cpus 2-3 =====
CPU     sec     noise_us    avail_%   max1_us       HW   NMI      IRQ   SIRQ  THREAD
2        29     29000048    0.00034      3613  5422901     0        5      0       2
3        29     28999998    0.00023      1659  5430946     0        6      0       4
===== [2/4] timerlat idle, 30s, cpus 2-3 =====
CPU     irq_n   irq_avg   irq_max    thr_n   thr_avg   thr_max
2       30002     135.2     720.0    30002     289.1     919.8
3       29999     112.9     892.5    29999     258.3    1108.2
===== [3/4] osnoise + hackbench load (cpus 0,1), 30s =====
2        29     29000347    0.00044      5826  5379325     0        4      0       2
3        28     27999976    0.00027      2837  5167472     0        2      0       2
===== [4/4] timerlat + hackbench load (cpus 0,1), 30s =====
2       29753     122.4    5338.7    29753     267.7    5649.5
3       29629     120.5    5927.9    29629     255.7    9781.8
```

## Raw output (baseline boot)

```text
cmdline: console=ttyAMA0 zl.test=noise zl.dur=30 zl.cpus=2-3
isolated:   nohz_full:
===== [1/4] osnoise idle, 30s, cpus 2-3 =====
2        29     29000003    0.00022      1257  4689387     0    28994      0     182
3        29     28999758    0.00103      1194  4653103     0    28992      0     635
===== [2/4] timerlat idle, 30s, cpus 2-3 =====
2       30000      83.0    2411.1    30000     339.8    2799.3
3       30001      83.0     903.3    30000     210.1    1430.3
===== [3/4] osnoise + hackbench load (cpus 0,1), 30s =====
2        29     29000306    0.00023      2140  4663940     0    24752      0     852
3        29     29000006    0.00023      1600  4681245     0    24435      0     951
===== [4/4] timerlat + hackbench load (cpus 0,1), 30s =====
2       29383     105.7    5642.7    29384     247.2    5928.6
3       29268     116.2    5856.4    29268     244.6    6615.7
```

## Matlab

- Boot line sahi hai: tick band, doosre kaam bahar. Phone pe yahi line CPU numbers badal ke lagegi (dekho [`../../cmdline/`](../../cmdline/README.md)).
- Agla asli number: arm64 KVM host ya Poco F1 pe wahi `ZL_ISOL` / `zl.test=noise` run.
