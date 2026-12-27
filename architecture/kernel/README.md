# kernel/: Layer 1, zl-kernel

zl-kernel mainline Linux ka fork hai (alag repo [`Araham7/zl-kernel`](https://github.com/Araham7/zl-kernel), branch `zl/7.3.y`), PREEMPT_RT on, aur RT cores alag. Is repo mein kernel ka sirf config aur patch series ki copy rehti hai, kernel source nahi.

**Andar ke folders:**

- [`cmdline/`](cmdline/)
- [`config/`](config/)
- [`drivers/`](drivers/)
- [`patches/`](patches/)
- [`qemu/`](qemu/): laptop pe QEMU build, boot, cyclictest, RT cores ka osnoise/timerlat test, aur SCHED_DEADLINE test (`zl-dltest`)
- [`rt-power/`](rt-power/)
- [`tracepoints/`](tracepoints/)

**Abhi tak (2026-12-27):** `zl/7.3.y` = 7.3.11 + chune hue upstream fixes; QEMU mein PREEMPT_RT boot, cyclictest, aur RT cores (CPU 2-3) alag karke osnoise/timerlat test ho gaya ([result](qemu/results/2026-12-27-rt-cores-noise.md)), aur CPU 2-3 pe SCHED_DEADLINE test: admission (9 audio task mile, 10th mana), affinity ke niyam, overrun signal sahi ([result](qemu/results/2026-12-27-sched-deadline.md)). Phir har RT CPU ka apna cpuset partition (`root`): CPU 2 aur 3 ka DL hisaab alag, har CPU pe 4 audio task, DL task ek CPU pe pin ([result](qemu/results/2026-12-27-cpuset-partition.md)); iske liye boot line ke `isolcpus` se `domain` hataya. `domain` hatne se kernel ke background threads CPU 2-3 pe aa gaye the; boot script ka `zl.hkfix=1` unhe aur workqueue/IRQs ko CPU 0-1 pe bhejta hai, aur CPU 2-3 phir shant ([result](qemu/results/2026-12-27-partition-noise.md)). Phir audio IRQ thread (FIFO) + DL task: ek CPU pe DL IRQ thread ko rokta hai (DL class FIFO se upar), alag CPU pe asar nahi ([result](qemu/results/2026-12-27-irq-thread-dl.md)). Ye poora RT CPU setup ab C program [`zl-rtsetup`](../init/rtsetup/README.md) karta hai, teeno test uske saath bhi wahi ([result](qemu/results/2026-12-27-zl-rtsetup.md)). Baaki: asli hardware pe number, `rt-power/`, `patches/` mein series ki copy, board config.

Pura design: [`docs/architecture.md`](../../docs/architecture.md), section "Layer 1: zl-kernel".

Wapas: [architecture/](../README.md)
