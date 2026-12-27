# ring/proto/: control plane protocol

[`zl_ring_proto.h`](zl_ring_proto.h) + [`zl_ring_proto.c`](zl_ring_proto.c) (27 Dec): bina malloc parser, fixed-buffer builder, `SCM_RIGHTS` ke saath send/recv (`MSG_CMSG_CLOEXEC`, `MSG_TRUNC`/`MSG_CTRUNC` pe saare fds band). zl-capd ke types bhi isi framing mein: `CAP_REQ`, `CAP_GRANT`, `CAP_VERIFY`, `CAP_OK`, `CAP_REVOKE`, `CAP_REVOKE_ACK` aur tags `UID`, `VERBS`, `EXPIRES_MS`, `TOKEN_ID`. Design se ek badlaav: `START`/`START_ACK` (client fds check kar le tab reader active) aur `CLOSE_ACK`. Tests: [`../tests/zl-ring-ctl-test.c`](../tests/zl-ring-ctl-test.c), [result](../../kernel/qemu/results/2026-12-27-zl-ring-ctl.md).

Control socket ka binary TLV protocol: message header, TLV tags, message types (HELLO, OPEN, OPEN_ACK, CLOSE, ERROR, STATS, BUF_POOL ...), aur version rules. Client `sdk/libzl` mein, server zl-hwd aur services mein. Spec: [`../zl-ring.md`](../zl-ring.md) ka "Control plane" section.

Wapas: [architecture/](../../README.md)
