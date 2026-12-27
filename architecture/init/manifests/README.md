# init/manifests/: service manifests

Har service ki ek TOML file (`/etc/zl/services/<naam>.toml`, file naam ke order mein padhi jaati hain). [`zl-init`](../zl-init/README.md) abhi ye keys padhta hai:

| Key | Matlab |
|---|---|
| `name`, `exec` | service ka naam, program aur uske args (space se alag) |
| `class` | `rt` (apne RT CPU ke `zl.rtN` cgroup mein) ya `normal` |
| `cpu` | `rt` ke liye RT CPU |
| `after` | in services ke baad shuru ho (`["a", "b"]`) |
| `[budget] policy` | `deadline`, `fifo` ya `other` |
| `runtime_us`, `deadline_us`, `period_us` | DL budget (deadline na do to = period) |
| `priority` | `fifo` priority (default 50) |
| `overrun` | `throttle` (default, kernel agle period tak rokta hai) ya `kill` (`SIGXCPU`, ginti, restart) |
| `after_ready` | `true` = budget tab lagao jab service [`zl_service_ready()`](../zl-init/zl_service.h) bheje (default `false`) |
| `ready_timeout_ms` | itne mein ready nahi to service band (default 3000) |
| `[memory] lock` | `true` = service ready se pehle mlockall kare, zl-init `VmLck` dekhta hai |
| `[memory] max_mb` | `RLIMIT_AS` |
| `[health] restart`, `max_restarts` | `always` / `on-failure` / `never`, kitni baar (default 3) |
| `[health] watchdog_ms` | service itne ms mein `zl_service_alive()` na bheje to band + restart niyam (0 = watchdog nahi) ([result](../../kernel/qemu/results/2026-12-27-zl-init-watchdog.md)) |

Test manifests: [`../../kernel/qemu/test-services/`](../../kernel/qemu/test-services/), [result](../../kernel/qemu/results/2026-12-27-zl-init-services.md).

Wapas: [architecture/](../../README.md)
