# 2026-12-27: boot splash, kaali screen se seedha logo

**Kya badla:**

- Logo repo mein: [`assets/logo/`](../../../../assets/logo/) ([docs/logo.md](../../../../docs/logo.md)).
- `zl-compositor --splash FILE.ppm`: pehla hi frame kaala background + beech mein logo. App ki window aate hi wo logo ke upar aati hai.
- Kernel ka text console screen pe nahi: boot line mein `fbcon=map:9 vt.global_cursor_default=0 logo.nologo` (console framebuffer 9 pe, jo hai hi nahi). Serial log waise hi chalta hai. Kernel code ya `zl-base.config` mein koi badlaav nahi.
- initramfs mein `/usr/share/zl/splash.ppm` (repo ke 512 px PNG se 320x320).
- Test: `run-ui-qemu.sh` `ZL_BOOTSHOTS=DIR` se QEMU shuru hote hi har 0.2 s screen ki tasveer, aur [`check-boot-frames.py`](../check-boot-frames.py) har tasveer ko naam deta hai (black, splash, app, ya "other" = flicker).

```sh
ZL_APP=ui ZL_FRAMES=300 ZL_HOLD=2 ZL_BOOTSHOTS=$HOME/zl-work/bootshots ./run-ui-qemu.sh
python3 check-boot-frames.py $HOME/zl-work/bootshots collage.png
```

**Pehle (ZL_SPLASH=0):**

```text
boot-frames: black x1 -> other x35 -> app x15  (qemu placeholder x38)
!! boot mein flicker ya galat kram
```

**Ab (ZL_SPLASH=1):**

```text
zl-compositor: splash 320x320 (/usr/share/zl/splash.ppm)
summary: 300 flips in 4.574 s, avg 15.297 ms, min 13.334 ms, max 26.669 ms, missed vblank 44 (period 13.335 ms)
ZL-COMP-OK
boot-frames: splash x7 -> app x17  (qemu placeholder x84)
ZL-BOOT-NOFLICKER-OK
```

Upar ki line pehle, neeche ki ab. Pehle kernel ka console aur do penguin logo ~7 second tak dikhte the (35 tasveerein), phir app. Ab kernel ke dauran screen kaali, phir seedha ZeroLag logo, phir app.

![pehle aur ab](2026-12-27-boot-before-after.png)

![boot splash](2026-12-27-boot-splash.png)

**Dhyan:**

- "qemu placeholder" wo tasveerein hain jab guest ne display chalu hi nahi kiya tha (QEMU ki apni screen). Phone pe us waqt bootloader ki aakhri tasveer ya kaali screen hogi; isse agla kaam (bootloader se hi logo) hai.
- Is run mein 44 missed vblank aaye: compositor normal priority pe tha aur har 0.2 s ka screendump QEMU ko dheema karta hai. Splash ka isse lena-dena nahi; RT priority ke saath pichhle test 0-2 miss dikhate hain.
