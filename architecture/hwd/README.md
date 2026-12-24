# hwd/: Layer 4, Hardware Tree aur zl-hwd

Phone ki har cheez ek node (`/hw/gyro`, `/hw/gpio/12`), chaar verbs: `read`, `write`, `stream`, `config`. zl-hwd daemon boot pe `hwmap.toml` padh ke tree banata hai aur `/run/zl/hw.sock` pe apps ko handle deta hai. Data path pe zl-hwd beech mein nahi aata: backend seedha zl-ring mein likhta hai.

**Andar ke folders:**

- [`backends/`](backends/)
- [`tree/`](tree/)

Pura design: [`docs/architecture.md`](../../docs/architecture.md), section "Layer 4: Hardware Tree (/hw) aur zl-hwd".

Wapas: [architecture/](../README.md)
