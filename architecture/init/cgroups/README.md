# init/cgroups/: CPU partitions

Har RT CPU N ka apna cgroup `zl.rtN`: `cpuset.cpus` = N, `cpuset.cpus.partition` = `root` (apna root domain, apna SCHED_DEADLINE hisaab). zl-kernel pe test kiya (QEMU): `isolated` partition mein RT CPUs ek saanjhe root domain mein jaate hain aur ek CPU pe DL mana hai, isliye DL CPUs ke liye `root` hi; aur boot line mein `isolcpus=domain` ho to `root` partition nahi banta ([result](../../kernel/qemu/results/2026-12-27-cpuset-partition.md)). Ye cgroups [`zl-rtsetup`](../rtsetup/README.md) banata hai. `zl.ui` aur `zl.normal` baaki.

Wapas: [architecture/](../../README.md)
