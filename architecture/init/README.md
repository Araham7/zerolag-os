# init/: Layer 3, zl-init (PID 1)

systemd ki jagah tumhara PID 1, C mein. Kaam: mounts, cgroup v2 partitions (`zl.rt`, `zl.ui`, `zl.normal`), service manifests padh ke har service ko sahi core, scheduler aur locked memory dena, deadline miss pakadna, aur `zl-ctl` control socket. PID 1 crash = phone reboot, isliye chhota aur simple.

**Andar ke folders:**

- [`cgroups/`](cgroups/)
- [`zl-init/`](zl-init/README.md): `zl-init`, PID 1 ka pehla version (ban gaya, QEMU mein boot)
- [`rtsetup/`](rtsetup/README.md): `zl-rtsetup`, RT CPUs ka boot setup (ban gaya, QEMU mein test)
- [`manifests/`](manifests/)
- [`zl-ctl/`](zl-ctl/)

Pura design: [`docs/architecture.md`](../../docs/architecture.md), section "Layer 3: zl-init".

Wapas: [architecture/](../README.md)
