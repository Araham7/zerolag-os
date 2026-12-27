# sdk/zl-log/: RT-safe logging (libzl-log, zl-logd, zl-log)

RT thread se log likhna bina ruke: call pe sirf ek binary record thread ke apne zl-ring mein jaata hai (format string ka pointer + args ke typed values + strings ki copy). Na malloc, na lock, na syscall, na `snprintf`. Text banana process ka background **flusher** thread karta hai (har 5 ms), aur bhejta hai **zl-logd** ko, jo saare processes ke logs ek file mein jodta hai. Ye zl-ring ka `DROP_NEWEST` + reliable reader wala pehla asli use hai (ring milestone M7).

```mermaid
flowchart LR
    RT["RT thread<br/>ZL_LOG(ZL_W, 'xrun %llu', n)"] -->|"binary record ~150 ns<br/>bhara = chhodo + gino"| R1["thread ka zl-ring<br/>DROP_NEWEST"]
    T2["doosra thread"] --> R2["apna zl-ring"]
    R1 --> FL["flusher thread (har 5 ms)<br/>text banao, ts se lagao"]
    R2 --> FL
    FL -->|"SEQPACKET"| LOGD["zl-logd<br/>naam + pid kernel se (SO_PEERCRED)"]
    FL -.->|"zl-logd nahi"| ERR["stderr"]
    LOGD --> FILE["/run/zl/log/zl.log<br/>(+ zl.log.1 rotation)"]
    FILE --> CLI["zl-log show / -f"]
```

## Use

```c
#include "zl_log.h"
zl_log_thread_init("audio-spk", 256);        /* RT loop se pehle: ring yahin banta hai */
for (;;) {
    ...
    if (underrun) ZL_LOG(ZL_W, "xrun %llu: fifo khaali", (unsigned long long)xruns);
}
```

- `ZL_LOG(level, "fmt", args...)`: level `ZL_E`, `ZL_W`, `ZL_I`, `ZL_D`. Args ke type `_Generic` se khud (int, unsigned, float/double, `char *`, pointer); 8 args tak; strings milake ~150 bytes (lambi ".." se kati). Format string literal ho.
- Formats: `%d %i %u %x %X %o %c %s %p %f %F %e %E %g %G %%`, flags, width, precision; length modifiers chalte hain (andar sab 64-bit).
- Ring bhara (flusher peeche) = naya log chhoot jaata hai, RT thread nahi rukta. Agle record ke saath line aati hai: `(N log chhoote: ring bhara tha)`.
- Env: `ZL_LOG_SINK` = `logd` (default, `/run/zl/log.sock`; na mile to stderr, har 1 s dobara), `logd:/path`, `stderr`, `file:/path`. `ZL_LOG_LEVEL` = `E|W|I|D` (default `I`).

**zl-logd:** `zl-logd [--sock P] [--file F] [--max-kb N] [--console]`. Har line ke aage process ka naam (`/proc/PID/comm`) aur pid kernel se (`SO_PEERCRED`), koi app doosre ka naam nahi le sakti. File `--max-kb` (default 1024) se badi = `zl.log` -> `zl.log.1`.

```text
  107.248573 W zl-audiod[309:315] audio-spk: xrun 59: fifo khaali, chup bajaya, phir prefill 4
```

**zl-log:** `zl-log show [-n N] [--level W] [--name zl-audiod] [-f] [--file F]` (zl.log.1 + zl.log, `-f` = naye aate raho, rotation sambhalta hai), `zl-log send LEVEL TEXT` (shell scripts ke liye).

**Kahan use ho raha hai:** zl-audiod (speaker thread ka xrun, mic band/khula), zl-sensord (filter reset, streams khule).

## Chalana

```sh
make                 # build/libzl-log.a, build/zl-logd, build/zl-log, build/zl-log-test
make test            # 6 tests + tests/cli-test.sh (4 checks)
make asan
```

## Tests

1. format: 11 formats `snprintf` se milaye (ints, `%lld`, `%zu`, hex/oct, padding, floats, strings, `%c`, `%%`, args kam = `<?>`, 8 args)
2. speed: 10 lakh `ZL_LOG` (3 args): call ka p50 / p99.9 / max, likhe + chhoote = 10 lakh
3. 64-slot ring pe 2000 logs tez: pahunche + "N log chhoote" lines ki ginti = 2000
4. 4 threads x 1000: 4000 lines, har thread ka order sahi
5. zl-logd: do processes (`app-a`, `app-b`), naam aur pid kernel se, 4 KB pe rotation, dono ki aakhri line bachi
6. zl-logd nahi: stderr pe

Natije: [`../../kernel/qemu/results/2026-12-27-zl-log.md`](../../kernel/qemu/results/2026-12-27-zl-log.md).

**Aage:** ring ko `mlock` (RT process mein page fault se bachne ke liye, abhi `mlockall` wala process hi bacha hai), zl-trace ke saath ek timeline, binary file format (text baad mein), boot ke pehle logs (zl-init) ka buffer.

Wapas: [architecture/](../../README.md)
