# init/zl-ctl/: zl-ctl CLI

[`zl-ctl.c`](zl-ctl.c): zl-init ke control socket `/run/zl/init.sock` pe baat karne wala chhota CLI (C). Socket sirf root ke liye (`srwx------`, zl-init `SO_PEERCRED` se uid 0 check karta hai). `zl-ctl latency` ([`latency.c`](latency.c)) poore system ki latency ek jagah dikhata hai.

| Command | Kaam |
|---|---|
| `zl-ctl status` | har service: STATE, PID, CPU, POLICY, BUDGET, RESTARTS, OVERRUNS, EXIT, MLOCK_KB, WATCHDOG_KILLS |
| `zl-ctl start NAME` | band service chalao (DL ho to kernel mana kar sakta hai: `ERR`) |
| `zl-ctl stop NAME` | SIGTERM, service `stopped`, restart niyam nahi lagta |
| `zl-ctl restart NAME` | band karke dobara chalao, restart ginti nahi badhti |
| `zl-ctl latency [--secs S] [--strict]` | sensors, fusion, audio, admission, services: neeche dekho |

Exit code: 0 = OK, 1 = ERR ya socket nahi mila, 2 = galat use. Test: [result](../../kernel/qemu/results/2026-12-27-zl-ctl.md).

## zl-ctl latency

```mermaid
flowchart LR
    CTL["zl-ctl latency"] -->|"har node ka thread, S second"| HWD["zl-hwd: /hw/gyro, /hw/accel ..."]
    CTL -->|"thread"| SD["zl-sensord: /hw/orientation"]
    CTL -->|"halat file"| AUD["/run/zl/audio"]
    CTL -->|"halat file"| ADM["/run/zl/admit"]
    CTL -->|"init.sock status"| INIT["zl-init: OVERRUNS, WATCHDOG_KILLS"]
```

- **sensors:** zl-hwd ke har non-sensitive node ko saath-saath padhta hai (mic/gps chhode: token chahiye): HZ, gaps, khoye samples, sample ke pal (`ts_ns`) se zl-ctl tak latency p50/p99/max, aur producer ka `LATE` (zl-hwd ki halat se).
- **fusion:** zl-sensord ka `/hw/orientation`, wahi naap.
- **audio:** zl-audiod: mic se speaker latency, speaker thread wake, xruns.
- **admission:** zl-admitd: har RT CPU kitna bhara, kitne contracts.
- **services:** zl-init ki halat se sirf woh services jinke `OVERRUNS` ya `WATCHDOG_KILLS` > 0.

Jo daemon nahi chal raha uska hissa "nahi chal raha". Problem wali line ke aage `!!`; `--strict` pe koi `!!` = exit 1. zl-ctl khud normal priority pe hai, isliye sensors ki latency mein uska apna wake bhi juda hai (asli app RT CPU pe kam paayegi).

Env (test ke liye): `ZL_HW_SOCK`, `ZL_HW_NODES`, `ZL_SENSOR_SOCK`, `ZL_AUDIO_STATUS`, `ZL_ADMIT_STATUS`, `ZL_CTL_SOCK`.

```sh
make                 # build/zl-ctl
make test            # tests/latency-test.sh: zl-capd, zl-hwd, zl-sensord, zl-audiod, zl-admitd saath chala ke, 8 checks
```

Output (PC, sim board, 2 s):

```text
sensors (zl-hwd, /tmp/zl-lat-test/hw.sock):
  NODE                  HZ SAMPLE  GAPS  KHOYE    P50_US    P99_US    MAX_US   LATE
  /hw/gyro          1000.0   2000     0      0       ...
  /hw/light           10.0     20     0      0       248       332       332      0
  (2 sensitive nodes chhode: token chahiye)
fusion (zl-sensord ...):
  /hw/orientation    200.0    400     0      0       278       505      1160
audio (zl-audiod ...):
  mic -> speaker latency (us): p50 1929 ...
  played 3495, xruns 0, mic chalu
admission (zl-admitd ...):
  cpu 2 used 0.200 free 0.750
sab theek
```

Natije (PC + QEMU): [result](../../kernel/qemu/results/2026-12-27-zl-ctl-latency.md).

Wapas: [architecture/](../../README.md)
