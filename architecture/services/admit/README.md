# services/admit/: zl-admitd

Layer 8: app kaam shuru karne se pehle contract maangta hai ("har 10 ms mein 2 ms CPU, aur `/hw/gyro` 1000 Hz pe"). zl-admitd hisaab lagata hai aur **GRANT** ya **DENY + wajah + counter-offer** deta hai. Haan bola to kernel pe bhi lagata hai (`--apply`): app ka process RT CPU ke cgroup `zl.rtN` mein, aur thread pe `SCHED_DEADLINE`. **Abhi kya bana hai (2026-12-27):** CPU, hardware aur thermal check, counter-offer, kernel pe lagana, `zl-admit` CLI. zl-audiod aur zl-sensord bhi apna RT thread isi se bante hain (`zl_admit_rt_thread`, neeche). **Renegotiation** bhi: hard/firm ke liye soft contracts apne `min_runtime_us` tak kam hote hain aur baad mein wapas badhte hain ([result](../../kernel/qemu/results/2026-12-27-admit-renegotiation.md)).

```mermaid
flowchart TB
    REQ["app: ADMIT runtime/period, class, streams"] --> BAD{"sahi numbers?"}
    BAD -->|"nahi"| D0["DENY why=bad"]
    BAD -->|"haan"| HW{"har stream hwmap.toml ke rate ke andar?"}
    HW -->|"nahi"| D1["DENY why=hw_rate + offer_rate_hz"]
    HW -->|"haan"| TH{"thermal theek? (hard ko chhoot)"}
    TH -->|"nahi"| D2["DENY why=thermal"]
    TH -->|"haan"| CPU{"koi RT CPU: used + u <= had?<br/>(soft 0.80, firm/hard 0.95,<br/>IRQ CPU pe sirf chhote jobs)"}
    CPU -->|"nahi"| D3["DENY why=cpu + offer_runtime_us / offer_period_us"]
    CPU -->|"haan, sabse khaali CPU"| AP{"--apply?"}
    AP -->|"nahi"| G["GRANT id cpu util"]
    AP -->|"haan"| MV["process -> cgroup zl.rtN<br/>MOVED: thread naye CPU pe aaye"]
    MV --> DL{"APPLY: kernel SCHED_DEADLINE?"}
    DL -->|"EBUSY"| D4["DENY why=kernel (hisaab wapas)"]
    DL -->|"haan"| G
```

## Hisaab

- **Har RT CPU ka apna budget**, kyunki har RT CPU ka apna cpuset root partition (apna DL root domain) hai. Kernel ka `fair_server` 5% leta hai, isliye default had **0.95**. Kernel bhi yahi kehta hai: 0.2 ke 4 task per CPU, 5th `EBUSY` ([partition result](../../kernel/qemu/results/2026-12-27-cpuset-partition.md)).
- **Class:** `soft` sirf 0.80 tak (firm/hard ke liye jagah bache), `firm` aur `hard` 0.95 tak. `hard` ko thermal pe bhi chhoot.
- **CPU chunna:** jahan fit ho, unme sabse khaali (kaam failao). Kernel pe lage contracts: ek process ke saare ek hi CPU pe (process ek hi cgroup mein reh sakta hai).
- **IRQ CPU** (`--irq-cpu C --irq-max-runtime-us N`): audio/touch IRQ threads wale CPU pe sirf chhote jobs, kyunki DL task FIFO IRQ threads ko rokta hai ([test](../../kernel/qemu/results/2026-12-27-irq-thread-dl.md)).
- **Counter-offer:** sabse khaali CPU pe isi period mein kitna runtime (`offer_runtime_us`), ya isi runtime pe kitna lamba period (`offer_period_us`).
- **Kernel ke baaki DL tasks bhi hisaab mein:** zl-admitd ke bahar ke DL tasks (jaise zl-init ke budget wale services) bhi kernel mein hain. Har `ADMIT` aur `LIST` pe zl-admitd `/proc` ke threads `sched_getattr` se padhta hai, aur jo DL thread ek RT CPU pe hai uska hissa `kernel_other` ban ke us CPU ke `used` mein judta hai. Isliye aisa CPU bhara dikhta hai aur app ko kernel `EBUSY` ke bajaye saaf `DENY why=cpu` + counter-offer milta hai ([result](../../kernel/qemu/results/2026-12-27-admit-kernel-scan.md)). Phir bhi kernel `EBUSY` de to `DENY why=kernel`. `--no-kernel-scan` se band.

**Threaded RT cgroups (`zl-rtsetup --threaded`):** RT cgroup threaded ho to zl-admitd sirf contract wala thread `cgroup.threads` mein daalta hai (warna poora process `cgroup.procs` mein), ek process ke threads alag RT CPUs pe ho sakte hain, aur contract khatam hone pe thread root cgroup (housekeeping) mein wapas ([result](../../kernel/qemu/results/2026-12-27-threaded-rt-cgroups.md)).

**Kernel pe lagana do kadam mein kyun:** kernel `SCHED_DEADLINE` dete waqt thread ke *abhi ke* CPU ka root domain dekhta hai. Cgroup badalne se thread ki affinity badal jaati hai, par soya hua thread agle wake tak purane (housekeeping) CPU pe rehta hai, tab `EPERM`. Isliye zl-admitd pehle `MOVED` bhejta hai, library (`zl_admit_request`) thread ke naye CPU pe aane tak rukti hai, phir `APPLY`.

## Daemons ke liye: `zl_admit_rt_thread`

```c
struct zl_admit_rt ro = { .name = "zl-audiod.speaker", .cls = ZL_CLASS_HARD, .runtime_us = 300, .period_us = 1000, .cpu = 3, .fifo = 80 };
int fd = zl_admit_rt_thread(&ro, desc, sizeof desc, &cpu);   /* RT thread ke andar bulao; fd khula rakho */
```

GRANT + `--apply` = thread `SCHED_DEADLINE` pe; GRANT sirf hisaab = grant ke CPU pe pin + FIFO; DENY ya zl-admitd nahi = `cpu` + `fifo`. `desc` mein ek line ki halat (daemons ise halat file ki `rt` line mein likhte hain). Daemon option: `--admit-runtime-us N` (0 = mat maango), `--admit-sock P`. QEMU: [result](../../kernel/qemu/results/2026-12-27-daemons-admit.md).

## Renegotiation

- Soft contract `min_runtime_us=N` ke saath maango: zl-admitd use N tak kam kar sakta hai. Bina iske soft bhi kabhi kam nahi hota.
- Hard/firm kahin fit na ho to woh RT CPU chuna jaata hai jahan sabse kam chhedna pade; sabse zyada chhod sakne wala soft pehle kam hota hai (kernel pe bhi). App ko `RENEG id= runtime_us= period_us= want_us= reason=` milta hai (`zl_admit_event()`).
- Min tak bhi kam karke jagah na bane to kuch nahi chheda jaata: `DENY why=cpu` + counter-offer.
- Contract jaate hi us CPU ke kam kiye soft contracts jitna ho sake wapas badhte hain (phir `RENEG`).
- **Thermal:** koi thermal zone had (`--thermal-max-c 85`) paar kare to saare soft contracts apne min pe (kernel pe bhi) aur `RENEG`; had se `--thermal-hyst-c 5` neeche aane tak garam hi maana jaata hai (soft wapas nahi badhte), phir sab wapas. Hard/firm ko nahi chhua jaata.
- `LIST`: `contract 1 music soft cpu 2 4500/10000 us (maanga 6000, kam kiya)`. CLI: `zl-admit request --class soft --runtime 6000 --min-runtime 3000 --period 10000 --hold 10`.

## Protocol (`/run/zl/admit.sock`, SOCK_SEQPACKET, ek line)

```text
ADMIT name=imu-scope class=firm runtime_us=200 period_us=1000 [deadline_us=..] [stream=/hw/gyro@1000] [tid=N]
  -> GRANT id=3 cpu=2 util=0.400 applied=0|1 [token=/hw/mic/0]
  -> MOVED id=3 cpu=2          (tid + --apply: phir APPLY id=3)
  -> DENY why=cpu|hw_rate|no_node|thermal|kernel|bad|full reason="..." [offer_runtime_us= offer_period_us= offer_cpu=] [offer_rate_hz= node=]
RELEASE id=3 -> OK | ERR
LIST         -> "cpu N used X free Y" aur "contract ..." lines
```

Socket band = us connection ke saare contracts khatam (thread wapas `SCHED_OTHER`). C API: [`include/zl_admit.h`](include/zl_admit.h).

## Chalana

```sh
make                 # build/zl-admitd, build/zl-admit, build/zl-admit-test
make test            # 7 tests, sirf hisaab (PC)
make asan
zl-admitd --rt-cpus 2-3 --apply --irq-cpu 2 --irq-max-runtime-us 500
zl-admit request --name a1 --runtime 4000 --period 10000 --hold 10
zl-admit ls
```

QEMU mein (kernel ke saath): `ZL_TEST=admit ZL_ISOL=2-3 ZL_ISOL_DOMAIN=0 ./run-qemu.sh` (pehle `zl-rtsetup` partitions banata hai, phir `zl-admit-test apply 2-3`).

## Tests

1. galat requests (runtime 0, deadline > period, period < 100 us, anjaan class, kachra, khaali): `why=bad`, phir sahi request chalti hai
2. 0.2 ke 8 contracts dono CPU pe 4-4, 9th `DENY why=cpu` offer 1500 us / 13334 us; offer maana to GRANT; ek app band = jagah wapas
3. soft ki had 0.80, firm 0.95
4. IRQ CPU pe 2000 us jobs nahi, 300 us job wahi
5. `/hw/gyro@2000` mana (offer 1000 Hz), anjaan node mana, `/hw/mic/0` pe `token=`
6. 90 C pe firm mana, hard chalta; 60 C pe firm chalta
7. (sirf `apply`) zl-admitd ki had jaan bujh ke 1.0: 10 apps mein 8 ko `SCHED_DEADLINE` + sahi cgroup, 2 ko kernel `EBUSY` = `DENY why=kernel`; ek app khatam to nayi ko jagah
8. renegotiation: hard ke liye soft min tak kam (RENEG 4500), min se neeche nahi (DENY), hard gaya to wapas (RENEG 6000)
9. thermal: 90 C pe soft min pe (RENEG 2000), hard ko kuch nahi, 82 C pe kuch nahi (hysteresis), 60 C pe wapas (RENEG 6000)
10. `SIGTERM`: saaf band

Natije: [`../../kernel/qemu/results/2026-12-27-zl-admitd.md`](../../kernel/qemu/results/2026-12-27-zl-admitd.md).

Design: [`docs/architecture.md`](../../../docs/architecture.md), "Layer 8".

Wapas: [architecture/](../../README.md)
