# services/: Layer 7 aur 8 ki system services

Hardware Tree ke upar baithne wali daemons. Har service zl-init se apne RT contract ke saath chalti hai. `admit/` aur `cap/` Layer 8 aur 9 ke hain, `link/` Layer 10 ka; baaki media services Layer 7 ki.

**Andar ke folders:**

- [`admit/`](admit/): zl-admitd, RT contract admission (bana, 27 Dec)
- [`audio/`](audio/): zl-audiod, mic + apps -> mix -> speaker 1 ms, libzl-audio + zl-play, RT contract zl-admitd se (bana, 27 Dec)
- [`camd/`](camd/): zl-camd, camera frames bina copy (dmabuf) apps tak; zl-capd token se ijazat; QEMU vivid pe 9/9
- [`cap/`](cap/): zl-capd, ijazat ke tokens (bana, 27 Dec)
- [`fingerprint/`](fingerprint/)
- [`gnss/`](gnss/)
- [`link/`](link/)
- [`modem/`](modem/)
- [`net/`](net/): zl-netd, network manager (ethernet + DHCP, WiFi khula aur WPA2) aur zl-btd (Bluetooth: power, scan)
- [`power/`](power/): zl-powerd, RT CPUs ki bijli contract ke hisaab se + garmi ki chetavni
- [`sensord/`](sensord/): zl-sensord, gyro + accel -> /hw/orientation (bana, 27 Dec)

Pura design: [`docs/architecture.md`](../../docs/architecture.md), section "Layer 7: Media services (audio, sensors, camera, GPS, fingerprint)".

Wapas: [architecture/](../README.md)
