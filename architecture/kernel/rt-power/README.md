# kernel/rt-power/: zl-rt-power driver

Tumhara apna kernel driver: RT cores ke deep idle states band karna (per-CPU PM QoS `pm_qos_resume_latency_us`), unki frequency fix karna, aur thermal throttling se pehle userspace ko warning dena.

Code kernel repo mein jayega; yahan design notes aur sysfs interface ka spec.

**2026-12-27:** teeno kaam (PM QoS, frequency fix, garmi ki chetavni) kernel ke maujooda sysfs se ho jaate hain, isliye pehle userspace mein [`zl-powerd`](../../services/power/README.md) bana (PC + QEMU pe 8/8). Ye kernel driver tabhi chahiye jab phone pe naapne ke baad userspace kam pade (jaise thermal trip pe IRQ ke waqt hi kuch karna).

Wapas: [architecture/](../../README.md)
