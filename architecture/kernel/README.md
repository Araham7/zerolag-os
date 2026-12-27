# kernel/: Layer 1, zl-kernel

zl-kernel mainline Linux ka fork hai (alag repo [`Araham7/zl-kernel`](https://github.com/Araham7/zl-kernel), branch `zl/7.3.y`), PREEMPT_RT on, aur RT cores alag. Is repo mein kernel ka sirf config aur patch series ki copy rehti hai, kernel source nahi.

**Andar ke folders:**

- [`cmdline/`](cmdline/)
- [`config/`](config/)
- [`drivers/`](drivers/)
- [`patches/`](patches/)
- [`qemu/`](qemu/): laptop pe QEMU build, boot, cyclictest, aur RT cores ka osnoise/timerlat test
- [`rtpm/`](rtpm/)
- [`tracepoints/`](tracepoints/)

Pura design: [`docs/architecture.md`](../../docs/architecture.md), section "Layer 1: zl-kernel".

Wapas: [architecture/](../README.md)
