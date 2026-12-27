# ring/bench/: latency benchmark

[`zl-ring-bench.c`](zl-ring-bench.c) v0 (27 Dec): `-m spin|futex|hybrid -r HZ -n COUNT -p CPU -c CPU -f PRIO`, ek RESULT line ([result](../../kernel/qemu/results/2026-12-27-zl-ring.md)). Plan: laptop pe do processes, alag cores: 10 lakh samples, `ts_ns` se pop tak ka latency, p50/p99/p99.9/max, spin aur futex dono modes, load ke saath aur bina. Setup aur report format: [`../zl-ring.md`](../zl-ring.md) ka "Benchmark plan".

Wapas: [architecture/](../../README.md)
