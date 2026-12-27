# ring/: Layer 5, zl-ring IPC

zl-ring ZeroLag OS ka "data ka highway" hai: ek producer shared memory ring mein timestamp ke saath sample likhta hai, aur kai readers bina copy aur bina syscall ke padhte hain. Control plane ek Unix socket (`SOCK_SEQPACKET` + `SCM_RIGHTS`) hai; data plane memfd ka ring.

**Poora design:** [`zl-ring.md`](zl-ring.md). Usme: memory layout ke C structs, producer aur reader ke algorithms (C code ke saath), memory ordering ka reasoning (ARM64 `stlr`/`ldar`), futex wait/wake ka protocol aur proof, dmabuf descriptors, TLV control protocol, security (seals, RO mappings, zl-capd), crash cases, versioning, `libzl-ring` API, sizing, performance targets (guess), test aur laptop benchmark plan, banane ka order, aur zl-ring v2 design.

**Abhi kya bana (27 Dec):** design ke M1-M3. Data plane poora: v2 header layout, sealed memfd, attach checks, bina lock push/pop, overwrite aur DROP_NEWEST, peek, pop_latest, futex/spin/hybrid wait. Control plane (socket, TLV), crash handling, dmabuf abhi nahi. [Test result](../kernel/qemu/results/2026-12-27-zl-ring.md) (10/10 pass, PC aur QEMU arm64).

```bash
cd architecture/ring
make test     # correctness, 10 lakh samples
make asan     # AddressSanitizer + UBSan
make bench    # latency: spin aur futex, 1 kHz
```

QEMU arm64 mein: `architecture/kernel/qemu` se `ZL_TEST=ring ZL_ISOL=2-3 EXTRA="zl.dur=5" ./run-qemu.sh`.

**Andar ke folders:**

- [`include/`](include/): public headers ([`zl_ring.h`](include/zl_ring.h), [`zl_ring_hot.h`](include/zl_ring_hot.h))
- [`src/`](src/): cold path code ([`zl_ring.c`](src/zl_ring.c): create, attach, seals, reader pages)
- [`proto/`](proto/): control plane TLV protocol (baaki, M4)
- [`tests/`](tests/): correctness tests ([`zl-ring-test.c`](tests/zl-ring-test.c))
- [`bench/`](bench/): latency benchmark ([`zl-ring-bench.c`](bench/zl-ring-bench.c))

Short design: [`docs/architecture.md`](../../docs/architecture.md), section "Layer 5: zl-ring IPC".

Wapas: [architecture/](../README.md)
