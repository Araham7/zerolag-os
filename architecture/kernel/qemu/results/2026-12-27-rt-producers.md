# 2026-12-27: zl-hwd ke producers RT CPU pe: audio xruns kam hue

**Sawaal:** zl-trace ne dikhaya ki QEMU mein zl-audiod ke xruns zl-hwd ke mic producer ki der se hain (producer housekeeping CPU pe normal priority pe tha: ek sample ka p99 3.6 ms, max 68 ms). Producer ko RT CPU pe FIFO priority dene se kya badlega?

**Kaise:** QEMU init ka section [1l/3]: wahi daemons, par `/etc/zl/hwmap.toml` ki copy mein `/hw/mic/0` ko `cpu = 3`, `fifo = 85` (zl-audiod ke CPU pe, usse ek priority upar) aur gyro/accel ko `cpu = 2`, `fifo = 75` (zl-sensord ke CPU pe). 5 s chalaya, zl-audiod ki halat aur `zl-trace stats` padhe.

```sh
ZL_TEST=ring ZL_ISOL=2-3 EXTRA="zl.dur=2 zl.ringn=100000" ./run-qemu.sh   # [1i/3] pehle jaisa, [1l/3] RT producers
```

## Natije (QEMU arm64 TCG)

| | Producers housekeeping pe, normal ([1i/3]) | Producers RT CPU pe, FIFO ([1l/3]) |
| --- | --- | --- |
| zl-hwd `sample` p50 / p99 / max | 42 us / 3.6 ms / 68 ms | 70 us / 0.3 ms / 1.5 ms |
| zl-audiod xruns per 1000 periods | ~19 (487 / 25170) | ~3.7 (16 / 4325) |
| mic -> speaker p50 / max | 7.9 ms / 98.9 ms | 7.0 ms / 9.0 ms |

(Dono run bilkul ek jaise nahi: [1i/3] mein saath mein `zl-trace record`, `zl-ctl latency` aur zl-admitd bhi chal rahe the. Phir bhi farak saaf hai.)

## Kya seekha

- **Producer bhi RT kaam hai:** sensor ka producer thread agar normal priority pe hai to uske consumer (zl-audiod, zl-sensord) kitne bhi RT hon, der producer se aati hai. Ab `hwmap.toml` mein `cpu` aur `fifo` isi ke liye hain, aur RT boards pe inhe bharna hai.
- **Max latency 98.9 ms se 9 ms:** emulator pe bhi tail bahut chhoti hui. Bache hue xruns TCG ke hain (speaker thread ka wake p99 16 ms, do FIFO threads ek emulated CPU pe).
- Asli number arm64 hardware pe.
