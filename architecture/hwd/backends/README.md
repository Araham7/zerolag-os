# hwd/backends/: backend plugins

Har kernel subsystem ka ek backend, sab ek hi `struct zl_backend_ops` (open, start, stop, read, write) ke saath. Naya chip = sirf `hwmap.toml` entry; naya *tareeka* (jaise DSP) = naya backend.

Banane ka order: `sim`, `gpiod`, `evdev`, `iio`, `alsa`, `drm`, `v4l2`, `dsp`.

**Andar ke folders:**

- [`alsa/`](alsa/)
- [`drm/`](drm/)
- [`dsp/`](dsp/)
- [`evdev/`](evdev/)
- [`gpiod/`](gpiod/)
- [`iio/`](iio/)
- [`sim/`](sim/)
- [`v4l2/`](v4l2/)

Wapas: [architecture/](../../README.md)
