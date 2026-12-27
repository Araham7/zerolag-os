# ring/: Layer 5, zl-ring IPC

zl-ring ZeroLag OS ka "data ka highway" hai: ek producer shared memory ring mein timestamp ke saath sample likhta hai, aur kai readers bina copy aur bina syscall ke padhte hain. Control plane ek Unix socket (`SOCK_SEQPACKET` + `SCM_RIGHTS`) hai; data plane memfd ka ring.

**Poora design:** [`zl-ring.md`](zl-ring.md). Usme: memory layout ke C structs, producer aur reader ke algorithms (C code ke saath), memory ordering ka reasoning (ARM64 `stlr`/`ldar`), futex wait/wake ka protocol aur proof, dmabuf descriptors, TLV control protocol, security (seals, RO mappings, zl-capd), crash cases, versioning, `libzl-ring` API, sizing, performance targets (guess), test aur laptop benchmark plan, banane ka order, aur zl-ring v2 design.

**Andar ke folders:**

- [`include/`](include/): public headers (`zl_ring.h`, `zl_ring_hot.h`)
- [`src/`](src/): cold path code (create, attach, seals, wait)
- [`proto/`](proto/): control plane TLV protocol
- [`tests/`](tests/): correctness tests
- [`bench/`](bench/): latency benchmark

Short design: [`docs/architecture.md`](../../docs/architecture.md), section "Layer 5: zl-ring IPC".

Wapas: [architecture/](../README.md)
