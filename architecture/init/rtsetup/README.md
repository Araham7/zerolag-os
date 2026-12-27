# init/rtsetup/: zl-rtsetup, RT CPUs ka boot setup

zl-init ka pehla asli program, C mein ([`zl-rtsetup.c`](zl-rtsetup.c), ek file, sirf libc). Boot pe RT CPUs ko baaki system se alag karta hai, har kadam wapas padh ke check karta hai, aur galti pe saaf `FAIL` line aur exit code 1 deta hai. Kabhi crash nahi karta, kyunki baad mein ye PID 1 ke andar chalega.

```mermaid
flowchart TB
    A["cgroup2 mount + root mein +cpuset"] --> B["har RT CPU N: cgroup zl.rtN<br/>cpuset.cpus = N, partition = root"]
    B --> C{"partition file = root?"}
    C -->|"nahi"| F["FAIL + exit 1<br/>(boot line mein isolcpus=domain?)"]
    C -->|"haan"| D["root cgroup cpus.effective = housekeeping?"]
    D --> E["unbound workqueue cpumask = housekeeping"]
    E --> G["unbound kernel threads -> housekeeping"]
    G --> H["IRQs -> housekeeping,<br/>--irq IRQ:CPU wale RT CPU pe"]
    H --> I["check: RT CPUs pe bache unbound kernel threads (warn)"]
```

## Use

```bash
zl-rtsetup --rt 2-3                 # housekeeping = baaki online CPUs
zl-rtsetup --rt 6-7 --hk 0-3 --irq 112:6   # phone: audio IRQ 112 RT CPU 6 pe
zl-rtsetup --rt 2-3 --check         # kuch mat badlo, sirf halat (partition root nahi = FAIL, exit 1)
zl-rtsetup --rt 2-3 --undo          # partitions hatao
zl-rtsetup --rt 2-3 --threaded      # RT cgroups threaded: process ka sirf RT thread RT CPU pe (cgroup.threads)
```

Options: `--prefix zl.rt` (cgroup naam), `--cg /sys/fs/cgroup`. Exit: 0 sab theek (warn ho sakte hain), 1 koi zaroori kadam fail, 2 galat use.

Boot line saath mein: `isolcpus=managed_irq,<RT> nohz_full=<RT> rcu_nocbs=<RT> irqaffinity=<HK>`, bina `domain` ([`../../kernel/cmdline/`](../../kernel/cmdline/README.md)).

## Build

```bash
aarch64-linux-gnu-gcc -O2 -Wall -static zl-rtsetup.c -o zl-rtsetup
```

QEMU test initramfs isse khud banata hai ([`../../kernel/qemu/build-initramfs.sh`](../../kernel/qemu/build-initramfs.sh)), aur `zl.rtsetup=1` se `/init` shell wale tareeke ki jagah ise chalata hai.

## Test (QEMU TCG, 27 Dec)

[`result`](../../kernel/qemu/results/2026-12-27-zl-rtsetup.md): DL partition, noise aur IRQ thread, teeno test zl-rtsetup ke saath dobara, nateeje shell wale jaise. `isolcpus=domain` wali boot line pe partition ke liye `FAIL` aur exit 1.

**`--threaded` (27 Dec):** har `zl.rtN` pehle `cgroup.type = threaded`, phir partition root. Threaded cgroup mein process nahi, thread jaata hai, isliye zl-admitd sirf contract wala thread daalta hai aur process ke baaki threads CPU 0-1 pe rehte hain. QEMU mein dono partitions threaded + root bane ([result](../../kernel/qemu/results/2026-12-27-threaded-rt-cgroups.md)).

## Aage

- ~~zl-init se chalana~~: ho gaya, [`zl-init`](../zl-init/README.md) boot pe `zl.rt=` se ise chalata hai. Aage: RT CPU list board ke `hwmap.toml` se lena
- driver load ke baad naye IRQs ke liye zl-hwd se dobara `--irq` chalana

Wapas: [init/](../README.md)
