# hwd/: Layer 4, Hardware Tree aur zl-hwd

Phone ki har cheez ek node (`/hw/gyro`, `/hw/mic/0`), chaar verbs: `read`, `write`, `stream`, `config`. zl-hwd daemon boot pe `hwmap.toml` padh ke tree banata hai aur `/run/zl/hw.sock` pe apps ko stream deta hai. Data path pe zl-hwd beech mein nahi aata: backend seedha zl-ring (memfd) mein likhta hai, app wahi memory padhti hai.

**Abhi kya bana hai (2026-12-27):** `sim` backend (PC/QEMU ke nakli sensors), `hwmap.toml` parser, rate ke hisaab se decimation, zl-capd ke token se sensitive nodes (mic, gps), aur `zl-hw` CLI. Asli hardware ke backends (`iio`, `gpiod`, `alsa` ...) abhi nahi.

```mermaid
flowchart LR
    MAP["hwmap.toml<br/>(boards/sim/hwmap.toml)"] --> HWD["zl-hwd"]
    HWD --> P1["producer thread /hw/gyro<br/>1000 Hz (rate_hz_max)"]
    HWD --> P2["producer thread /hw/mic/0<br/>48 kHz, 1 ms blocks"]
    P1 --> R1["ring 1000 Hz"]
    P1 -->|"10 samples ka average"| R2["ring 100 Hz"]
    P2 --> R3["ring mic"]
    R1 --> A1["app A (1000 Hz)"]
    R2 --> A2["app B, app C (100 Hz)"]
    R3 --> A3["app D (token ke saath)"]
    HWD -.->|"OPEN: token verify"| CAPD["zl-capd"]
    CAPD -.->|"revoke"| HWD
```

## Files

| File | Kya hai |
| --- | --- |
| [`include/zl_hw.h`](include/zl_hw.h) | sample formats (`vec3_f32`, `f32`, `pcm_s16_48k`, `pcm_s16_48k_stereo`, `gps`, `orient`), schema hash, `hwmap.toml` node struct |
| [`src/zl_hw.c`](src/zl_hw.c) | formats, SHA-256 schema hash, sample ko text mein |
| [`src/hwmap.c`](src/hwmap.c) | `hwmap.toml` parser (galat node log ke saath chhoda jaata hai, baaki chalte hain) |
| [`src/zl_hwd.c`](src/zl_hwd.c) | daemon: nodes, sim backend, decimation, zl-capd se verify, halat file |
| [`zl-hwd.c`](zl-hwd.c), [`zl-hw.c`](zl-hw.c) | daemon aur CLI ke `main` |
| [`tests/zl-hw-test.c`](tests/zl-hw-test.c) | 10 tests (neeche) |
| [`../boards/sim/hwmap.toml`](../boards/sim/hwmap.toml) | sim board: gyro, accel, light, proximity, gps, mic |

## hwmap.toml

```toml
[node."/hw/gyro"]
subsystem = "sim"         # abhi sirf sim; aage iio, gpiod, alsa ...
signal = "sine3"          # sim: sine3 | const | tone | gps | motion_gyro | motion_accel | replay (file = ...)
format = "vec3_f32"       # vec3_f32 | f32 | pcm_s16_48k | gps
unit = "rad/s"            # schema hash mein jaata hai: unit badla to purani app attach nahi karegi
rate_hz_max = 1000        # hardware ki sabse tez rate (mic: 1 ms blocks = 1000)
slots = 1024              # optional, 2 ki power; default ~1 s ki history
value = 2.0               # sine3 ka amplitude / const ki value
sensitive = false         # true = zl-capd ka token chahiye (mic, camera, gps)
cpu = 2                   # optional: producer thread ka CPU
fifo = 80                 # optional: producer thread SCHED_FIFO priority
```

`match`, `rt_class`, `allowed` asli hardware ke liye hain (docs/architecture.md, Layer 3); sim mein inhe chhoda jaata hai.

## Rate aur decimation

Node hamesha `rate_hz_max` pe chalta hai. App kam rate maange to zl-hwd us rate ka **ek alag ring** banata hai (pehli baar), aur producer har N samples ka average usme daalta hai (N = `rate_hz_max / rate`, neeche round). Do apps 100 Hz maangen to dono ek hi ring padhti hain. 300 Hz maanga aur max 1000 hai to 333 Hz milta hai (OPEN_ACK mein asli rate). Max se zyada maanga to `ERANGE`. Audio (`pcm_s16_48k`) ka decimation nahi hota: sirf poori rate.

```mermaid
sequenceDiagram
    participant App
    participant HWD as zl-hwd
    participant CAP as zl-capd
    App->>HWD: OPEN /hw/gyro rate=100
    HWD->>HWD: select_ring: 100 Hz ring hai? nahi to banao (decim 10)
    HWD-->>App: OPEN_ACK rate=100 + ring fds
    App->>HWD: OPEN /hw/mic/0 (bina token)
    HWD-->>App: ERROR EPERM "token chahiye"
    App->>CAP: CAP_REQ /hw/mic/0
    CAP-->>App: token fd
    App->>HWD: OPEN /hw/mic/0 + token fd
    HWD->>CAP: CAP_VERIFY
    CAP-->>HWD: OK
    HWD-->>App: OPEN_ACK + ring fds
    Note over CAP,App: user ijazat waapas le: zl-cap revoke -> zl-hwd -> EVENT REVOKED (3 ms)
```

**Producer bhi RT kaam hai:** sensor ka producer thread normal priority pe ho to consumer (zl-audiod, zl-sensord) kitne bhi RT hon, der producer se aati hai. QEMU mein mic producer ko zl-audiod ke CPU pe `fifo = 85` dene se xruns ~5x kam aur mic -> speaker max 98.9 ms se 9 ms hua ([result](../kernel/qemu/results/2026-12-27-rt-producers.md)). RT boards pe `cpu` aur `fifo` bharo.

## Recording replay

Sensor ka data record karo aur baad mein dobara chalao (asli phone ka recording PC/QEMU pe bhi):

```sh
zl-hw record /hw/gyro --secs 6 > gyro.csv      # CSV: t_ms,x,y,z; mic: raw s16le
```

```toml
[node."/hw/gyro"]
signal = "replay"
file = "/data/gyro.csv"
format = "vec3_f32"
rate_hz_max = 1000     # har line ek sample, isi rate pe
loop = true            # khatam pe shuru se, pehle sample pe ZL_F_DISCONT (default); false = aakhri pe ruko
```

App ko fark nahi pata: wahi format, schema, rate aur decimation. Galat ya gayab file wala node log ke saath chhoda jaata hai. Halat file mein node ke neeche `replay FILE samples N loops M`. [result](../kernel/qemu/results/2026-12-27-zl-hwd-replay.md)

## Timestamps

`ts_ns` us pal ka hai jab sample "hardware" pe bana (sim mein: producer ka tay kiya hua pal, `CLOCK_MONOTONIC`), app ke padhne ka nahi. Isliye `zl-hw stream` ka "ts jitter" sim pe 0 aata hai; asli number **sample se app tak latency** hai (pop ke pal se `ts_ns` ka farak). Producer ek poora period chook jaaye to halat file mein `LATE` badhta hai.

## Chalana

```sh
make                                     # build/zl-hwd, build/zl-hw, build/zl-hw-test
make test                                # 10 tests (root nahi chahiye)
make check                               # boards/sim/hwmap.toml jaancho
./build/zl-hwd --map ../boards/sim/hwmap.toml --no-mlock &
./build/zl-hw ls
./build/zl-hw cat /hw/accel
./build/zl-hw stream /hw/gyro --rate 100 --secs 3 --quiet
./build/zl-hw stream /hw/mic/0 --cap     # zl-capd chal raha ho aur grant ho
```

`zl-hw ls` ka output (PC):

```text
NODE           FORMAT        RATE_HZ UNIT     SENSITIVE READERS    SAMPLES   LATE RATES_IN_USE
/hw/gyro       vec3_f32         1000 rad/s    no              0       1007      0 1000
/hw/accel      vec3_f32          400 m/s2     no              0        402      0 400
/hw/light      f32                10 lux      no              0         10      0 10
/hw/proximity  f32                20 mm       no              0         20      0 20
/hw/gps        gps                 1 deg      yes             0          1      0 1
/hw/mic/0      pcm_s16_48k      1000 pcm      yes             0       1007      1 1000
```

## Tests (`make test`)

1. `hwmap.toml` parser: 10 tarah ki galtiyan pakadta hai, sahi nodes chalte hain
2. SHA-256 (test vectors) aur schema hash
3. gyro 1000 Hz: rate, seq gap nahi, value sahi, galat schema = `ENOTSUP`
4. do apps alag rate: 1000, 100 x2, 300 (333 milta hai), 100 Hz ka ek hi ring share
5. galat rate (`ERANGE`), anjaan node (`ENOENT`), light 10 Hz
6. mic bina token `EPERM`, mic 500 Hz `ERANGE`, token ke saath 1 kHz tone (zero crossings se)
7. zl-capd revoke: app ko `EVENT REVOKED`, usi token se dobara nahi
8. 50 baar open/close (kuch bina CLOSE ke): zl-hwd ke fds wahi, readers 0
9. replay: 100 line ki CSV 200 Hz pe, values sahi kram mein, loop pe `ZL_F_DISCONT` sirf pehle sample pe; gayab file wala node chhoda
10. `SIGTERM`: saaf band, socket aur halat file hatti hai

Natije: [`../kernel/qemu/results/2026-12-27-zl-hwd.md`](../kernel/qemu/results/2026-12-27-zl-hwd.md).

**Aage:** `gpiod` backend (sabse aasaan asli hardware), phir `evdev` (touch), `iio`, `alsa` (zl-audiod ke saath). Sim backend mein file se replay.

**Andar ke folders:** [`backends/`](backends/), [`tree/`](tree/)

Pura design: [`docs/architecture.md`](../../docs/architecture.md), section "Layer 4: Hardware Tree (/hw) aur zl-hwd".

Wapas: [architecture/](../README.md)
