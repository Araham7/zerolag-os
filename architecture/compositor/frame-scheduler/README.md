# compositor/frame-scheduler/: frame deadline

Agla vblank = pichhle page-flip ka timestamp + refresh period. Commit vblank se margin pehle (jaise 2 ms, naap ke tune). Jo app buffer deadline tak ready nahi, uska purana frame aur app ko "missed" event. Atomic commit, `IN_FENCE_FD`, `OUT_FENCE_PTR`.

Wapas: [architecture/](../../README.md)
