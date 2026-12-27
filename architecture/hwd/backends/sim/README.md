# hwd/backends/sim/: sim backend

PC aur QEMU pe upar ki saari layers isi se chalti hain, phone ke bina. Code: [`../../src/zl_hwd.c`](../../src/zl_hwd.c) (`sim_fill`), nodes: [`../../../boards/sim/hwmap.toml`](../../../boards/sim/hwmap.toml).

| signal | format | kya banata hai |
| --- | --- | --- |
| `sine3` | `vec3_f32` | teen axis, 0.5 / 1.3 / 2.1 Hz, amplitude = `value` (gyro, accel) |
| `sine3` | `f32` | dheere badalti value (light) |
| `const` | `f32` | ek hi value (proximity) |
| `tone` | `pcm_s16_48k` | 1 kHz sine, -12 dBFS, 48 frames har 1 ms (mic) |
| `gps` | `gps` | 10 m ka gol chakkar, 60 s mein ek, fix 3, 9 sats |
| `motion_gyro` | `vec3_f32` | ek jaana-pehchana ghumav (roll = 0.5 sin(2 pi 0.25 T), yaw = 0.5 T) ka body rate, x pe 0.02 rad/s bias + noise |
| `motion_accel` | `vec3_f32` | usi ghumav mein gravity (body frame) + 0.05 m/s2 noise; zl-sensord ka test isi se |

Har producer thread `clock_nanosleep(TIMER_ABSTIME)` se apni rate pe chalta hai. Aage: file se replay (asli phone ka recorded data).

Wapas: [architecture/](../../../README.md)
