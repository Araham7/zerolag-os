# compositor/: Layer 6, zl-compositor (display + input)

Seedha DRM/KMS pe, sirf yahi `/dev/dri/card0` ka master. Har frame ki deadline agla vblank, aur har frame touch-to-flip latency naapna. Touch input bhi yahin, kyunki touch aur display ek hi latency chain ke do sire hain.

**Andar ke folders:**

- [`frame-scheduler/`](frame-scheduler/)
- [`input/`](input/)
- [`protocol/`](protocol/)
- [`render/`](render/)

Pura design: [`docs/architecture.md`](../../docs/architecture.md), section "Layer 6: zl-compositor (display + input)".

Wapas: [architecture/](../README.md)
