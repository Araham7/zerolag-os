# kernel/cmdline/: boot command line

CPU split ki kernel command line, board ke hisaab se. SDM845 ke liye shuruaat:

```text
isolcpus=managed_irq,6-7 nohz_full=6-7 rcu_nocbs=6-7 irqaffinity=0-3
```

`isolcpus` mein `domain` nahi hai: RT CPUs ka scheduler-domain alagaav boot ke baad zl-init cgroup v2 cpuset partition (`root`, har RT CPU ka alag) se karta hai, taaki har CPU ka apna SCHED_DEADLINE hisaab ho. Boot line mein `domain` ho to kernel wo partition banane nahi deta ([test](../qemu/results/2026-12-27-cpuset-partition.md)).

Har option kya karta hai:

| Option | Kaam |
|---|---|
| `isolcpus=managed_irq,<RT>` | managed IRQs RT CPUs se door (`domain` flag cpuset partition ke saath nahi chalta, isliye nahi) |
| `nohz_full=<RT>` | CPU pe ek hi task ho to scheduler tick band |
| `rcu_nocbs=<RT>` | RCU callbacks housekeeping CPUs pe |
| `irqaffinity=<housekeeping>` | baaki IRQs default se housekeeping CPUs pe |

QEMU mein (4 CPU, RT = 2-3): `ZL_ISOL=2-3 ./run-qemu.sh` yahi line khud banata hai. Pehla test: [`../qemu/results/2026-12-27-rt-cores-noise.md`](../qemu/results/2026-12-27-rt-cores-noise.md) (CPU 2-3 pe tick band, IRQ 30 s mein ~29,000 se 2-6).

QEMU mein `ZL_ISOL_DOMAIN=0` se `domain` hatta hai (`ZL_TEST=part` ke liye).

`domain` ke bina boot ke baad teen kaam zl-init ko karne hain, warna kernel ke background threads RT CPUs pe aate hain: unbound workqueue cpumask = housekeeping, unbound kernel threads `taskset` se housekeeping, IRQ `smp_affinity_list` = housekeeping. QEMU mein ye `zl.hkfix=1` karta hai ([test](../qemu/results/2026-12-27-partition-noise.md)). Asli OS mein ye sab [`zl-rtsetup`](../../init/rtsetup/README.md) karta hai.

Har board ka cmdline aur uska naapa hua `cyclictest` / `timerlat` number yahan likho.

Wapas: [architecture/](../../README.md)
