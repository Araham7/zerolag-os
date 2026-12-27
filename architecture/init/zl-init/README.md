# init/zl-init/: zl-init, ZeroLag OS ka PID 1

Kernel ke baad sabse pehle chalne wala program, C mein ([`zl-init.c`](zl-init.c), ek file, sirf libc, ~260 line). Ye pehla chhota version hai: service manifests, `zl-ctl` aur watchdog baad mein judenge.

```mermaid
flowchart TB
    K["kernel: rdinit=/sbin/zl-init<br/>(phone pe init=/sbin/zl-init)"] --> M["mount: /proc /sys /dev /dev/pts<br/>/dev/shm /run /tmp debugfs tracefs"]
    M --> C["/proc/cmdline padho:<br/>zl.rt, zl.hk, zl.run, zl.respawn"]
    C --> R["zl-rtsetup --rt zl.rt<br/>(fail ho to log, boot chalta rahe)"]
    R --> S["main program: zl.run<br/>(apna session, /dev/console)"]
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

Har kadam ka log `[ boot se seconds] zl-init: ...` console pe aur `/run/zl/boot.log` mein. PID 1 kabhi exit nahi karta (exit = kernel panic): har galti sirf log hoti hai.

## Build

```bash
aarch64-linux-gnu-gcc -O2 -Wall -static zl-init.c -o zl-init
```

QEMU test initramfs ise `/sbin/zl-init` pe rakhta hai. `ZL_INIT=1 ./run-qemu.sh` se boot `rdinit=/sbin/zl-init zl.run=/init` ho jaata hai, yaani zl-init PID 1 aur test script uska main program.

## Test (QEMU TCG, 27 Dec)

[`result`](../../kernel/qemu/results/2026-12-27-zl-init.md): PID 1 zl-init, RT setup boot pe (~0.7 s), 5 orphan processes saaf, 0 zombie, respawn sahi, `isolcpus=domain` wali galat boot line pe "RT setup FAIL" log aur boot phir bhi chala, DL partition test zl-init ke neeche bhi wahi nateeje.

## Aage

- service manifests (`/etc/zl/services/*.toml`) padh ke services chalana, `after` ka order
- `SCHED_DEADLINE` budget har service pe, `SIGXCPU` miss counter
- `zl-ctl` control socket, watchdog

Wapas: [init/](../README.md)
