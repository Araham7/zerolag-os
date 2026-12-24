# kernel/cmdline/: boot command line

CPU split ki kernel command line, board ke hisaab se. SDM845 ke liye shuruaat:

```text
isolcpus=managed_irq,domain,6-7 nohz_full=6-7 rcu_nocbs=6-7 irqaffinity=0-3
```

Har board ka cmdline aur uska naapa hua `cyclictest` number yahan likho.

Wapas: [architecture/](../../README.md)
