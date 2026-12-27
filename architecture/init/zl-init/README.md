# init/zl-init/: zl-init, ZeroLag OS ka PID 1

Kernel ke baad sabse pehle chalne wala program, C mein ([`zl-init.c`](zl-init.c), ek file, sirf libc, ~780 line). Mounts, RT setup, manifest se services, main program, zombie safai, aur `/run/zl/init.sock` control socket ([`zl-ctl`](../zl-ctl/README.md)). Watchdog bhi (`[health] watchdog_ms`).

```mermaid
flowchart TB
    K["kernel: rdinit=/sbin/zl-init<br/>(phone pe init=/sbin/zl-init)"] --> M["mount: /proc /sys /dev /dev/pts<br/>/dev/shm /run /tmp debugfs tracefs"]
    M --> C["/proc/cmdline padho:<br/>zl.rt, zl.hk, zl.run, zl.respawn"]
    C --> R["zl-rtsetup --rt zl.rt<br/>(fail ho to log, boot chalta rahe)"]
    R --> SV["services: zl.svcdir/*.toml<br/>after order, CPU, DL/FIFO budget"]
    SV --> S["main program: zl.run<br/>(apna session, /dev/console)"]
    S --> L["loop: signalfd<br/>SIGCHLD = har bachcha saaf (zombie nahi)"]
    L -->|"main khatam"| P{"zl.respawn bacha?"}
    P -->|"haan"| S
    P -->|"nahi"| O["SIGTERM sabko, SIGKILL, sync, power off"]
    L -->|"SIGTERM / SIGINT / SIGUSR1"| O2["power off / reboot / halt"]
```

## Kernel cmdline

| Option | Kaam | Default |
|---|---|---|
| `zl.rt=LIST` | RT CPUs, [`zl-rtsetup`](../rtsetup/README.md) ko jaata hai | khaali = RT setup nahi |
| `zl.hk=LIST` | housekeeping CPUs (`--hk`) | baaki online CPUs |
| `zl.run=PATH` | main program | `/bin/sh` |
| `zl.respawn=N` | main program khatam ho to N baar dobara | 0 |
| (service ko) `ZL_READY_FD`, `ZL_MEMORY_LOCK` | zl-init service ke environment mein deta hai, `zl_service.h` padhta hai | |
| `zl.svcdir=DIR` | services ki manifest files | `/etc/zl/services` |

Har kadam ka log `[ boot se seconds] zl-init: ...` console pe aur `/run/zl/boot.log` mein. PID 1 kabhi exit nahi karta (exit = kernel panic): har galti sirf log hoti hai.

## Services

Har service ki ek `.toml` file (format: [`../manifests/`](../manifests/README.md)). zl-init file naam ke order mein padhta hai, `after` ke hisaab se chalata hai, RT service ko uske CPU ke `zl.rtN` cgroup aur budget ke saath. Kernel budget mana kare (`EBUSY`) to `refused`. `overrun = "kill"` wali service `SIGXCPU` pe band hoti hai aur overrun ginti badhti hai. Restart `always` / `on-failure` / `never`, `max_restarts` tak. Halat `/run/zl/services` mein. zl-init ke diye DL budget [zl-admitd](../../services/admit/README.md) apne aap ginta hai (kernel se padh ke, `kernel_other`), isliye apps ke contracts inke upar nahi chadhte ([result](../../kernel/qemu/results/2026-12-27-admit-kernel-scan.md)).

Dhyan: budget `exec` se pehle lagta hai, to startup bhi pehle period mein ginta hai; isliye default `overrun = "throttle"`. Hal: `after_ready = true`. Service pehle normal scheduler pe taiyaari karti hai, phir [`zl_service.h`](zl_service.h) ka `zl_service_ready()` bulati hai (`[memory] lock = true` ho to mlockall bhi), aur zl-init us thread pe budget lagata hai. `ready_timeout_ms` tak ready nahi = band. `max_mb` = `RLIMIT_AS`. Status table mein `MLOCK_KB` (`VmLck`).

Watchdog: `watchdog_ms` ho to service apne kaam ke loop se `zl_service_alive()` bulaye (1 byte, non-blocking, RT thread se bhi theek). Itni der khabar nahi = zl-init `SIGKILL`, `WATCHDOG_KILLS` ginti, restart niyam. Ginti `ready` ke baad se ([result](../../kernel/qemu/results/2026-12-27-zl-init-watchdog.md)).

## Build

```bash
aarch64-linux-gnu-gcc -O2 -Wall -static zl-init.c -o zl-init
```

QEMU test initramfs ise `/sbin/zl-init` pe rakhta hai. `ZL_INIT=1 ./run-qemu.sh` se boot `rdinit=/sbin/zl-init zl.run=/init` ho jaata hai, yaani zl-init PID 1 aur test script uska main program.

## Test (QEMU TCG, 27 Dec)

[`result`](../../kernel/qemu/results/2026-12-27-zl-init.md): PID 1 zl-init, RT setup boot pe (~0.7 s), 5 orphan processes saaf, 0 zombie, respawn sahi, `isolcpus=domain` wali galat boot line pe "RT setup FAIL" log aur boot phir bhi chala, DL partition test zl-init ke neeche bhi wahi nateeje.

Services test: [`result`](../../kernel/qemu/results/2026-12-27-zl-init-services.md) (`ZL_TEST=svc`).

## Aage

- ~~service manifests, `after` order, DL budget, `SIGXCPU` ginti~~: ho gaya
- ~~service "taiyaar" bataye tab DL lagana, `[memory]` lock aur max_mb~~: ho gaya ([result](../../kernel/qemu/results/2026-12-27-zl-init-ready.md))
- ~~watchdog~~: ho gaya ([result](../../kernel/qemu/results/2026-12-27-zl-init-watchdog.md))
- ~~`zl-ctl` control socket (status/start/stop/restart)~~: ho gaya ([result](../../kernel/qemu/results/2026-12-27-zl-ctl.md))

Wapas: [init/](../README.md)
