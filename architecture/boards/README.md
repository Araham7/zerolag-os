# boards/: Layer 2, board packages

Har phone ka ek package: Device Tree, kernel config fragment, `hwmap.toml`, `firmware.list` aur boot script. Kernel aur upar ka OS same rehta hai; naya phone matlab naya folder yahan.

Firmware blobs kabhi commit mat karna (license aur size). Sirf `firmware.list` mein likho kaunsi file kis partition se nikalni hai.

**Andar ke folders:**

- [`poco-f1/`](poco-f1/)
- [`sim/`](sim/)

Pura design: [`docs/architecture.md`](../../docs/architecture.md), section "Layer 2: Board package aur drivers".

Wapas: [architecture/](../README.md)
