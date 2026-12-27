# compositor/frame-scheduler/: frame deadline

Agla vblank = pichhle page-flip ka timestamp + refresh period. Commit vblank se margin pehle (jaise 2 ms, naap ke tune). Jo app buffer deadline tak ready nahi, uska purana frame aur app ko "missed" event. Atomic commit, `IN_FENCE_FD`, `OUT_FENCE_PTR`.

**Abhi tak (2026-12-27):** pehla version [`src/frame-scheduler.c`](../src/frame-scheduler.c): `vblank - margin` tak absolute timer se sona, phir input padh ke frame. Saath mein damage tracking (sirf badle hisse dobara), render ~12 ms se ~1 ms (QEMU TCG). Default margin 5 ms: touch->flip p50 20 se 12.4 ms, max 25.7 se 17.8 ms, 0 deadline miss ([result](../qemu/results/2026-12-27-frame-scheduler.md)). Apps ke buffer, `IN_FENCE_FD` aur "missed" event baad mein, jab `zl-display` protocol aayega.

Wapas: [architecture/](../../README.md)
