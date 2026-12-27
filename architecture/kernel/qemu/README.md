# kernel/qemu/: zl-kernel ko laptop pe QEMU mein boot karna

Phase 0 ka pehla kadam: apna zl-kernel (Linux 7.3 LTS, branch `zl/7.3.y`) arm64 ke liye PREEMPT_RT on karke build karo, QEMU ke `virt` machine pe ek chhote busybox initramfs ke saath boot karo, aur cyclictest se latency naapo. Phone ki zaroorat nahi.

```mermaid
flowchart LR
    A["zl-kernel<br/>zl/7.3.y"] --> B["defconfig +<br/>zl-base.config"]
    B --> C["build-kernel.sh<br/>arm64 Image"]
    D["busybox + rt-tests<br/>+ libnuma (static)"] --> E["build-initramfs.sh<br/>initramfs.cpio.gz"]
    C --> F["run-qemu.sh<br/>QEMU virt"]
    E --> F
    F --> G["/init: cyclictest<br/>idle + hackbench load"]
    F --> N["/init (zl.test=noise):<br/>osnoise + timerlat"]
    F --> DL["/init (zl.test=dl):<br/>zl-dltest SCHED_DEADLINE"]
    F --> PT["/init (zl.test=part):<br/>har RT CPU ka cpuset partition"]
    G --> H["qemu-boot.log"]
    N --> H
    DL --> H
```

## Files

| File | Kaam |
|---|---|
| [`../config/zl-base.config`](../config/zl-base.config) | RT config fragment: `PREEMPT_RT`, `HZ_1000`, `NO_HZ_FULL`, `RCU_NOCB_CPU`, `CPU_ISOLATION`, osnoise/timerlat tracers, pstore, USB configfs |
| [`build-kernel.sh`](build-kernel.sh) | zl-kernel shallow clone, defconfig + fragment merge, har option check, `Image` build |
| [`build-initramfs.sh`](build-initramfs.sh) | busybox 1.36.1, rt-tests 2.5 (cyclictest, hackbench), libnuma 2.0.18, aur apna `zl-dltest`, sab static arm64, phir `initramfs.cpio.gz` |
| [`zl-dltest.c`](zl-dltest.c) | apna SCHED_DEADLINE test: periodic DL tasks (miss, lateness, overrun), admission, pin, CPU hog, `irq`: IRQ thread jaisa FIFO thread ki wake latency, `svc`: zl-init test ke liye dummy service |
| [`test-services/`](test-services/) | `zl.test=svc` ke dummy service manifests (initramfs mein `/etc/zl/test-services/`) |
| [`../../init/zl-init/zl-init.c`](../../init/zl-init/zl-init.c) | PID 1, initramfs mein `/sbin/zl-init` (`ZL_INIT=1`) |
| [`../../init/rtsetup/zl-rtsetup.c`](../../init/rtsetup/zl-rtsetup.c) | RT CPUs ka boot setup (zl-init ka hissa), initramfs mein `/usr/bin/zl-rtsetup` |
| [`../../init/zl-ctl/zl-ctl.c`](../../init/zl-ctl/zl-ctl.c) | zl-init control socket ka CLI, initramfs mein `/usr/bin/zl-ctl` |
| [`../../ring/`](../../ring/README.md) | libzl-ring: initramfs mein `/usr/bin/zl-ring-test` aur `/usr/bin/zl-ring-bench` |
| [`init`](init) | initramfs ka `/init`: RT check, cyclictest idle, phir cyclictest + hackbench load, phir poweroff. `zl.test=noise` pe osnoise + timerlat, `zl.test=dl` pe SCHED_DEADLINE test, `zl.test=part` pe har RT CPU ka alag cpuset partition aur DL test, `zl.test=irq` pe FIFO IRQ thread + DL task ek CPU pe |
| [`run-qemu.sh`](run-qemu.sh) | `qemu-system-aarch64 -M virt`, arm64 host pe KVM, warna TCG; log `qemu-boot.log` mein. `ZL_ISOL` se RT cores ki boot line |
| [`results/`](results/) | har run ka result, ek file ek din/badlaav ke liye |

## Ek baar setup (Ubuntu 22.04 / 24.04)

```bash
sudo apt install build-essential gcc-aarch64-linux-gnu bc bison flex \
  libssl-dev libelf-dev cpio curl git qemu-system-arm
```

## Chalana

```bash
cd architecture/kernel/qemu
./build-kernel.sh        # ~/zl-work/build-arm64/arch/arm64/boot/Image
./build-initramfs.sh     # ~/zl-work/initramfs.cpio.gz
./run-qemu.sh            # boot + cyclictest, log: ~/zl-work/qemu-boot.log
```

Kaam ke variables (sab optional):

- `WORK=~/zl-work`: sab output yahan
- `KSRC=...`: pehle se clone kiya kernel source. Har run pe script `zl/7.3.y` ka naya version laata hai, lekin sirf tab jab source saaf ho aur usme tumhare apne commits na hon; warna purana source hi build hota hai aur script warning deta hai
- `ZL_NO_FETCH=1`: bina network, jo source pada hai wahi build
- `JOBS=8`: kitne parallel compile
- `ZL_DUR=60`: har cyclictest run kitne second
- `ZL_CPUS=2,3`: cyclictest sirf in CPUs pe (default: sab online CPUs, isolcpus wale bhi). `/init` khud `isolcpus` wale CPUs pe nahi chalta, isliye `init` cyclictest ko ye list `-a` se deta hai
- `ZL_TEST=shell`: test ki jagah busybox shell (QEMU se bahar: `Ctrl-A` phir `X`)
- `ZL_TEST=noise`: cyclictest ki jagah osnoise + timerlat (neeche dekho)
- `ZL_TEST=dl`: SCHED_DEADLINE test (neeche dekho). Tasks badalne ho to `EXTRA="zl.dlspec=a:2000:10000:10000:300,b:500:5000:5000:100"` (name:runtime:deadline:period:work, microseconds)
- `ZL_ISOL=2-3`: ye CPUs RT ke liye alag. Script khud boot line banata hai: `isolcpus=managed_irq,domain,2-3 nohz_full=2-3 rcu_nocbs=2-3 irqaffinity=0,1` (housekeeping = baaki CPUs), aur `ZL_CPUS` default `ZL_ISOL` ho jata hai
- `ZL_ISOL_DOMAIN=0`: `isolcpus` se `domain` hatao (sirf `managed_irq` bache). `ZL_TEST=part` ke liye zaroori, kyunki boot wala `domain` alagaav aur cpuset partition saath nahi chalte
- `ZL_TEST=part`: har RT CPU ka apna cpuset partition, per-CPU DL test (neeche dekho). `ZL_PART=isolated` se partition type badlo (default `root`)
- `ZL_PART=root` ke saath `ZL_TEST=noise`: noise test se pehle har RT CPU ka partition banta hai, aur load `taskset` ke bina chalta hai (cpuset use RT CPUs se door rakhe)
- `ZL_TEST=irq`: audio IRQ thread jaisa FIFO thread aur DL tasks ek RT CPU pe (neeche dekho)
- `ZL_INIT=1`: PID 1 shell `/init` nahi, apna [`zl-init`](../../init/zl-init/README.md) (`rdinit=/sbin/zl-init zl.run=/init`, `ZL_ISOL` ho to `zl.rt`/`zl.hk` bhi). Test script uska main program ban jaata hai
- `ZL_TEST=svc` (`ZL_INIT=1` aur `EXTRA="zl.svcdir=/etc/zl/test-services"` ke saath): zl-init services ka test, [`test-services/`](test-services/) ki 14 dummy services. [result](results/2026-12-27-zl-init-services.md), [ready + memory lock result](results/2026-12-27-zl-init-ready.md), [zl-ctl result](results/2026-12-27-zl-ctl.md) (`[5/6]` zl-ctl commands), [watchdog result](results/2026-12-27-zl-init-watchdog.md) (`[6/6]`)
- `ZL_TEST=admit` (`ZL_ISOL=2-3 ZL_ISOL_DOMAIN=0`): `zl-rtsetup` se har RT CPU ka root partition, phir zl-admitd ke 8 tests kernel ke saath (cgroup + `SCHED_DEADLINE`, kernel `EBUSY`) aur `zl-admit` CLI demo ([result](results/2026-12-27-zl-admitd.md)), phir zl-admitd kernel ke bahar ke DL task ko ginta hai ([result](results/2026-12-27-admit-kernel-scan.md)), renegotiation kernel pe ([result](results/2026-12-27-admit-renegotiation.md)), phir zl-audiod aur zl-sensord apna contract zl-admitd se lete hain ([result](results/2026-12-27-daemons-admit.md)). Aakhir mein threaded RT cgroups: sirf RT threads RT CPUs pe ([result](results/2026-12-27-threaded-rt-cgroups.md)).
- `ZL_TEST=net` (`ZL_NET=1`, test kernel): zl-netd ke 10 tests (veth + test ka DHCP server), WPA2 crypto/handshake ke 18 tests, WiFi ke 12 tests (nakli radios, test ka AP khula phir WPA2), phir asli virtio NIC pe QEMU ke DHCP se IP. [result](results/2026-12-27-zl-netd.md)
- `ZL_TEST=camera` (test kernel): zl-camd ke 9 tests (zl-capd token bhi) vivid nakli camera pe, `zl-cam bench` aur ek frame ki photo. [result](results/2026-12-27-zl-camd.md)
- `ZL_TEST=power` (`ZL_ISOL=2-3`): zl-powerd ke 8 tests, nakli sysfs pe policy aur asli `/sys` pe PM QoS. [result](results/2026-12-27-zl-powerd.md)
- `ZL_TEST=bt` (test kernel): zl-btd ke 10 tests, nakli Bluetooth controller (`/dev/vhci`) pe jiska firmware test khud hai. [result](results/2026-12-27-zl-btd.md)
- `ZL_TEST=gpio` (test kernel: `IMAGE=$WORK/build-arm64-test/arch/arm64/boot/Image`, `config/zl-test.config` se bana): zl-hwd ka gpiod backend nakli GPIO chip (gpio-sim) pe, zl-gpio-test ke 8 tests. [result](results/2026-12-27-zl-hwd-gpio.md)
- `ZL_TEST=ring` (`ZL_ISOL=2-3`, `EXTRA="zl.dur=5"`): [`libzl-ring`](../../ring/README.md) ke 10 correctness tests (`zl.ringn=N`, default 2 lakh), control socket ke 8 test groups ([result](results/2026-12-27-zl-ring-ctl.md)), crash ke 6 tests ([result](results/2026-12-27-zl-ring-crash.md)), zl-capd ke 8 tests ([result](results/2026-12-27-zl-capd.md)), zl-hwd ke 10 tests aur `/etc/zl/hwmap.toml` pe `zl-hw` demo ([result](results/2026-12-27-zl-hwd.md)), recording replay pe zl-sensord ([result](results/2026-12-27-zl-hwd-replay.md)), zl-audiod ke 18 tests (mic, apps, volume, stereo, contract) prefill 2 aur 4 pe, `emu` mode ([result](results/2026-12-27-zl-audiod.md), [apps](results/2026-12-27-zl-audiod-apps.md)), zl-sensord ke 5 tests ([result](results/2026-12-27-zl-sensord.md)), poora stack saath chala ke `zl-ctl latency` ([result](results/2026-12-27-zl-ctl-latency.md)), zl-logd ke saath saare daemons ke logs aur zl-log ke 6 tests ([result](results/2026-12-27-zl-log.md)), kernel + daemons ka trace aur zl-trace ke 7 tests ([result](results/2026-12-27-zl-trace.md)), wahi stack zl-hwd producers RT CPUs pe aur ek app (`zl-play`) ki awaaz ([result](results/2026-12-27-rt-producers.md), [apps](results/2026-12-27-zl-audiod-apps.md)), phir latency bench spin/hybrid/futex, producer aur reader RT CPUs pe, idle aur housekeeping load. [result](results/2026-12-27-zl-ring.md)
- `ZL_TEST=initcheck`: zl-init ka test (PID 1 kaun, boot log, orphans saaf hote hain, exit 3). `EXTRA="zl.respawn=N"` se respawn. [result](results/2026-12-27-zl-init.md)
- `EXTRA="zl.rtsetup=1"`: `root` partition + housekeeping fix shell ki jagah asli program [`zl-rtsetup`](../../init/rtsetup/README.md) se (part, noise, irq test). [result](results/2026-12-27-zl-rtsetup.md)
- `EXTRA="zl.hkfix=1"`: partition ke baad unbound workqueue, unbound kernel threads aur IRQs housekeeping CPUs pe (noise aur part test)
- `EXTRA="..."`: kernel cmdline mein aur cheezein

## RT cores alag karna aur noise naapna

```mermaid
flowchart LR
    subgraph HK["Housekeeping CPU 0-1"]
        A["scheduler tick"]
        B["IRQs (irqaffinity)"]
        C["RCU callbacks (rcu_nocbs)"]
        D["kworker, hackbench load"]
    end
    subgraph RT["RT CPU 2-3 (isolcpus, nohz_full)"]
        E["sirf RT task<br/>(osnoise / timerlat thread)"]
    end
    HK -.->|"kaam nahi bhejte"| RT
```

```bash
ZL_TEST=noise ZL_CPUS=2-3 ./run-qemu.sh   # baseline: koi isolation nahi, CPU 2-3 naapo
ZL_TEST=noise ZL_ISOL=2-3 ./run-qemu.sh   # CPU 2-3 alag karke wahi test
```

`zl.test=noise` har test CPU pe 4 run karta hai (har ek `ZL_DUR` second): osnoise idle, timerlat idle, phir dono `hackbench` load ke saath. Load sirf housekeeping CPUs pe chalta hai (`taskset`, ya `zl.hk=0,1` se khud do), taaki dono boots mein load ek jagah ho.

- **osnoise:** har test CPU pe ek kthread poora CPU leke ghoomta hai aur ginta hai kisne roka. `IRQ` aur `THREAD` column sabse kaam ke hain: isolated CPU pe ye lagbhag 0 hone chahiye. `noise_us` aur `HW` TCG mein bekaar hain (emulator ka time jump bhi "hardware noise" dikhta hai).
- **timerlat:** har test CPU pe 1 ms ka timer; IRQ aur thread kitni der baad jaage. Ye kernel ke andar wala cyclictest hai. Asli number sirf KVM ya board/phone pe.

Pehla result: [`results/2026-12-27-rt-cores-noise.md`](results/2026-12-27-rt-cores-noise.md). TCG mein bhi isolated CPU 2-3 pe IRQ 30 s mein ~29,000 se 2-6 aaye, aur doosre threads 182-951 se 2-4.

## SCHED_DEADLINE test (`zl.test=dl`)

Audio jaisa task kernel ko bolta hai "har 10 ms mein mujhe 2 ms CPU chahiye, aur 10 ms ke andar". Kernel ye guarantee tabhi deta hai jab sab DL tasks ka total CPU ki capacity mein aaye; warna naye task ko mana (`EBUSY`). zl-admitd (Layer 8) isi ke upar banega.

```mermaid
flowchart LR
    subgraph HK["Housekeeping CPU 0-1"]
        L["hackbench load"]
    end
    subgraph RT["RT CPU 2-3 (ek root domain)"]
        A1["audio1 DL<br/>2 ms / 10 ms"]
        A2["audio2 DL<br/>2 ms / 10 ms"]
        T["touch DL<br/>0.3 ms / 1 ms"]
        H["CFS hog (test 6)"]
    end
    K["kernel admission:<br/>sum runtime/period capacity<br/>(minus fair_server) ke andar"] -.-> RT
```

```bash
ZL_TEST=dl ZL_ISOL=2-3 ./run-qemu.sh
```

7 hisse: admission (CPU 2-3 aur 0-1), ek CPU pe pin, DL tasks idle, hackbench load ke saath, load + CPU 2-3 pe normal busy loop, aur jaan bujh ke budget se zyada kaam (overrun). Har run ke aakhir mein `RESULT misses=... overruns(SIGXCPU)=...`.

Do baatein jo test se pata chali:

- DL thread ki affinity poore root domain (yahan CPU 2-3) ki honi chahiye. Ek CPU pe pin karne ki koshish `EPERM`/`EBUSY` deti hai, to 2-3 ke beech kernel khud baantta hai.
- Is kernel pe `sched_rt_runtime_us = 1000000`, lekin har CPU ka `fair_server` 5% leta hai, to DL ke liye ~95% bachta hai.

Result: [`results/2026-12-27-sched-deadline.md`](results/2026-12-27-sched-deadline.md). Admission, pin ke niyam aur overrun signal sahi; miss ke number TCG ke hain (emulator ka overhead budget kha jaata hai), asli number KVM/phone pe.

## Har RT CPU ka alag DL hisaab (`zl.test=part`)

`zl.test=dl` mein CPU 2-3 ek root domain the, to DL task ek CPU pe pin nahi hota tha. Ab boot ke baad `/init` har RT CPU ka cgroup v2 cpuset partition banata hai (`zl.rt2`: CPU 2, `zl.rt3`: CPU 3, `cpuset.cpus.partition = root`). Har partition ka apna root domain, to apna DL hisaab.

```mermaid
flowchart LR
    subgraph HK["root cgroup: CPU 0-1"]
        I["/init, normal kaam"]
    end
    subgraph P2["zl.rt2: CPU 2 (root partition)"]
        A2["audio1 + touch DL<br/>max ~0.95"]
    end
    subgraph P3["zl.rt3: CPU 3 (root partition)"]
        A3["audio1 + touch DL<br/>max ~0.95"]
    end
```

```bash
ZL_TEST=part ZL_ISOL=2-3 ZL_ISOL_DOMAIN=0 ./run-qemu.sh
```

6 hisse: partition banana aur har CPU ka `dl_bw->total_bw` dikhana, admission har CPU pe, CPU 2 bhara hote hue CPU 2 aur 3 pe admission, ek CPU pe pin, dono CPU pe tasks saath, aur CPU 2 pe shor (CFS busy loop + budget se zyada maangne wala DL task) ke saath CPU 3 ke tasks. Aakhir mein partition hata ke check ki hisaab wapas pehle jaisa hua.

Jo pata chala ([result](results/2026-12-27-cpuset-partition.md)):

- Har CPU pe 2 ms / 10 ms ke 4 task mile, 5th `EBUSY` (1.0 - fair_server 0.05 = 0.95). CPU 2 bhara ho tab bhi CPU 3 pe 4.
- Affinity {2} pe DL ok (pehle `EPERM`), aur `moves` = 0.
- Boot line mein `isolcpus=domain` ho to partition `root invalid (partition config conflicts with housekeeping setup)`. Isliye `ZL_ISOL_DOMAIN=0`.
- `isolated` partition (`ZL_PART=isolated`) mein CPU 2-3 phir ek hisaab mein, ek CPU pe DL `EPERM`. DL ke liye `root` hi.

### Partition ke saath noise (`zl.hkfix=1`)

`domain` hatane se kernel ke apne background kaam (unbound kernel threads, workqueue) phir CPU 2-3 pe ja sakte hain; cpuset sirf user tasks ko rokta hai. `zl.hkfix=1` boot script mein workqueue cpumask, unbound kernel threads aur IRQs ko housekeeping CPUs pe bhejta hai. Kernel code nahi badla.

```bash
ZL_TEST=noise ZL_PART=root ZL_ISOL=2-3 ZL_ISOL_DOMAIN=0 EXTRA="zl.hkfix=1" ./run-qemu.sh
```

Result ([`results/2026-12-27-partition-noise.md`](results/2026-12-27-partition-noise.md)): bina fix 51 kernel threads CPU 2-3 pe ja sakte the aur 29 s mein IRQ 171-533, threads 58-182; fix ke baad IRQ 3-30, threads 2-9 (`isolcpus=domain` wale 2-6 / 2-4 ke paas). DL partition test fix ke saath dobara: sab niyam wahi, 0 WARN.

## IRQ thread + DL task ek CPU pe (`zl.test=irq`)

Phone pe audio chip ka IRQ ek kernel thread (SCHED_FIFO 50) mein chalta hai. Linux mein DL class FIFO se upar hai, to usi CPU pe DL task chal raha ho to IRQ thread rukta hai. `zl-dltest irq` ek FIFO 50 thread har 1 ms pe jagata hai aur der naapta hai: akela, lambe DL tukdon ke saath, chhote DL tukdon ke saath, aur DL doosre CPU pe.

```bash
ZL_TEST=irq ZL_ISOL=2-3 ZL_ISOL_DOMAIN=0 EXTRA="zl.hkfix=1" ./run-qemu.sh
```

Result ([`results/2026-12-27-irq-thread-dl.md`](results/2026-12-27-irq-thread-dl.md)): same CPU pe DL ke saath IRQ thread ka p99 880 se 5,650 us (TCG), alag CPU pe DL ho to koi farak nahi (920 us). Design: audio IRQ threads aur bhaari DL kaam alag RT CPU pe.

## Numbers ko kaise padhna hai

Ye sabse zaroori baat hai: **x86 laptop pe QEMU arm64 ko TCG se emulate karta hai.** Har guest instruction software mein translate hoti hai, aur guest ka "timer" host ke scheduler pe chalta hai. Isliye TCG mein cyclictest ka number milliseconds tak ja sakta hai, aur wo zl-kernel ka nahi, emulator ka number hai.

TCG run se sirf ye pata chalta hai:

- kernel boot hota hai, aur `/proc/config.gz` mein `CONFIG_PREEMPT_RT=y` hai (7.x mein `/sys/kernel/realtime` file nahi hai)
- cyclictest SCHED_FIFO pe chalta hai, load ke saath bhi system atakta nahi
- ek change ke baad kuch toota to nahi

**Asli latency number** ke liye do raaste:

1. **arm64 machine + KVM:** jaise Raspberry Pi 5, ya koi bhi arm64 Linux board jisme `/dev/kvm` ho. `run-qemu.sh` khud `-accel kvm -cpu host` le lega. Number ab bhi host kernel pe nirbhar karega, isliye host bhi RT ho to better.
2. **Seedha hardware (sabse sahi):** zl-kernel ko asli arm64 board ya phone (jaise Poco F1, SDM845) pe boot karke wahi `/init` aur cyclictest chalao. Wahi tumhara baseline hoga, jisse har badlaav ko compare karna hai.

## Aage kya

1. ~~RT cores alag + osnoise/timerlat~~: ho gaya, upar dekho. Cyclictest bhi isolated CPUs pe: `ZL_ISOL=2-3 ./run-qemu.sh`.
2. ~~SCHED_DEADLINE test~~: ho gaya (QEMU TCG), upar dekho.
3. Asli number: arm64 KVM host ya Poco F1 pe wahi `ZL_ISOL` aur `ZL_TEST=dl` run.
4. ~~cpuset partition `root` se har RT CPU ka alag root domain~~: ho gaya (QEMU TCG), upar dekho. Asli number ke liye KVM/phone pe `ZL_TEST=part`.
5. Har badlaav ke baad dobara naapo, aur result [`results/`](results/) mein nayi file mein likho.

Wapas: [kernel/](../README.md)
