# compositor/input/: touch path

Touch evdev thread RT core pe, kernel timestamp ke saath, zl-ring se seedha focused app tak. Compositor sirf focus decide karta hai, data copy nahi karta.

**Abhi tak (2026-12-27):** pehla version [`src/input.c`](../src/input.c) mein: `/dev/input/event*` se touch (`ABS_MT_POSITION_X/Y`, slot 0), tablet (`ABS_X/Y`) aur mouse (`REL_X/Y`) padhta hai, `EVIOCSCLOCKID` se clock `CLOCK_MONOTONIC` (DRM flip wala), aur har `SYN_REPORT` ka kernel time rakhta hai. Abhi main loop mein hi, flip ke baad ek baar padha jata hai; alag RT thread aur zl-ring baad mein. QEMU test: [result](../qemu/results/2026-12-27-touch-input.md).

Wapas: [architecture/](../../README.md)
