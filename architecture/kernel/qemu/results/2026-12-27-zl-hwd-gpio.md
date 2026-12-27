# zl-hwd gpiod backend: asli GPIO uAPI, nakli chip pe (2026-12-27)

**Kya test kiya:** zl-hwd ka pehla asli hardware backend. GPIO line kernel ke GPIO character device (uAPI v2, `/dev/gpiochipN`) se, bina libgpiod. Chip test kernel ki nakli GPIO chip hai (`CONFIG_GPIO_SIM`, configfs se banti, label `zl-sim`, 8 lines). Asli phone pe wahi code board ki chip pe chalega, sirf `hwmap.toml` mein chip ka naam aur line badlegi.

**Kernel:** zl-kernel zl/7.3.y + `zl-base.config` + [`zl-test.config`](../../config/zl-test.config) (sirf `CONFIG_GPIO_SIM`), alag folder `build-arm64-test` mein. `zl-base.config` aur phone wala kernel nahi badla.

```sh
OUT=$HOME/zl-work/build-arm64-test FRAGS="config/zl-test.config" ./build-kernel.sh
./build-initramfs.sh
ZL_TEST=gpio IMAGE=$HOME/zl-work/build-arm64-test/arch/arm64/boot/Image ./run-qemu.sh
```

```mermaid
flowchart LR
    T["zl-gpio-test<br/>sysfs pull-up / pull-down"] --> SIM["gpio-sim chip<br/>(kernel)"]
    SIM -->|"edge event<br/>kernel ka pal"| HWD["zl-hwd gpiod<br/>/hw/key/power, /hw/key/vol_up"]
    HWD --> R["ring"] --> T
    T -->|"SET /hw/led/0"| HWD
    HWD -->|"ioctl"| SIM
    SIM -->|"sim_gpio4/value"| T
```

## Natija (QEMU arm64 TCG): 8/8 pass, kernel WARN 0

| Test | Natija |
|---|---|
| 1 hwmap ke gpiod keys | 4 galat gpiod nodes pakde (chip nahi, format galat, galat edge, sim + gpio); 5 sahi |
| 2 nodes | 3 gpio nodes chale; `koi-chip-nahi` ("label wali chip nahi mili") aur line 99 ("sirf 8 lines") chhode, baaki chalte rahe |
| 3 input | judte hi `zl_ring_read_last` se halat 0; 200 edges mein 200 mile, value/edge/seqno/ts sab sahi, dropped 0 |
| 4 active_low | physical 0 pe value 1, pull-up pe value 0 (falling) |
| 5 output | LED: SET 1 se chip ki line 1 aur ring pe 1, SET 0 se wapas 0 |
| 6 ijazat | uid 5555 mana, uid 4242 (`set_uids`) OK, input pe SET `not_output`, anjaan node `no_node` |
| 7 zl-hwd kill -9 | kernel ne lines chhodi, naye zl-hwd ne teeno nodes le liye, edge mila |
| 8 SIGTERM | exit 0, set socket hata |

- **Kernel IRQ pal se app tak:** p50 2.9 ms, p99 10 ms. Ye TCG emulator ka number hai (wahan ghadi aur thread jagna asli nahi), isliye bematlab. Asli number arm64 KVM ya phone pe; tab producer ko RT CPU pe `fifo` ke saath chalana (`cpu`, `fifo` keys gpiod nodes pe bhi chalti hain).
- PC (x86 container) pe gpio-sim nahi, wahan sirf test 1 chalta hai aur baaki SKIP. `zl-gpio-test require` (QEMU) SKIP ko FAIL ginta hai.
- Saath mein libzl-ring mein `zl_ring_read_last()`: aakhri sample, tail hilaaye bina. Button kabhi-kabhi hi badalta hai, aur naya reader sirf naye samples dekhta hai, isliye app ko judte hi abhi ki halat isi se milti hai. zl-ring-test ke feature test mein jaancha.

**Aage:** asli phone pe buttons (power, volume) aur hall sensor ke liye board ka `hwmap.toml`; LED/vibrator jaise outputs ka PWM (abhi sirf 0/1); GPIO IRQ thread ko RT CPU pe rakhna.
