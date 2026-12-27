# sdk/libzl/: C API

`zl_contract_load`, `zl_admit`, `zl_stream_open`, `zl_stream_wait`, `zl_cycle_end`. Andar se ye zl-ring ka client hai: control socket se fds leta hai aur `libzl-ring` se padhta hai. seccomp aur Landlock profiles bhi yahi lagata hai. Baad mein C++/Rust bindings.

Abhi ka pehla hissa (27 Dec): [`../../init/zl-init/zl_service.h`](../../init/zl-init/zl_service.h), `zl_service_ready()` (memory lock + zl-init ko "ready"). Baad mein ye libzl ka hissa banega.

Wapas: [architecture/](../../README.md)
