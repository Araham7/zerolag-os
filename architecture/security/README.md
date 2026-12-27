# security/: Layer 9, defence ke levels

zl-capd ka code `services/cap/` mein hai; yahan baaki levels ka design: app UID, `/dev` permissions, seccomp, Landlock, privacy indicator, verified boot. (architecture.md ke layout mein ye folder nahi tha.)

**Andar ke folders:**

- [`sandbox/`](sandbox/)
- [`verified-boot/`](verified-boot/)

Pura design: [`docs/architecture.md`](../../docs/architecture.md), section "Layer 9: Security aur capability tokens".

Wapas: [architecture/](../README.md)
