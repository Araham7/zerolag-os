# kernel/config/: config fragments

`zl-base.config` (har phone) yahan; board ka fragment `boards/<phone>/<phone>.config` mein. Final `.config` = defconfig + dono fragments (`scripts/kconfig/merge_config.sh`).

On rakhna: `CONFIG_PREEMPT_RT`, `CONFIG_NO_HZ_FULL`, `CONFIG_RCU_NOCB_CPU`, `CONFIG_CPU_ISOLATION`, timerlat/osnoise tracers, `CONFIG_PSTORE_RAM`, `CONFIG_USB_CONFIGFS`.

Wapas: [architecture/](../../README.md)
