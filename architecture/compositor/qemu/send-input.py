#!/usr/bin/env python3
"""send-input.py: QEMU ke QMP socket se nakli mouse/touch bhejna (test ke liye).

Use: send-input.py QMP_SOCKET LOG_FILE tablet|touch|ui [WAIT_TEXT]
ui = zl-ui-demo ke liye: log se widgets ki jagah ("zl-ui: widget ...") padh ke slider ko
10% se 80% tak kheenchta hai, Wi-Fi toggle pe ek tap, aur button pe 3 tap.
LOG_FILE mein WAIT_TEXT (default "zl-input:") dikhne tak rukta hai, phir ~3 second tak ek gol raasta
(100 baar/second) chalata hai: tablet = button daba ke ghumana, touch = ek ungli.
"""
import json, math, os, socket, sys, time

sock_path, log_path, kind = sys.argv[1], sys.argv[2], sys.argv[3]
wait_text = sys.argv[4] if len(sys.argv) > 4 else "zl-input:"

for _ in range(1200):                      # compositor ke input khulne ka intezaar (max 10 min)
    try:
        if wait_text in open(log_path, errors="ignore").read():
            break
    except FileNotFoundError:
        pass
    time.sleep(0.5)
time.sleep(0.5)

s = socket.socket(socket.AF_UNIX)
s.connect(sock_path)
f = s.makefile("rw")
f.readline()                               # QMP greeting

def cmd(name, args=None):
    f.write(json.dumps({"execute": name, **({"arguments": args} if args else {})}) + "\n")
    f.flush()
    while True:
        r = json.loads(f.readline())
        if "return" in r or "error" in r:
            if "error" in r:
                print("send-input:", r["error"], file=sys.stderr)
            return r

def abs_xy(x, y):                          # QMP abs range 0..32767
    return [{"type": "abs", "data": {"axis": "x", "value": x}},
            {"type": "abs", "data": {"axis": "y", "value": y}}]

def mtt(t, x, y, tid=1):
    # QEMU: "begin"/"end" sirf slot + tracking id bhejta hai, jagah "data" type se jaati hai.
    head = [{"type": "mtt", "data": {"type": t, "slot": 0, "tracking-id": tid, "axis": "x", "value": 0}}] \
        if t in ("begin", "end") else []
    if t == "end":
        return head
    return head + [{"type": "mtt", "data": {"type": "data", "slot": 0, "tracking-id": tid, "axis": ax, "value": v}}
                   for ax, v in (("x", x), ("y", y))]

cmd("qmp_capabilities")

if kind == "ui":
    import re
    log = open(log_path, errors="ignore").read()
    sw, sh = map(int, re.search(r"display (\d+)x(\d+)", log).groups())
    wid = {m[1]: tuple(map(int, m[2:6])) for m in
           re.findall(r'zl-ui: widget \d+ (\w+) "([^"]*)" at (-?\d+) (-?\d+) (\d+) (\d+)', log) for _ in [0]
           for m in [(m[0], m[1], m[2], m[3], m[4], m[5])]}
    def to_abs(x, y):
        return int(x * 32767 / (sw - 1)), int(y * 32767 / (sh - 1))
    def touch(points, hold=0.06):
        for i, (x, y) in enumerate(points):
            ax, ay = to_abs(x, y)
            cmd("input-send-event", {"events": mtt("begin" if i == 0 else "data", ax, ay)})
            time.sleep(0.01 if i else hold)
        time.sleep(hold)
        cmd("input-send-event", {"events": mtt("end", 0, 0, -1)})
        time.sleep(0.15)
    rounds = int(os.environ.get("ZL_UI_ROUNDS", "1"))   # >1: pehla round JIT/cache garam karta hai
    for r in range(rounds):
        x, y, w, h = wid["Brightness"]
        ty = y + 40
        touch([(int(x + 14 + (w - 28) * (0.1 + 0.7 * i / 30)), ty) for i in range(31)])
        if r == 0:   # Wi-Fi sirf ek baar, taaki aakhir mein "on" rahe
            x, y, w, h = wid["Wi-Fi"]
            touch([(x + w - 30, y + h // 2)])
        x, y, w, h = wid["Tap me"]
        for _ in range(3):
            touch([(x + w // 2, y + h // 2)])
        time.sleep(1.0)
    print(f"send-input: ui script bheja x{rounds} (slider 10->80%, Wi-Fi tap, 3 button tap)")
    sys.exit(0)

N = 300
pts = [(int(16384 + 9000 * math.cos(2 * math.pi * i / N * 1.5)),
        int(16384 + 9000 * math.sin(2 * math.pi * i / N * 1.5))) for i in range(N)]
for i, (x, y) in enumerate(pts):
    if kind == "touch":
        ev = mtt("begin" if i == 0 else "data", x, y)
    else:
        ev = abs_xy(x, y)
        if i == 0:
            ev.append({"type": "btn", "data": {"down": True, "button": "left"}})
    cmd("input-send-event", {"events": ev})
    time.sleep(0.01)
if kind == "touch":
    cmd("input-send-event", {"events": mtt("end", 0, 0, -1)})   # ungli utha li
print(f"send-input: {N} {kind} events bheje")
