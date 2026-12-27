# services/power/: zl-powerd (RT CPUs ki bijli)

"Contract ho tab RT cores on": zl-powerd dekhta hai ki kis RT CPU pe abhi koi RT contract (zl-admitd) chal raha hai. Usi CPU pe gehri neend band karta hai (taaki jaagne mein der na ho) aur frequency sabse upar fix karta hai (taaki kaam ka time na badle). Contract khatam hote hi sab wapas, taaki kernel CPU ko sulaa sake aur battery bache. Saath mein garmi ki chetavni, throttling se pehle.

**Kernel code nahi chhua:** ye sab kernel ke maujooda sysfs interfaces se hota hai. Isliye design mein likha kernel driver `zl-rt-power` ([kernel/rt-power](../../kernel/rt-power/README.md)) abhi zaroori nahi.

```mermaid
flowchart LR
    ADM["zl-admitd halat<br/>contract ... cpu 3"] --> PD["zl-powerd<br/>(har 100 ms, housekeeping CPU)"]
    TH["/sys/class/thermal<br/>thermal_zone*/temp"] --> PD
    PD -->|"contract hai"| ON["cpu3: PM QoS n/a<br/>cpuidle state1+ disable<br/>cpufreq min = max"]
    PD -->|"contract nahi"| OFF["cpu3: purani values<br/>(kernel ki marzi = battery)"]
    PD -->|"80 C"| W["chetavni (zl-admitd 85 C pe<br/>soft apps kam karta)"]
```

| Kaam | sysfs |
| --- | --- |
| gehri neend band | `cpuN/power/pm_qos_resume_latency_us` = `n/a` (koi jaagne ki der nahi), aur `cpuN/cpuidle/stateK/disable` = 1 (K >= 1; state0 WFI chalu) |
| frequency fix | `cpuN/cpufreq/scaling_min_freq` = `cpuinfo_max_freq` |
| garmi | `thermal_zone*/temp` ka sabse bada, chetavni `--warn-c` (80), hysteresis `--hyst-c` (5) |

```sh
zl-powerd                         # RT CPUs boot line ke zl.rt= se (zl-init wala), ya --rt-cpus 2-3
zl-power                          # halat
zl-power screen off|on            # root (screen ki halat, aage ki policy ke liye)
```

- Halat (`/run/zl/power`): `screen`, `thermal T C max M warn W hyst H garam|theek warnings N`, aur har RT CPU: `cpu 3 rt 1 contracts 1 state on qos haan freq haan idle_states 2 on N off N`.
- Sirf RT CPUs; housekeeping CPUs ko nahi chhoota. Jo file machine pe nahi (QEMU pe cpuidle/cpufreq nahi), use chhod deta hai.
- Band hone pe (SIGTERM) har file ki shuru wali value wapas.

Test: [`tests/zl-power-test.c`](tests/zl-power-test.c), nakli sysfs ped pe policy aur phir asli `/sys`. PC aur QEMU arm64: 8/8 ([result](../../kernel/qemu/results/2026-12-27-zl-powerd.md)).

**Aage:** screen off pe soft contracts ka budget kam (zl-admitd ke saath), phone pe asli cpuidle/cpufreq (SDM845) ke saath naapna ki "on" ka jaagne ka time aur bijli kitni.

Wapas: [architecture/](../../README.md)
