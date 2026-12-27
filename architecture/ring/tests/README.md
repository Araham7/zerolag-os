# ring/tests/: correctness tests

[`zl-ring-test.c`](zl-ring-test.c) (27 Dec): create/attach ke checks, ek process, 4 readers, overwrite + dheema reader, DROP_NEWEST + reliable reader, chhote features, futex/spin/hybrid wait. 10/10 pass ([result](../../kernel/qemu/results/2026-12-27-zl-ring.md)). [`zl-ring-ctl-test.c`](zl-ring-ctl-test.c): control socket ke 8 groups (parser, fuzz, sahi raasta, ijazat, errors, dushman clients, kill -9, EVENT), 8/8 pass ([result](../../kernel/qemu/results/2026-12-27-zl-ring-ctl.md)). Baaki plan: unit tests (layout, seq encoding, validation), multi-reader stress, slow reader, crash injection (producer ko beech write mein kill), control protocol fuzzing, aur thread mode mein ThreadSanitizer. Poori list: [`../zl-ring.md`](../zl-ring.md) ka "Test plan".

Wapas: [architecture/](../../README.md)
