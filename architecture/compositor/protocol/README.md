# compositor/protocol/: zl-display protocol

Apna protocol, Wayland nahi (shuruaat mein): `surface_create`, `buffer_attach(dmabuf)`, `commit(target_vblank)`, `frame_done(ts_flip)`, `input_event`. zl-ring ke control plane pe chalega. Wayland bridge baad ka decision hai.

Wapas: [architecture/](../../README.md)
