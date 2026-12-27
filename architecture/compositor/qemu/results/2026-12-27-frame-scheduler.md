# 2026-12-27: frame scheduler, touch se flip ka time aadha

**Kya badla:**

- [`frame-scheduler.c`](../../src/frame-scheduler.c): agla vblank = pichhla flip + period. Compositor `vblank - margin` tak `clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME)` se sota hai, phir sabse taaza touch padh ke frame banata aur commit karta hai.
- **Damage tracking:** background + window ek baar "base" tasveer mein banti hai. Har buffer ke liye yaad rahta hai ki pichhli baar kahan dot/lakeer banayi thi; agli baar sirf wahi chhote hisse base se wapas copy hote hain. Poori screen har frame dobara banane mein QEMU TCG pe ~12 ms lagte the, ab ~1 ms.
- RT: `--rt-prio 80 --cpu 1` se compositor `SCHED_FIFO` pe, CPU 1 pe pin, aur `mlockall`.

**Setup:** QEMU TCG, virtio-gpu (75 Hz nakli vblank, period 13.33 ms), virtio-multitouch, [`send-input.py`](../send-input.py) se 100 Hz nakli ungli. Har run: `ZL_FRAMES=600 ZL_INPUT_TEST=1 ZL_RT_PRIO=80 ZL_CPU=1 ZL_MARGIN_US=<margin> ./run-ui-qemu.sh`.

| Margin | Render max | Deadline miss | Touch->flip p50 | p99 | max |
|---|---|---|---|---|---|
| 0 (purana: flip ke turant baad) | 1.1 ms | 0 | 20.1 ms | 25.5 ms | 25.7 ms |
| 3 ms | 1.0 ms | 7 / 600 | 10.4 ms | 27.3 ms | 29.0 ms |
| **5 ms (naya default)** | 1.0 ms | **0 / 600** | **12.4 ms** | **17.8 ms** | **17.8 ms** |

Damage tracking se pehle 3 ms margin pe 497/600 deadline miss the (render 12.8 ms, margin mein fit nahi hota tha).

**5 ms ka log:**

```text
frame-scheduler: margin 5.000 ms, rt-prio 80, cpu 1
summary: 600 flips in 7.987 s, avg 13.334 ms, min 13.334 ms, max 13.335 ms, missed vblank 0 (period 13.335 ms)
frame-scheduler: render max 0.982 ms, deadline miss 0, der se jaage 0, jaagne mein max der 2.082 ms
ZL-COMP-OK
input: 301 SYN_REPORT, 244 frames mein naya input dikha; touch->flip p50 12.351 ms, p99 17.813 ms, max 17.826 ms
ZL-INPUT-OK
```

**Matlab:**

- Touch se flip ka sabse bura time 25.7 se 17.8 ms, aur p99 25.5 se 17.8 ms. 5 ms margin pe ek bhi deadline nahi chhooti.
- 3 ms pe p50 aur kam (10.4 ms) hai, par QEMU TCG mein jaagne mein ~1-2 ms ki der aati hai, isliye kuch frame chhoot jaate hain aur p99 bigad jata hai. Isliye default 5 ms rakha.
- Margin phone pe asli panel aur asli timer jitter dekh ke dobara tune karna hai (wahan 2-3 ms chal sakta hai). QEMU ke number sirf tareeka sahi hai ye dikhate hain.

![frame scheduler](2026-12-27-frame-scheduler.png)
