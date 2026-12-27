# kernel/config/: config fragments

`zl-base.config` (har phone) yahan; board ka fragment `boards/<phone>/<phone>.config` mein. Final `.config` = defconfig + dono fragments (`scripts/kconfig/merge_config.sh`).

On rakhna: `CONFIG_PREEMPT_RT`, `CONFIG_NO_HZ_FULL`, `CONFIG_RCU_NOCB_CPU`, `CONFIG_CPU_ISOLATION`, timerlat/osnoise tracers, `CONFIG_HIST_TRIGGERS`, `CONFIG_PSTORE_RAM`, `CONFIG_USB_CONFIGFS`.

Abhi [`zl-base.config`](zl-base.config) mein ye sab on hai. [`../qemu/build-kernel.sh`](../qemu/build-kernel.sh) build se pehle check karta hai ki fragment ka har option sach mein laga. In options ke saath RT cores alag karne ka QEMU test: [`../qemu/results/2026-12-27-rt-cores-noise.md`](../qemu/results/2026-12-27-rt-cores-noise.md). Board fragment (jaise Poco F1) abhi nahi bana.

Wapas: [architecture/](../../README.md)
