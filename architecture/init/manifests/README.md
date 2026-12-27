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
| `[health] restart`, `max_restarts` | `always` / `on-failure` / `never`, kitni baar (default 3) |

`[memory]` aur `watchdog_ms` abhi nahi padhe jaate. Test manifests: [`../../kernel/qemu/test-services/`](../../kernel/qemu/test-services/), [result](../../kernel/qemu/results/2026-12-27-zl-init-services.md).

Wapas: [architecture/](../../README.md)
