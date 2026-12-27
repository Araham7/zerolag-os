# services/audio/

zl-audiod: mic, speaker aur app streams ka mix. ALSA mmap mode, 48 kHz pe 48 frame (1 ms) period, `SCHED_DEADLINE` thread RT core pe. Round-trip ka andaza ~5 ms (guess, loopback se naapna).

Wapas: [architecture/](../../README.md)
