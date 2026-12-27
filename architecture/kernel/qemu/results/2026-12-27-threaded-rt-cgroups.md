# 2026-12-27: threaded RT cgroups: sirf RT thread RT CPU pe

**Dikkat:** cgroup v2 mein process poora ek cgroup mein jaata hai. Jab zl-admitd ne zl-audiod ke speaker thread ko `SCHED_DEADLINE` diya, to zl-audiod ka **poora process** `zl.rt3` mein chala gaya: control thread, apps ka play thread aur logger bhi RT CPU 3 pe chalne lage. RT CPU pe sirf RT kaam hona chahiye.

**Hal:** `zl-rtsetup --threaded` har RT cgroup (`zl.rtN`) ko `cgroup.type = threaded` banata hai (phir `cpuset.cpus.partition = root`, apna DL root domain bana rehta hai). Threaded cgroup mein process nahi, **thread** jaata hai (`cgroup.threads`):

```mermaid
flowchart TB
    subgraph HK["root cgroup: CPU 0-1 (housekeeping)"]
        M["zl-audiod main"]
        P["audio-play (apps)"]
        L["zl-log"]
        SM["zl-sensord main"]
    end
    subgraph R2["zl.rt2 (threaded, partition root): CPU 2"]
        F["sensord-fusion<br/>DEADLINE 200/1000"]
        MIC["audio-mic<br/>DEADLINE 100/1000"]
    end
    subgraph R3["zl.rt3 (threaded, partition root): CPU 3"]
        S["audio-spk<br/>DEADLINE 300/1000"]
    end
```

- **zl-admitd:** RT cgroup threaded ho to contract wala thread hi `cgroup.threads` mein likhta hai (warna pehle jaisa poora process `cgroup.procs` mein). Ek process ke threads ab alag RT CPUs pe ho sakte hain. Contract khatam = thread wapas root cgroup (housekeeping) mein.
- **zl-init:** RT service ka cgroup threaded ho to `exec` se pehle apna thread `cgroup.threads` mein likhta hai (service ke naye threads usi mein paida hote hain).
- **zl-audiod:** mic thread bhi RT kaam hai. Threaded mode mein woh housekeeping pe reh jaata, isliye ab speaker ko contract mile to mic thread bhi chhota contract (firm 100/1000 us) leta hai.

```sh
ZL_TEST=admit ZL_ISOL=2-3 ZL_ISOL_DOMAIN=0 ./run-qemu.sh     # QEMU section [7/7]
```

## Natija (QEMU arm64)

```text
zl.rt2: type threaded, partition root
zl.rt3: type threaded, partition root
   zl-audiod        cgroup /        policy 0 CPU 0 allowed 0-1
   audio-spk        cgroup /zl.rt3  policy 6 CPU 3 allowed 3
   audio-mic        cgroup /zl.rt2  policy 6 CPU 2 allowed 2
   audio-play       cgroup /        policy 0 CPU 0 allowed 0-1
   zl-log           cgroup /        policy 0 CPU 0 allowed 0-1
   zl-sensord       cgroup /        policy 0 CPU 0 allowed 0-1
   sensord-fusion   cgroup /zl.rt2  policy 6 CPU 2 allowed 2
contract 2 zl-audiod.speaker hard cpu 3 300/1000 us
contract 3 zl-audiod.mic firm cpu 2 100/1000 us
zl-audiod band: zl.rt2 = [sensord-fusion], zl.rt3 = []
kernel WARN/BUG: 0
```

Sirf teen RT threads RT CPUs pe, baaki saare threads CPU 0-1 pe. zl-audiod band hote hi uske threads RT cgroups se hat gaye aur budget wapas mila. Purane mode (bina `--threaded`, section [6/7]) mein bhi mic thread ko ab contract milta hai, usi CPU pe. Admit ke 9/9 tests aur baaki sections bhi pass.

**Pehli koshish ka sabak:** mic thread ko contract nahi diya tha to woh housekeeping pe FIFO pe chala aur xruns badhe (TCG mein 2.6% se 6.6%). Mic thread ko contract dene ke baad dono mode barabar (TCG mein ~7%; emulator mein xruns run-to-run bahut badalte hain, asli number hardware pe).

## Aage

- Phone image mein `zl-rtsetup --threaded` default karna, jab asli hardware pe isse farak naap liya jaaye.
- Apps (root nahi) ke liye: thread zl-admitd hi move karta hai, isliye app ko cgroup likhne ki ijazat nahi chahiye.
