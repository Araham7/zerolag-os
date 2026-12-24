# boot/: Layer 0, boot chain

Phone ke stock ABL (unlock ke baad) se tumhare zl-kernel tak pahunchne ka raasta. PBL, XBL, TrustZone aur ABL ko kabhi flash nahi karna; tumhara control ABL ke baad shuru hota hai.

Yahan kya aayega: boot image banane ke scripts, U-Boot setup, aur initramfs.

**Andar ke folders:**

- [`boot-img/`](boot-img/)
- [`initramfs/`](initramfs/)
- [`u-boot/`](u-boot/)

Pura design: [`docs/architecture.md`](../../docs/architecture.md), section "Layer 0: Boot chain".

Wapas: [architecture/](../README.md)
