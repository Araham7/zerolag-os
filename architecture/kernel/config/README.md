# kernel/config/: config fragments

`zl-base.config` (har phone) yahan; board ka fragment `boards/<phone>/<phone>.config` mein. Final `.config` = defconfig + dono fragments (`scripts/kconfig/merge_config.sh`).

On rakhna: `CONFIG_PREEMPT_RT`, `CONFIG_NO_HZ_FULL`, `CONFIG_RCU_NOCB_CPU`, `CONFIG_CPU_ISOLATION`, timerlat/osnoise tracers, `CONFIG_HIST_TRIGGERS`, `CONFIG_PSTORE_RAM`, `CONFIG_USB_CONFIGFS`.

Abhi [`zl-base.config`](zl-base.config) mein ye sab on hai. [`../qemu/build-kernel.sh`](../qemu/build-kernel.sh) build se pehle check karta hai ki fragment ka har option sach mein laga. In options ke saath RT cores alag karne ka QEMU test: [`../qemu/results/2026-12-27-rt-cores-noise.md`](../qemu/results/2026-12-27-rt-cores-noise.md). Board fragment (jaise Poco F1) abhi nahi bana.

**Test kernel:** [`zl-test.config`](zl-test.config) sirf QEMU tests ke liye, `zl-base.config` ke upar: abhi nakli GPIO chip (`CONFIG_GPIO_SIM`, zl-hwd ka gpiod backend), veth (`CONFIG_VETH`, zl-netd ke tests), nakli WiFi radios (`CONFIG_MAC80211_HWSIM`) aur nakli Bluetooth controller (`CONFIG_BT_HCIVHCI`) aur nakli camera (`CONFIG_VIDEO_VIVID`, zl-camd), taaki ye sab bina phone ke asli kernel uAPI pe test ho. Phone ka kernel isse nahi banta. Alag folder mein banao, taaki phone wala kernel saaf rahe:

```sh
OUT=$HOME/zl-work/build-arm64-test FRAGS="config/zl-test.config" ./kernel/qemu/build-kernel.sh
```

`FRAGS` mein jitne fragments (space se alag), sab `zl-base.config` ke baad lagte hain, aur build-kernel.sh har ek ka har option jaanchta hai.

Wapas: [architecture/](../../README.md)
