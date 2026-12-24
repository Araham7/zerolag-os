# init/cgroups/: CPU partitions

`zl.rt` ka `cpuset.cpus` = RT cores aur `cpuset.cpus.partition`. Pech: `SCHED_DEADLINE` threads ke liye partition `root` chahiye (apna root domain), sirf FIFO pinned threads ke liye `isolated`. Asli behaviour apne kernel pe test karke yahan likho.

Wapas: [architecture/](../../README.md)
