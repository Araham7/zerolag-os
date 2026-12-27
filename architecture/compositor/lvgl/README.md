# compositor/lvgl/: LVGL, zl-display ka app

[LVGL](https://lvgl.io) (LVGL Kft, MIT license) ek taiyaar C UI library hai jisme bahut saare widgets hain (chart, list, keyboard, animation). Yahan wo zl-compositor pe ek normal app ki tarah chalta hai, zl-ui ke saath saath.

**Files:**

- [`fetch-lvgl.sh`](fetch-lvgl.sh): LVGL ka source unke GitHub se `~/zl-work/src/lvgl-<ver>` mein (default 9.6.1). Repo mein LVGL ka code copy nahi, taaki credit aur license unke paas rahe.
- [`lv_conf.h`](lv_conf.h): ZeroLag ke liye LVGL config (XRGB8888, OS nahi, Montserrat 14/20/28).
- [`zl-lvgl.c`](zl-lvgl.c): port + demo. Display: `LV_DISPLAY_RENDER_MODE_DIRECT` ek canvas pe, flush pe badla hissa zl-display buffer mein aur commit. Input: zl-display ka touch LVGL ke pointer mein, aur touch aate hi `lv_refr_now()`.
- `Makefile`: LVGL ke saare `.c` ek static `liblvgl.a` mein, phir `zl-lvgl`.

```sh
./fetch-lvgl.sh && make
```

QEMU initramfs `zl-lvgl` tabhi daalta hai jab LVGL source pehle se laaya gaya ho.

**Abhi tak (2026-12-27):** QEMU mein chal gaya: slider, switch, button touch se; touch->app->flip p50 15.0 ms ([result](../qemu/results/2026-12-27-lvgl.md)).

Wapas: [compositor/](../README.md)
