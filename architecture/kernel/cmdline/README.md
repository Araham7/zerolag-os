# kernel/cmdline/: boot command line

CPU split ki kernel command line, board ke hisaab se. SDM845 ke liye shuruaat:

```text
isolcpus=managed_irq,domain,6-7 nohz_full=6-7 rcu_nocbs=6-7 irqaffinity=0-3
```

Har option kya karta hai:

| Option | Kaam |
|---|---|
| `isolcpus=managed_irq,domain,<RT>` | scheduler load-balance aur managed IRQs RT CPUs se door |
| `nohz_full=<RT>` | CPU pe ek hi task ho to scheduler tick band |
| `rcu_nocbs=<RT>` | RCU callbacks housekeeping CPUs pe |
| `irqaffinity=<housekeeping>` | baaki IRQs default se housekeeping CPUs pe |

QEMU mein (4 CPU, RT = 2-3): `ZL_ISOL=2-3 ./run-qemu.sh` yahi line khud banata hai. Pehla test: [`../qemu/results/2026-12-27-rt-cores-noise.md`](../qemu/results/2026-12-27-rt-cores-noise.md) (CPU 2-3 pe tick band, IRQ 30 s mein ~29,000 se 2-6).

Har board ka cmdline aur uska naapa hua `cyclictest` / `timerlat` number yahan likho.

Wapas: [architecture/](../../README.md)
