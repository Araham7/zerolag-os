# boards/sim/: PC pe chalne wala fake board

Laptop ya QEMU pe poora userspace chalane ke liye. [`hwmap.toml`](hwmap.toml) mein saare nodes `sim` backend pe: gyro (1000 Hz) aur accel (400 Hz) ek hi jaane-pehchane ghumav se (zl-sensord ke liye), light (10 Hz), proximity (20 Hz), gps (1 Hz, token chahiye), mic (48 kHz, token chahiye). QEMU initramfs mein ye `/etc/zl/hwmap.toml` banta hai. Phase 0 ka saara kaam isi board pe hoga, phone ke bina.

Wapas: [architecture/](../../README.md)
