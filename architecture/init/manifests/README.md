# init/manifests/: service manifests

Har service ki ek TOML file (`/etc/zl/services/<name>.toml`): `class` (rt/ui/normal), `after`, `[budget]` (deadline/fifo/other, runtime/deadline/period), `[memory]` (lock, max_mb), `[health]` (watchdog, restart). Manifest ka format aur example yahan.

Wapas: [architecture/](../../README.md)
