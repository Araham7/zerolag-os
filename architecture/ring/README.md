# ring/: Layer 5, zl-ring IPC

zl-ring ZeroLag OS ka "data ka highway" hai: ek producer shared memory ring mein timestamp ke saath sample likhta hai, aur kai readers bina copy aur bina syscall ke padhte hain. Control plane ek Unix socket (`SOCK_SEQPACKET` + `SCM_RIGHTS`) hai; data plane memfd ka ring.

**Poora design:** [`zl-ring.md`](zl-ring.md). Usme: memory layout ke C structs, producer aur reader ke algorithms (C code ke saath), memory ordering ka reasoning (ARM64 `stlr`/`ldar`), futex wait/wake ka protocol aur proof, dmabuf descriptors, TLV control protocol, security (seals, RO mappings, zl-capd), crash cases, versioning, `libzl-ring` API, sizing, performance targets (guess), test aur laptop benchmark plan, banane ka order, aur zl-ring v2 design.

**Abhi kya bana (27 Dec):** design ke M1-M3. Data plane poora: v2 header layout, sealed memfd, attach checks, bina lock push/pop, overwrite aur DROP_NEWEST, peek, pop_latest, read_last (aakhri sample, tail hilaaye bina: button jaise state nodes ke liye), futex/spin/hybrid wait. [Test result](../kernel/qemu/results/2026-12-27-zl-ring.md) (10/10 pass, PC aur QEMU arm64).

**Control socket (M4, 27 Dec):** [`zl_ring_ctl.h`](include/zl_ring_ctl.h): server (broker) jo rings ko node naam se register karta hai, aur client jo `zl_ring_client_open("/hw/gyro")` se seedha `zl_ring_reader` paata hai. TLV protocol [`proto/`](proto/README.md) mein. Har node ki uid/gid policy, cap token hook, dushman clients ke tests ([result](../kernel/qemu/results/2026-12-27-zl-ring-ctl.md), 8/8 pass). 

**Crash handling (M6, 27 Dec):** app ke liye `zl_stream_open/pop/wait` ([`zl_ring_stream.c`](src/zl_ring_stream.c)): broker mare to backoff ke saath khud reconnect + reopen, producer naya ring banaye (`zl_ring_server_replace_node`) to `EVENT MOVED`, node hataya to `-EPIPE`, aur badlaav ke baad pehle sample pe `ZL_F_DISCONT` ([result](../kernel/qemu/results/2026-12-27-zl-ring-crash.md), 6/6 pass). dmabuf abhi nahi.

**Ijazat ke tokens (M5, 27 Dec):** node pe `require_token = 1` ho to OPEN ke saath zl-capd ka token chahiye; [`services/cap/`](../services/cap/README.md) ka `zl_cap_ring_authorize` hook ke roop mein, aur revoke pe `zl_ring_server_revoke()` + `EVENT REVOKED` (`zl_stream` ko `-EPERM`) ([result](../kernel/qemu/results/2026-12-27-zl-capd.md)).

**DROP_NEWEST ka pehla asli user (M7, 27 Dec):** [zl-log](../sdk/zl-log/README.md): har thread ka `DROP_NEWEST` ring, flusher reliable reader. Bhara ring pe RT thread nahi rukta, chhoote logs ki ginti agle record ke `ZL_F_DROPPED` + header `dropped` se.

**Rate ke hisaab se ring (27 Dec):** `zl_ring_server_opts.select_ring` optional hook: OPEN ke rate se ring chuno (stream apna ring yaad rakhta hai). zl-hwd isse ek node ke kam-rate (decimated) ring deta hai; hook ke bina pehle jaisa node ka ek ring. Hook `NULL` de to app ko `ERANGE` ([`../hwd/`](../hwd/README.md)).

```bash
cd architecture/ring
make test     # data plane (10 lakh samples) + control socket + crash tests
make asan     # AddressSanitizer + UBSan
make bench    # latency: spin aur futex, 1 kHz
```

QEMU arm64 mein: `architecture/kernel/qemu` se `ZL_TEST=ring ZL_ISOL=2-3 EXTRA="zl.dur=5" ./run-qemu.sh`.

**Andar ke folders:**

- [`include/`](include/): public headers ([`zl_ring.h`](include/zl_ring.h), [`zl_ring_hot.h`](include/zl_ring_hot.h))
- [`src/`](src/): cold path code ([`zl_ring.c`](src/zl_ring.c): create, attach, seals, reader pages; [`zl_ring_server.c`](src/zl_ring_server.c), [`zl_ring_client.c`](src/zl_ring_client.c): control socket; [`zl_ring_stream.c`](src/zl_ring_stream.c): crash ke baad khud judne wala reader)
- [`proto/`](proto/): control plane TLV protocol ([`zl_ring_proto.h`](proto/zl_ring_proto.h))
- [`tests/`](tests/): correctness tests ([`zl-ring-test.c`](tests/zl-ring-test.c), [`zl-ring-ctl-test.c`](tests/zl-ring-ctl-test.c), [`zl-ring-crash-test.c`](tests/zl-ring-crash-test.c))
- [`bench/`](bench/): latency benchmark ([`zl-ring-bench.c`](bench/zl-ring-bench.c))

Short design: [`docs/architecture.md`](../../docs/architecture.md), section "Layer 5: zl-ring IPC".

Wapas: [architecture/](../README.md)

**Trace hook (27 Dec):** `zl_ring_trace_fn` (NULL = band). libzl-trace `ZL_TRACE_DIR` pe ise set karta hai, aur har push (commit se pehle) aur pop pe ring ka naam + seq jaata hai. `ZL_RING_NO_TRACE` (params flag) header mein `ZL_FEAT_NO_TRACE` bit lagata hai, to us ring ke push aur pop dono trace nahi hote. [result](../kernel/qemu/results/2026-12-27-zl-ring-trace.md)

