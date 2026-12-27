# ZeroLag OS: naam rakhne ke niyam

Sabse pehla niyam: **naam padh ke hi samajh aaye ki wo cheez kya karti hai.** Mazedaar ya code-names nahi (jaise "SurfaceFlinger" type), seedhe kaam wale naam. Naya padhne wala bina docs khole andaza laga sake.

## 1. Prefix

Har ZeroLag hissa `zl` se shuru, chhote akshar, shabdon ke beech `-`.

- `zl-init`, `zl-ring`, `zl-compositor`, `zl-kernel`

## 2. Program ka naam

Kaam batane wala ek ya do shabd. Hamesha chalne wala background program (daemon) `d` pe khatam.

| Kaisa program | Example |
|---|---|
| ek baar chal ke khatam | `zl-rtsetup`, `zl-dltest` |
| hamesha chalne wala (daemon) | `zl-hwd`, `zl-audiod`, `zl-admitd` (chhoot: `zl-compositor`, neeche dekho) |
| command line tool | `zl-ctl` |

## 3. Library

`libzl-<naam>`: `libzl-ring`, `libzl-ui`. Header `zl/<naam>.h`, jaise `#include <zl/ring.h>`.

## 4. C code ke andar

- function aur variable `zl_` se: `zl_ring_push()`, `zl_ring_attach()`
- type bhi `zl_`: `zl_ring_hdr`, `zl_slot`
- constant aur macro bade akshar mein `ZL_`: `ZL_MAX_CPUS`, `ZL_FLAG_DL_OVERRUN`
- sirf file ke andar wale (`static`) helpers pe prefix zaroori nahi

## 5. Options

| Kahan | Format | Example |
|---|---|---|
| kernel config | `CONFIG_ZL_*` | `CONFIG_ZL_RT_POWER` |
| kernel boot line | `zl.*` | `zl.test=dl`, `zl.rt=2-3`, `zl.run=/init` |
| script / build settings (env) | `ZL_*` | `ZL_ISOL=2-3`, `ZL_INIT=1` |
| cgroup | `zl.<kaam>` | `zl.rt2`, `zl.rt3`, `zl.ui`, `zl.normal` |

## 6. Git

- kernel branch `zl/<version>.y`: `zl/7.3.y`
- commit message `hissa: kya badla` (English, chhota): `zl-init: add respawn`, `kernel/qemu: add noise test`
- kisi aur ka code (backport, cherry-pick) uske asli author ke naam se, `git cherry-pick -x`
- apna kaam Araham ke naam se, koi co-author line nahi

## 7. Docs aur results

- result file: `YYYY-MM-DD-vishay.md`, jaise `results/2026-12-27-zl-init.md`
- har folder mein ek `README.md` (wo folder kya hai, kaise chalana hai)
- bada design `docs/` mein, diagram Mermaid mein
- har push ke saath README aur us kaam se jude saare docs update

## 8. Version

Teen number, `bada.chhota.fix`: `0.1.0`. Pehli asli release se pehle sab `0.x`.

## Chhoot (exception)

- `zl-compositor`: "compositor" naam khud batata hai ki ye hamesha chalne wala display server hai, isliye iske peeche `d` nahi lagta. Araham ka faisla, 27 Dec.
- Host PC wale tools (jaise `zl-link-host`) daemon nahi, isliye `d` nahi.
- Purane result files ke raw logs (jaise `zl-rt2`) jaise the waise rahenge, wo us din ka record hain.

## 27 Dec ko badle gaye naam

Niyam banne ke baad purane naam is tarah badle (docs, folders, config comment; kernel code nahi chhua):

| Pehle | Ab | Niyam |
|---|---|---|
| `libzlring` | `libzl-ring` | 3 |
| `zlctl` (folder `init/zlctl/`) | `zl-ctl` (`init/zl-ctl/`) | 1 |
| `zlhw` (folder `tools/zlhw/`) | `zl-hw` (`tools/zl-hw/`) | 1 |
| `zl-audio` | `zl-audiod` | 2 (daemon) |
| `zl-admit` | `zl-admitd` | 2 |
| `zl-cap` | `zl-capd` | 2 |
| `zl-link` | `zl-linkd` | 2 |
| `zl-rtpm` (folder `kernel/rtpm/`) | `zl-rt-power` (`kernel/rt-power/`), config `CONFIG_ZL_RT_POWER` | naam padh ke samajh aaye |
| zl-init ke andar `wd_ms`, `wdfd`, `wd_kills` ... | `watchdog_ms`, `watchdog_fd`, `watchdog_kills` ... | naam padh ke samajh aaye (Araham ne poocha, 27 Dec) |
| status column `WATCHDOG` | `WATCHDOG_KILLS` (ginti kitni baar band kiya) | naam padh ke samajh aaye |
| `zl-dltest wd`, test service `test-wdokd` | `zl-dltest watchdog`, `test-alived` | naam padh ke samajh aaye |

Jo pehle se sahi the: `zl-init`, `zl-rtsetup`, `zl-dltest`, `zl-hwd`, `zl-sensord`, `zl-camd`, `zl-ring`, `zl-kernel`, `zl/7.3.y`, `zl-base.config`, `zl.*` boot options, `ZL_*` script settings, `zl_ring_*` functions.

Wapas: [README](../README.md), [architecture](architecture.md)
