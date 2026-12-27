# tools/zl-trace/: ek timeline (libzl-trace + zl-trace)

Kernel ke events (scheduler, IRQ) aur apne daemons ke events (period, sample, xrun ...) **ek hi timeline** pe, taaki dikhe ki kaunsa kaam kab chala, kis CPU pe, aur kisne kise roka. Timeline Perfetto (`ui.perfetto.dev`) ya `chrome://tracing` mein khulti hai.

```mermaid
flowchart LR
    subgraph USER["apps / daemons (ZL_TRACE_DIR=DIR)"]
        A["ZL_TRACE_BEGIN/END, INSTANT, COUNTER<br/>~55 ns, band ho to ~1 ns"] --> R["har thread ka zl-ring<br/>DROP_NEWEST"]
        R --> FL["background thread"] --> Z["DIR/naam-pid.ztr"]
    end
    subgraph KERNEL["kernel (ftrace)"]
        K["sched_switch, sched_wakeup,<br/>irq_handler_entry/exit<br/>trace_clock = mono"] --> KT["DIR/kernel.txt"]
    end
    Z --> EX["zl-trace export"]
    KT --> EX
    EX --> J["trace.json -> Perfetto"]
    Z --> ST["zl-trace stats: p50/p99/max"]
    KT --> ST
```

**Ek ghadi:** userspace ka `ts` `CLOCK_MONOTONIC` hai, aur `zl-trace record` kernel ka `trace_clock` `mono` karta hai, isliye dono bina jode ek line pe aate hain (QEMU test 7 ye jaanchta hai).


**zl-ring events (27 Dec):** tracing chalu ho to har zl-ring push aur pop bhi event banta hai (libzl-ring ka hook, band ho to ek pointer check). `zl-trace stats` mein har ring ki line: `RING (push -> pop) PUSH POP P50_US P99_US MAX_US`, processes ke paar (ring ke naam + seq se milaya). Export mein har sample ka push se pop tak teer. `ZL_RING_NO_TRACE` wale rings (zl-trace, zl-log ke apne) nahi aate; `ZL_TRACE_NO_RINGS=1` se sab ring events band. [result](../../kernel/qemu/results/2026-12-27-zl-ring-trace.md)

## Use

```c
#include "zl_trace.h"
zl_trace_thread_init("audio-spk", 4096);      /* RT loop se pehle */
for (;;) {
    ZL_TRACE_BEGIN("period");
    ...
    if (xrun) ZL_TRACE_INSTANT("xrun");
    ZL_TRACE_COUNTER("fifo", depth);
    ZL_TRACE_END("period");
}
```

Tracing sirf tab chalu hai jab process `ZL_TRACE_DIR=/dir` ke saath shuru ho; warna har macro ek int check hai. Naam string literal ho (pointer record hota hai). Ring bhara = event chhoot jaata hai (RT thread nahi rukta), ginti `.ztr` mein (`D` record) aur `stats` mein `!!`.

**Kahan events hain:** zl-hwd (`sample`: har producer ka ek sample banana + push), zl-sensord (`madgwick`), zl-audiod (`period`, `xrun`, `fifo` counter).

## zl-trace CLI

```sh
zl-trace record --out DIR [--secs 3] [--cpus 2-3]   # kernel ftrace -> DIR/kernel.txt (root, tracefs)
zl-trace export DIR -o trace.json                    # DIR ki .ztr + kernel.txt -> Perfetto JSON
zl-trace stats DIR                                   # BEGIN/END ka p50/p99/max, instants, counters, har CPU switches/IRQs
```

Poora tareeka (QEMU init ka [1i/3] yahi karta hai):

```sh
ZL_TRACE_DIR=/tmp/tr zl-hwd &  ZL_TRACE_DIR=/tmp/tr zl-sensord &  ZL_TRACE_DIR=/tmp/tr zl-audiod &
zl-trace record --out /tmp/tr --secs 2
zl-trace stats /tmp/tr ; zl-trace export /tmp/tr -o /tmp/tr/trace.json
```

**`.ztr` format** (little-endian): header `"ZLTR"` u32 version u32 pid char comm[16]; records `N` (naam id), `T` (thread naam), `E` (u8 type, u16 id, u32 tid, u64 ts_ns, i64 value), `D` (u32 tid, u64 chhoote). Poora: [`include/zl_trace.h`](include/zl_trace.h).

JSON mein: har process ka apna group, har thread ki apni line; kernel "kernel (CPUs)" group mein har CPU ki line (kaunsa task chala, `X` slices) aur "CPU N irq" line.

## Tests (`make test`)

1. `ZL_TRACE_DIR` ke bina: tracing band, folder nahi banta
2. 2 threads: BEGIN/END 1000 + 500, INSTANT 10, COUNTER 1000, thread naam, `stats` (work ~50 us)
3. export: JSON ke brackets sahi, 1500 `B` events
4. 64-slot ring pe 10000 events: likhe + chhoote = 10000
5. speed: chalu / band ek event ka samay
6. `kernel.txt` padhna: switch, irq, wakeup; CPU 2 pe 300 us ka slice
7. (root + tracefs, QEMU) kernel record ke saath user events: dono ka samay overlap karta hai, kernel ne unhi threads ke switches dekhe
8. zl-ring: ek thread push, ek pop, 500 samples: 500 push + 500 pop events, saare seq mile, `NO_TRACE` ring aur zl-trace ke apne rings ke 0 events, export mein 500 teer, stats mein push -> pop latency

`make asan`: AddressSanitizer + UBSan.

Natije: [`../../kernel/qemu/results/2026-12-27-zl-trace.md`](../../kernel/qemu/results/2026-12-27-zl-trace.md).

**Aage:** zl-hw aur zl-play mein bhi libzl-trace (har reader dikhe), zl-compositor ke frame/flip events (touch-to-photon), binary ftrace (`trace_pipe_raw`) taaki bade trace sasti padhe, zl-ctl latency ke saath jodna.

Wapas: [architecture/](../../README.md)
