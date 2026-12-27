#!/usr/bin/env python3
"""send-input.py: QEMU ke QMP socket se nakli mouse/touch bhejna (test ke liye).

Use: send-input.py QMP_SOCKET LOG_FILE tablet|touch [WAIT_TEXT]
LOG_FILE mein WAIT_TEXT (default "zl-input:") dikhne tak rukta hai, phir ~3 second tak ek gol raasta
(100 baar/second) chalata hai: tablet = button daba ke ghumana, touch = ek ungli.
"""
import json, math, socket, sys, time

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
