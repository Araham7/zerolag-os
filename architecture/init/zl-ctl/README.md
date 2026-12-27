# init/zl-ctl/: zl-ctl CLI

`/run/zl/init.sock` pe baat karne wala CLI: `zl-ctl status` (har service ka state, CPU, budget, deadline misses), `zl-ctl latency` (har chain ka p50/p99/max).

Abhi (27 Dec): socket aur CLI nahi bana. zl-init har badlaav pe halat `/run/zl/services` file mein likhta hai (SERVICE, STATE, PID, CPU, POLICY, BUDGET, RESTARTS, OVERRUNS, EXIT), to `cat /run/zl/services` hi abhi ka `zl-ctl status` hai.

Wapas: [architecture/](../../README.md)
