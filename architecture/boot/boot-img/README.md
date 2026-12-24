# boot/boot-img/: Option A, seedha boot.img

Shuruaat ka raasta: `Image.gz` + appended DTB + initramfs ko `mkbootimg` se ek Android `boot.img` mein pack karna. Test hamesha `fastboot boot boot.img` se (RAM se boot, flash nahi).

Yahan aayega: `mkbootimg` wala script aur har board ke page size / base address ke notes.

Wapas: [architecture/](../../README.md)
