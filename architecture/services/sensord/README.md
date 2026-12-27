# services/sensord/: zl-sensord

Gyro aur accel ko milake phone ka jhukaav (orientation) nikalta hai, aur use ek virtual node `/hw/orientation` pe deta hai. **Abhi kya bana hai (2026-12-27):** Madgwick filter (IMU, 6 axis), sim board ke jaane-pehchane ghumav pe test.

```mermaid
flowchart LR
    G["/hw/gyro 1000 Hz<br/>(bias ke saath)"] --> F["fusion thread<br/>Madgwick, har gyro sample"]
    A["/hw/accel 400 Hz<br/>(sabse taza, 20 ms se purana nahi)"] --> F
    F -->|"har 5 sample"| O["/hw/orientation 200 Hz<br/>quaternion + roll/pitch/yaw"]
    O --> APP["apps (UI rotate, game, camera)"]
```

**Kyun dono chahiye:** gyro akela tez aur smooth hai par uska bias samay ke saath jhukaav ko bhatkata hai. Accel gravity ki disha batata hai, isliye roll aur pitch ko sahi rakhta hai, par hilne pe noisy hai. Madgwick har gyro sample pe gyro se aage badhta hai aur accel ki taraf thoda (`beta`) kheenchta hai. Yaw accel se nahi pata chalta (aage magnetometer), wo sirf gyro se.

**Galat accel nahi lagata:** accel ka sample gyro se 20 ms se zyada purana ho (zl-hwd restart ke baad) to us sample pe sirf gyro. Restart / DISCONT pe filter taaze accel se dobara shuru hota hai.

## Chalana

```sh
make                 # build/zl-sensord, build/zl-sensor-test
make test            # 5 tests (zl-hwd sim board ke saath)
make asan
./build/zl-sensord --rate 200 --beta 0.1 --cpu 3 --fifo 70
ZL_HW_SOCK=/run/zl/sensor.sock zl-hw stream /hw/orientation --count 5
cat /run/zl/sensord
```

Options: `--hw-sock`, `--out-sock` (default `/run/zl/sensor.sock`), `--gyro` / `--accel` (default `/hw/gyro`, `/hw/accel`), `--rate` (default 200), `--beta` (default 0.1; 0 = sirf gyro), `--status` (default `/run/zl/sensord`), `--cpu`, `--fifo`, `--admit-runtime-us N` (fusion thread ka contract zl-admitd se, period 1 ms; [result](../../kernel/qemu/results/2026-12-27-daemons-admit.md)), `--admit-sock`, `--no-mlock`. Halat file ki `rt` line batati hai thread DEADLINE pe hai ya FIFO pe.

**Output format** `orient` (`struct zl_hw_orient`, [`../../hwd/include/zl_hw.h`](../../hwd/include/zl_hw.h)): `qw qx qy qz` (body se duniya), `roll pitch yaw` (rad, ZYX), `flags` (`ZL_ORIENT_SETTLING` shuru ke 200 samples). Sample ka `ts_ns` = us gyro sample ka pal jisse ye bana.

## Tests

sim board: roll = 0.5 sin(2 pi 0.25 T) rad (~29 deg), yaw = 0.5 T rad, gyro x pe 0.02 rad/s bias, gyro noise 0.005 rad/s, accel noise 0.05 m/s2.

1. fusion (beta 0.1, 6 s): roll aur pitch sach se 2 deg ke andar, yaw 5 deg se kam bhatke
2. `/hw/orientation` 200 Hz, seq gap nahi, gyro sample se app tak latency
3. sirf gyro (beta 0): roll error fusion se 4x se zyada (bias)
4. zl-hwd `kill -9`: zl-sensord zinda, naye zl-hwd pe filter reset, phir bhi 2 deg ke andar
5. `SIGTERM`: saaf band

Natije: [`../../kernel/qemu/results/2026-12-27-zl-sensord.md`](../../kernel/qemu/results/2026-12-27-zl-sensord.md).

**Logs:** filter reset aur streams khule/band [zl-log](../../sdk/zl-log/README.md) se: `zl-log show --name zl-sensord`.

**Aage:** `/hw/orientation` ko zl-hwd ke tree mein hi dikhana (abhi apne socket pe), magnetometer (9 axis) se yaw, step counter, gyro bias ka khud andaza.

Design: [`docs/architecture.md`](../../../docs/architecture.md), "Layer 7: Media services".

Wapas: [architecture/](../../README.md)
