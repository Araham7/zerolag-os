# compositor/protocol/: zl-display protocol (apps aur compositor ki baat-cheet)

Apps apni window ki tasveer compositor ko dete hain, aur compositor unhe touch aur "frame screen pe aaya" ki khabar deta hai. Wayland nahi, apna chhota protocol (v0). Wayland bridge baad mein Qt/Flutter ke liye.

**Files:**

- [`display-protocol.h`](display-protocol.h): wire format (message types aur structs). Compositor aur library dono yahi use karte hain.
- [`zl/display.h`](zl/display.h) + [`libzl-display.c`](libzl-display.c): apps ki library (`libzl-display.a`).
- [`zl-display-demo.c`](zl-display-demo.c): pehla app, ungli se drawing.
- Compositor ka hissa: [`../src/display-server.c`](../src/display-server.c).

**Kaise kaam karta hai (v0):**

- Unix socket `SOCK_SEQPACKET` `/run/zl/display.sock` (env `ZL_DISPLAY_SOCKET`). Har message ek packet.
- Pixel socket pe nahi jaate: app do `memfd` buffer banata hai, fd `SCM_RIGHTS` se ek baar bhejta hai, dono `mmap` kar lete hain.
- Commit ke saath sirf badla hissa (damage). Compositor usi hisse ko scene mein (z-order ke saath) jodta hai.
- Naya buffer commit hote hi purana buffer `RELEASE`: app ab usme likh sakta hai. Isliye app aur compositor ek hi buffer pe ek saath kabhi nahi.
- Touch: ungli jis surface pe neeche aayi, uthne tak saare events usi ko, surface ke coordinates aur kernel timestamp ke saath.
- Commit mein app batata hai ki ye frame kis touch ka jawab hai (`input_ts_ns`), taaki compositor poora "touch -> app -> screen" time naap sake.

```mermaid
sequenceDiagram
    participant A as App (libzl-display)
    participant C as zl-compositor
    A->>C: HELLO
    C->>A: WELCOME (screen size, refresh)
    A->>C: SURFACE_CREATE (x, y, w, h)
    C->>A: SURFACE_CREATED (id)
    A->>C: BUFFER_ATTACH x2 (memfd fd)
    Note over C: touch aaya (evdev)
    C->>A: INPUT (x, y, down, ts)
    A->>C: COMMIT (buffer, damage, input_ts)
    C->>A: RELEASE (purana buffer)
    Note over C: vblank - margin: compose + flip
    C->>A: FRAME_DONE (ts_flip)
```

**Aage (abhi nahi):** GPU ke liye dmabuf + `IN_FENCE_FD`, transport zl-ring pe, buffer setup alag thread pe, ek app ki kai windows, keyboard.

**Abhi tak (2026-12-27):** v0 QEMU mein chal gaya, touch->app->flip p50 12.6 ms ([result](../qemu/results/2026-12-27-zl-display-app.md)).

Wapas: [compositor/](../README.md)
