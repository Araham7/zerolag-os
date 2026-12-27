# 2026-12-27: zl-compositor v0.2, touch aur mouse input screen tak

**Kya test hua:** `zl-compositor` ne evdev se (bina libinput) touch aur tablet device khole, event ka clock `CLOCK_MONOTONIC` kiya (wahi clock jo DRM flip event ka hai), aur har frame mein ungli/pointer jahan tha wahan dot banaya. Har naye input ke liye "touch se flip" time naapa: `ts_flip - ts_input` (dono kernel ke timestamp).

**Setup:** QEMU TCG, `-device virtio-gpu-pci`, aur ya to `virtio-multitouch-pci` (phone jaisa touch) ya `virtio-tablet-pci` (absolute mouse). [`send-input.py`](../send-input.py) QMP se 100 baar/second, ~3 second tak gol raasta bhejta hai.

**Chalaya:**

```sh
ZL_FRAMES=600 ZL_INPUT=touch  ZL_INPUT_TEST=1 ZL_SHOT=touch.png ./run-ui-qemu.sh
ZL_FRAMES=600 ZL_INPUT=tablet ZL_INPUT_TEST=1 ./run-ui-qemu.sh
```

**Touch (virtio-multitouch):**

```text
zl-input: /dev/input/event0 "QEMU Virtio MultiTouch" touch
send-input: 300 touch events bheje
summary: 600 flips in 7.987 s, avg 13.334 ms, min 13.334 ms, max 13.335 ms, missed vblank 0 (period 13.335 ms)
ZL-COMP-OK
input: 301 SYN_REPORT, 244 frames mein naya input dikha; touch->flip p50 20.202 ms, p99 25.625 ms, max 25.819 ms
input: aakhri jagah 288,406 
ZL-INPUT-OK
```

**Tablet (virtio-tablet):**

```text
zl-input: /dev/input/event0 "QEMU Virtio Tablet" absolute pointer
send-input: 300 tablet events bheje
summary: 600 flips in 7.987 s, avg 13.334 ms, min 13.334 ms, max 13.335 ms, missed vblank 0 (period 13.335 ms)
ZL-COMP-OK
input: 300 SYN_REPORT, 242 frames mein naya input dikha; touch->flip p50 20.253 ms, p99 25.490 ms, max 25.634 ms
input: aakhri jagah 288,406 (daba hua)
ZL-INPUT-OK
```

**Screen (touch test ka aakhri frame):** ungli utha li gayi hai isliye dot narangi hai (dabi hui ungli = laal), pichhe ki lakeer pichhli 32 jagah.

![touch input](2026-12-27-touch-input.png)

**Matlab:**

- Touch aur mouse dono ka poora raasta chal gaya: kernel evdev se compositor tak, aur compositor se screen tak. 600/600 flip, 0 missed vblank, input ke saath bhi.
- Touch se flip ka p50 ~20 ms, max ~26 ms, yaani 75 Hz pe 1.5 se 2 frame. Ye abhi ke design ki wajah se hai: input sirf flip ke turant baad ek baar padha jata hai, aur frame agle vblank pe jata hai. Frame scheduler (input ko deadline se theek pehle padhna) aur input thread ko RT core pe rakhna isse kam karenge.
- QEMU ka vblank nakli timer hai, isliye ye number asli phone panel ke nahi. Asli touch-to-photon photodiode setup se hi naapa jayega (docs/architecture.md, Layer 6).
- QEMU multitouch ki ek baat: QMP `mtt` ka `begin` sirf slot aur tracking id bhejta hai, jagah ke liye `data` type chahiye. `send-input.py` waise hi bhejta hai.
