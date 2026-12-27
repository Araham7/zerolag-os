# boot/: Layer 0, boot chain

Phone ke stock ABL (unlock ke baad) se tumhare zl-kernel tak pahunchne ka raasta. PBL, XBL, TrustZone aur ABL ko kabhi flash nahi karna; tumhara control ABL ke baad shuru hota hai.

Yahan kya aayega: boot image banane ke scripts, U-Boot setup, aur initramfs.

**Boot screen (2026-12-27):** abhi QEMU mein kernel ke dauran screen kaali rehti hai (`fbcon=map:9 vt.global_cursor_default=0 logo.nologo`), phir zl-compositor ka pehla frame ZeroLag logo ([splash result](../compositor/qemu/results/2026-12-27-boot-splash.md), [logo](../../docs/logo.md)). Phone pe aage: bootloader (ABL/U-Boot) se hi wahi logo, taaki power button se app tak ek hi tasveer rahe.

**Andar ke folders:**

- [`boot-img/`](boot-img/)
- [`initramfs/`](initramfs/)
- [`u-boot/`](u-boot/)

Pura design: [`docs/architecture.md`](../../docs/architecture.md), section "Layer 0: Boot chain".

Wapas: [architecture/](../README.md)
