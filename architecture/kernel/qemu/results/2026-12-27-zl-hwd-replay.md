# 2026-12-27: zl-hwd recording replay

**Kya bana:** sensor ka data record karke baad mein zl-hwd se dobara chalaya ja sakta hai. Isse zl-sensord jaise services ko ek hi asli jaise data pe baar-baar test kar sakte hain, aur aage asli phone ka recording PC/QEMU pe chala sakte hain.

```mermaid
flowchart LR
    SIM["zl-hwd (sim ya asli sensor)"] --> REC["zl-hw record /hw/gyro > gyro.csv"]
    REC --> CSV["gyro.csv<br/>t_ms,x,y,z (har line ek sample)"]
    CSV --> MAP["hwmap.toml:<br/>signal = replay, file = gyro.csv"]
    MAP --> RHWD["zl-hwd replay:<br/>node ki rate pe, loop pe DISCONT"]
    RHWD --> APP["zl-sensord / koi bhi app<br/>(fark nahi pata)"]
```

```toml
[node."/hw/gyro"]
signal = "replay"
file = "/data/gyro.csv"   # CSV: t_ms,x,y,z (vec3) | t_ms,v (f32) | t_ms,lat,lon,alt[,fix,sats] (gps); # = comment
format = "vec3_f32"       # PCM (mic) ke liye file raw s16le, 48 frames = 1 ms block
rate_hz_max = 1000        # har line ek sample, isi rate pe (t_ms sirf jaankari)
loop = true               # khatam pe shuru se, pehle sample pe ZL_F_DISCONT; false = aakhri sample pe ruko
```

```sh
zl-hw record /hw/gyro --secs 6 > gyro.csv          # stats stderr pe
cd architecture/hwd && make test                     # PC: test 9
ZL_TEST=ring ZL_ISOL=2-3 EXTRA="zl.dur=2 zl.ringn=100000" ./run-qemu.sh   # QEMU [1e/3] test 9, [1m/3] round trip
```

## Natije

| | PC (x86-64) | QEMU arm64 TCG |
| --- | --- | --- |
| Test 9: 100 line ki file, 200 Hz, 0.9 s | 179 samples, galat 0, loop pe DISCONT sirf pehle sample pe; file nahi wala node chhoda | 180 samples, wahi |
| Round trip: sim se gyro + accel record, replay pe zl-sensord | 6 s record; orientation roll ±28.6°, pitch ~0 (sim ke ghumav jaisa) | 4 s record; roll -28.3 .. +18.1°, pitch ~0, resets 0 |
| zl-hw ke saare tests | 10/10, ASan bhi | 10/10, baaki saare tests pass, kernel WARN 0 |

## Kya seekha

- **Loop ka jod:** file ka aakhri aur pehla sample ek jaisa nahi hota (jaise 6 s ka recording, 4 s ka ghumav), isliye loop pe zl-hwd `ZL_F_DISCONT` lagata hai aur zl-sensord filter reset karta hai. Smooth loop ke liye recording motion ke poore chakkar jitna rakho, ya `loop = false`.
- **App ko fark nahi:** replay wala node wahi format, schema, rate aur decimation deta hai, isliye app ka code nahi badalta.
- QEMU mein zl-hwd normal priority pe tha, isliye `LATE` zyada (TCG). RT CPU wala tareeka: [rt-producers](2026-12-27-rt-producers.md).
