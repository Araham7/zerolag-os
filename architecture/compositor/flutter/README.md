# Flutter seedha zl-display pe (`zl-flutter` embedder)

`zl-flutter` Flutter ka apna chhota **embedder** hai (C, ~250 line): Flutter engine ko bina Wayland, X ya GTK ke seedha [`zl-display`](../protocol/README.md) se jodta hai. Flutter app ko pata bhi nahi chalta ki neeche ZeroLag ka compositor hai.

```mermaid
flowchart LR
    subgraph APP["Flutter app (Dart)"]
        W["Widgets: Slider, Switch, Button"]
    end
    subgraph EMB["zl-flutter (apna embedder)"]
        E["libflutter_engine.so<br/>(software renderer)"]
        P["present callback<br/>(raster thread)"]
        M["main loop: poll + platform tasks"]
        V["vsync = FRAME_DONE"]
    end
    C["zl-compositor"]
    W --> E --> P -->|"BGRA frame copy"| M
    M -->|"COMMIT (memfd buffer)"| C
    C -->|"INPUT (touch)"| M -->|"FlutterPointerEvent"| E
    C -->|"FRAME_DONE"| V -->|"FlutterEngineOnVsync"| E
```

**Kaise kaam karta hai:**

- Renderer: Flutter ka `kSoftware` renderer har frame ek 32-bit buffer deta hai (little-endian pe BGRA, yani wahi XRGB8888 jo compositor leta hai). Ye raster thread pe aata hai, isliye embedder use ek staging copy mein rakhta hai aur main thread khaali zl-display buffer mein daal ke COMMIT karta hai. Socket sirf ek thread se chalta hai.
- Vsync: engine "agla frame kab?" poochta hai; `zl-flutter` jawab tab deta hai jab pichhla frame screen pe aa chuka ho (compositor ka FRAME_DONE). Isse Flutter compositor ke asli flip ke saath chalta hai. (Bina iske engine ka apna timer vsync QEMU mein frame ko 2-8 second late kar raha tha.)
- Touch: zl-display ka INPUT Flutter ka touch pointer event (`kDown/kMove/kUp`) banta hai. Aakhri touch ka timestamp agle COMMIT ke saath jaata hai, taaki compositor touch->screen naap sake.
- Platform task runner apna hai: Flutter ke platform-thread ke kaam bhi isi main loop mein chalte hain (eventfd se jagte hain).
- Debug VM service band (`--disable-vm-service`), kyunki usko loopback network chahiye.

## Files

| File | Kya hai |
|---|---|
| [`zl-flutter.c`](zl-flutter.c) | embedder |
| [`zl_flutter_demo/`](zl_flutter_demo/) | Flutter ki Settings screen (Brightness, Wi-Fi, Tap me), widgets ki jagah log mein chhapti hai taaki nakli-ungli test chale |
| [`fetch-flutter.sh`](fetch-flutter.sh) | build ke waqt Flutter SDK (stable 3.50.4) aur engine ka `linux-arm64-embedder.zip` laata hai |
| [`build-flutter-app.sh`](build-flutter-app.sh) | embedder + app bundle banata hai aur arm64 rootfs disk (`/opt/zl/flutter`) mein daalta hai |
| [`Makefile`](Makefile) | `zl-flutter` ko arm64 ke liye cross-compile |

```sh
../qt/fetch-qt-sysroot.sh       # arm64 rootfs (glibc, fonts) jo Qt bhi use karta hai
./fetch-flutter.sh
./build-flutter-app.sh
cd ../qemu && ZL_APP=flutter ZL_UI_ROUNDS=2 ZL_FRAMES=7000 ZL_INPUT_TEST=1 ZL_SHOT=flutter.png ./run-ui-qemu.sh
```

Result: [2026-12-27-flutter](../qemu/results/2026-12-27-flutter.md).

## Abhi ki seemayein

- Flutter ka public arm64 embedder archive sirf **debug (JIT)** engine deta hai. QEMU TCG (nakli CPU) mein Dart JIT bahut dheema hai: pehla frame ~45 s, aur touch ke baad frame 2-8 s mein. Raster sirf 20-40 ms hai, dheemapan Dart ke UI thread mein hai, embedder mein nahi. Asli speed ke liye **release (AOT)** engine chahiye, jo Flutter engine ko source se build karke milega (bada kaam, alag kadam).
- Ek hi window, size baad mein nahi badalta, GPU nahi (phone pe OpenGL/Vulkan renderer).
- Text input, clipboard, platform channels abhi nahi.

## Credit

Flutter engine aur SDK: The Flutter Authors, **BSD 3-clause** license ([flutter/flutter](https://github.com/flutter/flutter)). Repo mein unka koi code copy nahi hai, sab `fetch-flutter.sh` build ke waqt laata hai. `flutter_embedder.h` bhi wahin se aata hai. Demo ka font DejaVu Sans Ubuntu ke arm64 package se build ke waqt copy hota hai (DejaVu fonts license).
