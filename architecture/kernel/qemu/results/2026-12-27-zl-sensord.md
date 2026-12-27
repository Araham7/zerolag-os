# 2026-12-27: zl-sensord pehla version: gyro + accel -> /hw/orientation

**Kya bana:** [`architecture/services/sensord/`](../../../services/sensord/README.md): Madgwick IMU filter har gyro sample pe (1000 Hz), sabse taza accel ke saath (20 ms se purana nahi), output `/hw/orientation` 200 Hz (quaternion + roll/pitch/yaw). zl-hwd ke sim backend mein naye signals `motion_gyro` / `motion_accel`: dono ek hi jaane-pehchane ghumav se, gyro bias aur noise ke saath, taaki test sach se error naap sake. `boards/sim/hwmap.toml` ke gyro/accel ab isi ghumav pe.

**Kaise chalaya:**

```sh
make -C architecture/services/sensord test   # PC
make -C architecture/services/sensord asan
ZL_TEST=ring ZL_ISOL=2-3 EXTRA="zl.dur=2 zl.ringn=100000" ./run-qemu.sh   # QEMU, section [1h/3], fusion CPU 3 FIFO 80
```

## Natije

| Test | PC (x86, normal kernel) | QEMU arm64 TCG |
| --- | --- | --- |
| 1 fusion 6 s: roll error RMS / max, pitch max, yaw bhatkav | 0.05 / 0.15, 0.14, 0.01 deg | 0.05 / 0.19, 0.16, 0.00 deg |
| 2 200 Hz: samples (2 s), seq gaps | 400, 0 | 401, 0 |
| 2 gyro sample se app tak p50 / p99 | 275 / 465 us | 1988 / 5098 us |
| 3 sirf gyro (beta 0): roll error max | 2.04 deg (fusion se 13.5x) | 2.39 deg (12.5x) |
| 4 zl-hwd `kill -9`: output wapas, resets, phir roll error max | 187 ms, 1, 0.17 deg | 225 ms, 1, 0.16 deg |
| 5 SIGTERM | 4 ms, exit 0 | 41 ms, exit 0 |
| ASan + UBSan, zl-hw-test (sim badlav ke baad) | PASS | PASS |
| kernel WARN/BUG | - | 0 |

## Kya seekha

- **Purana accel khatarnak hai:** pehli koshish mein zl-hwd restart ke baad filter 17.7 deg galat tha, kyunki reset 0.5 s purane accel se hua. Ab accel 20 ms se purana ho to reset ruk jaata hai aur us sample pe sirf gyro chalta hai.
- **Bias ka asar ghumav pe depend karta hai:** yaw 0.5 rad/s ghoomta hai, isliye x ka bias duniya mein gol ghoomta hai aur sirf-gyro ka roll error ~bias / yaw rate = 2.3 deg pe ruk jaata hai (seedha nahi badhta). Fusion phir bhi 12-13x behtar.
- **QEMU pe filter ki accuracy same, latency zyada:** ganit emulator se nahi badalta; latency (p50 2 ms) TCG ke wake ki hai.

**Aage:** `/hw/orientation` ko zl-hwd ke tree mein, magnetometer se yaw, gyro bias ka khud andaza, asli IMU (iio backend) pe test.
