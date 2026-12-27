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
| hamesha chalne wala (daemon) | `zl-hwd`, `zl-audiod` |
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
| kernel config | `CONFIG_ZL_*` | `CONFIG_ZL_RTPM` |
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

## Abhi ke naam jo in niyamon se match nahi karte

Ye sirf list hai. Badalna hai ya nahi, Araham tay karenge (abhi kuch rename nahi kiya).

| Abhi ka naam | Kahan | Niyam ke hisaab se | Kyun |
|---|---|---|---|
| `libzlring` | `docs/architecture.md`, `architecture/ring/` | `libzl-ring` | niyam 3 (beech mein `-`) |
| `zlctl` | Layer 3 docs, `architecture/init/zlctl/` | `zl-ctl` | niyam 1 (prefix ke baad `-`) |
| `zlhw` | Layer 4 docs (`/hw` ka CLI) | `zl-hw` | niyam 1 |
| `zl-audio` | Layer 6 docs, `architecture/services/audio/` | `zl-audiod` | niyam 2 (daemon) |
| `zl-compositor`, `zl-admit`, `zl-cap`, `zl-link` | docs, compositor code | `d` ke saath ya ek chhoot | ye bhi hamesha chalne wale hain; `zl-compositord` padhne mein bhaari, isliye "jaane maane naam (compositor) pe chhoot" ka niyam bhi rakh sakte hain |
| `zl-rtpm` | Layer 1 docs (kernel driver) | jaise `zl-rt-power` | "rtpm" padh ke samajh nahi aata |
| `zl-rt2`, `zl-rt3` | purane result files ke raw log | `zl.rt2`, `zl.rt3` | cgroup niyam; naye code mein badal chuka, purane logs jaise the waise rahenge |

Jo pehle se sahi hain: `zl-init`, `zl-rtsetup`, `zl-dltest`, `zl-hwd`, `zl-sensord`, `zl-camd`, `zl-ring`, `zl-kernel`, `zl/7.3.y`, `zl-base.config`, `zl.*` boot options, `ZL_*` script settings, `zl_ring_*` functions.

Wapas: [README](../README.md), [architecture](architecture.md)
