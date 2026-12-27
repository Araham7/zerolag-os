# 2026-12-27: zl-ctl latency: poore system ki latency ek jagah

**Kya bana:** [`architecture/init/zl-ctl/latency.c`](../../../init/zl-ctl/latency.c): `zl-ctl latency [--secs S] [--strict]`. zl-hwd ke har non-sensitive node aur zl-sensord ke `/hw/orientation` ko saath-saath naapta hai (rate, gaps, khoye, sample se app tak p50/p99/max, producer LATE), aur zl-audiod, zl-admitd, zl-init ki halat padhta hai. Problem pe `!!`.

**Kaise chalaya:**

```sh
make -C architecture/init/zl-ctl test      # PC: tests/latency-test.sh, poora stack /tmp sockets pe
ZL_TEST=ring ZL_ISOL=2-3 EXTRA="zl.dur=2 zl.ringn=100000" ./run-qemu.sh        # QEMU section [1i/3]: poora stack
ZL_INIT=1 ZL_TEST=svc ZL_ISOL=2-3 ZL_ISOL_DOMAIN=0 EXTRA="zl.svcdir=/etc/zl/test-services" ./run-qemu.sh   # [7/7]: services
```

## PC (8/8 checks pass, sab theek)

| Hissa | Natija |
| --- | --- |
| sensors | gyro 1000 Hz, accel 400, light 10, proximity 20: gap 0, khoye 0; light p50 248 us; mic/gps chhode (token) |
| fusion | `/hw/orientation` 200 Hz, gap 0, p50 278 us, p99 505 us |
| audio | mic -> speaker 1.9 ms, wake p99 298 us, xruns 0, mic chalu |
| admission | 1 contract: CPU 2 0.200 bhara |
| services | zl-init nahi (PC): saaf "nahi mila", crash nahi |

## QEMU arm64 TCG, poora stack ek saath ([1i/3])

```text
  NODE                  HZ SAMPLE  GAPS  KHOYE    P50_US    P99_US    MAX_US   LATE
  /hw/gyro          1000.0   3010     0      0      3087     40692     58516   1647  !!
  /hw/accel          400.0   1202     0      0      2735     11680     16403    127  !!
  /hw/light           10.0     30     0      0      3539      8830      8830      0
  /hw/orientation    200.0    603     0      0      3905     41216     57945
  mic -> speaker latency (us): p50 6930 p99 20000 ... max 38930
  played 4771, xruns 74, mic chalu  !!
```

## QEMU, zl-init PID 1 ke saath ([7/7])

```text
services (zl-init, /run/zl/init.sock):
  test-oldstartd   state failed     overruns 1, watchdog kills 0  !!
  test-overd       state failed     overruns 3, watchdog kills 0  !!
  test-hangd       state failed     overruns 0, watchdog kills 2  !!
  14 services, 3 mein overrun/watchdog
```

(Ye teeno test services jaan bujh ke budget todti / atakti hain; report ne theek wahi pakda.) kernel WARN/BUG: 0.

## Kya seekha

- **QEMU pe poora stack ek saath = emulator bhara:** paanch daemons, 1 kHz gyro, 1 kHz mic, 200 Hz fusion ek saath chalne pe zl-hwd ka gyro producer 3 s mein 1647 baar late hua aur audio ke 74 xruns aaye. Samples phir bhi gap ke bina pahunche (ring ne sambhala). Ye TCG ki had hai; asli number arm64 hardware pe.
- **Ek report kaafi hai:** pehle har daemon ki apni halat file alag padhni padti thi; ab ek command batata hai kahan dikkat hai (`!!`).

**Aage:** har chain ka end-to-end latency (gyro -> fusion -> app) ek hi sample ke ts se, deadline miss ginti (zl-init + zl-admitd), `--json` output.
