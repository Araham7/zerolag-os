# compositor/ui/: zl-ui, ZeroLag OS ka apna UI toolkit

`libzl-ui` C mein, koi bahar ki library nahi. [`libzl-display`](../protocol/README.md) ke upar ek window banata hai aur usme widgets.

**Files:**

- [`zl/ui.h`](zl/ui.h) + [`libzl-ui.c`](libzl-ui.c): toolkit (`libzl-ui.a`).
- [`zl-ui-demo.c`](zl-ui-demo.c): pehla app, ek Settings screen.
- [`make-font.py`](make-font.py): TTF font se bitmap font header banata hai (`make fonts`). `font-text.h` (18 px) aur `font-title.h` (30 px) isi se bane hain, DejaVu Sans Mono se. Font ka license [`FONT-LICENSE.txt`](FONT-LICENSE.txt) mein (credit: DejaVu font project).

**v0 mein kya hai:**

- Widgets: label (chhota ya bada font), button, slider, toggle.
- Layout: upar title bar, phir widgets upar se neeche (column), padding aur gap.
- Text: har glyph 8-bit alpha, background ke saath milake (antialiased).
- Touch: ungli jis widget pe neeche aayi wahi pakadta hai; button uthne pe click (bahar le jao to cancel), slider kheench ke, toggle tap se.
- Damage: sirf badla widget dobara banta hai, do buffers ka purana hissa yaad rehta hai, commit mein sirf wahi hissa.
- Har commit ke saath jis touch ka jawab hai uska time, taaki compositor poora latency naap sake.

```c
struct zl_ui ui;
zl_ui_open(&ui, "ZeroLag OS", 480, 720);
zl_ui_slider(&ui, "Brightness", 0.5f, on_brightness);
zl_ui_button(&ui, "Tap me", on_tap);
zl_ui_run(&ui);          // compositor band hone tak
```

**Aage:** scroll wali list, text input + keyboard, kai fonts aur Unicode (Hindi bhi), animation, theme, row layout, GPU path.

**Abhi tak (2026-12-27):** QEMU mein Settings screen touch se chali: slider 80%, toggle on, 3 tap, touch->app->flip p50 12.5 ms ([result](../qemu/results/2026-12-27-zl-ui.md)).

Wapas: [compositor/](../README.md)
