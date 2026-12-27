# compositor/qt/: Qt 6 seedha zl-display pe

`qzldisplay` Qt 6 ka QPA platform plugin hai: Qt apps bina Wayland ke, seedha zl-compositor pe. Qt (The Qt Company) ka code repo mein nahi; plugin Qt ke QPA interface (public + private headers) pe bana hai. Qt ka license LGPL-3.0/GPL hai.

**Files:**

- [`qzldisplay.cpp`](qzldisplay.cpp) + [`zldisplay.json`](zldisplay.json): plugin. Screen = compositor ki screen; ek window = ek zl-display surface; backing store = QImage (raster), flush pe badla hissa khaali buffer mein aur commit; touch Qt ko mouse press/move/release; fonts Qt ke FreeType se (`QT_QPA_FONTDIR`).
- [`zl-qt-demo.cpp`](zl-qt-demo.cpp): Qt Widgets Settings screen (zl-ui-demo jaisi).
- [`fetch-qt-sysroot.sh`](fetch-qt-sysroot.sh): Ubuntu 24.04 arm64 Qt 6 packages + dependencies ek sysroot (`~/zl-work/qt-root`) mein.
- [`build-qt-rootfs.sh`](build-qt-rootfs.sh): plugin + demo build, sysroot ka ext4 disk (`~/zl-work/qt-rootfs.ext4`).
- `Makefile`: cross-compile (`aarch64-linux-gnu-g++ --sysroot`), host ka `moc` (Ubuntu `qt6-base-dev-tools`).

```mermaid
flowchart LR
    APP["Qt app (Widgets)"] --> RASTER["Qt raster engine: QImage"]
    RASTER --> PLUG["qzldisplay: flush = badla hissa"]
    PLUG -->|"COMMIT (memfd buffer)"| COMP["zl-compositor"]
    COMP -->|"INPUT (touch)"| PLUG
    PLUG -->|"mouse press/move/release"| APP
```

Chalana (app ke andar): `QT_QPA_PLATFORM=zldisplay QT_QPA_PLATFORM_PLUGIN_PATH=<plugin folder> QT_QPA_FONTDIR=<fonts>`.

**Abhi tak (2026-12-27):** QEMU mein Settings screen touch se chali, touch->app->flip p50 25.6 ms ([result](../qemu/results/2026-12-27-qt.md)).

**Aage:** `requestUpdate` ko FRAME_DONE se jodna (latency kam), window resize, asli touch events (QML), GPU (EGL) path.

Wapas: [compositor/](../README.md)
