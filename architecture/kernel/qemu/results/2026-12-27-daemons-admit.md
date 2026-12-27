# 2026-12-27: zl-audiod aur zl-sensord apna RT contract zl-admitd se lete hain

**Kya badla:** pehle har daemon `--cpu` aur `--fifo` se khud RT banta tha, aur zl-admitd ko pata hi nahi tha ki CPU 2-3 pe kaun kitna le raha hai. Ab daemon ka RT thread start hote hi zl-admitd se contract maangta hai (libzl-admit ka `zl_admit_rt_thread`):

```mermaid
flowchart TB
    T["RT thread start<br/>(--admit-runtime-us N)"] --> C{"zl-admitd se contract"}
    C -->|"GRANT applied=1 (zl-admitd --apply)"| DL["process cgroup zl.rtN mein,<br/>thread SCHED_DEADLINE"]
    C -->|"GRANT, sirf hisaab"| GF["grant ke CPU pe pin + FIFO"]
    C -->|"DENY ya zl-admitd nahi"| FB["--cpu + --fifo (pehle jaisa),<br/>log mein wajah"]
    DL --> ST["halat file: rt line"]
    GF --> ST
    FB --> ST
```

Contract ka socket daemon ke saath zinda hai: daemon band ya crash = contract khatam, budget wapas.

```sh
cd architecture/services/audio && make test     # PC: 16 tests, inme 13-15 contract wale
ZL_TEST=admit ZL_ISOL=2-3 ZL_ISOL_DOMAIN=0 ./run-qemu.sh   # QEMU [4/4]: zl-admitd --apply ke saath
```

## Natije

**PC (zl-admitd sirf hisaab, RT CPUs 2-3):**

| Test | Natija |
| --- | --- |
| 13. GRANT | `rt fifo cpu=2 prio=0 contract id=1 (sirf hisaab, kernel pe nahi)`; `zl-admit` LIST mein `zl-audiod.speaker`; zl-audiod band hote hi contract khatam |
| 14. DENY (had 0.10) | `DENY why=cpu kisi RT CPU pe 0.200 ki jagah nahi`, phir bhi mic -> speaker chalta raha |
| 15. zl-admitd nahi | `zl-admitd nahi`, `--cpu/--fifo` pe chalta raha |

**QEMU arm64 (root partitions + `zl-admitd --apply`):**

```text
zl-audiod:  rt deadline cpu=2 id=1 runtime_us=300 period_us=1000 util=0.300
zl-sensord: rt deadline cpu=3 id=2 runtime_us=200 period_us=1000 util=0.200
   audio-spk: policy 6 (SCHED_DEADLINE), CPU 2, cgroup /zl.rt2
   sensord-fusion: policy 6 (SCHED_DEADLINE), CPU 3, cgroup /zl.rt3
zl-audiod band -> cpu 2 used 0.000; sirf zl-sensord.fusion bacha
kernel WARN/BUG: 0
```

zl-admitd ne dono ko alag RT CPU diye (sabse khaali CPU), aur kernel ne dono threads ko `SCHED_DEADLINE` diya. zl-sensord ka orientation chalta raha. zl-audiod ke `late_ticks` 987 / 4468 aaye: TCG mein speaker ka ek period 300 us se zyada CPU leta hai, tab kernel thread ko agle period tak rok deta hai (throttle). Asli phone pe ye kaam ~20-50 us ka hai, aur budget hardware pe naap ke tay hoga.

## Kya seekha

- **Ab ek hisaab:** zl-admitd ko pata hai kaunsa daemon kis RT CPU pe kitna leta hai, aur app ke contract usi hisaab mein fit hote hain.
- **Gir ke bhi chalta hai:** zl-admitd na ho ya mana kare, daemon pehle jaisa `--cpu/--fifo` pe chalta hai aur wajah halat file aur log mein likhta hai.
- **Poora process RT CPU pe:** cgroup process ka hota hai, isliye zl-audiod ke mic aur play threads bhi `zl.rt2` mein chale jaate hain. Iska hal: [threaded RT cgroups](2026-12-27-threaded-rt-cgroups.md). Aage: budget asli hardware pe naapna.
