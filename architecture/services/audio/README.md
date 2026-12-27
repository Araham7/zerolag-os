# services/audio/: zl-audiod

Mic, speaker aur (aage) app streams ka mix. **Abhi kya bana hai (2026-12-27):** pehla rasta mic -> gain + limiter -> speaker, 1 ms period, sim board pe (zl-hwd ka nakli mic, aur speaker ki jagah DAC jaisi 1 ms ghadi). Asli phone pe speaker thread ALSA mmap ka period loop banega.

```mermaid
flowchart LR
    HWD["zl-hwd<br/>/hw/mic/0 (48 kHz, 1 ms blocks)"] -->|"zl-ring + zl-capd token"| MT["mic thread<br/>(zl_stream: crash pe reconnect)"]
    MT -->|"SPSC fifo<br/>prefill 2 blocks"| ST["speaker thread (RT)<br/>har 1 ms: 1 block"]
    ST --> G["gain + limiter"]
    G --> SPK["speaker<br/>(sim: 1 ms ghadi)"]
    G --> MON["/audio/out<br/>monitor ring"]
    ST -.->|"fifo khaali"| XR["xrun: chup bajao,<br/>phir prefill"]
```

**Do threads kyun:** mic ka kaam block ho sakta hai (futex wait, zl-hwd crash pe reconnect, token maangna). Speaker thread kabhi block nahi hota: har 1 ms pe fifo se ek block leta hai. Fifo khaali = **xrun** (chup bajta hai, ginti badhti hai, phir se prefill). Fifo `prefill + 4` se zyada bhar jaaye (latency badh rahi) to purane blocks chhode jaate hain.

## Chalana

```sh
make                 # build/zl-audiod, build/zl-audio-test
make test            # 7 tests: zl-capd + zl-hwd (sim mic) + zl-audiod alag processes
make asan
./build/zl-audiod --gain-db -6 --prefill 2 --cpu 3 --fifo 80
cat /run/zl/audio    # halat
```

Options: `--hw-sock`, `--cap-sock`, `--mic NODE` (default `/hw/mic/0`), `--out-sock` (default `/run/zl/audio.sock`), `--status` (default `/run/zl/audio`), `--gain-db`, `--limit 0..1` (default 0.9), `--prefill N` (default 2), `--max-fill N` (default prefill + 4), `--cpu`, `--fifo`, `--no-mlock`. zl-init manifest: [`../../kernel/qemu/test-services/10-audio.toml`](../../kernel/qemu/test-services/10-audio.toml) jaisa (`zl_service_ready`, watchdog).

**Halat file (`/run/zl/audio`):**

```text
state chal_raha
mic chalu
periods 1520  played 1498  silence 2  xruns 0  dropped 0  limited 0  late_ticks 0  fifo 1  prefill 2
latency_us p50 1207 p99 1207 ...     # mic ke sample ke pal se speaker tick tak
wake_us p50 100 p99 242 ...          # speaker thread tick se kitna der jaaga
```

(asli file mein har key apni line pe.)

## Tests (`make test`, arg: `CPU FIFO PREFILL MIC_CPU [emu]`)

1. mic -> speaker chalu, xruns nahi
2. latency: mic ke pal se speaker tak (prefill + 2 ms se kam), aur speaker thread ka wake
3. `/audio/out`: koi block drop/dup nahi (mic blocks ke ts 1 ms ke), -6 dB gain (peak 4106), 1 kHz tone
4. limiter: +12 dB pe peak 29490 (0.9), ek bhi sample clip nahi
5. zl-hwd `kill -9`: zl-audiod zinda, chup bajta hai (xrun gina), naye zl-hwd pe awaaz wapas, pehle block pe `ZL_F_DISCONT`
6. zl-capd nahi: mic "ijazat_nahi", sirf chup, crash nahi
7. `SIGTERM`: saaf band, socket hata

`emu` (QEMU TCG): latency, xrun aur drop sirf naape jaate hain, jaanche nahi, kyunki emulator mein thread 5-9 ms tak der se jaagta hai. Natije: [`../../kernel/qemu/results/2026-12-27-zl-audiod.md`](../../kernel/qemu/results/2026-12-27-zl-audiod.md).

**Logs:** speaker thread ka har xrun aur mic band/khula [zl-log](../../sdk/zl-log/README.md) se (RT-safe): `zl-log show --name zl-audiod`.

**Aage:** app ke playback streams (app -> zl-audiod ka ulta ring), mixer, ALSA mmap backend, `SCHED_DEADLINE` budget, asli phone pe loopback se round-trip.

Design: [`docs/architecture.md`](../../../docs/architecture.md), "Layer 7: Media services".

Wapas: [architecture/](../../README.md)
