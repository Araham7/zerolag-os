# 2026-12-27: zl-ring push/pop trace events

**Kya bana:** tracing chalu ho (`ZL_TRACE_DIR`) to har zl-ring push aur pop apne aap ek zl-trace event banta hai. `zl-trace stats` har ring ka **push se pop tak ki latency** deta hai (processes ke paar, jaise zl-hwd -> zl-sensord), aur `zl-trace export` Perfetto mein har sample ka push se pop tak teer (flow) banata hai.

```mermaid
flowchart LR
    P["producer: zl_ring_push()<br/>event: ring NAAM, seq (commit se pehle)"] --> R["zl-ring (shared memory)"]
    R --> C["reader: zl_ring_pop()<br/>event: ring NAAM, seq"]
    P -.->|".ztr (producer ka)"| T["zl-trace stats / export"]
    C -.->|".ztr (reader ka)"| T
    T --> S["har ring: PUSH, POP,<br/>push -> pop p50/p99/max"]
    T --> F["Perfetto: push se pop tak teer"]
```

- **Kaise:** libzl-ring mein ek hook pointer (`zl_ring_trace_fn`). libzl-trace use tabhi set karta hai jab `ZL_TRACE_DIR` ho; band ho to push/pop mein sirf ek pointer check. Push aur pop ko ring ke naam (shared header mein) aur sample ke `seq` se milaya jaata hai, isliye producer aur reader alag processes mein ho sakte hain.
- **Push event commit se pehle:** pehle event commit ke baad likha tha, to tez reader ka pop event push se pehle ka dikhta tha (test 8 kabhi 498/500). Ab push ka pal hamesha pop se pehle.
- **Apne rings nahi:** zl-trace aur zl-log ke apne rings `ZL_RING_NO_TRACE` se bane hain (header feature bit, reader ko bhi pata), warna trace apna hi trace banata. Koi bhi ring yahi flag de sakta hai; `ZL_TRACE_NO_RINGS=1` se ring events band.
- Ring ka naam event ke liye copy hota hai (ring band hone ke baad bhi naam bacha rahe), har thread ka chhota cache.

```sh
cd architecture/tools/zl-trace && make test && make asan     # test 8
ZL_TRACE_DIR=/tmp/tr zl-hwd & ZL_TRACE_DIR=/tmp/tr zl-sensord & ...; zl-trace stats /tmp/tr
```

## Natije

**PC:** test 8: ek thread push, doosra pop, 500 samples: push 500, pop 500, saare seq mile, NO_TRACE ring ke 0 events, zl-trace ke apne ring ke 0, export mein 500 flow start aur 500 end; p50 ~53 us. ASan bhi pass. Demo (zl-hwd -> zl-sensord, normal priority): `/hw/gyro@1000` p50 59 us, `/hw/accel@400` p50 472 us. Accel zyada isliye ki zl-sensord accel ko gyro ke sample aane pe hi padhta hai (design se).

**QEMU arm64 TCG, poora stack ([1i/3]):**

```text
RING (push -> pop)                 PUSH      POP     P50_US     P99_US     MAX_US
/audio/out                        37113        0        0.0        0.0        0.0  (pop nahi mila: kisi ne nahi padha, ya padhne wale ka trace band)
/hw/mic/0@1000                    38259    36932      431.1     3378.7    24951.4
/hw/gyro@1000                     38431    37176      446.0     2585.4    56458.8
/hw/accel@400                     15365    14849     2152.2    19804.1    54720.1
/hw/orientation                    7427        0        0.0        0.0        0.0  (pop nahi mila: kisi ne nahi padha, ya padhne wale ka trace band)
/hw/proximity@20                    765        0        0.0        0.0        0.0  (pop nahi mila: kisi ne nahi padha, ya padhne wale ka trace band)
/hw/light@10                        382        0        0.0        0.0        0.0  (pop nahi mila: kisi ne nahi padha, ya padhne wale ka trace band)
/hw/gps@1                            38        0        0.0        0.0        0.0  (pop nahi mila: kisi ne nahi padha, ya padhne wale ka trace band)
kernel: 31654 events
```

"pop nahi mila" wale rings ko koi traced process nahi padh raha tha (`/audio/out` aur `/hw/orientation` ke reader `zl-hw`/tests bina `ZL_TRACE_DIR` ke the, light/proximity/gps ka koi reader nahi). Number emulator ke hain. Saare QEMU tests pass, kernel WARN 0.

## Kya seekha

- Ab dikhta hai der kis ring pe hai: jaise accel ka push -> pop zyada hai kyunki reader use gyro ke saath padhta hai, ring dheema nahi.
- **Buffer = latency, naap ke:** baad mein zl-play aur zl-hw (PC build) bhi libzl-trace ke saath bane. App ka ring zl-play se zl-audiod tak: PC pe buffer 8 ms ke saath push -> pop p50 7.4 ms, QEMU mein buffer 16 ms ke saath p50 14.3 ms. Jitna ring, utni der: wahi jo design kehta hai.
- `zl-trace stats` ab us ring ko bhi dikhata hai jiska sirf pop trace mein hai ("push nahi mila: likhne wale ka trace band").
