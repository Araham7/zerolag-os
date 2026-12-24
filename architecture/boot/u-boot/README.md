# boot/u-boot/: Option B, U-Boot as boot.img

Baad ka raasta: mainline U-Boot (generic Qualcomm target) ko `boot.img` bana ke flash karo, phir U-Boot kernel ko userdata se uthaye. Isse har naye kernel pe fastboot flash nahi karna padega.

Yahan aayega: U-Boot config, extlinux/EFI boot entries, aur A/B boot count ka env (dekho `rootfs/updates/`).

Wapas: [architecture/](../../README.md)
