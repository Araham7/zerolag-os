# services/camd/: zl-camd (camera)

Camera ke frames bina copy kiye apps tak. Kernel ka V4L2 driver frame ko buffer mein likhta hai; zl-camd wahi buffer (dmabuf) app ko de deta hai, sirf padhne ke liye. Har frame pe app ke paas sirf ek chhota sandesh jaata hai: kaunsa buffer, seq aur timestamp. Isliye 640x360 ka frame (450 KB) ho ya 12 MP ka, kaam utna hi.

```mermaid
flowchart LR
    S["sensor"] --> K["kernel V4L2 driver<br/>(phone: CAMSS, test: vivid)"]
    K -->|"DQBUF"| D["zl-camd"]
    D -->|"shuru mein: 8 dmabuf fds (sirf padhna)"| A1["app 1"]
    D -->|"har frame: index, seq, ts"| A1
    D --> A2["app 2 (wahi buffer)"]
    A1 -->|"REL"| D
    A2 -->|"REL"| D
    D -->|"sab ne chhoda: QBUF"| K
```

- **Camera band jab koi app nahi:** pehla app aate hi streaming chalu, aakhri jaate hi band (privacy aur bijli). `/run/zl/camera` mein `state on` UI ke privacy nishaan ke liye.
- **Dheema app camera nahi rokta:** ek app max 2 frames pakad sakta hai; zyada hon to naye frames use skip (gina jaata hai), baaki apps ko milte rahte. Ek saath 3 apps (8 buffers mein se 2 hamesha driver ke paas).
- **Crash:** app gaya to uske pakde buffers wapas.
- **Ijazat:** root aur `--allow-uids` wale system uids (jaise compositor) seedha; baaki har app ko [zl-capd](../cap/README.md) ka token chahiye (node `/hw/camera/back`, read+stream, rate = fps). User ijazat wapas le (`zl-cap revoke`) to us app ko turant `EKEYREVOKED` aur camera band agar wahi aakhri tha. Buffer pe likhna mana (dmabuf `O_RDONLY`).

```sh
zl-camd [--dev /dev/video0] [--size 640x360] [--fourcc YUYV] [--fps 30] [--allow-uids 1000] [--node /hw/camera/back]
zl-cam                        # halat: state, format, fps, har app ke frames/skip
zl-cam grab photo.ppm 30      # 30-va frame ki photo (YUYV -> RGB)
zl-cam bench 90               # fps aur zl-camd -> app ki der
```

App ke liye library (`src/libzl_cam.c`): `zl_cam_open_token` (zl-capd token ke saath), `zl_cam_next` (frame + mapping), `zl_cam_release`, `zl_cam_buf_fd` (dmabuf seedha GPU/encoder ko).

Test: [`tests/zl-cam-test.c`](tests/zl-cam-test.c), QEMU arm64 test kernel ke nakli camera (vivid) pe 9/9 ([result](../../kernel/qemu/results/2026-12-27-zl-camd.md)).

**Phone pe baaki (bina phone ke nahi ho sakta):** asli sensor (CAMSS + sensor driver, board fragment), RAW Bayer se software ISP (debayer, white balance, noise filter GPU shader se), focus/exposure controls, asli latency (sensor se app tak). Aage: zl-ui/compositor mein seedha dmabuf preview (UI track).

Wapas: [architecture/](../../README.md)
