# kernel/drivers/: tumhare drivers

Har driver kernel repo ke sahi subsystem folder mein, alag commits mein. Yahan har driver ke notes: chip ka naam, bus, address, register list ka source, aur test ka tareeka.

Tareeka har driver ke liye same: vendor kernel aur DTS padho, mainline mein driver hai ya nahi dekho, sabse milta-julta driver se shuru karo (`regmap`, threaded IRQ), timestamp IRQ ke paas lo, pehle `.ko` se test.

**Andar ke folders:**

- [`audio/`](audio/)
- [`camera/`](camera/)
- [`gpio/`](gpio/)
- [`panel/`](panel/)
- [`sensors/`](sensors/)
- [`touch/`](touch/)

Pura design: [`docs/architecture.md`](../../../docs/architecture.md), section "Layer 2: Board package aur drivers".

Wapas: [architecture/](../../README.md)
