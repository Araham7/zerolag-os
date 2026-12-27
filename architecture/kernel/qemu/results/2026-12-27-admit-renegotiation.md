# 2026-12-27: zl-admitd contract renegotiation

**Kya bana:** soft contract ab bata sakta hai ki woh kitne tak kam ho sakta hai (`min_runtime_us`). Jab hard ya firm contract ko kisi RT CPU pe jagah na mile, zl-admitd soft contracts ko unke min tak kam karke jagah banata hai, kernel pe unka `SCHED_DEADLINE` runtime ghata deta hai, aur us app ko `RENEG` message bhejta hai. Hard/firm contract jaate hi soft contracts wapas badhte hain (phir `RENEG`).

```mermaid
sequenceDiagram
    participant M as music (soft 6 ms, min 3 ms)
    participant A as zl-admitd
    participant K as kernel
    participant C as call (hard 5 ms)
    M->>A: ADMIT class=soft runtime_us=6000 min_runtime_us=3000
    A->>K: sched_setattr DL 6000/10000
    A-->>M: GRANT cpu=2
    C->>A: ADMIT class=hard runtime_us=5000
    Note over A: CPU 2: 0.6 + 0.5 > 0.95, music 0.15 chhod sakta hai
    A->>K: music ka DL 4500/10000
    A-->>M: RENEG runtime_us=4500 want_us=6000
    A->>K: call ka DL 5000/10000
    A-->>C: GRANT cpu=2 util=0.950
    C->>A: (band)
    A->>K: music ka DL 6000/10000
    A-->>M: RENEG runtime_us=6000 (poora wapas)
```

Niyam:
- Sirf `soft` contract kam hota hai, aur sirf tab jab usne `min_runtime_us` diya ho. Soft ke liye soft kam nahi hota.
- Hard/firm pehle normal tareeke se fit hone ki koshish karta hai. Sirf jab kahin fit na ho, tab woh CPU chuna jaata hai jahan sabse kam chhedna pade. Sabse zyada chhod sakne wala soft pehle kam hota hai.
- Min tak kam karke bhi jagah na bane to koi soft nahi chheda jaata: `DENY why=cpu` + counter-offer, pehle jaisa.
- Client library jawab ka intezaar karte waqt beech mein aaya `RENEG` sambhal leti hai; app use `zl_admit_event()` se padhti hai. `zl-admit request --min-runtime US --hold S` CLI RENEG print karta hai.

```sh
cd architecture/services/admit && make test                   # PC: test 8
ZL_TEST=admit ZL_ISOL=2-3 ZL_ISOL_DOMAIN=0 ./run-qemu.sh       # QEMU [5/6], kernel pe
```

## Natije

**PC (test 8, ek RT CPU):** music soft 6000 (min 3000) + fixed soft 1000 (min nahi), phir hard call 4000: GRANT util 0.950, music ko `RENEG 4500`, fixed ko kuch nahi. Doosra hard 3000: `DENY why=cpu` (music min tak bhi kam ho to jagah nahi), music nahi chheda. Call band: music ko `RENEG 6000`. ASan bhi pass.

**QEMU arm64 (root partitions + `--apply`, asli SCHED_DEADLINE):**

```text
contract 1 music1 soft cpu 2 6000/10000 us (min 3000)
contract 2 music2 soft cpu 3 6000/10000 us (min 3000)
RENEG contract 1: ab 4500 us har 10000 us (maanga 6000): call (contract 3) ke liye jagah
GRANT contract 3, CPU 2 (ab 0.950 bhara), is thread pe SCHED_DEADLINE
contract 1 music1 soft cpu 2 4500/10000 us (maanga 6000, kam kiya)
RENEG contract 1: ab 6000 us har 10000 us (maanga 6000): jagah wapas: poora maanga mila
kernel WARN/BUG: 0
```

Kernel ne music ka runtime ghatana maana aur phir call ko DEADLINE diya (warna `EBUSY` aata), aur call ke jaane pe music ko poora 6 ms wapas mila. Admit ke saare 9 tests, CLI demo, bahar ke DL task ka hisaab aur daemons ke contracts bhi isi run mein pass.

## Baad mein joda: thermal renegotiation (27 Dec)

zl-admitd har 500 ms thermal zones padhta hai. Koi zone had (`--thermal-max-c`, default 85 C) paar kare to saare soft contracts apne `min_runtime_us` pe (kernel pe bhi) aur har app ko `RENEG reason="phone garam (90.0 C): ..."`. Hard aur firm ko nahi chhua jaata. Jab tak `had - hyst` (`--thermal-hyst-c`, default 5 C) se neeche na aaye, garam hi maana jaata hai, aur tab tak koi soft contract wapas nahi badhta (hard ke jaane pe bhi nahi). Thanda hone pe sab wapas (`RENEG reason="phone thanda ..."`). Halat file mein `thermal 90.0 C had 85.0 hyst 5.0 garam`.

```mermaid
stateDiagram-v2
    theek --> garam: temp >= 85 C / soft contracts min pe, RENEG
    garam --> garam: 80 C < temp (hysteresis)
    garam --> theek: temp < 80 C / soft wapas poore, RENEG
```

Test 9 (PC + ASan + QEMU arm64): soft music 6000 (min 2000) + hard call 3000. 90 C pe music ko `RENEG 2000`, call ko kuch nahi; 82 C pe kuch nahi badla (hysteresis); 60 C pe music ko `RENEG 6000`. Admit ke 10/10 tests pass, kernel WARN 0.

## Aage

- App ko `RENEG` pe apna kaam chhota karna hai (jaise music app buffer bada kare). Abhi sirf message milta hai; libzl-audio jaisi libraries ise apne aap sambhalengi.
- Asli phone pe thermal zones ke naam aur had board package (`hwmap.toml`) se.
