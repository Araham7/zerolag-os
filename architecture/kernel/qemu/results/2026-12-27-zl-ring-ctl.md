# 2026-12-27: zl-ring control socket (M4), PC aur QEMU arm64

zl-ring ka data shared memory mein jaata hai; control socket sirf shuru mein ek baar ring dhoondhne aur jodne ke liye hai, jaise reception pe room ki chaabi. Is hisse mein: binary TLV protocol, server (broker), client library, `SCM_RIGHTS` se fds, aur har node ki ijazat.

```mermaid
sequenceDiagram
    participant A as app (zl_ring_client)
    participant S as server (broker thread)
    participant P as producer thread
    A->>S: HELLO (PROTO_MIN/MAX, CLIENT_NAME)
    Note over S: SO_PEERCRED (uid, gid, pid) + SO_PEERPIDFD
    S-->>A: HELLO_ACK
    A->>S: OPEN "/hw/gyro", RATE_HZ, WAIT_MODE [+ cap token fd]
    Note over S: node hai? uid/gid policy, token hook, rate, readers ki jagah
    S-->>A: OPEN_ACK + [data memfd, reader page memfd]  (ya ERROR code + REASON)
    Note over A: seals, size, magic, geometry check; data RO mmap
    A->>S: START
    Note over S: reader active: producer ab iska in_wait dekhta hai
    S-->>A: START_ACK
    P-)A: samples shared memory se (socket ka koi kaam nahi)
    A->>S: CLOSE (ya process mara: pidfd / EOF se apne aap)
```

| Cheez | Value |
|---|---|
| Code | [`proto/zl_ring_proto.h`](../../../ring/proto/zl_ring_proto.h) + [`.c`](../../../ring/proto/zl_ring_proto.c) (TLV), [`include/zl_ring_ctl.h`](../../../ring/include/zl_ring_ctl.h), [`src/zl_ring_server.c`](../../../ring/src/zl_ring_server.c), [`src/zl_ring_client.c`](../../../ring/src/zl_ring_client.c) |
| Test | [`tests/zl-ring-ctl-test.c`](../../../ring/tests/zl-ring-ctl-test.c): server ek thread mein, producer doosre mein, har client alag process (fork), ijazat ke liye `setuid`/`setgid` |
| Kernel | zl-kernel `zl/7.3.y` e2d66c4, koi kernel change nahi |
| QEMU boot | `ZL_TEST=ring ZL_ISOL=2-3 EXTRA="zl.dur=2 zl.ringn=100000" ./run-qemu.sh` (hissa `[1b/3]`) |

## Nateeja

PC (x86_64, 3 baar + ASan/UBSan) aur QEMU arm64: **8/8 test groups PASS**, ASan/UBSan 0 error, QEMU kernel WARN 0.

| Test | Kya dekha | QEMU arm64 |
|---|---|---|
| parser | sahi message; chhota, `len` alag, galat magic, ver 2, TLV bahar, tag do baar, galat size, string mein NUL, lambi string, anjaan zaroori tag (`ENOTSUP`), anjaan optional tag (ignore), anjaan type, 9 fds, builder 4096 se aage nahi | pass |
| fuzz | 1 lakh random aur bigade messages | 0 crash, har galti saaf code |
| sahi raasta | HELLO, OPEN, fds, START, 500 samples lagaataar (koi gap nahi), STATS, PING, CLOSE; reader mapping RO | pass, reader free |
| ijazat | uid 4242 sirf `/test/secret`; gid 4343 sirf `/test/staff`; **root ko bhi koi chhoot nahi**; mana hone pe client ke paas 0 naye fd | pass |
| saaf errors | `ENOENT` (node nahi), `ERANGE` ("100 Hz" ke saath), `EINVAL` (wait mode), `EBUSY` (teesra reader), `EMFILE` (9va stream), `ENOENT` (anjaan stream), cap token hook: token ke bina `EPERM`, token ke saath ok | pass |
| dushman clients | kachra bytes, HELLO se pehle OPEN, 8000 byte ka message, HELLO ke saath 8 faaltu fds, chup client (300 ms mein band), version 2, duplicate tag, client se server wala message, jawab na padhne wala PING spam (549 ke baad band), 24 connections (8 mana) | server chalta raha, naya client 500 ms se kam mein chala, **server fd leak 0**, clients 0 |
| `kill -9` | futex pe soya reader jiske 2 streams the | dono readers **23 ms** mein free (pidfd) |
| node hataya | client ko `EVENT CLOSED` us stream ke liye | pass |

## Faisle

- **START message naya:** design mein server OPEN_ACK ke baad khud reader active karta tha. Par tab tak client ne `tail` set nahi kiya hota, aur DROP_NEWEST ring pe purana `tail = 0` producer ko galti se rok sakta tha. Ab client fds check karke `START` bhejta hai, tabhi reader active hota hai.
- **Root ko chhoot nahi:** node policy mein uid/gid saaf likhne padte hain. Galti se root wale process ko mic ya camera na mile.
- **Kabhi block nahi:** server har reply `MSG_DONTWAIT` se bhejta hai. Client padh nahi raha to uska connection band, baaki clients pe asar nahi.
- **Kharab message = connection band:** `ENOTSUP` (naya tag ya type) pe connection bacha rehta hai, taaki naye clients purane server se baat kar sakein.
- **zl-capd abhi nahi:** `authorize` hook hai jisme cap token fd aata hai; asli token check zl-capd ke saath.

## Aage

M5 security ke baaki hisse (zl-capd token, reader ke `wakes` vs `pops` pe demote), M6 producer crash aur `MOVED`, M7 zl-log, M8 ARM64 hardware + GenMC. Phir zl-hwd isi server pe banega.

Wapas: [qemu/](../README.md)
