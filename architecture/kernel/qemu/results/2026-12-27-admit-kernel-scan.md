# 2026-12-27: zl-admitd kernel ke saare DL tasks ginta hai (ek hisaab)

**Dikkat:** zl-init apne budget wale services (`[budget] policy = "deadline"`) ko khud `SCHED_DEADLINE` deta hai, aur koi bhi root process bhi de sakta hai. zl-admitd ko inka pata nahi tha, isliye woh kisi CPU ko khaali samajh ke contract de deta tha aur kernel `EBUSY` deta (`DENY why=kernel`), bina counter-offer.

**Hal:** kernel hi asli hisaab hai. Har `ADMIT` aur `LIST` pe zl-admitd `/proc` ke saare threads mein `sched_getattr` se dekhta hai kaun `SCHED_DEADLINE` pe hai. Apne contracts chhod ke, jo thread ek hi RT CPU pe hai (root partition ek CPU ka hai) uska runtime/period us CPU ke hisaab mein `kernel_other` ban jaata hai. zl-init ko badalna nahi pada, aur zl-init zl-admitd se pehle chale ya baad mein, hisaab sahi rehta hai.

```mermaid
flowchart LR
    ZI["zl-init: [budget] deadline<br/>wale services"] -->|"sched_setattr"| K["kernel: DL threads<br/>har RT CPU ka root domain"]
    ADM["zl-admitd contracts"] -->|"sched_setattr"| K
    K -->|"ADMIT/LIST pe padho:<br/>sched_getattr + affinity"| H["zl-admitd hisaab:<br/>used = contracts + kernel_other"]
    H --> D{"naya contract fit?"}
    D -->|"haan"| G["GRANT"]
    D -->|"nahi"| X["DENY why=cpu + counter-offer<br/>(kernel EBUSY se pehle)"]
```

```sh
ZL_TEST=admit ZL_ISOL=2-3 ZL_ISOL_DOMAIN=0 ./run-qemu.sh     # QEMU section [4/5]
```

## Natija (QEMU arm64, root partitions + `zl-admitd --apply`)

CPU 3 pe zl-admitd ke bahar ek DL task (`zl-dltest`, 4 ms / 10 ms):

```text
cpu 2 used 0.000 free 0.950
cpu 3 used 0.400 free 0.550 kernel_other 0.400 (1 DL tasks)
x1 0.9:  GRANT contract 1, CPU 2 (ab 0.900 bhara), is thread pe SCHED_DEADLINE
x2 0.9:  DENY (cpu): kisi RT CPU pe 0.900 ki jagah nahi (firm ki had 0.95)
         offer: 5500 us har 10000 us, ya 9000 us har 16364 us
x3 0.5:  GRANT contract 2, CPU 3 (ab 0.900 bhara), is thread pe SCHED_DEADLINE
bahar ka task band: cpu 3 used 0.000 free 0.950
kernel WARN/BUG: 0
```

Pehle x2 CPU 3 pe jaata aur kernel `EBUSY` deta. Ab zl-admitd khud mana karta hai aur sahi counter-offer (0.95 - 0.4 = 0.55 = 5500 us) deta hai. Bahar ka task band hote hi CPU 3 phir khaali dikhta hai. Purane saare tests (zl-admit-test apply, CLI demo, daemons ke contracts) bhi pass.

## Kya seekha

- Do jagah hisaab rakhne se achha hai kernel se padhna: kernel jo maanta hai wahi sach hai.
- PC jaisa system jahan root partition nahi (DL task ki affinity saare CPUs): wahan ye thread kisi ek RT CPU ke hisaab mein nahi aata. Phone pe har RT CPU ka partition hai, isliye ye theek hai. `--no-kernel-scan` se band kar sakte hain.
- Aage: overload pe soft contracts kam karna (renegotiation).
