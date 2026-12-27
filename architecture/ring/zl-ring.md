# zl-ring: poora design (v1 draft)

24 Dec 2026 · Araham Abeddin

Status: design draft. Code abhi nahi likha gaya. Jahan number ya behaviour naapa nahi gaya, wahan **(guess)** likha hai; jahan kisi kernel feature ka version bataya hai aur check karna baaki hai, wahan **(check)** likha hai.

zl-ring ZeroLag OS ka "data ka highway" hai: ek process sample likhta hai, doosre process use padhte hain, bina copy ke (shared memory), bina syscall ke (jab tak kisi ko jagana na ho), aur har sample apne timestamp ke saath. Ye doc [`docs/architecture.md`](../../docs/architecture.md) ke "Layer 5: zl-ring IPC" section ko poori detail mein kholta hai. Jahan is doc ka design us section se alag hai, wo [aakhri hisse](#architecturemd-se-kya-badla) mein likha hai.

## Sections

1. [Kya hai aur kya nahi](#kya-hai-aur-kya-nahi)
2. [Shabd](#shabd)
3. [Poora naksha](#poora-naksha)
4. [Memory layout](#memory-layout)
5. [Position aur seq encoding](#position-aur-seq-encoding)
6. [Policies: overwrite ya drop](#policies-overwrite-ya-drop)
7. [Producer ka algorithm](#producer-ka-algorithm)
8. [Reader ka algorithm](#reader-ka-algorithm)
9. [Memory ordering: kyun sahi hai](#memory-ordering-kyun-sahi-hai)
10. [Intezaar aur jagaana](#intezaar-aur-jagaana)
11. [Bada data: dmabuf descriptors](#bada-data-dmabuf-descriptors)
12. [Control plane](#control-plane)
13. [Security](#security)
14. [Failure aur crash cases](#failure-aur-crash-cases)
15. [Versioning](#versioning)
16. [libzl-ring API](#libzl-ring-api)
17. [Ring ka size kaise chunein](#ring-ka-size-kaise-chunein)
18. [Performance targets](#performance-targets)
19. [Test plan](#test-plan)
20. [Benchmark plan (laptop pe)](#benchmark-plan-laptop-pe)
21. [Banane ka order](#banane-ka-order)
22. [zl-ring v2: aage ka design](#zl-ring-v2-aage-ka-design)
23. [Khule sawaal](#khule-sawaal)
24. [architecture.md se kya badla](#architecturemd-se-kya-badla)
25. [Sources](#sources)

## Kya hai aur kya nahi

**Goals:**

1. **Ek likhne wala, kai padhne wale (SPMC):** har ring ka ek hi producer thread. Har reader ko har sample milta hai (broadcast), sabka apna `tail`.
2. **Producer kabhi nahi rukta:** koi reader kitna bhi dheema ho, producer ka push fixed time mein khatam hota hai. Dheema reader sirf apna data khota hai, aur use pata chalta hai kitna khoya.
3. **Hot path pe zero syscall, zero malloc, zero page fault:** push aur pop sirf memory loads/stores. Syscall sirf tab jab koi reader so raha ho aur use jagana ho.
4. **Har sample ka timestamp:** `ts_ns` hardware ke paas liya gaya (driver IRQ ya kernel buffer se), taaki har hop ki latency naapi ja sake.
5. **Crash-safe:** koi reader ya producer kabhi bhi mar jaaye, baaki ka data galat nahi padha jaata, aur system bina reboot ke theek ho jaata hai.
6. **Security:** reader ring ka data sirf padh sakta hai, likh nahi sakta; koi app doosri app ke reader state ko chhoo nahi sakti; ring zl-capd ke token ke bina nahi milta.
7. **Portable:** pura design laptop (x86_64) pe bhi chalta hai, taaki Phase 0 phone ke bina ho sake. ARM64 pe bhi wahi code.

**Non-goals (v1 mein nahi):**

- Kai producers ek ring pe (MPMC). Do sources hain to do rings.
- Machine ke bahar (network). Wo zl-linkd (Layer 10) ka kaam hai, jo zl-ring ka ek normal reader hai.
- Har reader ke liye guaranteed delivery. Reliable reader sirf `DROP_NEWEST` policy mein aur sirf trusted readers ke liye (dekho [Policies](#policies-overwrite-ya-drop)).
- Bade buffers ki copy. Camera frame, display buffer ring mein copy nahi hote, sirf unka descriptor jaata hai.

## Shabd

| Shabd | Matlab |
| --- | --- |
| producer | wo ek thread jo ring mein likhta hai (jaise zl-hwd ka iio backend thread) |
| reader | ring padhne wala; ek process mein ek ring ke kai reader handle ho sakte hain, par har handle ek hi thread use kare |
| broker | jo ring banata hai, readers ko jodta hai aur control socket chalata hai. Aksar producer ka hi process (zl-hwd, zl-audiod) |
| position | har sample ka 64-bit number, 0 se shuru, kabhi wrap nahi hota |
| slot | ring ka ek dabba, fixed size. Position `p` slot `p & (slot_count - 1)` mein jaata hai |
| head | agla position jo producer likhega. `head` se pehle ke saare positions publish ho chuke |
| tail | kisi reader ka agla position jo wo padhega |
| lost | reader ke wo positions jo overwrite ho gaye padhne se pehle |
| dropped | producer ke wo samples jo `DROP_NEWEST` mein jagah na hone se likhe hi nahi gaye |
| epoch | producer ke restart ka counter (same process ke andar backend dobara start hua) |
| data region | ek memfd: header page + saare slots. Sirf producer likhta hai |
| reader page | har reader ka apna chhota memfd (4 KiB). Sirf wahi reader likhta hai |

## Poora naksha

Ek stream (jaise `/hw/gyro` 1 kHz) ke liye teen cheezein hoti hain: control socket (kabhi kabhi ki baat), data region (samples), aur har reader ka reader page (uska tail aur "main so raha hoon" flag).

```mermaid
flowchart LR
    subgraph BROKER["broker process: zl-hwd"]
        BE["backend thread = producer, RT core"]
        SRV["control server: /run/zl/hw.sock"]
    end
    subgraph SHM["shared memory"]
        DATA["data memfd: header page + slots<br/>producer RW, readers RO"]
        RP1["reader page 0<br/>reader 0 RW, producer RO"]
        RP2["reader page 1<br/>reader 1 RW, producer RO"]
    end
    subgraph APP1["app A"]
        R1["reader 0 thread"]
    end
    subgraph APP2["app B"]
        R2["reader 1 thread"]
    end
    SRV <-->|"SEQPACKET + SCM_RIGHTS: OPEN, fds"| R1
    SRV <-->|"SEQPACKET + SCM_RIGHTS"| R2
    BE -->|"slot likho, head++"| DATA
    DATA -->|"padho"| R1
    DATA -->|"padho"| R2
    R1 -->|"tail, in_wait"| RP1
    R2 -->|"tail, in_wait"| RP2
    RP1 -.->|"in_wait dekho"| BE
    RP2 -.->|"in_wait dekho"| BE
    BE -.->|"FUTEX_WAKE sirf jab koi so raha ho"| R1
```

**Ek ring = ek node + ek rate + ek permission group.** Ek ring ke saare readers ko bilkul same data milta hai. Isliye:

- App A ko gyro 1 kHz aur app B ko 100 Hz mila hai, to do rings bante hain. Producer hardware ko 1 kHz pe chalata hai aur 100 Hz wale ring mein decimate karke likhta hai. Ek hi ring hota to B ko bhi 1 kHz data dikhta, jo uski permission se zyada hai.
- Mic, camera aur location jaise sensitive nodes ke liye har app ka apna ring (sharing nahi), taaki permission revoke karne pe sirf us app ka ring band ho ([Security](#security) dekho).

## Memory layout

Ek ring ki memory teen tarah ki hai. Har hisse ka **ek hi likhne wala** hai. Yahi rule poore design ko simple aur safe rakhta hai.

```mermaid
flowchart TB
    subgraph D["data memfd (writer: producer)"]
        H0["offset 0: line 0, geometry (create ke baad fixed)"]
        H1["offset 64: line 1, naam"]
        H2["offset 128: line 2, head, state, epoch, counters"]
        H3["offset 192: line 3, wake_word (futex)"]
        HR["offset 256 se 4095: reserved, zero"]
        S0["offset 4096: slot 0"]
        S1["slot 1"]
        SN["... slot N-1"]
        H0 --> H1 --> H2 --> H3 --> HR --> S0 --> S1 --> SN
    end
    subgraph RPG["reader page memfd, har reader ka alag (writer: wahi reader)"]
        T0["line 0: tail, in_wait, lost, pops"]
    end
    subgraph RET["return ring memfd, sirf dmabuf streams (writer: reader)"]
        RR["reader se producer: buffer wapas"]
    end
```

### Header (data memfd ka pehla page)

```c
#include <stdint.h>
#include <stdatomic.h>
#include <stdalign.h>   /* alignas (C11) */
#include <assert.h>      /* static_assert */
#include <stddef.h>

#define ZL_RING_MAGIC      0x5A4C5247u   /* "ZLRG" */
#define ZL_RING_VER_MAJOR  1
#define ZL_RING_VER_MINOR  0
#define ZL_CACHELINE       64
#define ZL_RING_HDR_SIZE   4096u         /* header ka poora ek page */
#define ZL_MAX_READERS     16            /* ek ring pe zyada se zyada readers */

enum zl_ring_policy { ZL_POLICY_OVERWRITE = 0, ZL_POLICY_DROP_NEWEST = 1 };
enum zl_ring_state  { ZL_RING_INIT = 0, ZL_RING_LIVE = 1, ZL_RING_CLOSED = 2 };

/* features bits: optional cheezein, minor version ke saath aati hain */
#define ZL_FEAT_DESC        (1u << 0)    /* payload buffer descriptor hai (dmabuf) */
#define ZL_FEAT_RETURN_RING (1u << 1)    /* reader se producer return ring hai */

struct zl_ring_hdr {
    /* line 0: geometry. Producer create pe ek baar likhta hai, phir kabhi nahi. */
    uint32_t magic;          /* ZL_RING_MAGIC */
    uint16_t ver_major;      /* alag ho to attach mana */
    uint16_t ver_minor;      /* zyada ho to bhi attach chalega */
    uint32_t hdr_size;       /* 4096; slots isi offset se shuru */
    uint32_t slot_size;      /* bytes, 64 ka multiple, >= 64 */
    uint32_t slot_count;     /* 2 ki power, >= 2 */
    uint32_t policy;         /* enum zl_ring_policy */
    uint32_t clock_id;       /* ts_ns kis clock ka: CLOCK_MONOTONIC (1) */
    uint32_t features;       /* ZL_FEAT_* */
    uint32_t sample_format;  /* zl-hwd ka format id, jaise ZL_FMT_VEC3_F32 */
    uint32_t _rsv0;
    uint64_t stream_id;      /* broker ka diya number */
    uint8_t  _pad0[ZL_CACHELINE - 48];

    /* line 1: debug ke liye naam, jaise "/hw/gyro@1000" */
    char     name[ZL_CACHELINE];

    /* line 2: producer ki live state */
    alignas(ZL_CACHELINE) _Atomic uint64_t head;   /* agla position; isse pehle sab publish */
    _Atomic uint32_t state;      /* enum zl_ring_state */
    _Atomic uint32_t epoch;      /* producer restart (same process) pe ++ */
    _Atomic uint64_t dropped;    /* DROP_NEWEST mein chhode gaye samples */
    _Atomic uint64_t wakes;      /* kitni baar FUTEX_WAKE kiya (stats) */
    uint8_t  _pad2[ZL_CACHELINE - 32];

    /* line 3: futex word. Readers isi pe FUTEX_WAIT karte hain (read-only mapping pe). */
    alignas(ZL_CACHELINE) _Atomic uint32_t wake_word;
    uint8_t  _pad3[ZL_CACHELINE - 4];

    /* baaki page zero; aage ke minor versions yahan fields jod sakte hain */
    uint8_t  _rsv[ZL_RING_HDR_SIZE - 4 * ZL_CACHELINE];
};
static_assert(sizeof(struct zl_ring_hdr) == ZL_RING_HDR_SIZE, "header ek page");
static_assert(offsetof(struct zl_ring_hdr, head) == 128, "head line 2 pe");
static_assert(offsetof(struct zl_ring_hdr, wake_word) == 192, "wake_word line 3 pe");
```

`head` aur `wake_word` alag cache lines pe hain: readers `head` baar baar padhte hain, aur `wake_word` sirf jagaane pe badalta hai. Line 0 (geometry) kabhi nahi badalti, isliye wo har core ki cache mein shared state mein padi rehti hai.

### Slot aur sample header

```c
/* har sample ka header, sab streams mein same (architecture.md Layer 4 wala) */
struct zl_sample_hdr {
    uint64_t ts_ns;      /* hardware ke paas liya timestamp, clock_id wale clock mein */
    uint32_t seq;        /* source ka apna counter: source pe gap pakadne ke liye */
    uint16_t len;        /* payload ke bytes */
    uint16_t flags;      /* ZL_F_* */
};
static_assert(sizeof(struct zl_sample_hdr) == 16, "16 bytes");

#define ZL_F_DROPPED   0x0001  /* is sample se pehle source/producer pe data chhoota */
#define ZL_F_CLIPPED   0x0002  /* value range se bahar thi */
#define ZL_F_TS_USER   0x0004  /* timestamp userspace ka hai, kernel/hardware ka nahi */
#define ZL_F_DISCONT   0x0008  /* producer restart / config badla: pichhle se time ka rishta toota */
#define ZL_F_RING_LOST 0x0010  /* sirf reader ki copy mein: is reader ne ring mein samples khoye */
#define ZL_F_DESC      0x0100  /* payload ek struct zl_buf_desc hai */

struct zl_slot {
    _Atomic uint64_t     seq;  /* 0 = kabhi nahi likha, 2p+1 = position p likha ja raha, 2p+2 = p tayyar */
    struct zl_sample_hdr s;    /* 16 bytes */
    uint8_t              payload[];  /* slot_size - 24 bytes */
};
#define ZL_SLOT_OVERHEAD   (sizeof(struct zl_slot))   /* 24 */
#define ZL_PAYLOAD_MAX(ss) ((ss) - ZL_SLOT_OVERHEAD)
```

Do alag counters hain, aur dono ka kaam alag hai:

- **Slot ka `seq` (ring position se bana):** reader ko batata hai ki slot mein wahi position hai jo wo padhna chahta hai, aur padhte waqt overwrite to nahi hua.
- **Sample header ka `seq` (source ka counter):** zl-hwd ka backend isme hardware ka sample number daalta hai (jaise IIO ka counter). Isse ring se *pehle* ka gap (driver ne sample chhoda) pakda jaata hai.

Slot address:

```c
static inline struct zl_slot *zl__slot(uint8_t *base, uint32_t slot_size,
                                       uint64_t mask, uint64_t pos)
{
    return (struct zl_slot *)(base + ZL_RING_HDR_SIZE + (pos & mask) * slot_size);
}
```

`mask = slot_count - 1`, aur reader ise attach ke waqt apni private copy mein rakhta hai. Shared memory ki geometry dobara kabhi nahi padhi jaati ([Security](#security) mein wajah).

### Reader page (har reader ka alag memfd)

```c
struct zl_reader_page {
    /* line 0: sirf yahi reader likhta hai */
    alignas(ZL_CACHELINE) _Atomic uint64_t tail;   /* agla position jo padhna hai */
    _Atomic uint32_t in_wait;   /* 1 = main futex pe sone ja raha/so raha hoon */
    uint32_t         wait_mode; /* ZL_WAIT_*, attach pe ek baar */
    _Atomic uint64_t lost;      /* overwrite se khoye samples (total) */
    _Atomic uint64_t pops;      /* safal pop (total) */
    uint8_t  _pad[ZL_CACHELINE - 32];
    uint8_t  _rsv[4096 - ZL_CACHELINE];
};
static_assert(sizeof(struct zl_reader_page) == 4096, "ek page");
```

Har reader ka page alag memfd mein hai (architecture.md mein `tail[]` header ke andar ek array tha; badlaav ki wajah [aakhri section](#architecturemd-se-kya-badla) mein). Producer is page ko read-only map karta hai: use `in_wait` (jagaana hai ya nahi) aur `tail` (sirf `DROP_NEWEST` mein) chahiye.

Broker ki apni private table (shared nahi) mein har reader ke liye: `pidfd`, app UID, flags (`ZL_RD_RELIABLE`), page ka mapping, aur wake/pop counters ka pichhla snapshot. Jo cheez reader badal sakta hai, uspe broker bharosa nahi karta.

### Kul memory

`size = 4096 + slot_count * slot_size`, page size ke multiple tak round. Example: 1024 slots × 64 bytes = 64 KiB + 4 KiB header = 68 KiB.

## Position aur seq encoding

- Position 64-bit hai aur kabhi wrap nahi hota. 1 MHz pe bhi `2^64` tak pahunchne mein lagbhag 5.8 lakh saal lagenge, isliye wrap ka code hi nahi likhna.
- Slot ka `seq`:
  - `0`: slot kabhi likha nahi gaya.
  - `2p + 1`: producer abhi position `p` likh raha hai (odd = beech mein).
  - `2p + 2`: position `p` poora likha gaya aur publish ho gaya (even = tayyar).
- Reader jo position `t` padhna chahta hai, uske liye sahi `seq` sirf ek hai: `2t + 2`. Usse bada matlab slot overwrite ho chuka; chhota matlab producer ne galat kiya (honest producer mein ho hi nahi sakta, kyunki reader `head` dekh ke hi padhta hai).
- `2p + 2` mein `+2` isliye ki position 0 ka tayyar `seq` (2) "kabhi nahi likha" (0) se alag rahe.

## Policies: overwrite ya drop

| Policy | Ring bhar gaya to | Kiske liye | Reader ko kya pata chalta hai |
| --- | --- | --- | --- |
| `ZL_POLICY_OVERWRITE` (default) | producer sabse purana slot overwrite karta hai, kabhi nahi rukta | sensors, touch, audio capture, camera descriptors: jahan purana data bekaar hai | agle sample pe `ZL_F_RING_LOST`, aur `lost` counter |
| `ZL_POLICY_DROP_NEWEST` | producer naya sample chhod deta hai jab tak sabse dheema *reliable* reader jagah na bana de | zl-log, control events, app se service tak audio playback jaisa jahan har sample chahiye | producer agle likhe sample pe `ZL_F_DROPPED` lagata hai, aur header ka `dropped` counter |

**Reliable reader:** sirf `DROP_NEWEST` ring mein matlab rakhta hai. Producer sirf reliable readers ka `tail` dekhta hai. Ek reliable reader agar ruk jaaye to producer naye samples chhodne lagta hai (sabke liye), isliye `ZL_RD_RELIABLE` flag sirf broker deta hai aur sirf trusted readers ko (jaise zl-log ka flusher, zl-audiod). Normal app kabhi reliable nahi hoti. Non-reliable readers `DROP_NEWEST` ring mein bhi overwrite ki tarah lost count karte hain.

Producer kabhi bhi kisi reader ka wait (spin ya sleep) nahi karta, dono policies mein. Ye goal 2 ki guarantee hai.

## Producer ka algorithm

Producer ek hi thread hai. `zl_ring` handle uski private memory mein hai: `head_local` (head ki apni copy), `mask`, `slot_size`, readers ki private list, `drop_pending`.

Do-step API (zero copy): `reserve` slot ka pointer deta hai, caller seedha usme likhta hai, `commit` publish karta hai.

```mermaid
flowchart TB
    A["zl_ring_reserve"] --> B{"policy DROP_NEWEST aur reliable reader ke liye jagah nahi?"}
    B -->|"haan"| C["drop_pending++, NULL lautao"]
    B -->|"nahi"| D["slot.seq = 2h+1 (relaxed)"]
    D --> E["release fence"]
    E --> F["payload pointer lautao; caller ts, len, data likhta hai"]
    F --> G["zl_ring_commit"]
    G --> H["drop_pending ho to flags mein ZL_F_DROPPED"]
    H --> I["slot.seq = 2h+2 (release)"]
    I --> J["head = h+1 (seq_cst)"]
    J --> K{"kisi active reader ka in_wait = 1?"}
    K -->|"nahi"| L["khatam: koi syscall nahi"]
    K -->|"haan"| M["wake_word++ phir FUTEX_WAKE"]
```

```c
struct zl_ring {                         /* producer ki private handle */
    struct zl_ring_hdr *hdr;
    uint8_t            *base;
    uint64_t            head_local;
    uint64_t            mask;
    uint32_t            slot_size;
    uint32_t            policy;
    uint32_t            drop_pending;
    _Atomic uint32_t    active_mask;     /* broker set karta hai (release), producer padhta hai (acquire) */
    _Atomic uint32_t    reliable_mask;
    const struct zl_reader_page *rpage[ZL_MAX_READERS];  /* RO mappings */
    _Atomic uint64_t    qs_gen;          /* har commit ke end pe ++; broker ise page free karne se pehle dekhta hai */
};

static inline int zl__room(const struct zl_ring *r, uint64_t h)
{
    uint32_t m = atomic_load_explicit(&r->reliable_mask, memory_order_acquire)
               & atomic_load_explicit(&r->active_mask, memory_order_acquire);
    while (m) {
        int i = __builtin_ctz(m); m &= m - 1;
        uint64_t t = atomic_load_explicit(&r->rpage[i]->tail, memory_order_acquire);
        if (h - t >= r->mask + 1) return 0;   /* is reader ka purana slot abhi padha nahi gaya */
    }
    return 1;
}

/* NULL = DROP_NEWEST mein jagah nahi; caller sample chhod de (block kabhi nahi) */
static inline void *zl_ring_reserve(struct zl_ring *r, struct zl_sample_hdr **sh)
{
    uint64_t h = r->head_local;
    if (r->policy == ZL_POLICY_DROP_NEWEST && !zl__room(r, h)) {
        r->drop_pending++;
        return NULL;
    }
    struct zl_slot *s = zl__slot(r->base, r->slot_size, r->mask, h);
    atomic_store_explicit(&s->seq, 2 * h + 1, memory_order_relaxed);
    atomic_thread_fence(memory_order_release);   /* odd seq data se pehle dikhe */
    *sh = &s->s;
    (*sh)->flags = 0;
    return s->payload;
}

static inline void zl_ring_commit(struct zl_ring *r)
{
    uint64_t h = r->head_local;
    struct zl_slot *s = zl__slot(r->base, r->slot_size, r->mask, h);
    if (r->drop_pending) {
        s->s.flags |= ZL_F_DROPPED;
        atomic_fetch_add_explicit(&r->hdr->dropped, r->drop_pending, memory_order_relaxed);
        r->drop_pending = 0;
    }
    atomic_store_explicit(&s->seq, 2 * h + 2, memory_order_release);
    r->head_local = h + 1;
    atomic_store_explicit(&r->hdr->head, h + 1, memory_order_seq_cst);

    uint32_t m = atomic_load_explicit(&r->active_mask, memory_order_acquire);
    while (m) {
        int i = __builtin_ctz(m); m &= m - 1;
        if (atomic_load_explicit(&r->rpage[i]->in_wait, memory_order_seq_cst)) {
            zl__wake(r);          /* wake_word++ aur FUTEX_WAKE; neeche dekho */
            break;                /* ek hi wake sab sone walon ko jagata hai */
        }
    }
    atomic_fetch_add_explicit(&r->qs_gen, 1, memory_order_release);
}

/* copy wala aasaan version */
static inline int zl_ring_push(struct zl_ring *r, const void *data, uint16_t len,
                               uint64_t ts_ns, uint32_t src_seq, uint16_t flags)
{
    struct zl_sample_hdr *sh;
    if (len > ZL_PAYLOAD_MAX(r->slot_size)) return -EMSGSIZE;
    void *p = zl_ring_reserve(r, &sh);
    if (!p) return -ENOBUFS;
    memcpy(p, data, len);
    sh->ts_ns = ts_ns; sh->seq = src_seq; sh->len = len; sh->flags = flags;
    zl_ring_commit(r);
    return 0;
}
```

**Rules:**

- `reserve` aur `commit` ke beech koi syscall, lock ya malloc nahi. Ye beech ka waqt jitna chhota, utna kam chance ki reader us slot ko beech mein pakde.
- Ek `reserve` ke baad hamesha ek `commit`. Abort ka raasta nahi (v1): galat data ho to `ZL_F_CLIPPED` ya len 0 ke saath commit karo.
- Producer handle sirf ek thread se use ho. Do threads ko likhna hai to do rings.
- `active_mask` broker ka thread badalta hai (reader joda ya hataya). Reader hatane ke baad broker uska page tabhi unmap karta hai jab `qs_gen` kam se kam ek baar badal jaaye (matlab producer ne purani mask wala commit khatam kar liya), ya stream band ho. Ye ek chhota RCU jaisa grace period hai.

## Reader ka algorithm

Reader handle (`zl_ring_reader`) private memory mein: `tail_local`, apni copy ki geometry (`mask`, `slot_size`, `count`), data ka RO mapping, apne page ka RW mapping.

```mermaid
flowchart TB
    A["zl_ring_pop"] --> B["h = head (acquire)"]
    B --> C{"h == t?"}
    C -->|"haan"| EMPTY["-EAGAIN: khaali"]
    C -->|"nahi"| D{"h < t?"}
    D -->|"haan"| PROTO["-EPROTO: producer kharab, detach"]
    D -->|"nahi"| E{"h - t > slot_count?"}
    E -->|"haan"| F["t = h - slot_count + 1, lost += chhalaang"]
    E -->|"nahi"| G["s1 = slot.seq (acquire)"]
    F --> G
    G --> H{"s1 == 2t+2?"}
    H -->|"s1 bada"| LOST1["overwrite: lost++, t++, dobara"]
    H -->|"s1 chhota"| PROTO
    H -->|"haan"| I["header + payload copy (relaxed)"]
    I --> J["acquire fence"]
    J --> K["s2 = slot.seq (relaxed)"]
    K --> L{"s2 == s1?"}
    L -->|"nahi"| LOST1
    L -->|"haan"| M{"len sahi hai?"}
    M -->|"payload_max se bada"| PROTO
    M -->|"buf se bada"| SIZE["-EMSGSIZE, tail nahi badhta"]
    M -->|"theek"| N["t++, tail = t (release), lost ho to ZL_F_RING_LOST"]
    LOST1 --> B
```

```c
struct zl_ring_reader {
    const struct zl_ring_hdr *hdr;     /* RO mapping */
    const uint8_t            *base;
    struct zl_reader_page    *page;    /* RW mapping, sirf mera */
    uint64_t tail_local;
    uint64_t mask, count;
    uint32_t slot_size, payload_max;
    uint32_t wait_mode;
    uint32_t spin_ns;
    uint8_t *scratch;                  /* payload_max bytes, attach pe allocate */
};

static inline void zl__add_lost(struct zl_ring_reader *rd, uint64_t n)
{
    if (n) atomic_fetch_add_explicit(&rd->page->lost, n, memory_order_relaxed);
}

/* relaxed word copy: C11 ke hisaab se data race nahi (TSan bhi khush) */
static inline void zl__copy_relaxed(void *dst, const void *src, size_t n)
{
    uint64_t *d = dst; const _Atomic uint64_t *s = (const _Atomic uint64_t *)src;
    size_t w = (n + 7) / 8;              /* payload 8-byte aligned hai, slot 64 ka multiple */
    for (size_t i = 0; i < w; i++)
        d[i] = atomic_load_explicit(&s[i], memory_order_relaxed);
}

/* >0: payload ke bytes. -EAGAIN khaali, -EMSGSIZE buf chhota, -EPROTO producer kharab */
static inline int zl_ring_pop(struct zl_ring_reader *rd, struct zl_sample_hdr *out,
                              void *buf, size_t cap)
{
    uint64_t t = rd->tail_local, lost_now = 0;
    for (;;) {
        uint64_t h = atomic_load_explicit(&rd->hdr->head, memory_order_acquire);
        if (h == t) { rd->tail_local = t; zl__add_lost(rd, lost_now); return -EAGAIN; }
        if (h < t)  return -EPROTO;
        if (h - t > rd->count) { uint64_t nt = h - rd->count + 1; lost_now += nt - t; t = nt; }

        const struct zl_slot *s = (const struct zl_slot *)
            (rd->base + ZL_RING_HDR_SIZE + (t & rd->mask) * rd->slot_size);
        uint64_t s1 = atomic_load_explicit(&s->seq, memory_order_acquire);
        if (s1 != 2 * t + 2) {
            if (s1 < 2 * t + 2) return -EPROTO;
            lost_now++; t++; continue;               /* overwrite ho chuka */
        }
        struct zl_sample_hdr tmp;
        zl__copy_relaxed(&tmp, &s->s, sizeof tmp);
        size_t n = tmp.len;
        if (n > rd->payload_max) n = rd->payload_max; /* torn len se bhi overflow nahi */
        if (n > cap) n = cap;
        zl__copy_relaxed(rd->scratch, s->payload, n); /* scratch: payload_max ka private buffer */
        atomic_thread_fence(memory_order_acquire);
        uint64_t s2 = atomic_load_explicit(&s->seq, memory_order_relaxed);
        if (s2 != s1) { lost_now++; t++; continue; }  /* copy ke beech overwrite */

        if (tmp.len > rd->payload_max) return -EPROTO;
        if (tmp.len > cap) { rd->tail_local = t; zl__add_lost(rd, lost_now); return -EMSGSIZE; }
        memcpy(buf, rd->scratch, tmp.len);
        if (lost_now) tmp.flags |= ZL_F_RING_LOST;
        *out = tmp;
        t++;
        rd->tail_local = t;
        atomic_store_explicit(&rd->page->tail, t, memory_order_release);
        atomic_fetch_add_explicit(&rd->page->pops, 1, memory_order_relaxed);
        zl__add_lost(rd, lost_now);
        return (int)tmp.len;
    }
}
```

Note: upar ke code mein `scratch` isliye hai ki validate hone se pehle user ke `buf` mein adhoora data na jaaye. Agar caller ko ye guarantee nahi chahiye (wo khud `-EAGAIN`/error pe buf ignore karta hai), to seedha `buf` mein copy karke ek memcpy bachaya ja sakta hai. Ye micro-optimization benchmark ke baad tay karo.

**Overwrite ke baad chhalaang:** reader bahut peeche ho (`h - t > slot_count`) to wo `h - slot_count + 1` pe kood jaata hai, yaani sabse purane slot pe jo shayad abhi bacha ho. Wo bhi beech mein overwrite ho sakta hai; tab seq check use pakad leta hai aur reader aage badhta hai. Isse reader hamesha sabse purana *bacha hua* data deta hai. Agar app ko "sirf sabse naya" chahiye (jaise orientation), to `zl_ring_pop_latest()` seedha `head - 1` padhta hai.

### Zero-copy padhna (peek)

Bade payload (jaise 1 ms audio period) ko copy kiye bina jagah pe process karna ho:

```c
typedef struct { uint64_t pos; uint64_t seq; } zl_peek_t;

/* slot ka pointer deta hai; data abhi verified nahi */
const void *zl_ring_peek(struct zl_ring_reader *rd, struct zl_sample_hdr *hdr, zl_peek_t *tok);
/* 0 = jo padha wo sahi tha, tail aage; -ESTALE = beech mein overwrite, result phenk do */
int zl_ring_peek_end(struct zl_ring_reader *rd, const zl_peek_t *tok);
```

`peek_end` wahi seqlock check (acquire fence, phir seq dobara) karta hai. Caller ko peek aur peek_end ke beech jo bhi nikala, wo `-ESTALE` pe phenkna hai. Overwrite mode mein ye tabhi kaam ka hai jab processing slot ke overwrite hone (slot_count × period) se kaafi tez ho.

## Memory ordering: kyun sahi hai

Teen jodiyan (pairing) hain. Har ek ka kaam alag hai.

**Jodi 1: publish (producer `head` release/seq_cst, reader `head` acquire).** Producer ne slot ka data aur `seq = 2h+2` likha, phir `head = h+1`. Reader ne `head` acquire se padha aur `h+1` dekha, to producer ke `head` store se pehle ke saare writes reader ko dikhne ki guarantee hai. Isse reader kabhi adhoora *naya* sample nahi padhta.

**Jodi 2: seqlock (overwrite pakadna).** Ye Hans Boehm ke seqlock paper wala C11 pattern hai:

- Producer: `seq = odd` (relaxed), **release fence**, data stores, `seq = even` (release).
- Reader: `s1 = seq` (acquire), data loads (relaxed), **acquire fence**, `s2 = seq` (relaxed).

Agar reader ki kisi data load ne producer ka *naya* (overwrite wala) data dekha, to fence-fence synchronization se reader ka `s2` load kam se kam producer ka odd `seq` dekhega, to `s2 != s1` aur reader sample phenk deta hai. Agar `s1 == s2 == 2t+2`, to beech mein koi naya write data tak nahi pahuncha. Data ko relaxed atomics se copy karne se ye C11 mein bhi bina undefined behaviour ke hai; plain `memcpy` practically chalta hai (Linux kernel ka seqlock aisa hi karta hai) par formally data race hai aur ThreadSanitizer use pakdega. Isliye library mein ek build option rakho: debug/TSan build mein relaxed copy, release build mein benchmark se decide.

**Jodi 3: so jaana aur jagaana (store-buffering pattern).** Reader `in_wait = 1` likhta hai phir `head` padhta hai. Producer `head` likhta hai phir `in_wait` padhta hai. Ye classic store-buffering (SB) pattern hai: agar ye sab `seq_cst` hain, to dono mein se kam se kam ek doosre ka write zaroor dekhega. Matlab: ya to reader naya head dekh ke sota hi nahi, ya producer `in_wait = 1` dekh ke jagata hai. Release/acquire is jodi ke liye kaafi **nahi** hai (store ke baad load reorder ho sakta hai), isliye yahan `seq_cst` hai. Poora proof [Intezaar aur jagaana](#intezaar-aur-jagaana) mein.

**ARM64 pe ye kya banta hai** (GCC/Clang ka normal mapping):

| C11 operation | ARM64 | x86_64 |
| --- | --- | --- |
| load relaxed / store relaxed | `ldr` / `str` | `mov` |
| load acquire | `ldar` (ya `ldapr` agar `+rcpc` target ho) | `mov` |
| store release | `stlr` | `mov` |
| load seq_cst | `ldar` | `mov` |
| store seq_cst | `stlr` | `xchg` (ya `mov` + `mfence`) |
| fence release | `dmb ish` | kuch nahi (sirf compiler barrier) |
| fence acquire | `dmb ishld` | kuch nahi |

ARMv8 mein `ldar` pichhle `stlr` se pehle nahi ja sakta (RCsc), isliye SB jodi ke liye alag `dmb` nahi lagta. `ldapr` (RCpc) mein ye guarantee nahi hai, isliye `in_wait` aur `head` ke seq_cst loads ko acquire mein mat badalna.

Har push ka kharcha ARM64 pe: ek `dmb ish` (odd seq ke baad), do `stlr` (seq even, head), aur active readers ke `in_wait` pe `ldar`. Har pop: do `ldar` (head, seq), data ke `ldr`, ek `dmb ishld`, ek `ldr` (seq), ek `stlr` (tail).

**Sabse zaroori warning:** x86 (TSO) pe fences kuch nahi bante, to laptop pe galat ordering wala code bhi aksar sahi chalta hai. Ordering ke bugs sirf ARM64 hardware (ya model checker) pe dikhenge. Isliye [Test plan](#test-plan) mein ARM64 run aur GenMC zaroori hain.

## Intezaar aur jagaana

Reader ke paas chaar modes hain (attach pe chuna jaata hai):

| Mode | Kaise | Kab | Latency / kharcha |
| --- | --- | --- | --- |
| `ZL_WAIT_SPIN` | `head` padhta raho (`yield`/`wfe` hint ke saath) | sirf isolated RT core pe, jaise touch ya audio thread | sabse kam latency, poora core jalta hai |
| `ZL_WAIT_HYBRID` | `spin_ns` tak spin, phir futex | RT thread jiska agla sample jaldi aane wala ho | spin ka kharcha limited |
| `ZL_WAIT_FUTEX` | seedha futex pe sona | normal apps | wake ka syscall + scheduler latency |
| `ZL_WAIT_EVENTFD` | producer reader ka eventfd likhta hai | jin apps ka main loop `epoll` pe hai | futex jaisa, plus epoll |

Kai rings ek saath (jaise gyro + accel) pe sona ho to Linux 5.16 se aaya `futex_waitv()` kai futex words pe ek saath wait karta hai **(check: apne kernel pe)**.

### Protocol (eventcount)

```mermaid
flowchart TB
    subgraph READER["reader: zl_ring_wait(deadline)"]
        R1["in_wait = 1 (seq_cst)"] --> R2["w = wake_word (seq_cst)"]
        R2 --> R3{"head != t? (seq_cst)"}
        R3 -->|"haan, data aa gaya"| R6["in_wait = 0, return 0"]
        R3 -->|"nahi"| R4["FUTEX_WAIT_BITSET(wake_word, w, deadline)"]
        R4 --> R5["in_wait = 0"]
        R5 --> R7["head dobara dekho: data, -ETIMEDOUT ya -EINTR"]
    end
    subgraph PROD["producer: commit ke end"]
        P1["head = h+1 (seq_cst)"] --> P2{"kisi active reader ka in_wait == 1? (seq_cst)"}
        P2 -->|"haan"| P3["wake_word++ (release)"]
        P3 --> P4["FUTEX_WAKE(wake_word, INT_MAX)"]
        P2 -->|"nahi"| P5["kuch nahi"]
    end
```

```c
static inline int zl_ring_wait(struct zl_ring_reader *rd, uint64_t deadline_ns)
{
    uint64_t t = rd->tail_local;
    if (atomic_load_explicit(&rd->hdr->head, memory_order_acquire) != t) return 0;
    if (zl__spin_until(rd, t)) return 0;                   /* SPIN/HYBRID mode */

    atomic_store_explicit(&rd->page->in_wait, 1, memory_order_seq_cst);
    uint32_t w = atomic_load_explicit(&rd->hdr->wake_word, memory_order_seq_cst);
    if (atomic_load_explicit(&rd->hdr->head, memory_order_seq_cst) != t) {
        atomic_store_explicit(&rd->page->in_wait, 0, memory_order_relaxed);
        return 0;
    }
    struct timespec ts = zl__ns_to_ts(deadline_ns);         /* absolute CLOCK_MONOTONIC */
    long rc = syscall(SYS_futex, &rd->hdr->wake_word, FUTEX_WAIT_BITSET, w,
                      deadline_ns ? &ts : NULL, NULL, FUTEX_BITSET_MATCH_ANY);
    int err = rc ? errno : 0;
    atomic_store_explicit(&rd->page->in_wait, 0, memory_order_relaxed);
    if (atomic_load_explicit(&rd->hdr->head, memory_order_acquire) != t) return 0;
    if (atomic_load_explicit(&rd->hdr->state, memory_order_acquire) == ZL_RING_CLOSED) return -EPIPE;
    if (err == ETIMEDOUT) return -ETIMEDOUT;
    if (err == EINTR) return -EINTR;
    return -EAGAIN;                                        /* jhootha wake: caller loop kare */
}

static inline void zl__wake(struct zl_ring *r)
{
    atomic_fetch_add_explicit(&r->hdr->wake_word, 1, memory_order_release);
    syscall(SYS_futex, &r->hdr->wake_word, FUTEX_WAKE, INT32_MAX, NULL, NULL, 0);
    atomic_fetch_add_explicit(&r->hdr->wakes, 1, memory_order_relaxed);
    /* EVENTFD mode wale readers ke liye: in_wait wale har reader ke eventfd pe write(fd, 1) */
}
```

Dhyan do:

- Futex word shared memory mein hai aur alag processes use karte hain, isliye `FUTEX_PRIVATE_FLAG` **nahi** lagana.
- `FUTEX_WAIT_BITSET` ka timeout absolute hai aur bina `FUTEX_CLOCK_REALTIME` flag ke `CLOCK_MONOTONIC` pe chalta hai. Deadline wale RT loops ke liye yahi chahiye.
- Readers ke paas data region read-only hai. Linux 3.0 ke fix ke baad `FUTEX_WAIT` aur `FUTEX_WAKE` read-only shared mapping pe chalte hain. Ye ek throwaway prototype mein Linux 6.18 pe check kiya: sealed memfd ki read-only mapping pe `FUTEX_WAIT` theek chala.

**Proof ki koi wake nahi chhootta:** sab seq_cst operations ka ek total order S hai. Maan lo reader ne R3 mein `head == t` dekha (yaani producer ka P1 S mein R3 ke baad hai). Reader ka R1 (`in_wait = 1`) S mein R3 se pehle hai, isliye P1 se bhi pehle, aur P2 P1 ke baad hai. To P2 `in_wait == 1` dekhega aur P3, P4 chalenge. Ab do hi raaste: (a) P3 (`wake_word++`) reader ke `FUTEX_WAIT` se pehle hua, to kernel `wake_word != w` dekh ke turant `EAGAIN` lautayega; (b) baad mein hua, to reader so chuka hai aur P4 ka `FUTEX_WAKE` use jagayega (kernel `FUTEX_WAIT` mein value check aur queueing ek hi hash bucket lock ke andar karta hai). `w` R2 pe padha gaya, jo R3 se pehle hai, isliye `w` hamesha P3 se purana value hai. Dono raaston mein reader nahi phansta.

**Kharcha:** koi reader so nahi raha to producer sirf `in_wait` ke kuch loads karta hai (har reader ki ek cache line, jo tabhi invalidate hoti hai jab reader state badle). Spin karne wale readers ke liye producer kabhi syscall nahi karta.

**Kai readers ek word pe:** `FUTEX_WAKE(INT_MAX)` us ring ke saare sone wale readers ko jagata hai, chahe sirf ek ko zaroorat ho. 16 readers tak ye theek hai **(guess)**. Agar ye mehenga nikla to v2 mein har reader ka apna wake word (producer ke likhne wale "doorbell" page mein).

## Bada data: dmabuf descriptors

Camera frame (jaise 12 MP raw, megabytes) ya display buffer ring mein copy nahi hota. Wo dmabuf hote hain, aur ring mein sirf ek chhota descriptor jaata hai (`features` mein `ZL_FEAT_DESC`, sample `flags` mein `ZL_F_DESC`).

```c
struct zl_buf_desc {
    uint32_t pool_id;     /* BUF_POOL message wala */
    uint32_t buf_id;      /* pool ke andar index */
    uint32_t gen;         /* buffer har reuse pe ++ */
    uint32_t bytes_used;
    uint32_t crop_x, crop_y, crop_w, crop_h;   /* zaroorat ho to */
};  /* ts_ns aur seq sample header mein */
```

```mermaid
flowchart LR
    P["producer: zl-camd"] -->|"setup pe ek baar: BUF_POOL + dmabuf fds (SCM_RIGHTS)"| R["reader: compositor ya app"]
    P -->|"har frame: descriptor ring mein"| RING["zl-ring"]
    RING --> R
    R -->|"kaam khatam: buf_id, gen"| RET["return ring (SPSC, reader likhta hai)"]
    RET --> P
    P --> POOL{"buffer ka refmask khaali?"}
    POOL -->|"haan"| REUSE["agle capture mein use"]
    POOL -->|"nahi, deadline nikal gayi"| RECLAIM["force reclaim, reader ka reclaimed++"]
```

**Rules:**

1. **Pool ek baar:** OPEN ke baad server `BUF_POOL` bhejta hai: har buffer ka id, size, format (fourcc, width, height, stride), aur fds (ek message mein 8 tak, zyada hon to kai messages). Reader har fd ko ek baar import (mmap ya GPU import) karta hai.
2. **Ownership:** publish ke waqt producer us buffer ka `refmask` = saare active readers. Reader kaam khatam karke return ring mein `(buf_id, gen)` likhta hai; producer us reader ka bit hatata hai. `refmask == 0` hone pe hi buffer dobara capture mein jaata hai.
3. **Producer kabhi nahi rukta:** koi free buffer nahi to producer naya frame chhodta hai (agle frame pe `ZL_F_DROPPED`), wait nahi karta.
4. **Atka hua reader:** har reader ko buffer `hold_deadline` (jaise 2 frame periods) ke andar lautana hai. Uske baad producer use force-reclaim karta hai aur reader ka `reclaimed` counter badhta hai. Reclaim ke baad bhi agar reader us buffer ko padh raha ho to use naya (tora hua) frame dikh sakta hai. Isliye v1 mein camera streams ke readers kam aur trusted rakho (compositor, zl-camd ke clients). Ye [khula sawaal](#khule-sawaal) hai.
5. **Sync:** V4L2 se aaya frame `DQBUF` ke baad poora hai, alag fence nahi chahiye. GPU ne buffer mein render kiya ho to reader `DMA_BUF_IOCTL_EXPORT_SYNC_FILE` se dmabuf ki implicit fence ka `sync_file` le sakta hai (Linux 6.0 se **(check)**), ya producer apni fence signal hone ke baad hi descriptor publish kare (aasaan, thoda latency). CPU se dmabuf padhna ho to `DMA_BUF_IOCTL_SYNC` start/end lagana hai.
6. **Return ring** ek normal zl-ring hai jisme reader producer hai aur slot ek `{buf_id, gen}` hai. Uska data memfd reader banata hai aur producer ko RO deta hai. Return ring ka v1 mein `DROP_NEWEST` policy aur producer (camera) reliable reader.

## Control plane

### Socket

- `AF_UNIX`, `SOCK_SEQPACKET`: message boundaries bachi rehti hain (stream jaisa length parsing nahi), delivery reliable hai, aur `SCM_RIGHTS` se fds jaate hain.
- Filesystem path pe (`/run/zl/hw.sock`, `/run/zl/audio.sock` ...), abstract namespace pe nahi, taaki file permissions aur Landlock lag sakein.
- Server har naye connection pe peer ki pehchaan leta hai: `SO_PEERCRED` (uid, gid, pid) aur `SO_PEERPIDFD` (Linux 6.5 se) se ek pidfd. Pidfd se PID reuse ka dhokha nahi hota, aur reader ke marne pe pidfd `poll` mein readable ho jaata hai.
- Har `recvmsg` `MSG_CMSG_CLOEXEC` ke saath. `MSG_CTRUNC` aaye (fds kat gaye) to jitne fds aaye unhe band karo aur connection error ke saath band.
- Client side har request ka timeout (jaise 500 ms) rakhta hai; control plane hot path nahi hai, par atak bhi nahi sakta.

### Message format

Little-endian, 4-byte aligned. Ek message max 4096 bytes aur max 8 fds.

```c
struct zl_msg_hdr {
    uint16_t magic;      /* 0x5A43 "ZC" */
    uint8_t  ver;        /* protocol major, abhi 1 */
    uint8_t  type;       /* ZL_MSG_* */
    uint32_t req_id;     /* reply mein wahi; server events mein 0 */
    uint32_t len;        /* header ke baad TLV bytes */
    uint32_t n_fds;      /* is message ke saath kitne fds, order TLVs ke FD_ROLE se */
};

struct zl_tlv {
    uint16_t tag;        /* bit 15 = optional: anjaan ho to ignore; warna -ENOTSUP */
    uint16_t len;        /* value ke bytes */
    uint8_t  val[];      /* 4-byte boundary tak padding */
};
```

Parser rules: har `len` ko bache hue bytes se check karo, strings NUL ke bina aati hain aur max length tag table mein fixed hai, ek tag do baar aaye to error, aur zaroori (non-optional) anjaan tag pe `ZL_MSG_ERROR` with `ENOTSUP`. Parser kabhi malloc nahi karta (fixed size structs mein bharta hai), taaki fuzzing aasaan ho.

### Messages

| Type | Kaun bhejta | Zaroori TLVs | fds |
| --- | --- | --- | --- |
| `HELLO` | client | `PROTO_MIN`, `PROTO_MAX`, `CLIENT_NAME` | 0 |
| `HELLO_ACK` | server | `PROTO` (chuna gaya), `SERVER_NAME`, `FEATURES` | 0 |
| `OPEN` | client | `NODE` ("/hw/gyro"), `RATE_HZ`, `WAIT_MODE`, optional `SLOT_COUNT_HINT`, `POLICY_WANT` | cap token fd; `WAIT_MODE = EVENTFD` ho to eventfd bhi |
| `OPEN_ACK` | server | `STREAM_ID`, `READER_IDX`, `SLOT_SIZE`, `SLOT_COUNT`, `POLICY`, `RATE_HZ` (jo mila), `SAMPLE_FORMAT`, `CLOCK_ID`, `FD_ROLE` list | data memfd (RO), reader page memfd (RW) |
| `CONFIG` | client | `STREAM_ID`, key/value (jaise naya rate) | 0 |
| `CLOSE` | client | `STREAM_ID` | 0 |
| `BUF_POOL` | server | `STREAM_ID`, `POOL_ID`, har buffer ka `BUF_INFO` | dmabuf fds, 8 tak |
| `EVENT` | server | `STREAM_ID`, `EVENT_KIND` (`CLOSED`, `MOVED`, `REVOKED`, `PRODUCER_RESTART`) | `MOVED` mein naye fds |
| `STATS_REQ` / `STATS` | client / server | `STREAM_ID`; jawab mein pushes, dropped, lost, wakes | 0 |
| `START` / `START_ACK` | client / server | `STREAM_ID` (client ne fds check aur mmap kar liye; tabhi reader active) | 0 |
| `CLOSE_ACK` | server | `STREAM_ID` | 0 |
| `PING` / `PONG` | dono | koi nahi | 0 |
| `ERROR` | server | `CODE` (errno jaisa), `REASON` (max 128 bytes, insaan ke padhne ke liye) | 0 |

`OPEN` reply aane tak client ring ko map nahi karta. Agar reply mein `ERROR` aaye, jaise `EPERM` (token nahi), `EBUSY` (`ZL_MAX_READERS` bhar gaye), `ERANGE` (rate node ki limit se bahar, `REASON` mein counter-offer), to client ke paas koi fd nahi bachta.

### Stream kholne ka flow

```mermaid
flowchart TB
    A["app: zl_stream_open('/hw/gyro', 1000 Hz)"] --> B["libzl: connect /run/zl/hw.sock, HELLO"]
    B --> C["zl-hwd: SO_PEERPIDFD, uid; HELLO_ACK"]
    C --> D["libzl: OPEN + zl-capd token fd"]
    D --> E{"zl-hwd: token zl-capd se verify"}
    E -->|"galat"| ERR["ERROR EPERM"]
    E -->|"sahi: node, verbs, max_rate"| F{"rate aur reader slot milega?"}
    F -->|"nahi"| ERR2["ERROR ERANGE ya EBUSY + REASON"]
    F -->|"haan"| G["is node + rate + group ka ring dhoondho ya banao"]
    G --> H["reader page memfd banao, reader idx do"]
    H --> I["OPEN_ACK + data fd (RO) + reader page fd"]
    I --> J{"libzl: fd checks: F_GET_SEALS, fstat size, magic, ver_major, geometry"}
    J -->|"fail"| K["sab fds band, error"]
    J -->|"pass"| L["mmap: data PROT_READ, page PROT_READ|WRITE, mlock"]
    L --> M["tail = head (naya reader sirf naya data dekhta hai)"]
    M --> N["zl-hwd: active_mask mein bit set (release)"]
    N --> O["app: zl_ring_pop / zl_ring_wait"]
```

Naya reader `tail = head` se shuru karta hai, yaani purani history nahi milti. Purani history chahiye (jaise "pichhle 1 second ka gyro") to `OPEN` mein optional `HISTORY` TLV, aur reader `tail = head - min(history, slot_count - 1)` se shuru kare.

## Security

### Kaun kya map kar sakta hai

| Memory | Kaun banata hai | Likhne wala (RW) | Padhne wale (RO) | Kaise enforce |
| --- | --- | --- | --- | --- |
| data memfd | producer | sirf producer | readers, broker | producer RW map karke `F_SEAL_FUTURE_WRITE` lagata hai; uske baad koi naya writable `mmap` ya `write()` `EPERM` |
| reader page | broker (reader ke liye) | sirf wo reader | producer | broker banata hai, apni mapping RO rakhta hai, reader ko RW fd deta hai; doosre readers ko ye fd kabhi nahi milta |
| return ring data | reader | sirf reader | producer | wahi `F_SEAL_FUTURE_WRITE` |
| dmabuf | producer (driver) | producer / GPU | readers | dmabuf import; CPU mmap ke permissions exporter tay karta hai |

Seals jo har data memfd pe hone chahiye: `F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_FUTURE_WRITE | F_SEAL_SEAL`. memfd `MFD_CLOEXEC | MFD_ALLOW_SEALING | MFD_NOEXEC_SEAL` se banta hai (`MFD_NOEXEC_SEAL` Linux 6.3 se). Receiver `mmap` se pehle `fcntl(fd, F_GET_SEALS)` se seals aur `fstat` se size check karta hai. `SHRINK` seal ke bina producer file chhoti karke reader ko `SIGBUS` dila sakta tha; isliye ye check zaroori hai.

Prototype check (Linux 6.18, throwaway code): `F_SEAL_FUTURE_WRITE` lagne ke baad usi memfd ka `PROT_WRITE` mmap `EPERM` se fail hua, aur producer ki pehle wali writable mapping likhti rahi.

### zl-capd ka hook

`OPEN` ke saath app ka capability token fd aata hai (architecture.md Layer 9). Ye ring ka hissa nahi, par ring ka darwaza yahi hai. Ek proposal (zl-capd ke apne doc mein final karna): token fd ek `socketpair` ka end hai jo zl-capd ne banaya. App ise khud nahi bana sakti. zl-hwd ye fd apne trusted socket se zl-capd ko bhejta hai, zl-capd `fstat` se `(st_dev, st_ino)` apni table mein dhoondh ke batata hai ki token kis app UID ka hai, kis node, verbs aur max rate ke liye, aur expiry kab hai. zl-hwd token ki app UID ko `SO_PEERCRED` ki UID se bhi milata hai.

### Revoke

Ek baat saaf samajh lo: kisi doosre process ki `mmap` ko zabardasti hataya nahi ja sakta. Revoke ke baad bhi app ke paas purani mapping bachti hai. Isliye revoke ka matlab hai "us ring mein naya data aana band":

- **Sensitive nodes (mic, camera, location):** har app ka apna ring. Revoke pe producer us ring mein likhna band karta hai aur `state = CLOSED`. App ke paas sirf purana data bachta hai, naya nahi.
- **Shared ring wale nodes:** revoke pe producer ek naya ring banata hai, baaki readers ko `EVENT MOVED` ke saath naye fds bhejta hai, aur purana ring `CLOSED`. Re-attach control plane pe hota hai, RT path pe nahi; beech mein readers ko kuch samples ka gap (`ZL_F_DISCONT`) dikh sakta hai.

### Reader aur producer pe bharosa

**Malicious reader kya kar sakta hai, kya nahi:**

| Koshish | Nateeja |
| --- | --- |
| data region mein likhna | nahi ho sakta: RO mapping, naya RW mmap `EPERM` |
| doosre reader ka tail badalna | nahi ho sakta: uske page ka fd hi nahi hai |
| apna tail ulta-seedha likhna | sirf khud ka nuksaan; `DROP_NEWEST` mein bhi sirf reliable readers ka tail gina jaata hai, aur reliable sirf trusted readers hain |
| `in_wait = 1` hamesha rakhna | producer har push pe ek `FUTEX_WAKE` karega (extra syscall). Broker har reader ke `wakes` vs `pops` dekhta hai; ratio kharab ho to reader ko `SPIN`/poll mode pe demote ya detach |
| zyada rate ka data padhna | ring hi us rate ka nahi milta (ek ring = ek rate) |
| bahut saare OPEN | broker per-app ring aur reader limit rakhta hai |

**Untrusted producer (jaise app se zl-audiod tak playback ring):** reader (zl-audiod) maan ke chalta hai ki data region mein kuch bhi ho sakta hai:

- Geometry (`slot_size`, `slot_count`, `mask`) attach ke waqt ek baar copy, validate (power of 2, 64 ka multiple, size `fstat` se milta hai), aur uske baad shared header se kabhi nahi padhi jaati.
- Slot ka index hamesha `& mask` se, apni copy ke mask se. Out-of-bounds read namumkin.
- `len` ko `payload_max` aur caller ke `cap` se clamp karke hi copy; `head` peeche jaaye ya `seq` impossible ho to `-EPROTO` aur detach.
- Producer ka data copy karke hi validate hota hai (TOCTOU: shared memory mein check karne ke baad value badal sakti hai).

## Failure aur crash cases

```mermaid
flowchart TB
    F["kuch gadbad"] --> Q{"kya?"}
    Q -->|"reader dheema"| S1["OVERWRITE: reader ko lost + ZL_F_RING_LOST; producer pe asar nahi"]
    Q -->|"reader mar gaya"| S2["broker ka pidfd readable: active_mask se bit hatao, grace period ke baad page free"]
    Q -->|"producer beech write mein mara"| S3["slot ka seq odd bacha, head nahi badha: readers ko kabhi adhoora data nahi"]
    S3 --> S3b["control socket EOF ya EVENT; naya ring (sealed memfd dobara RW nahi ho sakta)"]
    Q -->|"broker (zl-hwd) mara"| S4["sabke socket EOF; zl-init restart; libzl reconnect + reopen; pehle sample pe ZL_F_DISCONT"]
    Q -->|"producer atka (zinda par data nahi)"| S5["readers ka wait timeout; zl-init watchdog backend restart karta hai"]
    Q -->|"producer kharab data"| S6["-EPROTO, reader detach, broker log"]
```

| Case | Kya hota hai | Kaun theek karta hai | Test |
| --- | --- | --- | --- |
| Reader dheema (overwrite ring) | reader samples khota hai, `lost` badhta hai, agle sample pe `ZL_F_RING_LOST` | koi nahi chahiye; app decide kare | slow reader test: `got + lost == pushed` |
| Reliable reader dheema (`DROP_NEWEST`) | producer naye samples chhodta hai, `dropped` badhta hai | broker reader ka lag monitor karta hai; trusted reader hi reliable hai | drop test |
| Reader `kill -9` | page mein stale tail aur `in_wait` reh sakte hain | broker: pidfd readable → `active_mask` se hatao → `qs_gen` badalne ke baad page unmap. Mask se hatte hi stale `in_wait` ki wajah se wakes band | 1 ms ke andar cleanup |
| (27 Dec ko bana) | `zl_stream` neeche ki teen lines (producer kill, backend restart, broker crash) apne aap sambhalta hai; naya ring `EVENT MOVED` se, naye reader ka tail 0 (naya ring), MOVED ke baad server reader turant active karta hai | `libzl-ring` | [crash test](../kernel/qemu/results/2026-12-27-zl-ring-crash.md) |
| Producer `kill -9` beech write mein | us slot ka seq odd, `head` purana. Readers ko naya data nahi, adhoora bhi nahi | readers socket EOF / `EVENT` dekhte hain. Sealed memfd ko naya process RW map nahi kar sakta, isliye restart pe naya ring + `MOVED` | test hook se reserve aur commit ke beech kill |
| Backend ka restart (same process, jaise sensor reconfig) | wahi ring, `epoch++`, pehle sample pe `ZL_F_DISCONT` | producer | reconfig test |
| Broker (zl-hwd) crash | saare control sockets band, data aana band | zl-init restart karta hai; libzl backoff ke saath reconnect aur reopen; app ko naye ring ka pehla sample `ZL_F_DISCONT` ke saath | zl-hwd kill test |
| Producer zinda par atka | `head` nahi badhta | readers `zl_ring_wait` ke timeout se jaante hain; zl-init ka service watchdog | hang injection |
| Memory pressure | ring memory mlocked hai, swap ya page fault nahi | `[memory] lock = true` (zl-init) aur `RLIMIT_MEMLOCK` | `stress-ng --vm` ke saath latency |
| OOM killer reader ko maare | reader crash jaisa | upar wala pidfd cleanup | |
| Suspend / resume | `CLOCK_MONOTONIC` suspend mein rukta hai, `CLOCK_BOOTTIME` nahi | `clock_id` header mein hai; suspend ke paar time chahiye to BOOTTIME wala ring | khula sawaal |
| 64-bit position overflow | practically namumkin (1 MHz pe 5.8 lakh saal) | kuch nahi | |

## Versioning

- **Data layout:** `ver_major` alag ho to attach mana (`-EPROTONOSUPPORT`). `ver_minor` reader se bada ho to bhi attach chalega: minor version sirf header ke reserved hisse mein naye fields aur naye `features` bits jod sakta hai, aur reserved bytes ka purana matlab (zero) nahi badalta. Slot ka layout ya seq encoding badle to major bump.
- **`features`:** reader jo feature nahi samajhta aur jo us stream ke liye zaroori hai (jaise `ZL_FEAT_DESC`), us stream pe attach mana karta hai.
- **Control protocol:** `HELLO` mein dono taraf min/max protocol version; server dono ka sabse bada common version chunta hai. TLV tags ka bit 15 "optional" hai, isliye naye optional TLVs purane clients ko nahi todte.
- **Sample formats:** `sample_format` id zl-hwd ki format table se. Format ka matlab kabhi nahi badalta; naya format = naya id.

```mermaid
flowchart LR
    A["attach"] --> B{"magic sahi?"}
    B -->|"nahi"| X["-EBADF"]
    B -->|"haan"| C{"ver_major == 1?"}
    C -->|"nahi"| Y["-EPROTONOSUPPORT"]
    C -->|"haan"| D{"zaroori features samajh aate hain?"}
    D -->|"nahi"| Z["-ENOTSUP"]
    D -->|"haan"| E{"seals + size + geometry sahi?"}
    E -->|"nahi"| W["-EINVAL"]
    E -->|"haan"| OK["attach ho gaya"]
```

## libzl-ring API

Do headers: `zl_ring.h` (structs, cold path declarations) aur `zl_ring_hot.h` (`static inline` hot path, taaki inline ho). Library sirf ring sambhalti hai; socket, tokens aur node naam `libzl` aur zl-hwd ka kaam hain.

```c
/* ---------- banana aur hatana (cold path, producer/broker) ---------- */

struct zl_ring_params {
    const char *name;          /* debug naam, 63 chars tak */
    uint32_t slot_payload;     /* chahiye kitne payload bytes; slot_size isse round hota hai */
    uint32_t slot_count;       /* 2 ki power, 2 .. 2^20 */
    uint32_t policy;           /* ZL_POLICY_* */
    uint32_t clock_id;         /* CLOCK_MONOTONIC */
    uint32_t sample_format;
    uint32_t features;
    uint32_t flags;            /* ZL_RING_HUGETLB, ZL_RING_NO_MLOCK */
    uint64_t stream_id;
};

/* memfd banao, size, mmap RW + MAP_POPULATE, mlock, header likho, seals lagao.
   0 ya -errno. *out sirf success pe. */
int  zl_ring_create(const struct zl_ring_params *p, struct zl_ring **out);

/* data memfd ka fd (readers ko bhejne ke liye; RO hi map ho sakta hai) */
int  zl_ring_data_fd(const struct zl_ring *r);

/* naya reader slot: reader page memfd banata hai, producer ke liye RO map karta hai.
   *page_fd reader ko bhejna hai (RW). flags: ZL_RD_RELIABLE.
   Reader tab tak inactive jab tak zl_ring_reader_activate() na ho. */
int  zl_ring_reader_alloc(struct zl_ring *r, uint32_t flags, int *page_fd, uint32_t *idx);
int  zl_ring_reader_activate(struct zl_ring *r, uint32_t idx);
/* mask se hatao; page grace period (qs_gen) ke baad free */
void zl_ring_reader_free(struct zl_ring *r, uint32_t idx);

/* state = CLOSED, sabko jagao (readers -EPIPE dekhte hain) */
void zl_ring_close(struct zl_ring *r);
void zl_ring_destroy(struct zl_ring *r);

/* ---------- producer hot path (zl_ring_hot.h) ---------- */

void *zl_ring_reserve(struct zl_ring *r, struct zl_sample_hdr **sh);   /* NULL = drop */
void  zl_ring_commit(struct zl_ring *r);
int   zl_ring_push(struct zl_ring *r, const void *data, uint16_t len,
                   uint64_t ts_ns, uint32_t src_seq, uint16_t flags);   /* 0, -ENOBUFS, -EMSGSIZE */
void  zl_ring_mark_discont(struct zl_ring *r);   /* epoch++, agle sample pe ZL_F_DISCONT */

/* ---------- reader (attach cold, baaki hot) ---------- */

struct zl_attach_opts {
    uint32_t wait_mode;        /* ZL_WAIT_SPIN | HYBRID | FUTEX | EVENTFD */
    uint32_t spin_ns;          /* HYBRID ke liye */
    uint32_t history;          /* kitne purane samples se shuru (0 = sirf naya) */
    uint32_t expect_format;    /* 0 = koi bhi; warna milna chahiye */
};

/* fds ke checks (seals, size, magic, version, geometry), mmap, mlock.
   fds library ke paas chale jaate hain (detach pe band). */
int  zl_ring_attach(int data_fd, int page_fd, const struct zl_attach_opts *o,
                    struct zl_ring_reader **out);
void zl_ring_detach(struct zl_ring_reader *rd);

int  zl_ring_pop(struct zl_ring_reader *rd, struct zl_sample_hdr *hdr, void *buf, size_t cap);
int  zl_ring_pop_latest(struct zl_ring_reader *rd, struct zl_sample_hdr *hdr, void *buf, size_t cap);
const void *zl_ring_peek(struct zl_ring_reader *rd, struct zl_sample_hdr *hdr, zl_peek_t *tok);
int  zl_ring_peek_end(struct zl_ring_reader *rd, const zl_peek_t *tok);
int  zl_ring_wait(struct zl_ring_reader *rd, uint64_t deadline_ns);      /* absolute, 0 = hamesha */
int  zl_ring_wait_fd(const struct zl_ring_reader *rd);                   /* EVENTFD mode ka fd */

/* ---------- stats (dono taraf) ---------- */
struct zl_ring_stats { uint64_t head, dropped, wakes, tail, lost, pops; uint32_t epoch, state; };
void zl_ring_stats_get(const struct zl_ring_reader *rd, struct zl_ring_stats *st);
```

**Threading rules:**

- `struct zl_ring` ka hot path sirf producer thread se. `reader_alloc/activate/free` broker ke kisi bhi thread se (wo sirf atomic masks badalte hain).
- `struct zl_ring_reader` ek hi thread se. Ek process ke do threads ko same stream chahiye to do readers.
- Hot path functions signal-safe hain (sirf atomics), isliye signal handler se `push` kiya ja sakta hai. `wait` signal se `-EINTR` laut sakta hai.

**Error codes:**

| Code | Kab |
| --- | --- |
| `>0` (pop) | payload ke bytes |
| `-EAGAIN` | ring khaali (pop) / jhootha wake (wait) |
| `-ETIMEDOUT` | wait ki deadline nikal gayi |
| `-EINTR` | wait signal se toota |
| `-EPIPE` | ring `CLOSED` |
| `-EMSGSIZE` | `buf` chhota hai (tail nahi badhta, bade buf se dobara bulao) |
| `-ENOBUFS` | `DROP_NEWEST` mein jagah nahi (push) |
| `-EPROTO` | producer ne impossible state likhi; reader ko detach karna chahiye |
| `-EINVAL`, `-EBADF`, `-EPROTONOSUPPORT`, `-ENOTSUP` | attach ke checks fail |

## Ring ka size kaise chunein

Rule: `slot_count >= 2 × (reader ka sabse lamba atakna × rate)`, aur 2 ki power tak round up. `slot_size = round_up_64(24 + payload)`. Ring ki gehrai latency nahi badhati: reader jab tak saath chal raha hai, use naya sample turant milta hai. Gehrai sirf ye tay karti hai ki reader kitna atak sakta hai bina data khoye.

| Stream | Rate | Payload | slot_size | slot_count | Memory | Kitni history |
| --- | --- | --- | --- | --- | --- | --- |
| gyro / accel | 1 kHz | 12 B (3 × float) | 64 | 1024 | 64 KiB + 4 KiB | ~1 s |
| touch (ek scan ke saare contacts) | 240 Hz **(guess)** | 10 contacts × 12 B = 120 B | 192 | 512 | 96 KiB + 4 KiB | ~2 s |
| audio capture 48 kHz stereo s16, 1 ms period | 1000 /s | 192 B | 256 | 256 | 64 KiB + 4 KiB | 256 ms |
| camera descriptors | 30-60 fps | 24 B | 64 | 64 | 4 KiB + 4 KiB | ~1-2 s |
| zl-log (har process) | burst | 256 B record | 320 | 4096 | 1.25 MiB + 4 KiB | burst size pe |

Huge pages (`MFD_HUGETLB`) sirf bade rings (jaise zl-log ya kai MB wale) ke liye. Iske liye pehle se huge pages reserve chahiye (`vm.nr_hugepages`), aur hugetlb memfd pe sealing ka support Linux 4.16 ke aas paas aaya **(check)**. 64 KiB ke rings ke liye normal pages theek hain.

## Performance targets

Saare numbers **(guess)** hain jab tak apne laptop aur phone pe naape na jaayein. Naapne ke baad yahan asli number likhna aur `docs/latency-budgets.md` mein bhi.

| Cheez | Target (guess) | Naapne ka tareeka |
| --- | --- | --- |
| `push` (64 B slot, koi sone wala nahi) | < 50 ns, phone ke Gold core pe | 1000 pushes ka batch, `clock_gettime` baseline minus |
| `pop` (64 B copy) | < 50 ns | same |
| producer se spin karte reader tak (cross-core) | p99 < 1 µs | `ts_ns` se pop tak, bench |
| futex wake se reader chalne tak, PREEMPT_RT + isolated core | p99 < 20 µs | bench, `ZL_WAIT_FUTEX` |
| Hot path pe syscalls (koi sone wala nahi) | 0 | `strace -c` / `perf trace` |
| Hot path pe page faults | 0 | `perf stat -e page-faults` |
| Hot path pe malloc | 0 | LD_PRELOAD counter ya `ltrace` |

**Ek anchor number (target nahi):** is design ke ek throwaway C prototype ko 24 Dec 2026 ko ek shared cloud VM pe chalaya (x86_64, 4 vCPU, normal non-RT Linux 6.18, producer aur reader alag vCPU pe, 2 µs ke gap pe 10 lakh samples, 64 B slots, 1024 slots):

| Mode | p50 | p99 | p99.9 | max |
| --- | --- | --- | --- | --- |
| spin | 229 ns | 270 ns | 8.5 µs | 78 µs |
| futex | 4.9 µs | 16.5 µs | 32.7 µs | 306 µs |

Usi prototype ke slow-reader test (reader har 100 samples pe 2 ms soya) mein 10,00,000 pushes = 1,02,823 mile + 8,97,177 lost, aur ek bhi torn sample nahi. Ye sirf dikhata hai ki algorithm end-to-end chalta hai. Cloud VM ka scheduler aur shared hardware tumhare laptop jaisa nahi hai, aur RT kernel bhi nahi tha, isliye inhe target mat maanna.

## Test plan

```mermaid
flowchart LR
    U["unit: layout, encoding, validation"] --> F["functional: 1 aur kai readers, policies"]
    F --> C["concurrency: TSan (threads mode), GenMC model check, litmus"]
    C --> X["crash: kill -9 producer/reader, test hooks"]
    X --> Z["fuzz: TLV parser, attach, random producer bytes"]
    Z --> A["ARM64 hardware run + mutation test"]
    A --> L["24 ghante soak"]
```

**Unit:**

- `static_assert`: struct sizes aur offsets (upar wale), `sizeof(struct zl_slot) == 24`.
- Seq encoding: `2p+1` / `2p+2` helpers, `p = 0` aur bade `p` pe.
- `zl_ring_create` mana kare: slot_count 2 ki power nahi, 1, ya 2^20 se zyada; payload itna bada ki slot_size `uint32` se bahar.
- `zl_ring_attach` mana kare: galat magic, `ver_major = 2`, `F_SEAL_SHRINK` ya `F_SEAL_FUTURE_WRITE` missing, `fstat` size geometry se alag, `slot_size` 64 ka multiple nahi.

**Functional:**

- 1 reader, 10 lakh samples: sab order mein, `seq` mein gap nahi, payload sahi.
- 4 readers: har ek ko saare samples.
- Overwrite: dheema reader ke liye `got + lost == pushed`, aur jo mila wo order mein aur bina torn.
- `DROP_NEWEST` + 1 reliable reader: reader kuch nahi khota; `got + dropped == pushed`; producer kabhi block nahi.
- `peek` / `peek_end`: forced overwrite pe `-ESTALE`.
- `pop_latest`: hamesha `head - 1` wala.
- `history` option: naya reader sahi purane position se shuru.
- `-EMSGSIZE` ke baad bade buf se wahi sample milta hai.

**Concurrency:**

- **Thread mode:** same memory ko threads mein map karke ThreadSanitizer (`-fsanitize=thread`) ke saath stress, relaxed-copy build mein. TSan processes ke beech shared memory ko nahi dekhta, isliye ye threads wala variant zaroori hai.
- **GenMC** (C11 memory model ka model checker): chhota model (2 slots, producer 3 push, 1 reader 3 pop, ek waiter) aur assert ki reader kabhi torn sample accept na kare aur kabhi wake na chhoote.
- **Litmus tests** (`herd7`, aarch64 model): publish (MP pattern), seqlock, aur wake (SB pattern) teeno ke liye, taaki ARM64 pe bhi ordering ka hisaab sahi ho.

**Crash:**

- Test hook (`ZL_TEST_HOOK_AFTER_RESERVE`) jo reserve aur commit ke beech `raise(SIGKILL)` kare: reader kabhi adhoora sample na de, aur control socket EOF ya timeout dekhe.
- Reader ko random waqt pe `kill -9`: broker 1 ms ke andar bit hata de, aur page grace period ke baad free ho.
- Producer `kill -9` → naya ring + `MOVED` flow.

**Fuzz:**

- libFuzzer: TLV parser (random messages), `zl_ring_attach` (random header bytes ek memfd mein).
- Malicious producer simulation: ek thread data region mein random bytes likhta rahe aur reader `pop` kare, AddressSanitizer ke saath: reader kabhi crash ya out-of-bounds na kare, sirf `-EPROTO` ya lost.

**ARM64:**

- Poora test suite asli ARM64 hardware pe (Raspberry Pi 4/5, koi ARM64 board, ya baad mein phone). QEMU TCG ordering bugs pakadne ka bharosemand tareeka nahi hai.
- Mutation test: jaan-boojh ke ek fence hata ke build karo; ARM64 pe stress test fail hona chahiye. Fail na ho to test kamzor hai.

**Soak:** 24 ghante, 4 streams × 1 kHz, kai readers aate-jaate: fd count aur RSS nahi badhne chahiye, `lost` sirf jaan-boojh wale dheeme readers pe.

## Benchmark plan (laptop pe)

Bina phone ke, laptop pe do processes, alag physical cores.

```mermaid
flowchart TB
    S["setup: governor performance, cores chuno, RT priority"] --> B["bench chalao: mode x load x rate x readers"]
    B --> H["har sample: latency = pop time - ts_ns"]
    H --> HG["histogram: 10 ns bins 0-100 us, phir log bins, overflow"]
    HG --> R["report: p50, p99, p99.9, max, lost, push/pop ns"]
    R --> D["docs/latency-budgets.md mein likho"]
```

**Setup:**

```bash
# CPU frequency fix (numbers stable)
sudo cpupower frequency-set -g performance
# physical cores dekho: SMT siblings (same CORE) pe producer aur reader mat rakho
lscpu -e=CPU,CORE,ONLINE
# memory lock ki limit
ulimit -l unlimited
# run: producer core 2 pe, reader core 4 pe, FIFO priority 80
sudo chrt -f 80 taskset -c 2 ./zl-ring-bench --role producer --rate 1000 --count 1000000 &
sudo chrt -f 80 taskset -c 4 ./zl-ring-bench --role reader --mode spin
```

Laptop pe RT kernel aur `isolcpus` optional hain: pehle normal kernel pe naapo, phir RT kernel pe, aur dono numbers likho. Fark khud ek seekh hai.

**Bench program ka design:**

- Producer har sample mein `ts_ns = clock_gettime(CLOCK_MONOTONIC)` likhta hai, phir commit. Reader pop ke turant baad `clock_gettime` leta hai. Dono same machine pe hain, to clock sync ki zaroorat nahi.
- `clock_gettime` (vDSO) ka apna kharcha (~20-30 ns **(guess)**) pehle back-to-back calls se naapo aur latency se ghatao.
- Latency histogram fixed array mein (10 ns ke bins 0 se 100 µs tak, uske baad log2 bins, phir overflow), taaki bench khud malloc ya syscall na kare.
- Producer ka push cost: 1000 pushes ke batch ka time / 1000.
- Har run ke baad output: CSV histogram + ek line summary.

**Run matrix:**

| Parameter | Values |
| --- | --- |
| wait mode | spin, hybrid (20 µs), futex |
| load | idle; doosre cores pe `stress-ng --cpu N --vm 2 --io 2` |
| rate | 1 kHz, 10 kHz, jitna tez ho sake |
| readers | 1, 4 |
| slot | 64 B, 256 B |

**Report ka format (har run ki ek row):**

| Machine | Kernel | Mode | Load | Rate | Readers | p50 | p99 | p99.9 | max | lost | push ns | pop ns |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| laptop, CPU naam | 6.x, RT ya nahi | spin | idle | 1 kHz | 1 | | | | | | | |

## Banane ka order

**Abhi tak (27 Dec):** M5 ka zl-capd hissa bhi ho gaya: token check [`services/cap/`](../services/cap/README.md), server mein `require_token` aur `zl_ring_server_revoke()`, `EVENT REVOKED` ([result](../kernel/qemu/results/2026-12-27-zl-capd.md)). M6 bhi ho gaya: [`src/zl_ring_stream.c`](src/zl_ring_stream.c) (`zl_stream`: reconnect + reopen, MOVED, DISCONT) aur `zl_ring_server_replace_node()` ([result](../kernel/qemu/results/2026-12-27-zl-ring-crash.md)). M4 bhi ho gaya: [`proto/`](proto/), [`src/zl_ring_server.c`](src/zl_ring_server.c), [`src/zl_ring_client.c`](src/zl_ring_client.c), saath mein M5/M6 ke kuch hisse (`SO_PEERPIDFD`, reader mara to cleanup, uid/gid policy, cap token hook) ([result](../kernel/qemu/results/2026-12-27-zl-ring-ctl.md)). M1, M2 aur M3 ho gaye (v2 header line 0 ke saath): [`include/`](include/), [`src/zl_ring.c`](src/zl_ring.c), [`tests/`](tests/), [`bench/`](bench/). [Result](../kernel/qemu/results/2026-12-27-zl-ring.md).

Har milestone ke aakhir mein ek gate hai. Gate pass hue bina aage mat badhna (architecture.md ke roadmap jaisa).

```mermaid
flowchart TB
    M1["M1: structs + create/attach + ek thread mein push/pop"] --> G1{"unit tests pass"}
    G1 --> M2["M2: fork se do processes, spin mode, bench v0"]
    M2 --> G2{"latency histogram laptop pe"}
    G2 --> M3["M3: futex wait/wake (eventcount)"]
    M3 --> G3{"futex mode mein 10 lakh samples, koi atka nahi"}
    G3 --> M4["M4: control plane: SEQPACKET, TLV, SCM_RIGHTS, HELLO/OPEN/CLOSE"]
    M4 --> G4{"fuzzer 1 ghanta bina crash"}
    G4 --> M5["M5: security: seals, RO maps, reader pages, SO_PEERPIDFD, cap hook (stub)"]
    M5 --> G5{"RW mmap EPERM, malicious reader tests"}
    G5 --> M6["M6: crash handling: pidfd cleanup, MOVED, epoch"]
    M6 --> G6{"kill -9 tests pass"}
    G6 --> M7["M7: DROP_NEWEST + reliable readers (zl-log ke liye)"]
    M7 --> M8["M8: ARM64 run, GenMC, litmus, mutation test"]
    M8 --> G8{"ARM64 pe sab pass, fence hatane pe fail"}
    G8 --> M9["M9: dmabuf descriptors + return ring (camera ke saath, Phase 8)"]
```

M1 se M3 Phase 0 ka sabse pehla kaam hai, aur inke liye sirf laptop chahiye.

## zl-ring v2: aage ka design

Ye section 24 Dec 2026 ki baat-cheet ke "zl-ring v2" suggestions ko design mein badalta hai. Code abhi likha nahi gaya, isliye header ki jo cheezein v2 mein hain, unhe chaho to seedha pehle release (layout 1.0) mein le sakte ho; alag isliye rakhi hain taaki tum chun sako. Kai cheezein upar ke v1 design mein pehle se hain; table mein likha hai kaunsi nayi hai.

| Suggestion | v1 mein pehle se? | v2 mein kya |
| --- | --- | --- |
| Ek API, teen stream kinds (queue, mailbox, descriptor) | queue aur descriptor haan, mailbox nahi | header mein `kind`, mailbox ka triple buffer |
| Generation counter | haan (`epoch`) | naam `generation`, har pop pe check |
| Schema hash | nahi (sirf `sample_format` id) | header mein 64-bit `schema_hash` |
| Clock index | nahi | `period_ns` + `zl_ring_find_ts()` |
| Per-hop latency trace aur health counters | counters thode (dropped, wakes, lost, pops) | optional trace block + health counters ka poora set |
| Batch publish | nahi | `reserve_n` / `commit_n` |
| Reader ki cached head | nahi | slot ka seq hi publish signal, head kam padhna |
| Har reader ka apna wake word | nahi (khula sawaal tha) | header page mein per-reader wake words |
| RT reader spin apne core pe | haan (`ZL_WAIT_SPIN`) | ARM64 `wfe` wala low-power spin |
| PROT_READ, memfd seals, mlock, huge pages | haan | badlaav nahi |
| Audio dataflow graph | nahi | zl-audiod ka graph, ek RT thread, ek period |
| Ring mirroring (zl-linkd + PTP) | nahi | PC pe wahi ring, wahi API |

```mermaid
flowchart TB
    API["libzl-ring: ek API (open, attach, pop, wait, stats)"] --> K{"header.kind"}
    K -->|"ZL_KIND_QUEUE"| Q["queue: SPMC ring, har sample<br/>audio, IMU, touch"]
    K -->|"ZL_KIND_MAILBOX"| MB["mailbox: triple buffer, sirf sabse naya<br/>light, proximity, battery"]
    K -->|"ZL_KIND_DESC"| DS["descriptor: ring mein dmabuf id<br/>camera, display"]
    Q --> HDR["common header: generation, schema_hash, clock index, health"]
    MB --> HDR
    DS --> HDR
    HDR --> GRAPH["upar: zl-audiod dataflow graph"]
    HDR --> MIRROR["upar: zl-linkd mirror, PC pe same API"]
```

### 1. Teen stream kinds, ek API

Teeno kinds ka control plane (`OPEN`, `OPEN_ACK`, fds, seals, zl-capd token) aur attach ke checks same hain. Sirf data region ka layout aur pop ka matlab alag hai. `OPEN_ACK` mein `KIND` TLV aata hai aur header ke `kind` field se milna chahiye.

| Kind | Data region | Reader ko kya milta hai | Producer kabhi rukta hai? | Kab use karo |
| --- | --- | --- | --- | --- |
| `ZL_KIND_QUEUE` | upar wala slot ring | har sample order mein, ya `lost` count | nahi | jahan har sample zaroori: audio, IMU, touch |
| `ZL_KIND_MAILBOX` | triple buffer | sirf sabse naya value, kabhi purana ya adhoora nahi | nahi | dheema badalne wale sensors jahan sirf "abhi ki value" chahiye |
| `ZL_KIND_DESC` | queue ring jiske payload `zl_buf_desc` hain + return ring | frame ka buffer id, data dmabuf mein | nahi (free buffer na ho to frame chhodta hai) | camera, display |

**Mailbox (triple buffer):** teen buffers aur ek atomic `state` word, jisme "beech wale buffer ka index" aur "naya hai" bit hai. Producer aur reader kabhi ek hi buffer nahi chhoote, isliye koi retry ya torn read nahi.

```mermaid
flowchart LR
    subgraph PROD["producer"]
        PB["back buffer mein likho"] --> PX["state = exchange(state, back | FRESH)"]
        PX --> PN["purana middle ab naya back"]
    end
    subgraph RD["reader"]
        RQ{"state mein FRESH?"} -->|"haan"| RX["state = exchange(state, front)"]
        RX --> RN["purana middle ab naya front: padho"]
        RQ -->|"nahi"| RF["front wahi, kuch naya nahi"]
    end
    PX -.-> RQ
```

```c
#define ZL_MB_FRESH 0x4u          /* bit 2; bits 0-1 = middle buffer ka index */

struct zl_mailbox {               /* data region ke header page ke baad */
    alignas(ZL_CACHELINE) _Atomic uint32_t state;  /* middle | FRESH */
    uint8_t _pad[ZL_CACHELINE - 4];
    /* iske baad 3 buffers, har ek slot_size ka (64 ka multiple):
       buf(i) = (uint8_t *)m + ZL_CACHELINE + i * slot_size */
};

/* producer: back ka index private (shuru mein 0, middle 1, reader ka front 2) */
static inline void zl_mb_publish(struct zl_mailbox *m, uint32_t *back)
{
    /* buf[*back] pehle hi likh diya gaya hai */
    uint32_t old = atomic_exchange_explicit(&m->state, *back | ZL_MB_FRESH,
                                            memory_order_acq_rel);
    *back = old & 3u;
}

/* reader: 1 = naya value front mein, 0 = kuch naya nahi */
static inline int zl_mb_take(struct zl_mailbox *m, uint32_t *front)
{
    if (!(atomic_load_explicit(&m->state, memory_order_relaxed) & ZL_MB_FRESH)) return 0;
    uint32_t old = atomic_exchange_explicit(&m->state, *front, memory_order_acq_rel);
    *front = old & 3u;
    return 1;
}
```

Ek zaroori pech: triple buffer **ek producer, ek reader** ke liye hai, kyunki `state` word mein reader ka bhi likhna hai (exchange). Is design mein reader ke paas data region RO hai, isliye ye directly nahi chalega. Do raaste:

- **Har reader ka apna mailbox, reader ke page mein nahi, producer ke data memfd mein**, aur reader sirf `FRESH` padhe aur producer ko return ring se "maine le liya" bataye. Ye pechida hai.
- **Aasaan raasta (suggestion):** mailbox ko andar se 4 slots ka queue ring + `zl_ring_pop_latest()` banao. Producer har update pe naya slot likhta hai, reader hamesha `head - 1` padhta hai aur seqlock check karta hai. Kai readers chal jaate hain, sab kuch RO rehta hai, aur API mein `kind = MAILBOX` sirf ye batata hai ki purane samples ka matlab nahi. Asli triple buffer sirf wahan jahan reader trusted ho aur use RW mapping di ja sake (jaise zl-hwd ke andar ke do threads).

Main aasaan raasta suggest karta hoon jab tak benchmark kuch aur na kahe.

### 2. Header mein naya kya

```c
/* line 0 v2: _rsv0 ki jagah kind, aur do naye fields. Line abhi bhi 64 bytes. */
uint32_t magic;          /* 0  */
uint16_t ver_major;      /* 4  */
uint16_t ver_minor;      /* 6  */
uint32_t hdr_size;       /* 8  */
uint32_t slot_size;      /* 12 */
uint32_t slot_count;     /* 16 */
uint32_t policy;         /* 20 */
uint32_t clock_id;       /* 24 */
uint32_t features;       /* 28 */
uint32_t sample_format;  /* 32 */
uint32_t kind;           /* 36: ZL_KIND_QUEUE / MAILBOX / DESC */
uint64_t stream_id;      /* 40 */
uint64_t schema_hash;    /* 48 */
uint64_t period_ns;      /* 56: nominal period, jaise 1 kHz = 1000000; 0 = irregular */
```

**Generation counter:** v1 ka `epoch` hi hai, naam `generation`. Producer restart (same process) ya config badalne pe `generation++`. Reader har pop pe `generation` (head wali line pe, to extra cache miss nahi) apni copy se milata hai; badla ho to us sample pe `ZL_F_DISCONT`. Producer ka process hi mar jaaye to naya ring aata hai (v1 wala `MOVED` flow), aur naye ring ka pehla sample `ZL_F_DISCONT` ke saath.

**Schema hash:** data format ka 64-bit hash, taaki galat format kabhi padha hi na jaaye.

- Schema ek canonical string hai, jaise `zl.vec3/1{x:f32,y:f32,z:f32}unit=rad/s`. Field order, types aur unit sab isme.
- `schema_hash` = us string ke SHA-256 ke pehle 8 bytes (cryptographic hash isliye ki galti se do schemas ka hash same na ho; ye security nahi, sirf collision se bachna hai).
- App attach pe apna expected hash deta hai (`zl_attach_opts.expect_schema`); alag ho to `-ENOTSUP`, aur `REASON` mein dono schema strings (control plane se).
- `sample_format` id bacha rahega (chhota, switch-case ke liye); hash uski guarantee hai.

**Clock index:** "is microsecond wala sample do".

- Queue ring mein positions lagataar hain aur `ts_ns` badhta hi hai, isliye `tail..head` ke beech binary search ho sakta hai.
- Pehle `period_ns` se andaza: `pos ≈ head - 1 - (ts_last - ts) / period_ns`, phir aas paas binary search. Har padha hua slot seqlock se validate.
- API: `int zl_ring_find_ts(zl_ring_reader *rd, uint64_t ts_ns, uint64_t *pos)` aur `zl_ring_read_at(rd, pos, ...)`. Jo position overwrite ho chuka, uspe `-ESTALE`.
- Ye sirf utni history pe chalta hai jitni ring mein bachi hai. Lambi history chahiye to ring bada rakho ya zl-trace mein record karo.

**Per-hop latency trace (optional, `ZL_FEAT_TRACE`):** sample header ke baad ek chhota block:

```c
struct zl_trace_blk {             /* 16 bytes, sirf ZL_FEAT_TRACE wale rings mein */
    uint32_t d_irq_ns;            /* ts_ns se driver IRQ thread tak */
    uint32_t d_backend_ns;        /* ts_ns se backend ne data padha */
    uint32_t d_push_ns;           /* ts_ns se commit tak */
    uint32_t d_relay_ns;          /* agar koi service beech mein (jaise zl-sensord) */
};
```

Har value `ts_ns` se delta hai (32-bit = 4.29 s tak), aur reader apna pop time khud jodta hai. Har slot 16 bytes bada hota hai, isliye ye debug build ya "har Nth sample" sampling ke liye; production mein band. `zl-ctl latency` aur zl-trace inhi se har hop ka p50/p99 dikhate hain.

**Health counters:** producer ke (header line 2 aur ek nayi line): `pushes`, `dropped`, `wakes`, `max_push_ns` (reserve se commit tak, sabse bada). Reader ke (uske page mein): `pops`, `lost`, `max_lag` (sabse bada `head - tail`), `max_pop_ns`. Ye sab relaxed atomics hain aur `STATS` message aur `zl-ctl` se padhe jaate hain. Max values ko reset karne ke liye `STATS_REQ` mein `RESET_MAX` flag.

### 3. Speed ke liye

**Batch publish (producer):** 8 ya 16 samples ek saath publish.

```c
/* k slots reserve; har slot ka seq odd, ek hi release fence */
int  zl_ring_reserve_n(struct zl_ring *r, unsigned k, struct zl_slot_view *v);
/* har slot ka seq even (release), phir head += k ek seq_cst store, ek hi waiter check */
void zl_ring_commit_n(struct zl_ring *r, unsigned k);
```

Fayda: `head` ka store aur `in_wait` ka check k samples pe ek baar. Kharcha: batch ka pehla sample k-1 periods der se dikhta hai. Isliye batching sirf bahut tez streams (jaise 8 kHz IMU, ya per-frame audio) ke liye; touch aur 1 kHz gyro jaise streams mein k = 1. Kitna fayda hota hai, ye benchmark se naapna **(guess: tez streams pe producer ka kharcha aadha ya kam)**.

**Cached head (reader):** reader `head` ko har pop pe nahi padhta.

- Slot ka seq hi publish ka signal hai: `seq == 2t+2` (acquire) matlab position `t` tayyar hai, kyunki producer seq ko data ke baad release se likhta hai. To reader pehle seedha slot ka seq dekhta hai.
- `seq == 2t+1` ya chhota (purane round ka): abhi nahi aaya, "khaali". `seq > 2t+2`: overwrite, ab hi `head` padh ke kood lagao.
- `head` sirf tab padha jaata hai jab overwrite pakda jaaye, wait mein jaana ho, ya lag stats chahiye. Isse readers producer ki head wali cache line ko kam kheenchte hain.
- v1 mein `seq < 2t+2` ko `-EPROTO` maana tha (kyunki tab head pehle padha jaata tha). Cached-head mode mein iska matlab "abhi nahi aaya" hai. Corruption ka pata tab bhi chalta hai jab `head` padha jaaye aur `head > t` ho par seq chhota ho.

**Har reader ka apna wake word:** v1 ka khula sawaal yahan band hota hai.

```c
/* header page mein, line 4 se: har reader ki ek cache line. Producer likhta hai, reader RO padhta hai. */
alignas(ZL_CACHELINE) struct { _Atomic uint32_t word; uint8_t _pad[60]; } wake[ZL_MAX_READERS];
```

Reader `i` apne `wake[i].word` pe `FUTEX_WAIT` karta hai (RO mapping pe chalta hai). Producer sirf un readers ko jagata hai jinka `in_wait == 1`: `wake[i].word++` phir `FUTEX_WAKE(&wake[i].word, 1)`. Fayda: koi thundering herd nahi, aur jo reader `in_wait` jhooth-mooth set rakhe, uska nuksaan sirf ek syscall per push tak. Kharcha: agar teen reader so rahe hain to teen syscalls. 16 lines × 64 B = 1 KiB header page ke reserved hisse mein aa jaata hai. `ZL_FEAT_PER_READER_WAKE` feature bit, aur benchmark se tay karo default kaunsa **(guess: 1-2 sone wale readers pe per-reader behtar, zyada pe shared)**.

**RT reader ka spin apne core pe:** `ZL_WAIT_SPIN` sirf isolated RT core pe (zl-admitd isi shart pe deta hai). ARM64 pe busy loop ki jagah low-power spin: `head` ya slot seq ko exclusive load (`ldaxr`) se padho aur `wfe` karo; jab producer us cache line pe likhta hai to exclusive monitor clear hota hai aur core jaag jaata hai. Linux kernel arm64 pe `smp_cond_load_acquire` mein yahi tareeka use karta hai. Is spin ki wake latency aur bijli ka kharcha phone pe naapna **(guess)**. x86 laptop pe `pause` instruction, ya naye Intel CPUs pe `umonitor`/`umwait`.

**Memory:** readers ke liye `PROT_READ`, memfd seals, `mlock` aur huge pages v1 mein jaise likhe hain waise hi ([Security](#security), [Ring ka size kaise chunein](#ring-ka-size-kaise-chunein)). v2 mein badlaav nahi.

### 4. Audio ke liye dataflow graph

zl-audiod mein mic se filter se speaker tak ki chain ek hi RT thread mein, ek period ke andar, order se chalti hai. Graph ke andar nodes ke beech koi zl-ring aur koi wake nahi: ek node ka output seedha agle node ka input buffer hai (same thread, same cache). zl-ring sirf graph ki seema pe hai, jahan apps audio dete ya lete hain.

```mermaid
flowchart LR
    ALSA_IN["ALSA capture (mmap), 1 ms period"] --> N1["node: mic gain"]
    APP1["app A playback ring"] --> N3["node: mixer"]
    APP2["app B playback ring"] --> N3
    N1 --> N2["node: filter (jaise high-pass, EQ)"]
    N2 --> N3
    N2 --> OUT_APP["app C capture ring"]
    N3 --> N4["node: volume + limiter"]
    N4 --> ALSA_OUT["ALSA playback (mmap)"]
    CLK["SCHED_DEADLINE period: ALSA period se align"] -.-> N1
```

**Design:**

- **Ek cycle:** ALSA period ka interrupt (ya `snd_pcm_mmap` ka avail) cycle shuru karta hai. Thread graph ke nodes ko topological order mein ek ke baad ek chalata hai, har node ka `process(in, out, frames)`, phir ALSA ko output deta hai. Ye JACK aur PipeWire ke "process cycle" jaisa idea hai.
- **Budget:** har node apna worst-case kharcha (µs per period) batata hai. zl-admitd naya node (jaise naye app ka stream) tabhi jodta hai jab saare nodes ka total thread ke `SCHED_DEADLINE` runtime ke andar ho. Overrun pe `SIGXCPU` (zl-init wala raasta) aur us node ka miss counter.
- **Graph ki seema pe zl-ring:** app ka playback ring `DROP_NEWEST` hai jisme zl-audiod reliable reader hai (app pehle likhti hai, graph har cycle mein ek period padhta hai). Data na ho (app late) to us app ka input us cycle ke liye silence, aur app ko `underrun` count. Capture ke liye app reader hai, overwrite policy.
- **Graph badalna:** node jodna/hatana control thread karta hai, RT thread nahi. Naya graph alag banta hai, phir RT thread cycle ke shuru mein ek atomic pointer swap se use leta hai. Purana graph grace period ke baad free (v1 ke `qs_gen` jaisa).
- **Kabhi nahi:** RT thread mein malloc, lock, file I/O, ya kisi app ka wait.

### 5. Ring mirroring (zl-linkd + PTP)

zl-linkd phone ke kisi ring ka reader banta hai aur PC pe wahi ring bana deta hai: same header, same `schema_hash`, same API. PC ki app ke liye fark nahi ki data laptop ka hai ya phone ka.

```mermaid
flowchart LR
    subgraph PHONE["phone"]
        PR["zl-ring: /hw/gyro"] --> LR["zl-linkd: normal reader"]
        LR --> PK["packets: positions + samples (batch)"]
    end
    PK -->|"USB FunctionFS / NCM / WiFi"| HOST["PC: zl-link-host"]
    PTP["PTP-style time sync: phone ka offset"] -.-> HOST
    subgraph PC["PC"]
        HOST --> MR["mirror zl-ring: same schema_hash, generation"]
        MR --> PA["PC app: libzl-ring, same API"]
    end
```

**Design:**

- **Positions same:** phone pe jo position `p` thi, PC ke mirror mein bhi `p`. Iske liye mirror producer ek khaas commit use karta hai: `zl_ring_commit_at(r, pos)`, jo `head` ko seedha `pos + 1` pe le jaata hai. Beech ke chhoote positions (link pe packet gaya) ke slots purane rehte hain.
- **Sparse rings:** mirror ke header mein `ZL_FEAT_SPARSE`. Aise ring mein reader `head > t` hote hue chhota seq milne ko corruption nahi, "ye position link pe khoya" maanta hai, `lost` badhata hai aur aage badhta hai.
- **Time:** har sample ka `ts_ns` phone ke clock ka hai. zl-link-host PTP-style offset (Layer 10) se use PC ke `CLOCK_MONOTONIC` mein badal ke mirror mein likhta hai, aur original phone time trace block mein (`ZL_FEAT_TRACE`) ya ek alag field mein rakh sakta hai. Offset ka andaza badalne pe (sync drift) `generation` nahi badalta; sirf bada jump ho to `ZL_F_DISCONT`.
- **Generation:** phone pe `generation` badla to mirror mein bhi badalta hai.
- **Latency:** mirror ka data link ki latency ke baad aata hai (Layer 10 ke rough numbers). Mirror "wahi API" deta hai, "wahi latency" nahi; PC app ko trace block ya `ts_ns` se asli age dikhti hai.

### 6. Jo abhi chhoda, aur kyun

| Option | Kya hota | Abhi kyun nahi | Kab dobara socho |
| --- | --- | --- | --- |
| io_uring | syscalls ko kernel ke ring se batch karna | hot path pe hum syscall karte hi nahi; wakeup aur scheduling pe control kam milta | jab control plane ya zl-log flusher ka I/O bottleneck bane |
| eBPF | kernel mein chhote programs se filtering/routing | RT path pe kya chalega uska control kam, aur debug mushkil | zl-trace ke liye kernel side events jodne mein |
| Kernel ring device (`/dev/zlring`) | ring kernel driver ke andar | ek bug poora kernel gira sakta hai, aur userspace wale design se latency ka fayda saaf nahi | jab driver seedha ring mein likhna chahe (IRQ se app tak bina backend thread) |
| Direct handoff | producer seedha reader thread ko CPU de de | scheduler badalna padega, aur PREEMPT_RT ke saath risky | jab futex wake latency naap ke bahut kharab nikle |
| Time-triggered table | har stream ka fixed time slot, pehle se bani table | naya stream jodna mushkil, phone pe streams aate-jaate rehte hain | sirf fixed, safety-critical chain (jaise ek dedicated control loop) ke liye |

### v2 ka banane ka order

v2 ki cheezein v1 milestones ke upar aati hain:

1. M2 ke saath: `schema_hash`, `generation`, `period_ns` header mein (layout pehle din se final rakhne ke liye).
2. M3 ke saath: per-reader wake word (shared word se benchmark compare).
3. M7 ke baad: batch publish aur cached head (benchmark dikhaye fayda tab).
4. zl-audiod (Phase 4-5) ke saath: dataflow graph.
5. zl-linkd (Phase 6) ke saath: mirroring aur sparse rings.
6. Mailbox: pehle aasaan raasta (4-slot queue + `pop_latest`), asli triple buffer sirf zaroorat pe.
7. Trace block aur clock index: zl-trace ke saath.

## Khule sawaal

Ye abhi tay nahi hain; code ya naap ke baad decide karna:

1. **Har reader ka apna wake word** ya ek shared `wake_word`: v2 section mein per-reader design likha hai; default kaunsa ho, ye benchmark se tay karna.
2. **`memcpy` vs relaxed word copy** release build mein: fark naapna.
3. **Clock:** `CLOCK_MONOTONIC` (kernel subsystems isi mein dete hain) ya `CLOCK_BOOTTIME` (suspend ke paar chalta hai). Phone suspend hoga, to sensor history suspend ke paar kaise dikhe?
4. **dmabuf reclaim** atke hue reader se: kya force reclaim theek hai, ya reader ko "claim" karna chahiye? Compositor ke scanout buffers ke liye khaas dhyan.
5. **Push mein `dmb ish`:** kya `DROP_NEWEST` + sirf reliable readers wale rings mein seqlock hata ke ye bachaya jaaye (feature bit)?
6. **`ZL_MAX_READERS = 16`** kaafi hai ya `active_mask` 64-bit kare.
7. **Rust:** agar services Rust mein likhni hain, to `libzl-ring` ka Rust port same layout ke saath (`#[repr(C)]`, `AtomicU64`) ya C library ka binding.
8. **zl-capd token ka asli format** (upar socketpair wala proposal zl-capd doc mein final hoga).

## architecture.md se kya badla

| Cheez | architecture.md (Layer 5) | Is doc mein | Kyun |
| --- | --- | --- | --- |
| Readers ke tail | header ke andar `tail[ZL_MAX_READERS]`, ek hi cache line pe | har reader ka alag memfd page | ek line pe kai readers likhte to false sharing hota; aur alag page se ek reader doosre ka tail nahi badal sakta |
| Slot ka seq | seqlock jaise check ka zikr, par slot layout mein seq nahi | har slot ke shuru mein `_Atomic uint64_t seq` (`2p+1` / `2p+2`) | overwrite pakadne ke liye yahi chahiye |
| Waiters | ek global `waiters` futex word | har reader ka `in_wait` flag + producer ka `wake_word` | reader ke marne pe global counter galat reh jaata; aur readers ke paas header RO hai, wo shared counter likh nahi sakte |
| Clock | `CLOCK_MONOTONIC_RAW` (sample header ke comment mein) | `clock_id` header mein, default `CLOCK_MONOTONIC` | `ktime_get_ns()`, evdev, IIO aur futex timeouts MONOTONIC mein hain; RAW se milane mein conversion lagta. Ye suggestion hai, final decision tumhara |
| fds | memfd + eventfd | memfd (data) + memfd (reader page), eventfd sirf `EVENTFD` mode mein | zyada tar readers futex se sote hain |
| Socket type | Unix socket | `SOCK_SEQPACKET` specifically | message boundaries aur fds dono ek saath |
| Ring ki pehchaan | har node ka ring | ek ring = node + rate + permission group | rate bhi permission hai, aur revoke sirf naya data rok sakta hai |

`docs/architecture.md` ko maine nahi badla. Ye faisle tumhe theek lagein to wahan Layer 5 mein bhi update kar dena.

## Sources

- [memfd_create(2)](https://man7.org/linux/man-pages/man2/memfd_create.2.html): `MFD_ALLOW_SEALING`, `MFD_HUGETLB`, `MFD_NOEXEC_SEAL`.
- [F_ADD_SEALS(2const)](https://man7.org/linux/man-pages/man2/F_ADD_SEALS.2const.html): seals, `F_SEAL_FUTURE_WRITE` (Linux 5.1), pehle se bani writable mappings likh sakti hain.
- [futex(2)](https://man7.org/linux/man-pages/man2/futex.2.html): `FUTEX_WAIT_BITSET`, absolute timeout, shared vs private.
- [futex: Fix regression with read only mappings](https://lkml.iu.edu/hypermail/linux/kernel/1107.3/01085.html) (2011): read-only shared mapping pe `FUTEX_WAIT` dobara chalu.
- [unix(7)](https://man7.org/linux/man-pages/man7/unix.7.html): `SOCK_SEQPACKET`, `SCM_RIGHTS`, `SO_PEERCRED`.
- [Add SCM_PIDFD and SO_PEERPIDFD](https://lore.kernel.org/lkml/20230901205145.10640-A-hca@linux.ibm.com/T/) (patch series, 2023).
- [Buffer Sharing and Synchronization (dma-buf)](https://docs.kernel.org/driver-api/dma-buf.html): dmabuf, implicit fences, `DMA_BUF_IOCTL_SYNC`.
- Hans-J. Boehm, "Can Seqlocks Get Along With Programming Language Memory Models?" (MSPC 2012): C11 mein seqlock ka sahi tareeka.
- [GenMC](https://github.com/MPI-SWS/genmc): C11 programs ka model checker.

Versions jo is doc mein "(check)" ke saath hain (jaise `futex_waitv` 5.16, `DMA_BUF_IOCTL_EXPORT_SYNC_FILE` 6.0, hugetlb sealing 4.16), unhe code likhne se pehle kernel source ya man page mein dekh lena.
