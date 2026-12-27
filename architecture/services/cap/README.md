# services/cap/: zl-capd, ijazat ke tokens (Layer 9)

zl-capd tay karta hai ki kaunsi app mic, camera, location jaise node khol sakti hai. Ijazat ek **token** hai jo file descriptor hai: zl-capd ek socketpair banata hai, ek end apne paas rakhta hai aur doosra app ko deta hai. App ise bana ya guess nahi kar sakti, kernel iski guarantee deta hai.

```mermaid
sequenceDiagram
    participant A as app (uid 1000)
    participant C as zl-capd
    participant B as broker (zl-ring server, aage zl-hwd)
    A->>C: CAP_REQ "/hw/mic" (cap.sock)
    Note over C: SO_PEERCRED uid; caps.conf mein grant? (user ne haan bola)
    C-->>A: CAP_GRANT + token fd (socketpair ka app wala end)
    A->>B: OPEN "/hw/mic" + token fd
    B->>C: CAP_VERIFY + token fd + app ka uid (cap-verify.sock)
    Note over C: fstat (st_dev, st_ino) se token dhoondho: uid, node, verbs, rate, muddat
    C-->>B: CAP_OK (ya EPERM / ERANGE / EKEYEXPIRED / EKEYREVOKED + wajah)
    B-->>A: OPEN_ACK + ring fds (ya ERROR + wajah)
    Note over C: zl-cap revoke 1000 /hw/mic (ya muddat khatam)
    C-)B: CAP_REVOKE event
    B-)A: EVENT REVOKED: zl_stream -EPERM
```

## Files

| File | Kaam |
|---|---|
| [`include/zl_cap.h`](include/zl_cap.h) | `libzl-cap` API: `zl_cap_request` (app), `zl_cap_verify` + revoke events (broker), `zl_cap_revoke` (admin), `zl_cap_ring_authorize` (zl-ring server ka hook) |
| [`src/zl_cap.c`](src/zl_cap.c) | library |
| [`src/zl_capd.c`](src/zl_capd.c), [`zl-capd.c`](zl-capd.c) | daemon |
| [`zl-cap.c`](zl-cap.c) | CLI: `zl-cap request NODE [RATE]`, `zl-cap revoke UID [NODE]` |
| [`tests/zl-cap-test.c`](tests/zl-cap-test.c) | test (root chahiye, apps alag uid pe) |

Protocol: zl-ring ka hi TLV framing ([`../../ring/proto/`](../../ring/proto/README.md)), naye types `CAP_REQ/GRANT/VERIFY/OK/REVOKE/REVOKE_ACK` aur tags `UID, VERBS, EXPIRES_MS, TOKEN_ID`.

## Config (`/etc/zl/caps.conf`)

```
# grant = user ne haan bola. Bina grant ke koi token nahi.
grant uid=1000 node=/hw/mic verbs=read,stream max_rate=48000
grant uid=1000 node=/hw/gyro max_rate=100          # rate bhi ijazat hai
grant uid=1002 node=/hw/sensors/* max_rate=200     # "/*" = folder ke andar sab
grant uid=1003 node=/hw/mic expires_s=3600         # 1 ghante ki ijazat
verifier uid=0                                     # kaun broker token check kar sakta hai
```

Sockets: `/run/zl/cap.sock` (sab apps), `/run/zl/cap-verify.sock` (0600 + `verifier` uid list). Halat `/run/zl/caps` (TOKEN, UID, NODE, MAX_RATE, EXPIRES_MS, STATE).

## Broker mein kaise jodein

```c
struct zl_cap_verifier *v;
zl_cap_verifier_connect(ZL_CAP_VERIFY_SOCK, &v);
struct zl_ring_server_opts so = { .path = "/run/zl/hw.sock", .authorize = zl_cap_ring_authorize, .auth_ctx = v };
struct zl_node_policy mic = { .any = 1, .require_token = 1 };   /* token ke bina OPEN nahi */
/* broker loop: */
zl_ring_server_run_once(srv, 5);
while (zl_cap_verifier_next_revoke(v, &uid, node, sizeof node) == 1) zl_ring_server_revoke(srv, uid, node);
```

## Test (27 Dec)

PC aur QEMU arm64: 8/8 pass. Chori ka token, nakli token, galat node, zyada rate, bina grant sab mana; 1 s wala token ~1 s pe chalta stream band karta hai; revoke ke ~21 ms (QEMU) mein chalta stream band. [Result](../../kernel/qemu/results/2026-12-27-zl-capd.md).

Wapas: [services/](../README.md)
