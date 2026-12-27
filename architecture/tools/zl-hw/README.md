# tools/zl-hw/: Hardware Tree CLI

Code: [`../../hwd/zl-hw.c`](../../hwd/zl-hw.c) (zl-hwd ke saath build hota hai: `make -C ../../hwd`).

```sh
zl-hw ls                                  # nodes, rate, readers, samples, LATE, rates in use
zl-hw cat /hw/accel                       # ek taza sample
zl-hw stream /hw/gyro --rate 200 --secs 5 # samples, aakhir mein rate, seq gap, latency
zl-hw stream /hw/mic/0 --cap              # pehle zl-capd se token
```

Env: `ZL_HW_SOCK` (default `/run/zl/hw.sock`), `ZL_HW_NODES` (default `/run/zl/hw-nodes`), `ZL_CAP_APP_SOCK`. Har naya node isi se pehli baar test hota hai.

Wapas: [architecture/](../../README.md)
