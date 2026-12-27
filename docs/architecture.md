# ZeroLag OS: poora architecture

24 Dec 2026 · Araham Abeddin

## Overview

ZeroLag OS ek Linux-kernel based phone OS hai jo “jitna ho sake utna fast” nahi, balki “har kaam apni deadline pe” ke usool pe bana hai. Kernel mainline Linux ka fork rahega (PREEMPT\_RT on), aur uske upar ka har hissa (init, hardware layer, IPC, display server, app model, security) tum khud likhoge.

Paanch design rules jo har layer pe lagenge:

1. **Deadline pehle, throughput baad mein:** har service aur app apna latency budget batata hai (jaise “audio: 2 ms”), aur OS usi hisaab se CPU, priority aur memory deta hai.
2. **CPU do hisson mein:** kuch cores sirf real-time kaam ke liye (touch, audio, sensors, display), baaki normal kaam ke liye. Dono kabhi ek doosre ko nahi rokte.
3. **Ek hi hardware model:** har sensor, pin, camera, mic ek node hai (`/hw/gyro`, `/hw/gpio/12`). Naya phone matlab naya board package, upar ka code same.
4. **Har data pe timestamp:** sensor sample, touch event, audio buffer, display frame, sab pe ek hi monotonic clock ka nanosecond timestamp. Isse latency hamesha naapi ja sakti hai, aur PC tak sync bhi hota hai.
5. **Zero copy, zero surprise:** data shared memory ring buffers mein chalta hai, hot path pe koi malloc, koi syscall-heavy copy, koi page fault nahi.

Naam rakhne ke niyam (programs, libraries, C code, options, git, docs, version): [`naming.md`](naming.md). Seedhe, kaam batane wale naam.

Layers neeche se upar: Boot chain, zl-kernel, board package aur drivers, zl-init, Hardware Tree (zl-hwd), zl-ring IPC, zl-compositor (display + input), media services (audio, sensors, camera, GPS), app model aur RT contracts, capability security, aur zl-linkd (PC tak low-latency data). Har layer ke section mein likha hai: wo kya karti hai, uska design aur interfaces, kaise banana hai, aur kya test karna hai.

Ye doc architecture ka plan hai, final decision nahi. Jo cheezein abhi guess hain, unpe “guess” likha hai.

## Poore system ka nakshaa

Neeche ka diagram dikhata hai ki data hardware se app tak kaise jaata hai: kernel drivers se Hardware Tree, wahan se ring buffers, aur phir apps ya display tak. Real-time cores (RT island) aur normal cores alag dikhaye gaye hain.

```mermaid
flowchart TB
    subgraph APPS["Apps aur SDK"]
        A1["RT app: contract 'gyro 1 kHz, 2 ms'"]
        A2["Normal app: UI, settings"]
        SDK["libzl SDK: hw, ring, ui, contract API"]
    end

    subgraph SYS["System services (userspace, tumhare likhe)"]
        ADM["zl-admitd: admission control"]
        CAP["zl-capd: capability tokens"]
        COMP["zl-compositor: DRM/KMS + input"]
        AUD["zl-audiod"]
        SEN["zl-sensord"]
        CAM["zl-camd"]
        LINK["zl-linkd: USB gadget + PTP"]
        HWD["zl-hwd: Hardware Tree /hw"]
        INIT["zl-init: PID 1, latency budgets"]
    end

    subgraph IPC["zl-ring IPC"]
        RING["shared memory ring buffers, har sample pe timestamp"]
    end

    subgraph KERNEL["zl-kernel: mainline fork + PREEMPT_RT"]
        RTC["RT cores: isolcpus, nohz_full"]
        GPC["normal cores"]
        SUBS["subsystems: input, DRM/KMS, ALSA/ASoC, V4L2, IIO, gpiod, USB gadget"]
        DRV["tumhare drivers"]
    end

    subgraph BOARD["Board package (har phone ka alag)"]
        DTS["Device Tree .dts"]
        FW["firmware blobs"]
        MAP["hwmap.toml: node -> driver mapping"]
    end

    subgraph BOOT["Boot chain"]
        ABL["stock ABL (unlocked)"] --> UB["U-Boot ya seedha boot.img"]
    end

    HW["Phone hardware: SoC, sensors, display, mic, camera, GPIO"]

    HW --> DRV
    BOOT --> KERNEL
    BOARD --> KERNEL
    DRV --> SUBS
    SUBS --> HWD
    INIT --> HWD
    INIT --> SYS
    HWD --> RING
    SEN --> RING
    AUD --> RING
    CAM --> RING
    RING --> SDK
    SDK --> A1
    SDK --> A2
    A1 --> ADM
    ADM --> CAP
    CAP --> HWD
    COMP --> SUBS
    A2 --> COMP
    RING --> LINK
    LINK --> PC["PC: same clock, timestamped data"]
```

Sabse zaroori raasta: driver se `zl-hwd`, wahan se `zl-ring`, aur ring se seedha app ya `zl-linkd`. Is raaste pe koi copy nahi hoti, aur har hop ka time naapa jaata hai.

## Layer 0: Boot chain

Boot chain ka kaam hai phone ke stock bootloader se tumhare kernel tak pahunchna, bina phone brick kiye. Qualcomm phones mein pehle ke stages (PBL, XBL, TrustZone) signed hote hain aur tum unhe nahi chhuoge; tumhara control ABL (Android Bootloader) ke baad shuru hota hai.

```mermaid
flowchart LR
    PBL["PBL (ROM, chhu nahi sakte)"] --> XBL["XBL + TrustZone (signed)"]
    XBL --> ABL["ABL / fastboot (unlock ke baad)"]
    ABL -->|"Option A: test"| BIMG["boot.img: Image.gz + DTB + initramfs"]
    ABL -->|"Option B: final"| UB["U-Boot as boot.img"]
    UB --> EFI["EFI / extlinux: kernel userdata se"]
    BIMG --> K["zl-kernel"]
    EFI --> K
    K --> INITRD["zl-initramfs: USB shell, logs"]
    INITRD --> ROOT["rootfs mount, phir zl-init"]
```

**Design:**

- **Do raaste:** shuru mein Option A (kernel, DTB aur initramfs ko ek Android `boot.img` mein pack karo). Baad mein Option B: mainline U-Boot ko `boot.img` bana ke flash karo, phir U-Boot kernel ko userdata se uthaye. Isse har naye kernel ke liye fastboot flash nahi karna padega. U-Boot ka generic Qualcomm target SDM845 phones ko ABL se chainload hone ke liye support karta hai ([U-Boot docs](https://docs.u-boot.org/en/latest/board/qualcomm/board.html)).
- **Partition plan:** `boot` mein boot image, `userdata` ke andar ZeroLag rootfs (ext4 ya erofs read-only + ek writable data partition). Stock modem/WiFi firmware partitions (`modem`, `dsp`, `persist`) ko sirf padhna, kabhi overwrite nahi.
- **Kabhi flash mat karna:** `xbl`, `abl`, `tz`, `keymaster` jaise partitions. Galti se ye kharab hue to phone EDL mode ke bina wapas nahi aayega.

**Kaise banana hai:**

1. Phone ka bootloader unlock karo (Xiaomi ke liye unka official unlock tool aur unka waiting period; ye tumhara step hai).
2. Pehle `fastboot boot boot.img` se kernel chalao. Ye RAM se boot karta hai, flash nahi karta, isliye sabse safe test hai.
3. `mkbootimg` se boot image banao: `Image.gz` + appended DTB + initramfs, page size 4096, base address board ke hisaab se.
4. Initramfs mein ek chhota busybox, aur USB gadget se `ttyGS0` serial console aur RNDIS network. Phone ka UART pins nikalna mushkil hota hai, isliye USB console hi tumhara pehla “serial port” hoga.
5. Kernel mein `pstore/ramoops` on karo, taaki kernel crash ka log agle boot pe `/sys/fs/pstore` mein mil jaye.
6. Kaam chal jaye to U-Boot wala Option B lagao.

**Test:**

- `fastboot boot` se kernel log USB serial pe dikhe.
- Crash karwa ke (`echo c > /proc/sysrq-trigger`) dekho ki ramoops log agle boot pe milta hai.
- Power button se boot se initramfs shell tak ka time naapo. Ye tumhara pehla latency number hai.

## Layer 1: zl-kernel

zl-kernel mainline Linux ka fork hoga, jisme PREEMPT\_RT on, kuch CPU cores real-time ke liye alag, aur phone ke liye bekaar cheezein config se bahar. PREEMPT\_RT ab patch nahi hai: ARM64, RISC-V aur x86 ke liye ye Linux 6.12 se mainline mein hai ([Phoronix](https://phoronix.com/news/Linux-6.12-Does-Real-Time)). Abhi (24 Dec 2026) latest release Linux 7.4 hai, aur Linux 7.3 is saal ka LTS kernel declare hua hai ([7.4](https://www.phoronix.com/news/Linux-7.4-Released), [7.3 LTS](https://phoronix.com/news/Linux-7.3-LTS-Confirmed)).

**Base choose karo:** fork 7.3 LTS pe banao (branch `zl/7.3.y`). LTS pe saalon tak bug fixes aate hain, aur tumhe har 9 hafte naya kernel rebase nahi karna padega. Naye hardware ke liye kabhi kabhi mainline se patches backport karne honge.

**CPU split (SDM845 ka example):** SDM845 mein 4 chhote (Silver, CPU 0-3) aur 4 bade (Gold, CPU 4-7) cores hain. Plan:

| Cores | Kaam | Settings |
| --- | --- | --- |
| CPU 0-3 (Silver) | normal apps, background, kernel housekeeping, saare normal IRQ | default scheduler, normal power saving |
| CPU 4-5 (Gold) | UI rendering, compositor ka normal hissa | performance-biased |
| CPU 6-7 (Gold) | RT island: touch, audio, sensors, frame deadline | `isolcpus`, `nohz_full`, `rcu_nocbs`, deep idle band |

Ek dikkat: SDM845 mein chaaron Gold cores ek hi frequency domain share karte hain (guess, apne phone pe `/sys/devices/system/cpu/cpufreq/policy*/related_cpus` se check karna). To CPU 6-7 ki frequency lock karne se 4-5 bhi lock honge.

**Kernel command line (shuruaat):**

```text
isolcpus=managed_irq,6-7 nohz_full=6-7 rcu_nocbs=6-7 irqaffinity=0-3
```

`isolcpus` mein `domain` nahi: RT CPUs ka scheduler alagaav boot ke baad zl-init cgroup v2 cpuset partition (`root`, har RT CPU ka alag) se karta hai. Boot line ka `domain` aur `root` partition saath nahi chalte (QEMU test, 27 Dec). `domain` ke bina zl-init ko partition ke baad unbound workqueue cpumask, unbound kernel threads aur IRQs housekeeping CPUs pe bhejne hain; warna 51 kernel threads RT CPUs pe ja sakte the aur noise badha ([test](../architecture/kernel/qemu/results/2026-12-27-partition-noise.md)).

**Config mein kya on aur off:**

- On: `CONFIG_PREEMPT_RT`, `CONFIG_NO_HZ_FULL`, `CONFIG_RCU_NOCB_CPU`, `CONFIG_HIGH_RES_TIMERS`, `CONFIG_CPU_ISOLATION`, `CONFIG_FTRACE` + `CONFIG_TIMERLAT_TRACER` + `CONFIG_OSNOISE_TRACER`, `CONFIG_PSTORE_RAM`, `CONFIG_USB_CONFIGFS`, `CONFIG_PTP_1588_CLOCK`.
- Off: jo hardware phone mein hai hi nahi (PCI graphics cards, SATA, purane filesystems, sound cards jo phone pe nahi), `CONFIG_DEBUG_*` ke heavy options production build mein.
- Do config fragments rakho: `zl-base.config` (har phone) aur `boards/<phone>.config`. Final `.config` = defconfig + dono fragments (`scripts/kconfig/merge_config.sh`).

**Tumhare apne kernel changes (fork mein):**

1. **zl-rt-power driver:** RT cores ke deep idle states band karna (per-CPU PM QoS `pm_qos_resume_latency_us`), unki frequency fix karna, aur thermal throttling aane se pehle userspace ko warning dena. **2026-12-27:** ye teeno kaam kernel ke maujooda sysfs se ho jaate hain, isliye pehle userspace daemon [`zl-powerd`](../architecture/services/power/README.md) bana, contract wale RT CPU pe hi (PC + QEMU 8/8). Kernel driver tab, jab phone pe userspace kam pade.
2. **SCHED\_DEADLINE ka use:** Linux mein `SCHED_DEADLINE` (runtime, deadline, period) pehle se hai aur iska apna admission test hai. Tumhara RT contract system (Layer 8) isi ke upar banega, naya scheduler likhne ki zaroorat nahi.
3. **Latency tracepoints:** driver IRQ se userspace tak ke har hop pe tracepoint, jaise `zl_hw_sample`, `zl_ring_push`. Ye Layer 4 aur 5 ke timestamps se match honge.
4. **Tumhare drivers:** Layer 2 ke saare drivers `drivers/` ke sahi subsystem folder mein, alag commits mein.

**Git workflow:** har change ek alag commit, `git format-patch` se patch series bhi rakho. Naya LTS aaye to `git rebase --onto` se series naye base pe chadhao. Kernel ko kabhi ek bade “sab kuch” commit mein mat badalna, warna rebase namumkin ho jayega.

**Test:**

- `cyclictest -m -p95 -a 6-7 -t 2 -i 1000` RT cores pe, aur saath mein `stress-ng --cpu 4 --io 2 --vm 2` normal cores pe, kam se kam 1 ghante.
- `rtla timerlat top -c 6-7` se dekho ki latency kahan se aa rahi hai (IRQ ya thread).
- `rtla osnoise` se RT cores pe bacha hua noise.
- Target number abhi guess hai: SDM845 pe max latency 100 µs se neeche aaye to achha start hai. Asli number naap ke hi pata chalega.

**Abhi tak (2026-12-27):** laptop pe QEMU mein ye sab chal gaya: `zl/7.3.y` (7.3.11 + backports) PREEMPT_RT ke saath boot, cyclictest, aur 4 vCPU mein CPU 2-3 alag karke osnoise/timerlat test (`ZL_ISOL=2-3`, `zl.test=noise`). Isolated CPUs pe scheduler tick band hua: 30 s mein IRQ ~29,000 se 2-6, doosre threads 182-951 se 2-4. Initramfs mein `rtla` nahi hai, isliye test seedha `/sys/kernel/tracing` se osnoise/timerlat chalata hai. Phir CPU 2-3 pe SCHED\_DEADLINE test (`zl.test=dl`, apna `zl-dltest`): admission control sahi (2 ms / 10 ms ke 9 task mile, 10th `EBUSY`), DL thread ki affinity poore root domain (2-3) ki honi chahiye (ek CPU pe pin mana), budget se zyada kaam pe `SIGXCPU` aata hai, aur CPU 2-3 pe normal busy loop DL tasks ko nahi rokta. Latency aur deadline miss ke asli number abhi baaki hain (TCG emulator ke number kaam ke nahi). Details: [`architecture/kernel/qemu/`](../architecture/kernel/qemu/README.md), [noise result](../architecture/kernel/qemu/results/2026-12-27-rt-cores-noise.md), [DL result](../architecture/kernel/qemu/results/2026-12-27-sched-deadline.md). Phir har RT CPU ka apna cpuset partition (`zl.test=part`): `root` partition se CPU 2 aur CPU 3 ke alag root domain, alag DL hisaab (har CPU pe 2 ms / 10 ms ke 4 task, 5th `EBUSY`, ek CPU bhara ho to doosre pe asar nahi), DL task ek CPU pe pin, `moves` 0. Boot line ke `isolcpus=domain` ke saath partition nahi banta, aur `isolated` partition mein CPUs phir ek hisaab mein; isliye boot line se `domain` hataya aur DL CPUs ke liye `root` partition. [partition result](../architecture/kernel/qemu/results/2026-12-27-cpuset-partition.md). `domain` hatne se kernel ke background threads CPU 2-3 pe aa gaye (29 s mein IRQ 5 se 171-533); boot script se workqueue, unbound kernel threads aur IRQs CPU 0-1 pe bheje to IRQ 3-30 aur threads 2-9, aur DL test sahi raha. [partition noise result](../architecture/kernel/qemu/results/2026-12-27-partition-noise.md). Phir audio IRQ thread (SCHED_FIFO 50) aur DL task ek CPU pe: DL class FIFO se upar hai, to IRQ thread ka p99 880 se 5,650 us (TCG) ho gaya; DL doosre CPU pe ho to koi farak nahi. [IRQ + DL result](../architecture/kernel/qemu/results/2026-12-27-irq-thread-dl.md).

## Layer 2: Board package aur drivers

Board package hi ZeroLag ko “har phone pe chalne wala” banata hai: kernel aur upar ka OS same rehta hai, sirf ye package phone ke hisaab se badalta hai. Ek board package mein teen cheezein hoti hain: Device Tree, firmware blobs, aur `hwmap.toml`.

```mermaid
flowchart LR
    subgraph PKG["boards/poco-f1/"]
        DTS["sdm845-xiaomi-beryllium.dts"]
        CFG["poco-f1.config (kernel fragment)"]
        FW["firmware/: GPU, DSP, WiFi blobs"]
        MAP["hwmap.toml"]
    end
    DTS --> KER["zl-kernel probe karta hai drivers"]
    CFG --> KER
    FW --> KER
    KER --> DEV["/dev, /sys nodes: input, drm, snd, video, iio, gpiochip"]
    MAP --> HWD["zl-hwd: /hw/gyro, /hw/mic ..."]
    DEV --> HWD
```

**Device Tree:** batata hai kaunsa chip kis bus pe, kis address aur kis interrupt pin pe hai. Example (touch controller ka hissa, values sirf samjhane ke liye):

```dts
&i2c14 {
    status = "okay";
    touchscreen@38 {
        compatible = "focaltech,fts8719";
        reg = <0x38>;
        interrupts-extended = <&tlmm 31 IRQ_TYPE_EDGE_FALLING>;
        reset-gpios = <&tlmm 32 GPIO_ACTIVE_LOW>;
    };
};
```

**hwmap.toml:** tumhara apna file, jo kernel ke device ko ZeroLag ke node naam se jodta hai:

```toml
[node."/hw/gyro"]
subsystem = "iio"
match = { name = "bmi160_gyro" }
rate_hz_max = 1600
rt_class = "sensor"

[node."/hw/key/power"]
subsystem = "gpiod"
chip = "gpiochip0"          # ya chip ka label
line = 12
format = "gpio"
edge = "both"
active_low = true
```

**Har hardware kis subsystem mein jayega:**

| Hardware | Kernel subsystem | Userspace interface | Tumhara kaam |
| --- | --- | --- | --- |
| Touch display ka touch | input (multitouch protocol B) | `/dev/input/eventN` | I2C touch driver, DTS |
| Display panel | DRM/KMS + MIPI DSI panel driver | `/dev/dri/card0` | panel driver (init sequence), DTS |
| GPU | DRM (msm/freedreno on Qualcomm) | Mesa | zyada tar mainline mein hai, firmware chahiye |
| Speaker, mic | ALSA/ASoC (machine + codec driver) | `/dev/snd/*` | machine driver, UCM ya apna routing |
| Gyro, accel, light, proximity | IIO | `/sys/bus/iio`, buffer `/dev/iio:deviceN` | IIO driver ya DSP ke peeche (neeche dekho) |
| Camera | V4L2 + media controller | `/dev/video*`, `/dev/media*` | sensor driver, ISP sabse mushkil |
| GPIO | gpiolib | `/dev/gpiochipN` (uAPI v2, zl-hwd seedha bina libgpiod) | DTS mein free lines dhoondhna |
| GPS | modem/DSP ke andar (QMI) | gnss subsystem ya QMI | firmware pe depend |
| Fingerprint | SPI + aksar TrustZone app | vendor specific | kai phones pe namumkin |
| USB | USB gadget (configfs) | ACM, RNDIS, FunctionFS | zl-linkd (Layer 10) |

**Driver likhne ka tareeka (har driver ke liye same):**

1. Phone ka stock Android kernel source (vendor GPL release) aur uska DTS padho: chip ka naam, I2C address, register list wahin milegi.
2. Dekho mainline mein us chip ka driver pehle se hai ya nahi (`git grep "compatible-string"`). Hai to bas DTS likho.
3. Nahi hai to us subsystem ka sabse milta-julta mainline driver copy karke shuru karo. Register access `regmap` se, interrupts threaded IRQ se.
4. RT ke liye: interrupt handler mein hi `ktime_get_ns()` se timestamp lo (PREEMPT\_RT mein IRQ handler bhi thread hote hain, isliye hard IRQ ke andar timestamp lena ho to `IRQF_NO_THREAD` wala chhota top-half rakho).
5. Pehle driver ko module (`.ko`) bana ke `insmod` se test karo, phir built-in karo.

**Poco F1 ke liye khaas baatein:**

- Is phone ke sensors seedhe I2C pe nahi, balki SLPI (Qualcomm ka sensor DSP) ke peeche hain. Linux mein inhe padhne ke liye DSP firmware aur us se baat karne wala userspace (FastRPC, jaise `hexagonrpcd`) chahiye. postmarketOS ka `firmware-xiaomi-beryllium-sensors` package iske liye files deta hai ([pkg](https://pkgs.postmarketos.org/package/master/postmarketos/aarch64/firmware-xiaomi-beryllium-sensors)), par ye abhi kitna chalta hai, wo phone pe test karke hi pata chalega.
- Is phone mein do alag display panels aate hain (Tianma aur EBBG), aur EBBG wale mein mainline pe dikkat batayi gayi hai. Kharidne se pehle panel check karna (pichhli baat-cheet se, verify karna).
- Is tarah ke DSP ke peeche wale sensors “har phone ke liye ek hi tareeka” wale rule ko todte hain. Isliye Hardware Tree mein ek “backend” concept rakha hai (Layer 4).

## Layer 3: zl-init

zl-init tumhara PID 1 hai, systemd ki jagah. Iska khaas kaam: har service ko uske latency budget ke hisaab se sahi core, sahi scheduler aur locked memory dena, aur deadline miss ho to pakadna.

```mermaid
flowchart TB
    P0["Phase 0: mount /proc /sys /dev, cgroup2, pstore"] --> P1["Phase 1: zl-rtsetup: zl.rt6, zl.rt7 (root partition, ek CPU ek),<br/>background kaam + IRQ housekeeping pe; zl.ui (4-5), zl.normal (0-3)"]
    P1 --> P2["Phase 2: zl-hwd start, /hw tree ready hone ka wait"]
    P2 --> P3["Phase 3: RT services: zl-audiod, zl-sensord (SCHED_DEADLINE)"]
    P3 --> P4["Phase 4: zl-compositor, zl-capd, zl-admitd"]
    P4 --> P5["Phase 5: launcher aur apps"]
    P5 --> RUN["Running: watchdog, deadline-miss counter, restart policy"]
    RUN -->|"service crash"| RST["restart ya safe mode"]
    RST --> RUN
```

**Service manifest** (har service ki ek file, `/etc/zl/services/zl-audiod.toml`):

```toml
name = "zl-audiod"
exec = "/usr/lib/zl/zl-audiod"
class = "rt"            # rt | normal (ui baad mein)
cpu = 7                 # rt: kis RT CPU pe (cgroup zl.rt7)
after = ["zl-hwd"]

[budget]
policy = "deadline"     # deadline | fifo | other
runtime_us = 300
deadline_us = 2000
period_us = 2000
overrun = "throttle"    # throttle (default) | kill (SIGXCPU = band + ginti + restart)
after_ready = true      # budget tab, jab service zl_service_ready() bhejti hai
ready_timeout_ms = 3000

[memory]
lock = true             # service ready se pehle mlockall (zl_service.h), zl-init VmLck check
max_mb = 32             # RLIMIT_AS

[health]
watchdog_ms = 100       # har 100 ms zl_service_alive() nahi = service band + restart niyam
restart = "always"      # always | on-failure | never
max_restarts = 3
```

**Abhi tak (27 Dec):** zl-init ye manifests padh ke services chalata hai: `after` ka order, RT service apne CPU ke `zl.rtN` cgroup mein, DL/FIFO/normal policy, kernel ka `EBUSY` = service `refused`, `SIGXCPU` = overrun ginti, restart policy, halat `/run/zl/services` mein. QEMU mein 9 dummy services se test ([result](../architecture/kernel/qemu/results/2026-12-27-zl-init-services.md)). Seekh: budget `exec` se pehle lagta hai, to program ka startup bhi pehle period mein ginta hai; isliye default `overrun = "throttle"`. Iska hal bhi ho gaya: `after_ready = true` pe service normal scheduler pe taiyaari karti hai, [`zl_service.h`](../architecture/init/zl-init/zl_service.h) ka `zl_service_ready()` (mlockall + "ready TID") bhejti hai, tab zl-init us thread pe budget lagata hai; ready timeout pe band. 300 ms taiyaari wali service strict mode mein bachi ([result](../architecture/kernel/qemu/results/2026-12-27-zl-init-ready.md)).

**Design:**

- **cgroup v2 cpuset partitions:** har RT CPU ka apna `zl.rt<N>` cgroup: `cpuset.cpus` = N (jaise 6 aur 7 alag alag) aur `cpuset.cpus.partition` = `root`. Har partition ka apna root domain banta hai, to `SCHED_DEADLINE` ka hisaab har CPU ka alag, aur DL thread ek CPU pe pin ho sakta hai. zl-init partition likhne ke baad file padh ke check kare ki `root` hi aaya (`root invalid (...)` = boot fail). QEMU test (27 Dec, [result](../architecture/kernel/qemu/results/2026-12-27-cpuset-partition.md)): `root` partition se har CPU pe 0.95 ka alag hisaab mila aur pin chala; `isolated` partition mein CPUs ek saanjhe default root domain mein jaate hain (ek CPU pe DL `EPERM`), isliye DL CPUs ke liye `isolated` nahi; aur boot line mein `isolcpus=domain` ho to `root` partition banta hi nahi, isliye boot line se `domain` hataya. Partition ke baad zl-init workqueue cpumask, unbound kernel threads aur IRQs housekeeping pe bhejta hai, aur check karta hai ki RT CPUs pe koi unbound kernel thread nahi bacha ([noise result](../architecture/kernel/qemu/results/2026-12-27-partition-noise.md)). RT CPUs ka bantwara: audio/touch ke IRQ threads (FIFO) ek RT CPU pe, bhaari DL kaam doosre pe, kyunki DL class FIFO se upar hai aur usi CPU pe IRQ thread ko rok deti hai ([IRQ + DL result](../architecture/kernel/qemu/results/2026-12-27-irq-thread-dl.md)).
- **Budget se scheduler:** `policy = "deadline"` pe zl-init `sched_setattr()` se `SCHED_DEADLINE` lagata hai. Kernel khud check karta hai ki total budget CPU ki capacity se zyada na ho; zyada ho to call fail hoti hai aur zl-init service ko start nahi karta (pehli admission control yahin hai).
- **Deadline miss pakadna:** `SCHED_FLAG_DL_OVERRUN` lagao, to budget se zyada chalne pe thread ko `SIGXCPU` milta hai. zl-init har service ka miss counter rakhta hai.
- **Main loop:** ek hi `poll` loop: `signalfd` (child exit, SIGXCPU reports), ready aur watchdog pipes (timeout bhi yahin), aur ek control socket (`/run/zl/init.sock`) jisse `zl-ctl` command chalti hai.
- **Language:** C mein likho (tumhara firmware background, kam dependencies). Bas ek baat: PID 1 crash = poora phone reboot, isliye isse chhota rakho, parser simple rakho, aur har error pe crash nahi balki log.

**Kaise banana hai:**

0. ~~RT CPU setup~~: ho gaya, [`zl-rtsetup`](../architecture/init/rtsetup/README.md) (C, ek file): partitions, workqueue/kernel threads/IRQ housekeeping pe, har kadam check, galti pe exit 1. QEMU mein teeno RT test iske saath wahi nateeje ([result](../architecture/kernel/qemu/results/2026-12-27-zl-rtsetup.md)). zl-init ise Phase 1 mein chalayega.
1. ~~Pehle ek 200 line ka init~~: ho gaya, [`zl-init`](../architecture/init/zl-init/README.md) (C, ~260 line): mounts, boot pe `zl-rtsetup` (`zl.rt=`), main program (`zl.run=`), signalfd se har bachcha saaf, `zl.respawn`, SIGTERM/SIGINT pe power off/reboot, boot log `/run/zl/boot.log`. QEMU mein PID 1 ke roop mein boot: 5 orphans saaf, 0 zombie, galat boot line pe bhi boot chala, DL test wahi nateeje ([result](../architecture/kernel/qemu/results/2026-12-27-zl-init.md)).
2. ~~TOML parser~~: ho gaya, apna chhota parser (`[section]`, string, number, `["a", "b"]`, `#` comment).
3. ~~cgroup aur `cpuset`~~: ho gaya ([`zl-rtsetup`](../architecture/init/rtsetup/README.md)), RT service apne CPU ke `zl.rtN` mein.
4. ~~`sched_setattr` wrapper~~: ho gaya (`syscall(SYS_sched_setattr, ...)`), DL aur FIFO.
5. ~~Dependency order~~: ho gaya; cycle ya missing `after` = service `blocked`, boot nahi rukta.
6. ~~Watchdog~~: ho gaya. `[health] watchdog_ms`: service `zl_service_alive()` bhejti rahe, warna zl-init band karke restart niyam lagata hai ([result](../architecture/kernel/qemu/results/2026-12-27-zl-init-watchdog.md)).
7. `zl-ctl status` command: ho gaya. zl-init `/run/zl/init.sock` (sirf root) pe `status`, `start`, `stop`, `restart` leta hai ([result](../architecture/kernel/qemu/results/2026-12-27-zl-ctl.md)). `zl-ctl latency` ka pehla version bhi bana: sensors, fusion, audio, admission aur services ki latency/halat ek report mein, problem pe `!!` ([result](../architecture/kernel/qemu/results/2026-12-27-zl-ctl-latency.md)).

**Test:**

- ~~Ek jaan-boojh ke slow test service~~: ho gaya, `test-overd` pe 3 `SIGXCPU` gine, 2 restart ke baad band.
- ~~Total budget 100% se upar~~: ho gaya, CPU 3 pe 0.75 ke baad `test-big2d` ko kernel ne `EBUSY` diya, `refused`.
- Boot ka har phase timestamp ke saath log ho: “power on se launcher” ka time tumhara KPI hai.

## Layer 4: Hardware Tree (/hw) aur zl-hwd

Hardware Tree ZeroLag ka dil hai: phone ki har cheez ek node hai, aur har node ke saath kaam karne ke chaar hi verbs hain: `read`, `write`, `stream`, `config`. App ko kabhi pata nahi chalta ki gyro IIO se aa raha hai ya DSP se, ya GPIO kis chip pe hai.

```mermaid
flowchart TB
    APP["App: zl_hw_open('/hw/gyro')"] --> CAPC{"capability token valid?"}
    CAPC -->|"nahi"| DENY["EPERM"]
    CAPC -->|"haan"| HWD["zl-hwd"]
    HWD --> NODE["node: /hw/gyro"]
    NODE --> BE{"backend"}
    BE --> IIO["iio backend: /dev/iio:deviceN buffer"]
    BE --> DSP["dsp backend: FastRPC / QMI"]
    BE --> GPIOB["gpiod backend: /dev/gpiochipN"]
    BE --> SIM["sim backend: PC pe fake data"]
    IIO --> RING["zl-ring: app ka ring buffer"]
    DSP --> RING
    GPIOB --> RING
    SIM --> RING
```

**Tree ka naksha (example):**

```text
/hw
  /gyro        stream  (x,y,z rad/s, ts)
  /accel       stream
  /light       stream  (lux)
  /proximity   stream  (near/far, mm)
  /gps         stream  (lat, lon, alt, fix, ts)
  /mic/0       stream  (pcm s16/s32)
  /speaker/0   write   (pcm)
  /camera/back stream  (frames, dmabuf)
  /touch       stream  (slots x,y,pressure)
  /display/0   config  (mode, brightness)
  /gpio/12     read|write|stream(edge)
  /fingerprint stream  (sirf jahan possible)
```

**Har node ka descriptor** (C struct, zl-hwd ke andar):

```c
struct zl_node_desc {
    const char   *path;        /* "/hw/gyro" */
    uint32_t      kind;        /* ZL_STREAM | ZL_READ | ZL_WRITE */
    uint32_t      sample_size; /* bytes per sample */
    uint32_t      rate_min_hz, rate_max_hz;
    uint32_t      latency_us;  /* sensor se ring tak ka naapa hua latency */
    const char   *unit;        /* "rad/s" */
    const struct zl_backend_ops *ops;
};

struct zl_backend_ops {
    int (*open)(struct zl_node *n, const struct zl_stream_cfg *cfg);
    int (*start)(struct zl_node *n, struct zl_ring *r);
    int (*stop)(struct zl_node *n);
    int (*read)(struct zl_node *n, void *buf, size_t len);
    int (*write)(struct zl_node *n, const void *buf, size_t len);
};
```

**Har sample ka header** (sab streams mein same):

```c
struct zl_sample_hdr {
    uint64_t ts_ns;     /* CLOCK_MONOTONIC_RAW, hardware ke paas liya gaya */
    uint32_t seq;       /* gap pakadne ke liye */
    uint16_t len;
    uint16_t flags;     /* ZL_F_DROPPED, ZL_F_CLIPPED ... */
};
```

**Design:**

- **zl-hwd ek daemon hai**, kernel module nahi. Boot pe ye `hwmap.toml` padh ke tree banata hai, aur apps ko ek Unix socket (`/run/zl/hw.sock`) pe handle deta hai. Data path pe zl-hwd beech mein nahi aata: ring buffer ka memory (memfd) app ko de diya jaata hai, aur backend seedha usme likhta hai.
- **Backend plugins:** har subsystem ka ek backend (`iio`, `gpiod`, `alsa`, `v4l2`, `evdev`, `drm`, `dsp`, `sim`). Naya chip = naya backend nahi, sirf `hwmap.toml` mein naya entry. Naya *tareeka* (jaise DSP) = naya backend.
- **sim backend:** PC pe poora OS stack chalane ke liye fake sensors (file se replay). Isse tum laptop pe hi upar ki layers bana aur test kar sakte ho, phone ke bina.
- **Timestamps:** jitna hardware ke paas ho sake: IIO buffer mein `in_timestamp` channel, evdev mein `SYN_REPORT` ka time, ALSA mein `snd_pcm_status` ka `tstamp`. Jahan backend kernel ka timestamp na de, wahan ye flag lagao ki timestamp userspace ka hai.

**Kaise banana hai:**

1. Pehle `sim` aur `gpiod` backend (sabse aasaan), aur ek `zl-hw` CLI: `zl-hw ls /hw`, `zl-hw cat /hw/key/power`, `zl-hw stream /hw/gyro --rate 200`, `zl-hw set /hw/led/0 1`. **Ho gaya (2026-12-27):** dono backends, gpiod test kernel ki nakli GPIO chip pe ([result](../architecture/kernel/qemu/results/2026-12-27-zl-hwd-gpio.md)).
2. Phir `evdev` (touch) aur `iio` (sensors). IIO ke liye triggered buffer + `/dev/iio:deviceN` se block read.
3. Phir `alsa` (mic, speaker) aur `drm` (display config).
4. Sabse baad `v4l2` (camera) aur `dsp`.

**Abhi tak (27 Dec):** step 1 ka `sim` hissa ho gaya: [`architecture/hwd/`](../architecture/hwd/README.md) mein zl-hwd daemon, `hwmap.toml` parser ([`boards/sim/hwmap.toml`](../architecture/boards/sim/hwmap.toml): gyro, accel, light, proximity, gps, mic), har node ka producer thread, aur `zl-hw ls | cat | stream`. Do apps alag rate maangen to node sabse tez rate pe chalta hai aur kam rate ka alag ring banta hai (N samples ka average, sab same-rate apps ek hi ring share karti hain). Mic aur gps jaise nodes bina zl-capd token ke `EPERM`, revoke pe stream turant band. 9 tests PC aur QEMU arm64 dono pe pass; QEMU mein 1 kHz gyro seq gap ke bina, revoke 17 ms ([result](../architecture/kernel/qemu/results/2026-12-27-zl-hwd.md)). Recording replay bhi: `zl-hw record` se CSV (mic: raw PCM), aur `signal = "replay"` wala node usi rate pe dobara chalata hai, loop pe `ZL_F_DISCONT`; sim se record karke replay pe zl-sensord sahi orientation deta hai ([result](../architecture/kernel/qemu/results/2026-12-27-zl-hwd-replay.md)). Abhi `gpiod` aur baaki asli backends baaki hain.

**Test:**

- Har stream ke liye: sample rate sahi hai, `seq` mein gap nahi, aur `ts_ns` ke beech ka jitter.
- Do apps ek hi gyro ko alag rate pe maange: zl-hwd ko hardware ko sabse tez rate pe chalana chahiye aur dheemi app ke liye decimate karna chahiye.

## Layer 5: zl-ring IPC

zl-ring do hisson mein bata hai: **control plane** (Unix socket, kabhi kabhi baat: open, config, fd dena) aur **data plane** (shared memory ring buffers, har sample yahin se, bina syscall aur bina copy). Hot path pe kernel tabhi aata hai jab consumer ko jagana ho.

```mermaid
flowchart LR
    subgraph CTRL["Control plane: /run/zl/*.sock"]
        C1["app: OPEN /hw/gyro rate=1000"] --> C2["zl-hwd: memfd + eventfd bhejta hai (SCM_RIGHTS)"]
    end
    subgraph DATA["Data plane: shared memory"]
        P["producer (backend thread, RT core)"] -->|"write slot, head++"| R["ring: 2^n slots, header + payload"]
        R -->|"read slot, tail++"| Q["consumer (app thread)"]
        P -.->|"sirf jab consumer so raha ho"| W["futex / eventfd wake"]
        W -.-> Q
    end
    C2 --> R
    BIG["camera frame, display buffer"] -->|"dmabuf fd, ring mein sirf descriptor"| R
```

**Ring ka layout:**

```c
#define ZL_CACHELINE 64

struct zl_ring_hdr {
    uint32_t magic, version;
    uint32_t slot_size;          /* zl_sample_hdr + payload, 64 ka multiple */
    uint32_t slot_count;         /* 2 ki power */
    uint32_t policy;             /* ZL_OVERWRITE_OLDEST | ZL_DROP_NEWEST */
    alignas(ZL_CACHELINE) _Atomic uint64_t head;   /* sirf producer likhta hai */
    alignas(ZL_CACHELINE) _Atomic uint32_t waiters; /* futex word */
    alignas(ZL_CACHELINE) _Atomic uint64_t tail[ZL_MAX_READERS]; /* har reader ka apna */
};
/* iske baad slots: slot i ka address = base + (i & (slot_count-1)) * slot_size */
```

**Design:**

- **Ek producer, kai readers:** har stream ka ek hi likhne wala (backend thread). Har reader ka apna `tail`. Producer kabhi readers ka wait nahi karta: dheema reader peeche reh jaata hai aur use `ZL_F_DROPPED` flag milta hai. Overwrite mode mein reader slot copy karne se pehle aur baad seq padhta hai (seqlock jaisa); dono alag hon to slot beech mein overwrite hua, use chhod do. Isse ek kharab app RT path ko kabhi block nahi kar sakti.
- **Memory ordering:** producer slot likhta hai, phir `head` ko `memory_order_release` se badhata hai; reader `head` ko `memory_order_acquire` se padhta hai. ARM64 pe ye `stlr`/`ldar` instructions banenge, alag `dmb` ki zaroorat nahi.
- **Memory:** `memfd_create` + `F_SEAL_SHRINK | F_SEAL_GROW`, dono taraf `mmap` + `mlock`. Agar huge pages milein (`MFD_HUGETLB`) to TLB misses kam honge.
- **Jagaana:** RT reader chahe to spin kare (sirf apne isolated core pe), warna `waiters` futex pe `FUTEX_WAIT` kare. Producer `waiters` dekh ke hi `FUTEX_WAKE` call karta hai, to busy reader ke liye koi syscall nahi.
- **Bada data:** camera frames aur display buffers ring mein copy nahi hote. Wo dmabuf hote hain, unka fd control socket se ek baar diya jaata hai, aur ring mein sirf `buffer_id + ts + fence` jaata hai.
- **Control protocol:** apna chhota binary TLV format (type, length, value), version number ke saath. JSON mat use karna, parsing ka time aur allocation dono bachenge.

**Kaise banana hai:**

1. `libzl-ring` C library: `zl_ring_create`, `zl_ring_attach`, `zl_ring_push`, `zl_ring_pop`, `zl_ring_wait`. Sirf header-only hot path functions, taaki inline ho sakein.
2. Pehle laptop pe do processes ke beech test karo (ye poori tarah portable hai), phir phone pe.
3. Control socket server zl-hwd mein, client `libzl` mein.

**Abhi tak (27 Dec):** step 1 ka pehla hissa ho gaya, design ke milestones M1-M3: [`libzl-ring`](../architecture/ring/README.md) (`zl_ring.h` + header-only `zl_ring_hot.h` + `src/zl_ring.c`): v2 header layout, sealed memfd (readers RO, naya RW mmap `EPERM`), attach pe saare checks, bina lock push/pop, overwrite aur DROP_NEWEST, peek, pop_latest, futex/spin/hybrid wait. 10 correctness tests PC aur QEMU arm64 dono pe pass; QEMU TCG mein 1 kHz spin p50 3.1 µs, futex p50 0.5 ms (emulator number) ([result](../architecture/kernel/qemu/results/2026-12-27-zl-ring.md)). Control socket (M4) bhi ho gaya: TLV protocol, broker server aur client library, `SCM_RIGHTS` se fds, node ki uid/gid policy (root ko chhoot nahi), cap token hook, START message (reader tabhi active jab client ne fds check kar liye), dushman clients ke tests (fuzz, kachra, spam, bheed), `kill -9` pe readers 23 ms mein free ([result](../architecture/kernel/qemu/results/2026-12-27-zl-ring-ctl.md)). Crash handling (M6) bhi ho gaya: app ke liye `zl_stream` jo broker `kill -9` pe khud reconnect + reopen karta hai, producer naya ring banaye to `EVENT MOVED` se bina reconnect naye ring pe jaata hai, aur badlaav ke baad pehle sample pe `ZL_F_DISCONT`; beech write mein mara producer kabhi adhoora sample nahi deta ([result](../architecture/kernel/qemu/results/2026-12-27-zl-ring-crash.md)). Ijazat ke tokens (M5) bhi ho gaye: [`zl-capd`](../architecture/services/cap/README.md) socketpair ka end token ke roop mein deta hai, broker `fstat` se pehchaan karwata hai; chori ka, nakli, galat node, zyada rate wala token mana, muddat aur revoke pe chalta stream band (QEMU mein revoke ~21 ms) ([result](../architecture/kernel/qemu/results/2026-12-27-zl-capd.md)). Pehla producer bhi aa gaya: [zl-hwd](../architecture/hwd/README.md) (Layer 4) isi server pe chalta hai; server mein optional `select_ring` hook joda gaya taaki ek node ke alag-alag rate ke ring ho sakein.

**Test:**

- Producer ek core pe, reader doosre pe: `ts_ns` se `pop` tak ka latency histogram (p50, p99, max), 10 lakh samples.
- Ek reader ko jaan-boojh ke rok do: producer aur doosre readers pe koi asar nahi hona chahiye.
- ThreadSanitizer (laptop pe) se data race check, aur random kill/restart se crash-safety.

## Layer 6: zl-compositor (display + input)

zl-compositor seedha DRM/KMS pe chalta hai, har frame ki ek deadline (agla vblank) rakhta hai, aur “touch se screen tak” ka time har frame naapta hai. Touch input bhi isi ke paas hai, kyunki touch aur display ek hi latency chain ke do sire hain.

```mermaid
flowchart LR
    T["touch IRQ, ts_touch"] --> EV["evdev backend (RT core)"]
    EV --> FOC["compositor: focused app ko event, ring se"]
    FOC --> APP["app render: GPU ya CPU, dmabuf mein"]
    APP -->|"submit: buffer + fence + target vblank"| SCH["frame scheduler: deadline = vblank - margin"]
    SCH --> ATOM["DRM atomic commit: planes + IN_FENCE_FD"]
    ATOM --> VB["vblank: page flip event, ts_flip"]
    VB --> MEAS["latency = ts_flip - ts_touch, har frame log"]
    VB --> PANEL["panel scanout: photon"]
```

**Design:**

- **DRM master:** sirf compositor `/dev/dri/card0` ka master hai. Atomic modesetting (`DRM_CLIENT_CAP_ATOMIC`), aur jitne hardware planes milein unka use: UI ek plane, video ya camera preview overlay plane pe, taaki GPU se compose na karna pade.
- **Frame scheduler:** compositor ko pata hai agla vblank kab hai (pichhle page-flip event ka timestamp + refresh period). Wo commit ko vblank se thoda pehle bhejta hai (margin, jaise 2 ms, naap ke tune karna). Jo app buffer deadline tak ready nahi, uska purana frame dikhta hai aur app ko “missed” event milta hai.
- **Explicit sync:** app ke GPU kaam ka `sync_file` fence buffer ke saath aata hai, aur commit mein `IN_FENCE_FD` lagta hai. `OUT_FENCE_PTR` se compositor ko pata chalta hai frame screen pe kab gaya.
- **Apna protocol, Wayland nahi (shuruaat mein):** `zl-display` protocol zl-ring control socket pe: `surface_create`, `buffer_attach(dmabuf)`, `commit(target_vblank)`, `frame_done(ts_flip)`, `input_event`. Baad mein normal Linux GUI apps chahiye to ek alag Wayland bridge likh sakte ho (ye decision tumhara hai).
- **Touch path:** touch evdev thread RT core pe, `SYN_REPORT` ke kernel timestamp ke saath, ring se seedha focused app tak. Compositor sirf decide karta hai kaunsa app focused hai, data copy nahi karta.
- **Rendering:** SDM845 ke Adreno 630 ke liye Mesa ka freedreno (OpenGL ES) aur turnip (Vulkan) driver hai. Shuruaat CPU rendering se karo (seedha dmabuf mein pixel likhna), phir GLES pe jao.

**Touch-to-photon asli mein kaise naapo:** software sirf `ts_flip` tak naap sakta hai; panel ka apna delay alag hai. Screen pe ek photodiode chipkao, aur ESP32 se photodiode ka signal aur tap ka time (solenoid ya capacitive stylus se) dono record karo. Ye tumhare liye aasaan hardware setup hai aur asli number dega.

**Kaise banana hai:**

1. `modetest` (libdrm) se panel pe ek rang dikhao, taaki pata chale panel driver chal raha hai.
2. Apna chhota program: atomic commit se double buffer, page-flip event padhna, har frame ka `ts_flip` print.
3. Usme evdev touch padho aur jahan ungli hai wahan ek dot draw karo. Yahi tumhara pehla latency demo hai.
4. Phir protocol, multiple surfaces, planes, aur GPU path.

**UI toolkit ka faisla (2026-12-27, Araham):** teeno, ek ke baad ek, sab zl-compositor ke upar: (1) apna **zl-ui** C mein (system UI isi se), (2) **LVGL** zl-display protocol ka client backend, (3) **Qt / Flutter** seedha plugin se (Qt QPA plugin, Flutter ka apna embedder), Wayland bridge nahi (Araham ka faisla, 2026-12-27). Laptop/QEMU mein software rendering (GPU nahi chahiye), phone pe Adreno (freedreno/turnip).

**Abhi tak (2026-12-27):** step 2 QEMU mein ho gaya: [`zl-compositor` v0](../architecture/compositor/README.md) seedhe DRM ioctl se (bina libdrm) virtio-gpu pe atomic modeset, double buffer aur har frame ka page-flip timestamp. 300/300 flip, 0 missed vblank ([result](../architecture/compositor/qemu/results/2026-12-27-first-window.md)); QEMU ka vblank nakli timer hai, number asli panel ke nahi. Kernel ke liye alag fragment [`compositor.config`](../architecture/compositor/qemu/compositor.config) (`zl-base.config` nahi badla). Step 3 bhi ho gaya: [`input.c`](../architecture/compositor/src/input.c) evdev se touch (multitouch slot 0), tablet aur mouse padhta hai, event clock `CLOCK_MONOTONIC` (flip wala), ungli jahan wahan dot; QEMU virtio-multitouch pe touch->flip p50 ~20 ms, max ~26 ms (75 Hz pe 1.5-2 frame, kyunki input flip ke baad ek hi baar padha jata hai) ([result](../architecture/compositor/qemu/results/2026-12-27-touch-input.md)). Frame scheduler bhi ho gaya: [`frame-scheduler.c`](../architecture/compositor/src/frame-scheduler.c) `vblank - margin` tak sota hai, phir taaza input padh ke frame; damage tracking se render ~12 ms se ~1 ms; `SCHED_FIFO` + CPU pin + `mlockall`. Margin 5 ms pe touch->flip p50 12.4 ms, max 17.8 ms, 0 deadline miss ([result](../architecture/compositor/qemu/results/2026-12-27-frame-scheduler.md)). `zl-display` protocol v0 bhi chal gaya ([protocol](../architecture/compositor/protocol/README.md)): abhi transport Unix `SOCK_SEQPACKET` socket aur app buffer `memfd` (SCM_RIGHTS), CPU path; dmabuf + fence aur zl-ring transport GPU ke saath. Pehla app `zl-display-demo` (drawing) `libzl-display` se: touch->app->flip p50 12.6 ms ([result](../architecture/compositor/qemu/results/2026-12-27-zl-display-app.md)). zl-ui toolkit v0 bhi ban gaya ([ui](../architecture/compositor/ui/README.md)): `libzl-ui` C mein, antialiased bitmap font (DejaVu se bana), label/button/slider/toggle, column layout, touch hit-test, damage ke saath commit; Settings screen QEMU mein touch se chali ([result](../architecture/compositor/qemu/results/2026-12-27-zl-ui.md)). LVGL bhi chal gaya ([lvgl](../architecture/compositor/lvgl/README.md)): LVGL 9.6.1 build ke waqt unke GitHub se, DIRECT mode canvas, flush pe zl-display commit, touch aate hi `lv_refr_now()`; touch->app->flip p50 15.0 ms ([result](../architecture/compositor/qemu/results/2026-12-27-lvgl.md)). Apna bada toolkit **zerolag-ui** alag repo mein ban gaya ([`Araham7/zerolag-ui`](https://github.com/Araham7/zerolag-ui)): C99, bina malloc, 60 widgets, partial redraw, zl-display port (`ports/zerolag`), ESP32/STM32/Arduino/Linux fb ports bhi; PC pe LVGL 9.6.1 se tez (touch->pixels 11.6 vs 34.5 µs, 480x800). Ye zl-ui v0 ki jagah system UI ke liye aage badhega. Boot splash bhi: `zl-compositor --splash` pehle frame se logo ([logo](logo.md)), aur kernel ka text console boot line `fbcon=map:9 vt.global_cursor_default=0 logo.nologo` se screen pe nahi (kernel code/config nahi badla); QEMU mein black -> logo -> app, koi flicker nahi ([result](../architecture/compositor/qemu/results/2026-12-27-boot-splash.md)). Qt/Flutter ke liye Araham ne seedha plugin chuna (Wayland bridge nahi). Qt 6: [`qzldisplay`](../architecture/compositor/qt/README.md) QPA plugin, raster QImage se badla hissa commit, touch Qt ko mouse ki tarah; Qt Widgets Settings QEMU mein chali, p50 25.6 ms ([result](../architecture/compositor/qemu/results/2026-12-27-qt.md)). Flutter: [`zl-flutter`](../architecture/compositor/flutter/README.md) apna embedder, engine ka software renderer, vsync compositor ke FRAME_DONE se, touch Flutter pointer event; Material 3 Settings QEMU mein touch se sahi chali ([result](../architecture/compositor/qemu/results/2026-12-27-flutter.md)). Abhi public archive ka debug (JIT) engine hai, jo emulator mein bahut dheema (touch->screen ~4.5 s, raster sirf 28-140 ms); asli speed ke liye release (AOT) engine source se build karna baaki.

**Test:**

- Panel ke asli refresh rate pe 10 minute tak frames: sirf compositor chalte hue koi missed vblank nahi.
- Normal cores pe `stress-ng` chalate hue touch-to-flip latency ka p99 na badhe.
- Photodiode setup se asli touch-to-photon number.

## Layer 7: Media services (audio, sensors, camera, GPS, fingerprint)

Ye services Hardware Tree ke upar baithti hain aur “kachcha” data ko kaam ka data banati hain: audio mixing, sensor fusion, camera image processing. Har service ek RT contract ke saath zl-init se chalti hai.

```mermaid
flowchart LR
    MIC["/hw/mic/0"] --> AG["zl-audiod graph: 1 ms period"]
    APPA["app audio rings"] --> AG
    AG --> MIX["mixer + volume + limiter"]
    MIX --> SPK["/hw/speaker/0"]
    GY["/hw/gyro"] --> FUS["zl-sensord: fusion"]
    AC["/hw/accel"] --> FUS
    FUS --> ORI["virtual node /hw/orientation"]
    CAMR["/hw/camera/back: raw Bayer"] --> ISP["zl-camd: GPU software ISP"]
    ISP --> FR["RGB/YUV frames, dmabuf"]
```

| Service | Kya karti hai | Design ka khaas point | Mushkil kitni |
| --- | --- | --- | --- |
| zl-audiod | mic, speaker, app streams ka mix | ALSA ko seedha mmap mode mein chalao (`snd_pcm_mmap_begin`), 48 kHz pe 48 frame (1 ms) period, 2-3 periods buffer; `SCHED_DEADLINE` thread RT core pe; ASoC mixer controls se routing | medium: machine driver aur routing phone ke hisaab se |
| zl-sensord | gyro + accel fusion, step, orientation | Madgwick ya complementary filter (tumhare IMU mocap ka kaam yahan seedha kaam aayega); output ek virtual node `/hw/orientation` | aasaan, agar sensors I2C pe hain; DSP ke peeche hon to mushkil |
| zl-camd | camera stream, focus, exposure | Qualcomm CAMSS driver se raw Bayer frames milte hain; ISP ka hardware hissa open nahi hai, isliye debayer, white balance, noise filter GPU shader se (software ISP). libcamera mein bhi aisa software ISP hai, use padh ke apna likho. **2026-12-27:** V4L2 capture se dmabuf, bina copy kai apps tak, ban gaya ([zl-camd](../architecture/services/camd/README.md), zl-capd token se ijazat, QEMU vivid 9/9); ISP aur asli sensor phone pe | sabse mushkil |
| GPS | location | Qualcomm phones mein GPS modem ke andar hai (QMI location service). Agar phone pe na chale to bench pe ek USB ya UART GNSS module (u-blox jaisa) ka backend bana do, taaki upar ka API same rahe | mushkil, firmware pe depend |
| Fingerprint | unlock | aksar sensor SPI pe aur matching TrustZone app mein hota hai. Kai phones pe Linux se ise chalana practically namumkin hai | bahut mushkil, optional rakho |
| WiFi, Bluetooth | network | SDM845 ka WiFi chip (WCN3990) mainline ath10k driver se chalta hai, firmware chahiye. Upar apna chhota network manager: `zl-netd` ([services/net](../architecture/services/net/README.md); wired/USB ethernet, DHCP, WiFi (khula + WPA2) ho gaya; Bluetooth `zl-btd` (power, scan) ho gaya, pairing aage) | medium |
| Modem (calls, SMS, data) | cellular | QMI protocol modem se baat karta hai (libqmi padhne layak hai). RT path se bilkul bahar rakho | mushkil, baad ka kaam |

**Abhi tak (27 Dec):** [zl-audiod](../architecture/services/audio/README.md) ka pehla rasta bana: `/hw/mic/0` (zl-hwd, zl-capd token) -> mic thread -> fifo -> RT speaker thread (1 ms ghadi, sim board pe DAC ki jagah) -> gain + limiter, aur `/audio/out` monitor. Fifo khaali = xrun (chup + prefill), zl-hwd crash pe mic thread reconnect karta hai aur speaker thread nahi rukta. PC pe 7/7 tests, xrun 0, mic se speaker 1.2 ms (prefill 2). QEMU TCG mein thread 5-9 ms tak der se jaagta hai, isliye wahan 1 ms ka number bematlab ([result](../architecture/kernel/qemu/results/2026-12-27-zl-audiod.md)). **Apps (27 Dec):** apps [libzl-audio](../architecture/services/audio/include/zl_audio.h) se apna zl-ring (`DROP_NEWEST`) banati hain aur fds socket pe deti hain; zl-audiod reliable reader hai, isliye app zl-audiod ki ghadi se chalti hai aur ring size hi buffer latency hai. Speaker thread har 1 ms mic + 8 apps tak ka mix + limiter bajata hai, bina lock; crash ya toote ring wali app ka slot saaf hota hai. 13/13 tests PC + QEMU ([result](../architecture/kernel/qemu/results/2026-12-27-zl-audiod-apps.md)). Har app ka volume bhi (app khud ya volume control id se, 1 ms ki ramp, mute). Baaki: stereo, resampling, ALSA mmap.

[zl-sensord](../architecture/services/sensord/README.md) bhi bana: Madgwick filter har gyro sample pe, sabse taza accel (20 ms se purana nahi) ke saath, output virtual node `/hw/orientation` 200 Hz. sim board ke gyro/accel ab ek hi jaane-pehchane ghumav se aate hain (gyro bias ke saath), isliye test sach se error naapta hai: roll/pitch max ~0.2 deg, sirf gyro se 12x behtar, PC aur QEMU dono pe ([result](../architecture/kernel/qemu/results/2026-12-27-zl-sensord.md)).

**Audio ka latency budget (guess, naap ke badalna):** mic se speaker tak round-trip = ADC + 2 periods in + processing + 2 periods out + DAC, yaani 1 ms period pe lagbhag 5 ms. Isse kam karna ho to period 0.5 ms (24 frames) try karo, par tab xruns ka risk badhta hai.

**Kaise banana hai:**

1. Audio: `aplay`/`arecord` se pehle hardware chalao, phir apna mmap loop, phir mixer graph.
2. Sensors: `zl-hw stream /hw/gyro` chalne lage, tab fusion.
3. Camera: pehle V4L2 se raw frame file mein save karo, PC pe debayer karke dekho ki image theek hai, tabhi GPU ISP likho.
4. GPS, fingerprint, modem: sabse aakhir mein, aur sirf jahan phone support kare.

**Test:**

- Audio: 1 ghanta playback + record, xrun count zero; loopback cable se round-trip latency naapo.
- Sensors: phone ko table pe rakh ke drift, aur rate pe jitter.
- Camera: frame rate aur frame timestamp ka jitter, aur preview ka glass-to-screen latency (photodiode setup se).

## Layer 8: App model, RT contracts aur admission control

ZeroLag ka sabse naya idea yahi hai: app chalne se pehle OS se ek contract maangta hai (“mujhe 1 kHz gyro, 2 ms latency, aur har 1 ms mein 200 µs CPU chahiye”), aur OS tabhi haan bolta hai jab wo isse poora kar sake. Haan bola to guarantee hai; na bola to app ko saaf wajah aur ek counter-offer milta hai.

```mermaid
flowchart TB
    REQ["app: contract request"] --> PARSE["zl-admitd: manifest padho"]
    PARSE --> C1{"CPU budget: RT cores pe sum(runtime/period) limit ke andar?"}
    C1 -->|"nahi"| OFFER["DENY + counter-offer: '500 Hz de sakta hoon'"]
    C1 -->|"haan"| C2{"hardware: node itna rate de sakta hai?"}
    C2 -->|"nahi"| OFFER
    C2 -->|"haan"| C3{"thermal aur battery headroom?"}
    C3 -->|"nahi"| OFFER
    C3 -->|"haan"| GRANT["GRANT: sched_setattr, ring fds, capability tokens"]
    GRANT --> MON["monitor: deadline misses, overrun"]
    MON -->|"thermal ya overload"| RENEG["soft contracts ko renegotiate"]
```

**App manifest** (`app.toml`, app bundle ke andar):

```toml
id = "com.araham.imu-scope"
exec = "bin/imu-scope"

[[contract.stream]]
node = "/hw/gyro"
rate_hz = 1000
max_latency_us = 2000
class = "firm"           # hard | firm | soft

[contract.cpu]
runtime_us = 200
period_us = 1000

[contract.display]
fps = 60

[permissions]
hw = ["/hw/gyro", "/hw/accel"]
```

**Contract classes:**

| Class | Matlab | Overload pe kya hota hai |
| --- | --- | --- |
| hard | kabhi nahi tootega (system audio, touch, emergency call) | kabhi wapas nahi liya jaata; inka total pehle se reserve |
| firm | app ne maanga, OS ne guarantee di | thermal emergency mein hi app ko notice ke saath kam kiya jaata hai |
| soft | “jitna ho sake” | sabse pehle kam hota hai |

**Design:**

- **Admission ka hisaab:** CPU ke liye `SCHED_DEADLINE` ka hi test (har root domain mein sum of runtime/period ek limit ke andar). zl-kernel (7.3) pe naapa: `sched_rt_runtime_us = 1000000` (limit 100%), lekin har CPU pe kernel ka `fair_server` (normal tasks ke liye DL server, 50 ms / 1 s) 5% pehle se leta hai, to DL ke liye ~95% bachta hai. QEMU mein CPU 2-3 pe 2 ms / 10 ms ke 9 task mile, 10th `EBUSY` ([result](../architecture/kernel/qemu/results/2026-12-27-sched-deadline.md)). zl-admitd ko apne hisaab mein fair\_server ka hissa bhi ghataana hai. Har RT CPU ka `root` cpuset partition hone pe hisaab per-CPU hai: QEMU mein har CPU pe 4 task (0.2 ke) mile, 5th `EBUSY`, aur CPU 2 bhara hone pe bhi CPU 3 pe 4 ([partition result](../architecture/kernel/qemu/results/2026-12-27-cpuset-partition.md)). To zl-admitd pehle task ke liye RT CPU chunta hai (jahan budget bacha ho), phir usi CPU ke 0.95 mein check karta hai. zl-admitd pehle khud hisaab lagata hai taaki counter-offer de sake, phir kernel se asli thread pe lagata hai.
- **Hardware ka hisaab:** har node ki max rate aur bandwidth `hwmap.toml` se. Do apps ek hi gyro ko 1 kHz aur 100 Hz pe maangen to hardware 1 kHz pe chalega aur doosri ko decimate karke milega.
- **Thermal:** RT cores garam hone pe throttle hue to guarantee toot jayegi. Isliye zl-admitd thermal zones (`/sys/class/thermal`) padhta hai aur ek “sustainable” budget rakhta hai, burst budget nahi.
- **App isolation:** har app apne cgroup mein (CPU aur memory limit), apne mount namespace mein (sirf apna folder dikhe), aur sirf zl sockets tak pahunch.
- **SDK (`libzl`):** C API pehle, baad mein C++/Rust bindings:

```c
zl_contract_t *c = zl_contract_load("app.toml");
zl_grant_t g;
if (zl_admit(c, &g) != 0) {
    printf("denied: %s, offer: %u Hz\n", g.reason, g.offer_rate_hz);
    return 1;
}
zl_stream_t *gyro = zl_stream_open(&g, "/hw/gyro");
for (;;) {
    struct zl_gyro_sample s;
    zl_stream_wait(gyro, &s, sizeof s);   /* ring se, copy nahi */
    process(&s);                          /* budget ke andar khatam */
    zl_cycle_end(&g);                     /* sched_yield on SCHED_DEADLINE */
}
```

**Abhi tak (27 Dec):** step 2 ka bada hissa bana: [zl-admitd](../architecture/services/admit/README.md) har RT CPU ka DL budget rakhta hai (0.95, soft 0.80), sabse khaali CPU chunta hai, IRQ wale CPU pe sirf chhote jobs, hwmap.toml se stream rate aur thermal check karta hai, aur mana pe counter-offer deta hai. `--apply` pe app ka process cgroup `zl.rtN` mein aur thread pe `SCHED_DEADLINE`, do kadam mein (soya thread pehle naye CPU pe aaye, warna kernel `EPERM`). QEMU mein root partitions ke saath 8 apps ko DL mila, aur kernel ka `EBUSY` saaf `DENY why=kernel` bana ([result](../architecture/kernel/qemu/results/2026-12-27-zl-admitd.md)). zl-audiod aur zl-sensord bhi ab apna RT contract zl-admitd se lete hain (`zl_admit_rt_thread`): QEMU mein dono `SCHED_DEADLINE` pe alag RT CPUs pe, aur zl-admitd na ho to `--cpu/--fifo` ([result](../architecture/kernel/qemu/results/2026-12-27-daemons-admit.md)). zl-init ke saath ek hisaab bhi ban gaya: zl-admitd har ADMIT/LIST pe kernel ke saare DL threads padhta hai (`sched_getattr`), aur bahar ke DL tasks `kernel_other` ban ke us RT CPU ke hisaab mein judte hain; QEMU mein 0.4 ke bahar ke task wale CPU pe 0.9 maangne wali app ko kernel `EBUSY` ke bajaye `DENY` + sahi counter-offer mila ([result](../architecture/kernel/qemu/results/2026-12-27-admit-kernel-scan.md)). Renegotiation bhi bana: soft contract `min_runtime_us` de to hard/firm ke liye zl-admitd use kernel pe min tak kam karta hai, app ko `RENEG` bhejta hai, aur hard ke jaane pe wapas badhata hai ([result](../architecture/kernel/qemu/results/2026-12-27-admit-renegotiation.md)). Sirf RT thread ka cgroup bhi: `zl-rtsetup --threaded` RT cgroups ko threaded banata hai, zl-admitd aur zl-init thread ko `cgroup.threads` mein likhte hain, to process ke baaki threads housekeeping pe rehte hain; QEMU mein sirf audio-spk, audio-mic aur sensord-fusion RT CPUs pe the ([result](../architecture/kernel/qemu/results/2026-12-27-threaded-rt-cgroups.md)). Thermal pe bhi renegotiation: garam phone pe saare soft contracts apne min pe, 5 C hysteresis, thanda hone pe wapas. Baaki: app manifest se contract.

**Kaise banana hai:**

1. Pehle contract ke bina apps (sirf `libzl` stream API).
2. Phir `zl-admitd` daemon: sirf CPU check, phir hardware check, phir thermal.
3. Counter-offer logic aur renegotiation sabse aakhir mein.
4. Ek demo app: “IMU scope” jo gyro graph dikhaye aur apna deadline miss counter bhi.

**Test:**

- Itne apps chalao ki contracts 100% se upar jaayein: aakhri wala saaf reason ke saath mana ho, aur pehle walon ke latency numbers na badlein.
- Phone ko garam karo (stress test) aur dekho ki soft contracts pehle kam hote hain aur hard wale bachte hain.

## Layer 9: Security aur capability tokens

ZeroLag mein koi app seedha `/dev` ko nahi chhoo sakta. Hardware tak pahunchne ka ek hi raasta hai: zl-capd se mila capability token, jo ek file descriptor hota hai. File descriptor ko koi app bana ya guess nahi kar sakta, kernel khud iski guarantee deta hai.

```mermaid
flowchart LR
    APP["app (apna UID, seccomp, Landlock)"] -->|"maango: /hw/mic stream"| CAP["zl-capd"]
    CAP --> POL{"manifest mein hai + user ne haan bola?"}
    POL -->|"nahi"| NO["deny + log"]
    POL -->|"haan"| TOK["token fd: node + verbs + rate + expiry"]
    TOK --> HWD["zl-hwd: sirf token fd pe kaam"]
    HWD --> DEV["/dev/snd/... (sirf zl-hwd ke paas permission)"]
    CAP -->|"revoke"| HWD
    COMP["zl-compositor"] -->|"mic/camera on hai to indicator"| SCR["screen ka top bar"]
```

**Token mein kya hota hai:**

```c
struct zl_cap {
    char     node[64];     /* "/hw/mic/0" */
    uint32_t verbs;        /* ZL_READ | ZL_STREAM */
    uint32_t max_rate_hz;
    uint64_t expires_ns;   /* 0 = jab tak app chale */
    uint32_t app_uid;
};
/* app ke paas sirf fd hai; struct zl-capd ke andar rehta hai */
```

**Layers of defence:**

| Level | Kya | Kaise |
| --- | --- | --- |
| Hardware access | sirf zl-hwd ke paas device files | `/dev` nodes ka group `zl-hw`, sirf zl-hwd us group mein |
| App identity | har app ka alag Linux UID | install pe UID diya jaata hai |
| Syscalls | app wahi syscalls kare jo chahiye | seccomp-bpf filter, `libzl` khud lagata hai |
| Files | app sirf apna folder dekhe | mount namespace + Landlock |
| Privacy | mic aur camera ka indicator | compositor draw karta hai, koi app use dhak nahi sakta |
| Boot | sirf tumhara signed kernel chale | U-Boot FIT image signature + rootfs pe dm-verity |

**Design ke points:**

- **Revoke turant:** user permission waapas le to zl-capd zl-hwd ko bolta hai, aur us app ka ring band. App ke paas fd bachta hai par wo kisi kaam ka nahi.
- **Rate bhi permission hai:** app ko gyro 100 Hz pe mila hai to wo 1 kHz nahi le sakta. Isse battery aur privacy dono bachte hain (tez sensor data se kabhi kabhi baatein aur keystrokes tak andaza lagaya ja sakta hai).
- **TrustZone tumhare haath mein nahi:** Qualcomm phones mein TrustZone vendor ka signed code hai. Isliye hardware-backed keystore aur fingerprint matching jaise kaam ZeroLag mein waise nahi milenge jaise Android mein. Ye honest limit hai.

**Kaise banana hai:**

1. Pehle UID per app aur `/dev` permissions (sabse sasta, sabse bada fayda).
2. Phir zl-capd daemon aur fd-based tokens. **Ho gaya (27 Dec):** [`services/cap/`](../architecture/services/cap/README.md), config `/etc/zl/caps.conf` (`grant uid=... node=... max_rate=... expires_s=...`), revoke `zl-cap revoke UID NODE` ([result](../architecture/kernel/qemu/results/2026-12-27-zl-capd.md)).
3. Phir seccomp aur Landlock profiles `libzl` mein.
4. Sabse aakhir mein verified boot, kyunki development ke time ye har build ko dheema karega.

**Test:**

- Ek “evil” test app likho jo seedha `/dev/snd` khole, bina token mic maange, aur zyada rate maange: teeno fail hone chahiye.
- Mic chalte hue permission revoke karo: stream 1 frame ke andar band ho aur indicator hate.

## Layer 10: zl-linkd (phone se PC tak data)

zl-linkd kisi bhi `/hw` stream ko PC tak bhejta hai, aur dono ki ghadi ek kar deta hai, taaki PC ko har sample ka sahi time pata ho. Latency kabhi zero nahi hogi, isliye asli target hai: kam aur stable latency, aur bilkul sahi timestamp.

```mermaid
flowchart LR
    RING["zl-ring: /hw/gyro, /hw/mic ..."] --> LNK["zl-linkd daemon (RT core)"]
    LNK --> FFS["USB gadget: FunctionFS, apna vendor interface"]
    LNK --> NCM["USB gadget: NCM Ethernet"]
    LNK --> WIFI["WiFi: UDP"]
    FFS -->|"bulk endpoint: data"| PC1["PC: libusb reader"]
    NCM -->|"PTP sync packets"| PC2["PC: ptp4l / apna sync"]
    WIFI --> PC3["PC: UDP reader"]
    PC1 --> OUT["PC app: phone time ko PC time mein badlo"]
    PC2 --> OUT
    PC3 --> OUT
```

**Raaste aur rough numbers** (pichhli baat-cheet ke andaze, apne setup pe naapna):

| Link | Latency (rough) | Kab use karo |
| --- | --- | --- |
| USB, apna FunctionFS protocol | \~125 µs se 1 ms | sabse pehle, bench pe |
| USB NCM (Ethernet over USB) | \~100 µs ke aas paas, RT ke saath | PTP sync aur normal network tools chahiye ho |
| WiFi UDP | 1-5 ms, kabhi kabhi 20 ms tak | wire nahi lag sakta to; timestamps zaroori |
| Bluetooth | 7.5 ms se upar | real-time ke liye mat use karo |

**Packet format** (apne protocol ke liye):

```c
struct zl_link_pkt {
    uint16_t magic;        /* 0x5A4C 'ZL' */
    uint8_t  version;
    uint8_t  stream_id;    /* /hw node ka number, OPEN pe tay */
    uint32_t seq;
    uint64_t ts_ns;        /* phone ka CLOCK_MONOTONIC_RAW */
    uint16_t n_samples;
    uint16_t sample_size;
    uint8_t  payload[];    /* samples, ring se seedha copy */
};
```

**Time sync ke do tareeke:**

1. **PTP style do-taraf exchange:** PC aur phone `t1, t2, t3, t4` timestamps badalte hain (jaise PTP aur NTP mein), aur offset = ((t2 - t1) + (t3 - t4)) / 2. NCM link pe ise `linuxptp` (`ptp4l`) se seedha chala sakte ho; USB pe hardware timestamping nahi hai, isliye software timestamps se accuracy kuch microseconds se kuch dasiyon microseconds tak hogi (guess, naapna padega).
2. **USB SOF counter (naya idea, test karna padega):** USB host har 1 ms (full speed) ya 125 µs (high speed microframe) pe Start-of-Frame bhejta hai, aur phone ka USB controller frame number dekh sakta hai. Dono taraf ek hi SOF counter hai, to ye ek shared clock ki tarah kaam kar sakta hai, bilkul EtherCAT Distributed Clocks ke idea jaisa. Isse phone ka driver har SOF pe apna `ktime` note kare, to PC aur phone ki ghadi ek line pe aa sakti hai.

**Kaise banana hai:**

1. configfs se USB gadget: pehle ACM (console) + NCM, phir ek FunctionFS function apne protocol ke liye.
2. Phone pe zl-linkd: OPEN stream, ring se padho, batch banao (jaise 1 ms ke samples ek packet mein), bulk endpoint pe likho.
3. PC pe `zl-link-host` (C ya Python + libusb): packets padho, `seq` gap check karo, CSV ya live plot.
4. Phir time sync: pehle tareeka 1, phir SOF wala experiment.

**Test:**

- Phone pe ek GPIO toggle karo aur usi pal ka sample bhejo; PC pe ek logic analyzer se GPIO aur USB packet ka time milao. Isse end-to-end latency ka asli number milega.
- 1 ghante tak 1 kHz gyro: zero packet loss, aur sync kiye hue time mein drift kitna hai.

## Saari layers mein lagne wali cheezein

Ye paanch hisse kisi ek layer ke nahi hain, par inke bina baaki layers ko test ya ship karna mushkil hoga.

| Hissa | Kya karta hai | Design |
| --- | --- | --- |
| **zl-trace** | ek hi timeline pe saare timestamps: IRQ, ring push/pop, frame flip, deadline miss | kernel tracepoints (`ftrace`) + userspace events ek binary file mein; PC pe Perfetto jaise viewer mein kholne ke liye converter. **Bana (27 Dec):** [`tools/zl-trace/`](../architecture/tools/zl-trace/README.md): `ZL_TRACE_*` macros (~55 ns, band ~1 ns), `zl-trace record/export/stats`, kernel aur userspace ek ghadi (mono) pe ([result](../architecture/kernel/qemu/results/2026-12-27-zl-trace.md)); har zl-ring push/pop bhi event, stats mein har ring ka push -> pop latency aur Perfetto mein teer ([result](../architecture/kernel/qemu/results/2026-12-27-zl-ring-trace.md)) |
| **zl-log** | logs, RT path ko roke bina | har thread ka ek chhota zl-ring (`DROP_NEWEST`); RT thread sirf binary record likhta hai (format string ka pointer + args), string banana baad mein background thread karta hai. **Bana (27 Dec):** [`sdk/zl-log/`](../architecture/sdk/zl-log/README.md): `ZL_LOG` ~150 ns, zl-logd saare processes ek file mein, zl-audiod aur zl-sensord isi se log karte ([result](../architecture/kernel/qemu/results/2026-12-27-zl-log.md)) |
| **Build system** | toolchain, rootfs, images | shuruaat Buildroot se (aarch64 toolchain, busybox, musl ya glibc, libdrm, Mesa), apne packages ek Buildroot external tree mein. Baad mein chaho to apna build system |
| **Updates** | naya OS bina phone kharab kiye | do rootfs slots (A aur B) userdata mein; naya image doosre slot mein, U-Boot env mein boot count; 3 baar fail hua to purane slot pe wapas |
| **Power** | battery bachana, RT todhe bina | screen off pe RT island ka budget kam (sirf jo hard contracts chal rahe), normal cores suspend; screen on pe RT cores fix frequency. Ye battery vs latency ka asli tradeoff hai |

**Battery ke baare mein seedhi baat:** RT cores ko kabhi deep sleep na hone dena aur fix frequency pe rakhna battery khayega. Isliye “RT island hamesha on” ki jagah “contract ho tab on” wala design rakho: koi hard ya firm contract nahi hai to RT cores bhi normal power saving mein jaayein.

**Latency dashboard:** `zl-ctl latency` command jo har chain ka live p50, p99 aur max dikhaye: touch-to-flip, mic-to-speaker, gyro-to-app, gyro-to-PC. Ye numbers ZeroLag ka asli “spec sheet” banenge. Abhi (27 Dec) mic-to-speaker, gyro-to-app aur fusion bane hain ([zl-ctl](../architecture/init/zl-ctl/README.md)); touch-to-flip compositor ke saath, gyro-to-PC zl-link ke saath.

## zerolag-os repo layout

Kernel ko alag repo mein rakho (wo bahut bada hai aur uska apna git history hai), aur baaki sab ek `zerolag-os` repo mein. Isse kernel ka rebase aur OS ka kaam ek doosre mein nahi uljhenge.

```text
zerolag-os/                   # main repo
  README.md                   # Mermaid diagrams ke saath
  docs/
    architecture.md
    latency-budgets.md        # har chain ka target aur naapa hua number
  boards/
    poco-f1/
      sdm845-xiaomi-beryllium.dts   # (ya kernel repo mein, yahan sirf reference)
      poco-f1.config          # kernel config fragment
      hwmap.toml
      firmware.list           # kaunse blobs, kahan se (blobs repo mein nahi)
      boot.sh                 # mkbootimg / U-Boot image banana
    sim/                      # PC pe chalne wala fake board
      hwmap.toml
  kernel/
    zl-base.config
    patches/                  # kernel repo ki patch series ki copy, review ke liye
  init/                       # zl-init/ (PID 1) + rtsetup/ (zl-rtsetup) + zl-ctl
  hwd/                        # zl-hwd + backends/{iio,gpiod,evdev,alsa,drm,v4l2,dsp,sim}
  ring/                       # libzl-ring (header-only hot path)
  compositor/                 # zl-compositor + zl-display protocol
  services/
    audio/ sensord/ camd/ admit/ cap/ link/
  sdk/
    libzl/                    # C API
    examples/imu-scope/
  tools/
    zl-hw/                     # CLI: ls, cat, stream
    zl-trace/                 # trace converter, latency report
    zl-link-host/             # PC side reader
    bench/                    # photodiode + ESP32 latency rig firmware
  rootfs/
    buildroot-external/       # Buildroot BR2_EXTERNAL tree
  tests/
    unit/ latency/ hil/       # hil = phone pe hardware-in-loop tests
  ci/

zerolag-kernel/               # alag repo: mainline fork
  branch zl/7.3.y             # LTS pe tumhare commits
```

**Kuch rules:**

- Firmware blobs repo mein commit mat karna (license aur size dono ki dikkat). Sirf `firmware.list` mein likho ki kaunsi file chahiye aur phone ke kis partition se nikalni hai.
- Har folder ka apna `meson.build` (ya CMake), aur poora userspace pehle `boards/sim` pe laptop par build aur test ho, phir phone ke liye cross-compile.
- `docs/latency-budgets.md` ko har release pe update karo, ye tumhara sabse important document hoga.

## Build roadmap: kis order mein banana hai

Sabse pehla kaam phone pe nahi, laptop pe hai: IPC, init aur Hardware Tree ka sim version laptop par ban sakta hai, jab tak phone unlock aur kernel bring-up chal raha ho. Har phase ke aakhir mein ek “gate” hai, jo pass hue bina aage mat badhna.

```mermaid
flowchart TB
    P0["Phase 0: laptop pe. libzl-ring, zl-init, zl-hwd sim, QEMU aarch64"] --> G0{"Gate: ring latency histogram, init QEMU mein boot"}
    G0 --> P1["Phase 1: phone unlock, mainline kernel fastboot boot, USB console"]
    P1 --> G1{"Gate: USB pe shell, ramoops crash log"}
    G1 --> P2["Phase 2: zl-kernel RT: config, CPU isolation, zl-rt-power"]
    P2 --> G2{"Gate: cyclictest max latency naapa aur docs mein likha"}
    G2 --> P3["Phase 3: Buildroot rootfs + zl-init phone pe"]
    P3 --> G3{"Gate: zl-ctl status mein saari services"}
    G3 --> P4["Phase 4: drivers + zl-hwd: GPIO, touch, sensors, panel, audio"]
    P4 --> G4{"Gate: har node zl-hw stream se chale"}
    G4 --> P5["Phase 5: zl-compositor + touch dot demo"]
    P5 --> G5{"Gate: touch-to-flip p99 naapa, photodiode test"}
    G5 --> P6["Phase 6: zl-linkd USB + PC host"]
    P6 --> G6{"Gate: 1 kHz gyro 1 ghanta, zero loss, sync drift naapa"}
    G6 --> P7["Phase 7: RT contracts, zl-admitd, zl-capd"]
    P7 --> G7{"Gate: overload test me hard contracts safe"}
    G7 --> P8["Phase 8: camera, WiFi, GPS, modem"]
    P8 --> P9["Phase 9: updates A/B, verified boot, power, doosra phone"]
```

**Har phase mein kya karna hai:**

1. **Phase 0 (laptop):** `libzl-ring` aur uske tests; `zl-init` ko `qemu-system-aarch64 -M virt` pe ek RT kernel ke saath boot karo (pehla version ho gaya, 27 Dec); `zl-hwd` ka `sim` backend aur `zl-hw` CLI. Isme phone ki zaroorat bilkul nahi.
2. **Phase 1 (phone bring-up):** phone lo aur bootloader unlock karo. postmarketOS ka kernel config aur DTS ek reference ki tarah padho (copy nahi, samajhne ke liye). `fastboot boot` se mainline kernel + initramfs, USB `ttyGS0` console.
3. **Phase 2 (RT kernel):** `zl/7.3.y` branch, config fragments, command line, `zl-rt-power`. cyclictest aur rtla se numbers. (QEMU mein pehle se ho gaya: branch, `zl-base.config`, RT cores ki command line, osnoise/timerlat test, SCHED\_DEADLINE test, har RT CPU ka `root` cpuset partition (alag DL hisaab), partition ke saath noise check aur background kaam housekeeping pe, IRQ thread + DL ek CPU pe ka test, ye setup C program `zl-rtsetup` mein, aur `zl-init` PID 1 jo boot pe ise chalata hai aur manifest se services chalata hai. Phone pe numbers aur `zl-rt-power` baaki.)
4. **Phase 3 (rootfs + init):** Buildroot external tree, rootfs userdata pe, zl-init PID 1. U-Boot wala Option B yahin lagao.
5. **Phase 4 (drivers + /hw):** order: GPIO, touch, panel (`modetest`), sensors, audio. Har driver ke baad `hwmap.toml` mein entry aur `zl-hw stream` test.
6. **Phase 5 (display):** compositor ka chhota version, touch dot demo, frame timestamps, photodiode + ESP32 rig.
7. **Phase 6 (PC link):** configfs gadget, FunctionFS protocol, `zl-link-host`, time sync.
8. **Phase 7 (contracts + security):** zl-admitd, zl-capd, per-app UID, seccomp.
9. **Phase 8 (baaki hardware):** camera (raw frame pehle), WiFi, GPS, modem.
10. **Phase 9 (product jaisa):** A/B updates, verified boot, power policy, aur ek doosre phone ka board package, taaki “har phone pe chale” wala idea sach mein test ho.

Phase 0 aur Phase 1 saath saath chal sakte hain. Baaki phases mostly ek ke baad ek hain, kyunki har ek pichhle ke numbers pe khada hai.

## Limits aur risks

Sabse bada risk tumhare code mein nahi, phone ke band hisson mein hai: bootloader lock, vendor firmware, aur TrustZone. Inhe pehle se maan ke chalo.

| Risk | Asar | Kya karna hai |
| --- | --- | --- |
| Har phone nahi chalega | iPhone aur locked bootloader wale phones pe apna kernel boot hi nahi hoga | “har phone” ka matlab rakho: unlock hone wale, mainline support wale phones |
| Vendor firmware blobs | GPU, DSP, WiFi, modem bina blobs ke nahi chalte, aur unka code tum nahi badal sakte | blobs ko phone ke partition se uthao, `firmware.list` mein track karo |
| DSP ke peeche sensors (Poco F1 ki SLPI) | sensors seedhe I2C pe nahi, unki latency DSP firmware tay karta hai | `dsp` backend + naap ke latency likho; agar latency kharab ho to RT sensor ke liye external IMU (USB/I2C) ka option |
| Camera ISP band hai | photo quality Android jaisi nahi aayegi | GPU software ISP, expectations kam rakho |
| Fingerprint, secure keystore | TrustZone ke bina namumkin ya bahut mushkil | optional feature, PIN/password se unlock |
| Thermal throttling | RT guarantee garam hone pe toot sakti hai | sustainable budget, thermal-aware admission |
| Battery | RT cores always-on battery khaate hain | “contract ho tab on” power policy |
| Bootloader unlock aur brick | galat partition flash = dead phone | sirf `boot` aur `userdata` chhuo, pehle `fastboot boot` |
| Kaam ka size | ye saalon ka project hai, akele | phase gates; har phase ka ek dikhne wala demo; sim board pe zyada kaam |
| Mainline support badalta rehta hai | koi feature ek kernel version mein toot sakta hai | LTS base, apni patch series chhoti aur saaf |

**Jo abhi guess hai (phone pe naap ke tay karna):** SDM845 pe max RT latency ka number, Gold cores ka frequency domain, cpuset `root` partition mein ek CPU ka shor doosre RT CPU ke DL task pe asar daalta hai ya nahi (QEMU mein kernel hisaab alag mila, timing TCG nahi bata sakta), Poco F1 pe sensors aur GPS ki asli halat, audio round-trip number, aur USB SOF wala time-sync idea.

## Sources

- [Real-Time PREEMPT\_RT Support Merged For Linux 6.12](https://phoronix.com/news/Linux-6.12-Does-Real-Time) (Phoronix): ARM64, RISC-V, x86 pe mainline RT.
- [With Linux 7.1 The Mainline Kernel Now Supports Real-Time RT On ARM](https://phoronix.com/news/linux-7.1-arm-rt) (Phoronix, Apr 2026): 32-bit ARM ke liye RT.
- [Linux 7.4 Released](https://www.phoronix.com/news/Linux-7.4-Released) (Phoronix, 20 Dec 2026).
- [Linux 7.3 Confirmed As This Year’s LTS Kernel](https://phoronix.com/news/Linux-7.3-LTS-Confirmed) (Phoronix, 22 Dec 2026).
- [U-Boot: Qualcomm generic boards](https://docs.u-boot.org/en/latest/board/qualcomm/board.html): SDM845 phones pe ABL se U-Boot chainload.
- [postmarketOS: firmware-xiaomi-beryllium-sensors](https://pkgs.postmarketos.org/package/master/postmarketos/aarch64/firmware-xiaomi-beryllium-sensors): Poco F1 sensor files ka package.
- [postmarketOS: device-xiaomi-beryllium](https://pkgs.postmarketos.org/package/master/postmarketos/aarch64/device-xiaomi-beryllium): Poco F1 device package.

Poco F1 ke display panel aur GPS ki baatein is channel ki pichhli baat-cheet se hain, aur unhe phone kharidne se pehle dobara check karna.
