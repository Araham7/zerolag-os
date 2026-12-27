# services/admit/

zl-admitd (Layer 8): app ka RT contract check: CPU budget (`SCHED_DEADLINE` jaisa sum runtime/period), hardware rate, thermal headroom. Haan to grant, na to saaf reason aur counter-offer.

Kernel ke admission ka pehla test (QEMU, CPU 2-3): [`kernel/qemu/results/2026-12-27-sched-deadline.md`](../../kernel/qemu/results/2026-12-27-sched-deadline.md). Hisaab mein har CPU ke `fair_server` (5%) ko bhi ghataana hai.

Har RT CPU ka apna cpuset partition (`root`) hone pe hisaab per-CPU hai: har CPU pe ~0.95, ek CPU ka bacha budget doosre CPU ke task ko nahi milta. QEMU mein 2 ms / 10 ms ke 4 task per CPU mile, 5th `EBUSY` ([result](../../kernel/qemu/results/2026-12-27-cpuset-partition.md)). zl-admitd ko task ke liye CPU chun ke usi CPU ke budget se check karna hai.

Jis RT CPU pe audio/touch ke IRQ threads (FIFO) hain, wahan DL tasks un threads ko rokte hain (DL class FIFO se upar). To zl-admitd bhaari DL kaam ko IRQ wale CPU se alag CPU pe rakhe, ya us CPU pe ek DL job ka max runtime chhota rakhe ([test](../../kernel/qemu/results/2026-12-27-irq-thread-dl.md)).

Wapas: [architecture/](../../README.md)
