#!/usr/bin/env python3
"""check-boot-frames.py: boot ki screen tasveeron (run-ui-qemu.sh ZL_BOOTSHOTS) mein flicker dhoondhna.

Use: check-boot-frames.py DIR [OUT.png]
Har frame ko ek naam deta hai:
  qemu     - guest ne abhi display shuru hi nahi kiya (QEMU ki apni placeholder screen, phone pe nahi hoti)
  black    - poori screen kaali
  splash   - sirf beech mein logo, baaki kaala
  app      - app ki window aa gayi
  other    - kuch aur (jaise kernel ka text console) = flicker
Sahi boot: black* splash+ app* , koi "other" nahi, aur logo ke baad wapas kaala nahi.
OUT.png diya ho to har tarah ke pehle frame ka chhota collage bhi banata hai.
"""
import glob, os, sys
from PIL import Image

d = sys.argv[1]
frames = sorted(glob.glob(os.path.join(d, "frame-*.ppm")))
kinds = []
for f in frames:
    try:
        im = Image.open(f).convert("RGB")
    except Exception:
        continue
    w, h = im.size
    if (w, h) != (1280, 800):
        kinds.append(("qemu", f)); continue
    bbox = im.point(lambda v: 255 if v > 24 else 0).convert("L").getbbox()
    if not bbox:
        kinds.append(("black", f)); continue
    x0, y0, x1, y1 = bbox
    cx, cy = (x0 + x1) / 2, (y0 + y1) / 2
    if x1 - x0 <= 330 and y1 - y0 <= 330 and abs(cx - w / 2) < 20 and abs(cy - h / 2) < 20:
        kinds.append(("splash", f)); continue
    # app: badi halki (light) window
    small = im.resize((128, 80)).tobytes()
    light = sum(1 for i in range(0, len(small), 3) if min(small[i:i + 3]) > 200)
    kinds.append(("app" if light > 500 else "other", f))

seq = [k for k, _ in kinds if k != "qemu"]
runs = []
for k in seq:
    if not runs or runs[-1][0] != k: runs.append([k, 0])
    runs[-1][1] += 1
order = {"black": 0, "splash": 1, "app": 2}
ok = all(k in order for k, _ in runs) and all(order[a[0]] < order[b[0]] for a, b in zip(runs, runs[1:])) and any(k == "splash" for k, _ in runs)
print("boot-frames: " + " -> ".join(f"{k} x{n}" for k, n in runs) + f"  (qemu placeholder x{sum(1 for k, _ in kinds if k == 'qemu')})")
print("ZL-BOOT-NOFLICKER-OK" if ok else "!! boot mein flicker ya galat kram")

if len(sys.argv) > 2:
    firsts, seen = [], set()
    for k, f in kinds:
        if k not in seen and k != "qemu":
            seen.add(k); firsts.append((k, f))
    tiles = [Image.open(f).convert("RGB").resize((320, 200)) for _, f in firsts]
    col = Image.new("RGB", (330 * len(tiles) + 10, 210), (40, 40, 40))
    for i, t in enumerate(tiles): col.paste(t, (10 + 330 * i, 5))
    col.save(sys.argv[2])
    print("boot-frames: collage", sys.argv[2], "=", ", ".join(k for k, _ in firsts))
sys.exit(0 if ok else 1)
