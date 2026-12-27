# 2026-12-27: zl-ring crash handling (M6), PC aur QEMU arm64

Mic ya sensor ka data likhne wala program (producer/broker) achanak mar jaaye to app ko pata chale, aur zl-init jab naya program chalaye to app bina khud restart hue naye ring se jud jaaye. App ke liye naya aasaan API: `zl_stream` ([`zl_ring_ctl.h`](../../../ring/include/zl_ring_ctl.h), [`src/zl_ring_stream.c`](../../../ring/src/zl_ring_stream.c)).

```mermaid
flowchart TB
    A["app: zl_stream_pop / zl_stream_wait"] --> Q{"kya hua?"}
    Q -->|"data hai"| D["sample (badlaav ke baad pehle pe ZL_F_DISCONT)"]
    Q -->|"EVENT MOVED<br/>(producer ne naya ring banaya)"| M["naye fds attach, purana chhodo<br/>socket wahi, reconnect nahi"]
    Q -->|"socket EOF<br/>(broker kill -9)"| R["backoff 10, 20, 40 .. 200 ms<br/>connect + OPEN dobara"]
    R -->|"retry_ms mein lauta"| D
    R -->|"nahi lauta"| X["-ENOTCONN"]
    Q -->|"EVENT CLOSED<br/>(node jaan bujh ke hataya)"| P["-EPIPE, reconnect nahi"]
    M --> D
```

Mara hua producer futex pe kisi ko nahi jagata, isliye `zl_stream_wait` har `check_ms` (default 100 ms) pe socket bhi dekhta hai. Data aane pe jaagna pehle jaisa turant hai. Producer naya ring banaye to `zl_ring_server_replace_node()` har reader ko `EVENT MOVED` aur naye fds bhejta hai; purana ring `zl_ring_close()` karne se us pe soye readers turant jaagte hain.

| Cheez | Value |
|---|---|
| Test | [`tests/zl-ring-crash-test.c`](../../../ring/tests/zl-ring-crash-test.c): broker (server + producer, ~2 kHz) aur har app alag process; parent zl-init jaisa: broker ko `kill -9`, 200 ms baad naya broker |
| Kernel | zl-kernel `zl/7.3.y` e2d66c4, koi kernel change nahi |
| QEMU boot | `ZL_TEST=ring ZL_ISOL=2-3 EXTRA="zl.dur=2 zl.ringn=100000" ./run-qemu.sh` (hissa `[1c/3]`) |

## Nateeja

PC (x86_64, 2 baar + ASan/UBSan) aur QEMU arm64: **6/6 PASS**, kernel WARN 0.

| Test | QEMU arm64 |
|---|---|
| broker `kill -9` + 200 ms baad naya broker | app khud wapas judi: reconnect 1, `ZL_F_DISCONT` ek baar, restart ke baad 752 samples, sabse bada gap 397 ms (200 ms jaan bujh ke restart ka waqt + judne ka), order galat 0, torn 0, fd leak 0 |
| producer beech write mein mara (reserve ke baad, commit se pehle `SIGKILL`) | aakhri sample 299, adhoora 300va **kabhi nahi mila**, torn 0, phir naye broker se 200 samples |
| producer ne naya ring banaya (`EVENT MOVED`) | moves 1, reconnect 0, DISCONT 1, naye ring se 526 samples, purane ring ke reader pages free |
| node jaan bujh ke hataya | app ko `-EPIPE`, koi bekaar reconnect nahi |
| broker wapas nahi aaya (`retry_ms` 800) | app ko `-ENOTCONN` 1031 ms baad, atki nahi, fd leak 0 |
| 4 apps ek saath, broker restart | 4/4 wapas judi |

PC pe: restart gap 361 ms, MOVED gap 23 ms (test ke broker thread ka 10 ms poll bhi isme hai).

## Seekh

- Sealed memfd ko naya process dobara RW map nahi kar sakta, isliye producer ke restart pe hamesha naya ring banta hai. Purane ring mein adhoora slot (odd seq) bacha rehta hai, aur reader use kabhi accept nahi karta.
- App ka kaam sirf `-EPIPE` (node gaya) aur `-ENOTCONN` (system mein dikkat) sambhalna hai. Baaki sab `zl_stream` khud karta hai.
- Recovery usi thread mein hoti hai jo `pop`/`wait` bulata hai. Isolated RT thread wale app ke liye ye baad mein ek alag helper thread mein le jaana behtar hoga (khula sawaal).

Wapas: [qemu/](../README.md)
