# boot/initramfs/: zl-initramfs

Pehla userspace: chhota busybox, USB gadget se `ttyGS0` serial console aur RNDIS/NCM network, aur rootfs mount karke `zl-init` ko chalana. Phone ka UART nikalna mushkil hai, isliye USB console hi pehla "serial port" hai.

Yahan aayega: initramfs ki file list aur `/init` script.

Wapas: [architecture/](../../README.md)
