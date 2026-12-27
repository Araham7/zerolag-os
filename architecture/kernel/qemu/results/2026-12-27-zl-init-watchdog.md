# 2026-12-27: zl-init watchdog, QEMU TCG

Process zinda ho par kaam atak gaya ho (deadlock, kisi cheez ka intezaar), to wo crash nahi hota aur restart niyam kabhi nahi lagta. Ab manifest mein `[health] watchdog_ms = N` ho to service ko har N ms se pehle "zinda hoon" bhejna hota hai, warna zl-init use atki maan ke band karta hai aur restart niyam lagata hai.

```mermaid
sequenceDiagram
    participant S as service
    participant I as zl-init
    I->>S: fork + exec (ZL_WATCHDOG_FD, ZL_WATCHDOG_MS)
    loop har kaam ke loop mein
        S->>I: zl_service_alive() (1 byte, non-blocking pipe)
        Note over I: samay aage badhao (ready ke baad se ginti)
    end
    Note over S: kaam atak gaya, alive band
    I->>S: watchdog_ms poora: SIGKILL
    Note over I: WATCHDOG_KILLS ginti +1, restart niyam (on-failure / always)
```

Service ki taraf: [`zl_service.h`](../../../init/zl-init/zl_service.h) ka `zl_service_alive()`. Ye ek non-blocking `write` hai, to RT/DL thread se bhi bula sakte ho, aur zl-init atka ho tab bhi service nahi rukti.

| Cheez | Value |
|---|---|
| Kernel | zl-kernel `zl/7.3.y` e2d66c4, koi kernel change nahi |
| Boot | `ZL_INIT=1 ZL_TEST=svc ZL_ISOL=2-3 ZL_ISOL_DOMAIN=0 EXTRA="zl.svcdir=/etc/zl/test-services" ./run-qemu.sh` |
| Test services | pichhli 12 + 2 nayi ([`90-watchdog-ok`](../test-services/90-watchdog-ok.toml), [`91-watchdog-hang`](../test-services/91-watchdog-hang.toml)); `test-audiod` (DL, CPU 3) ko bhi `watchdog_ms = 1000` |

## Nateeja

| Service | Setting | Kya hua |
|---|---|---|
| `test-alived` | har 100 ms alive, watchdog 500 ms | poore test (~20 s) chalti rahi, WATCHDOG_KILLS 0 |
| `test-hangd` | 1.5 s baad jaan bujh ke atakti hai, watchdog 500 ms, `on-failure`, max 1 restart | 9.53 s pe watchdog ne band ki, 9.67 s pe dobara chali, 11.62 s pe phir atki aur band, "1 restart ho chuke, ab band". Halat `failed`, RESTARTS 1, WATCHDOG_KILLS 2 |
| `test-audiod` | DL 2000/10000 us CPU 3, har period alive, watchdog 1000 ms | `kill -9` aur `zl-ctl restart` ke baad bhi chalti rahi, WATCHDOG_KILLS 0, policy 6 (DEADLINE) |
| kernel | | WARN/BUG 0, power off saaf |

Status table mein naya aakhri column `WATCHDOG_KILLS` (kitni baar watchdog ne band kiya). `zl-ctl status` mein bhi dikhta hai.

## Seekh

- Watchdog ki ginti `ready` ke baad se shuru hoti hai (`after_ready` wali service ka taiyaari ka samay `ready_timeout_ms` dekhta hai).
- `zl_service_alive()` ko us loop se bulao jo asli kaam karta hai. Alag "heartbeat thread" banaoge to kaam atakne pe bhi wo alive bhejta rahega aur watchdog kuch nahi pakdega.
- TCG mein bhi 500 ms watchdog pe koi galat kill nahi hua. Asli phone pe chhota watchdog (100 ms) bhi chalega.

Wapas: [qemu/](../README.md)
