# kernel/rt-power/: zl-rt-power driver

Tumhara apna kernel driver: RT cores ke deep idle states band karna (per-CPU PM QoS `pm_qos_resume_latency_us`), unki frequency fix karna, aur thermal throttling se pehle userspace ko warning dena.

Code kernel repo mein jayega; yahan design notes aur sysfs interface ka spec.

Wapas: [architecture/](../../README.md)
