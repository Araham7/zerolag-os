# services/admit/

zl-admit (Layer 8): app ka RT contract check: CPU budget (`SCHED_DEADLINE` jaisa sum runtime/period), hardware rate, thermal headroom. Haan to grant, na to saaf reason aur counter-offer.

Kernel ke admission ka pehla test (QEMU, CPU 2-3): [`kernel/qemu/results/2026-12-27-sched-deadline.md`](../../kernel/qemu/results/2026-12-27-sched-deadline.md). Hisaab mein har CPU ke `fair_server` (5%) ko bhi ghataana hai.

Wapas: [architecture/](../../README.md)
