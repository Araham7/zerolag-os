# 2026-12-27: zl-display protocol v0, pehla app screen pe

**Kya test hua:** `zl-compositor --server` ne `/run/zl/display.sock` khola. Pehla app [`zl-display-demo`](../../protocol/zl-display-demo.c) (ungli se drawing) [`libzl-display`](../../protocol/libzl-display.c) se juda, 800x500 surface banayi, do memfd buffer diye (SCM_RIGHTS), aur har touch pe sirf badla hissa commit kiya. Compositor ne touch app ko bheja (surface ke coordinates mein, kernel timestamp ke saath), aur commit ke saath aaya touch time flip se ghata ke "touch se app se screen" time naapa.

**Setup:** QEMU TCG, virtio-gpu (75 Hz nakli vblank), virtio-multitouch, compositor `SCHED_FIFO 80` CPU 1 pe, margin 5 ms. App normal scheduling pe.

```sh
ZL_APP=demo ZL_FRAMES=600 ZL_INPUT_TEST=1 ZL_RT_PRIO=80 ZL_CPU=1 ZL_SHOT=app.png ./run-ui-qemu.sh
```

**Log:**

```text
zl-compositor: display 1280x800 @ 74.993 Hz, crtc 40, plane 35
zl-display: /run/zl/display.sock pe apps ka intezaar
zl-input: /dev/input/event0 "QEMU Virtio MultiTouch" touch
frame-scheduler: margin 5.000 ms, rt-prio 80, cpu 1
zl-display: app 0 juda
zl-display: app 0 ne surface 1 banayi: 800x500 at 240,150
zl-display-demo: screen 1280x800, surface 1 (800x500) at 240,150
zl-display-demo: pehla frame bheja
send-input: 300 touch events bheje
summary: 600 flips in 8.001 s, avg 13.357 ms, min 13.334 ms, max 26.669 ms, missed vblank 1 (period 13.335 ms)
frame-scheduler: render max 2.078 ms, deadline miss 1, der se jaage 0, jaagne mein max der 4.410 ms
ZL-COMP-OK
zl-display: 1 apps aaye, 295 commits
zl-display: touch->app->flip p50 12.574 ms, p99 26.127 ms, max 98.649 ms (294 samples)
ZL-DISPLAY-OK
zl-display: app 0 chala gaya
zl-display-demo: 301 inputs, 295 commits, 127 frame_done
```

**Screen:** app ki window, nakli ungli ka gol raasta app ne khud banaya (compositor ka apna dot band, kyunki app screen pe hai).

![zl-display app](2026-12-27-zl-display-app.png)

**Matlab:**

- Poora raasta chal gaya: kernel touch -> compositor -> app (socket) -> app ka buffer (shared memory, koi copy socket pe nahi) -> compositor scene -> screen. 301 touch app tak gaye, 295 commits.
- Touch se app se screen ka p50 **12.6 ms**, yaani app ke beech aane se aam frame mein koi extra der nahi (compositor ke apne dot jitna, 12.4 ms). p99 26 ms (2 frame), aur ek baar 98.6 ms: shuruaat ka pehla touch, jab app ka code pehli baar chala (page faults); baad mein dekhna hai.
- 600 mein 1 deadline miss: compositor ek baar 4.4 ms der se jaaga (QEMU TCG ka timer jitter).
- Ek kami pakdi aur theek ki: `mlockall(MCL_FUTURE)` se app ke naye buffer ka mmap poora lock hota tha aur compositor ~130 ms ruk gaya. Ab sirf `MCL_CURRENT`; app buffer ka setup baad mein alag thread pe jayega.
- Ek niyam test mein dikha: ungli jis window pe neeche aayi, uthne tak saare touch usi ko jaate hain. Agar ungli app ki window aane se pehle neeche thi, to wo touch app ko nahi milta (Android jaisa hi). Isliye test app ka pehla frame aane ke baad hi touch bhejta hai.
- Bina app wala purana test bhi dobara chala: 600/600 flip, 0 miss, touch->flip p50 12.4 ms (kuch nahi bigda).
