# ring/src/: cold path code

[`zl_ring.c`](zl_ring.c) (bana, 27 Dec). Jo hot path nahi hai: ring banana (`memfd_create`, seals, `mmap`, `mlock`), reader page allocate/free, attach ke time validation, aur wait/wake ke syscalls. Spec: [`../zl-ring.md`](../zl-ring.md).

Wapas: [architecture/](../../README.md)
