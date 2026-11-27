"""okin_spp.py - send Okin envelope frames to a paired LP BED CONTROL over Bluetooth Classic SPP.

Usage (Windows, bed already paired; run from the repo root):
  python tools/okin_spp.py <MAC> STEP [STEP ...]

  STEP = env:WORD:HOLD_MS   E5 FE 16 + 32-bit big-endian WORD (hex) + checksum,
                            resent every 100 ms for HOLD_MS, then 4 stop frames
         raw:WORD:HOLD_MS   same with a plain 04 02 + WORD frame (untested here)
         wait:MS            pause

  e.g. head up for 1.5 s:   python tools/okin_spp.py <MAC> env:1:1500
       flat:                python tools/okin_spp.py <MAC> env:08000000:500
       poll status:         python tools/okin_spp.py <MAC> env:0:300

Connects on RFCOMM channel 1 (retries; the first attempt often times out),
prints every reply, and logs to captures/session-*.txt without the address.
Confirmed button words are in docs/protocol.md.
"""
import socket, sys, time, threading, pathlib, datetime
a = sys.argv[1]
logf = (pathlib.Path("captures") / datetime.datetime.now().strftime("session-%Y%m%d-%H%M%S.txt")).open("a", encoding="utf-8")
def log(m):
    line = datetime.datetime.now().strftime("%H:%M:%S.%f")[:-3] + "  " + m
    print(line, flush=True); logf.write(line + "\n"); logf.flush()
def env(w):
    b = bytes([0xE5, 0xFE, 0x16]) + w.to_bytes(4, "big"); return b + bytes([(0xFF - sum(b)) & 0xFF])
def raw(w): return bytes([0x04, 0x02]) + w.to_bytes(4, "big")
for attempt in range(5):
    s = socket.socket(socket.AF_BLUETOOTH, socket.SOCK_STREAM, socket.BTPROTO_RFCOMM); s.settimeout(10)
    try: s.connect((a, 1)); break
    except OSError as e: print("connect attempt", attempt + 1, "failed: WinError", e.winerror, flush=True); s.close(); time.sleep(2)
else: sys.exit("could not connect; nothing sent")
s.settimeout(0.3); log("# connected rfcomm ch 1 (bed address not logged)")
alive = True
def rx():
    while alive:
        try: d = s.recv(1024)
        except (socket.timeout, TimeoutError): continue
        except OSError as e: log(f"# rx error {e}"); return
        if not d: log("# closed by remote"); return
        log("<- " + d.hex(" "))
threading.Thread(target=rx, daemon=True).start()
def tx(b): s.sendall(b)
for step in sys.argv[2:]:
    kind, *rest = step.split(":")
    if kind == "wait": time.sleep(int(rest[0]) / 1000); continue
    f = env if kind == "env" else raw; w = int(rest[0], 16); hold = int(rest[1])
    frame = f(w); n = max(1, hold // 100)
    log(f"-> {frame.hex(' ')}  x{n} ({kind} word 0x{w:08x}, hold {hold} ms)")
    for _ in range(n): tx(frame); time.sleep(0.1)
    if w and hold:
        st = f(0); log(f"-> {st.hex(' ')}  x4 (stop)")
        for _ in range(4): tx(st); time.sleep(0.1)
time.sleep(2); alive = False; time.sleep(0.4); s.close(); log("# done")
