# ring/proto/: control plane protocol

Control socket ka binary TLV protocol: message header, TLV tags, message types (HELLO, OPEN, OPEN_ACK, CLOSE, ERROR, STATS, BUF_POOL ...), aur version rules. Client `sdk/libzl` mein, server zl-hwd aur services mein. Spec: [`../zl-ring.md`](../zl-ring.md) ka "Control plane" section.

Wapas: [architecture/](../../README.md)
