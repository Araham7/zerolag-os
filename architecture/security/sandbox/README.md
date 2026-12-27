# security/sandbox/: app isolation

Har app ka alag UID, mount namespace, Landlock, seccomp-bpf filter (`libzl` lagata hai), aur sirf zl sockets tak pahunch. `/dev` nodes ka group `zl-hw`, sirf zl-hwd us group mein.

Wapas: [architecture/](../../README.md)
