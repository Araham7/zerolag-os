# architecture/: ZeroLag OS ka poora folder tree

Ye folder ZeroLag OS ke har hisse ki jagah dikhata hai: har folder ek component hai, aur har folder ke `README.md` mein likha hai ki wahan kya banega, kis layer ka hissa hai, aur pehla kadam kya hai. Abhi yahan sirf design hai, code nahi.

Folders ka naksha [`docs/architecture.md`](../docs/architecture.md) ke "zerolag-os repo layout" section se liya gaya hai. Jo folders us layout mein nahi the (jaise `boot/`, `security/`, `services/gnss/`), unke README mein ye likha hai.

**Sabse detailed doc abhi:** [`ring/zl-ring.md`](ring/zl-ring.md), zl-ring IPC ka poora design (data structures, algorithms, memory ordering, crash cases, security, API, test aur benchmark plan, aur v2 design).

## Naksha

```mermaid
flowchart TB
    ROOT["architecture/"] --> BOOT["boot/: L0 boot chain"]
    ROOT --> KER["kernel/: L1 zl-kernel"]
    ROOT --> BRD["boards/: L2 board packages"]
    ROOT --> INIT["init/: L3 zl-init"]
    ROOT --> HWD["hwd/: L4 Hardware Tree"]
    ROOT --> RING["ring/: L5 zl-ring IPC"]
    ROOT --> COMP["compositor/: L6 display + input"]
    ROOT --> SVC["services/: L7 media, L8 admit, L9 cap, L10 link"]
    ROOT --> SDK["sdk/: L8 app SDK"]
    ROOT --> SEC["security/: L9 defence levels"]
    ROOT --> TOOLS["tools/"]
    ROOT --> RFS["rootfs/: build + updates"]
    ROOT --> TST["tests/"]
    ROOT --> CI["ci/"]
    BOOT --> B1["boot-img/, u-boot/, initramfs/"]
    KER --> K1["config/, cmdline/, rt-power/, tracepoints/, patches/"]
    KER --> K2["drivers/: touch, panel, audio, sensors, camera, gpio"]
    BRD --> BR1["poco-f1/, sim/"]
    INIT --> I1["manifests/, cgroups/, zl-ctl/"]
    HWD --> H1["tree/, backends/: sim, gpiod, evdev, iio, alsa, drm, v4l2, dsp"]
    RING --> R0["zl-ring.md (poora design)"]
    RING --> R1["include/, src/, proto/, tests/, bench/"]
    COMP --> C1["frame-scheduler/, input/, protocol/, render/"]
    SVC --> S1["audio/, sensord/, camd/, admit/, cap/, link/"]
    SVC --> S2["gnss/, net/, modem/, fingerprint/, power/"]
    SDK --> D1["libzl/, zl-log/, examples/imu-scope/"]
    SEC --> SE1["sandbox/, verified-boot/"]
    TOOLS --> T1["zl-hw/, zl-trace/, zl-link-host/, bench/"]
    RFS --> RF1["buildroot-external/, updates/"]
    TST --> TS1["unit/, latency/, hil/"]
```

## Layer se folder

| Layer | Kya | Folder |
| --- | --- | --- |
| 0 | Boot chain | [`boot/`](boot/) |
| 1 | zl-kernel | [`kernel/`](kernel/) |
| 2 | Board package aur drivers | [`boards/`](boards/), [`kernel/drivers/`](kernel/drivers/) |
| 3 | zl-init (PID 1) | [`init/`](init/) |
| 4 | Hardware Tree, zl-hwd | [`hwd/`](hwd/) |
| 5 | zl-ring IPC | [`ring/`](ring/) |
| 6 | zl-compositor | [`compositor/`](compositor/) |
| 7 | Media services | [`services/`](services/) (audio, sensord, camd, gnss, net, modem, fingerprint) |
| 8 | App model, RT contracts | [`services/admit/`](services/admit/), [`sdk/`](sdk/) |
| 9 | Security, capability tokens | [`services/cap/`](services/cap/), [`security/`](security/) |
| 10 | zl-linkd | [`services/link/`](services/link/), [`tools/zl-link-host/`](tools/zl-link-host/) |
| cross-cutting | trace, log, build, updates, power | [`tools/zl-trace/`](tools/zl-trace/), [`sdk/zl-log/`](sdk/zl-log/), [`rootfs/`](rootfs/), [`rootfs/updates/`](rootfs/updates/), [`services/power/`](services/power/) |

## Rules

- Git khaali folders nahi rakhta, isliye har folder mein ek `README.md` hai.
- Jab kisi component ka code shuru ho, to code repo ki root pe usi naam ke folder mein jayega (jaise `ring/`, `init/`), jaisa `docs/architecture.md` ke layout mein hai. Ye `architecture/` folder us component ke design docs ki jagah rahega.
- Har component ka detailed doc uske folder mein, jaise `ring/zl-ring.md`. Agla detailed doc kis component ka banana hai, ye tum tay karo.
- Diagrams sirf Mermaid flowcharts mein.
