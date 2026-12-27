# init/zl-ctl/: zl-ctl CLI

[`zl-ctl.c`](zl-ctl.c): zl-init ke control socket `/run/zl/init.sock` pe baat karne wala chhota CLI (C, sirf libc). Socket sirf root ke liye (`srwx------`, zl-init `SO_PEERCRED` se uid 0 check karta hai).

| Command | Kaam |
|---|---|
| `zl-ctl status` | har service: STATE, PID, CPU, POLICY, BUDGET, RESTARTS, OVERRUNS, EXIT, MLOCK_KB, WATCHDOG_KILLS |
| `zl-ctl start NAME` | band service chalao (DL ho to kernel mana kar sakta hai: `ERR`) |
| `zl-ctl stop NAME` | SIGTERM, service `stopped`, restart niyam nahi lagta |
| `zl-ctl restart NAME` | band karke dobara chalao, restart ginti nahi badhti |

Exit code: 0 = OK, 1 = ERR ya socket nahi mila, 2 = galat use. Test: [result](../../kernel/qemu/results/2026-12-27-zl-ctl.md).

Baaki: `zl-ctl latency` (har chain ka p50/p99/max), jab zl-ring aur latency counters banenge.

Wapas: [architecture/](../../README.md)
