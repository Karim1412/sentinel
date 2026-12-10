"""Watch Haris, Markaz and Raqib together and confirm every LoRa hop.

Usage: python tools/sentinel_linktest.py [seconds]  (default 60)
Ports: HARIS=COM11 MARKAZ=COM12 RAQIB=COM13 (edit BOARDS below if they change)
"""
import re
import sys
import threading
import time

import serial

BOARDS = {"COM11": "HARIS", "COM12": "MARKAZ", "COM13": "RAQIB"}
DUR = int(sys.argv[1]) if len(sys.argv) > 1 else 60
logs = {p: [] for p in BOARDS}


def reader(port):
    s = serial.Serial(port, 115200, timeout=0.1)
    s.dtr = False
    s.rts = False
    buf = b""
    end = time.time() + DUR
    while time.time() < end:
        buf += s.read(4096)
        while b"\n" in buf:
            line, buf = buf.split(b"\n", 1)
            logs[port].append(line.decode("utf-8", "replace").strip())
    s.close()


threads = [threading.Thread(target=reader, args=(p,)) for p in BOARDS]
for t in threads:
    t.start()
for t in threads:
    t.join()

L = {BOARDS[p]: logs[p] for p in BOARDS}


def count(node, pattern):
    return sum(1 for line in L[node] if re.search(pattern, line))


def rssi(node, kind):
    vals = [float(m.group(1)) for line in L[node]
            for m in [re.search(rf"RADIO RX kind=(?:{kind}) .*RSSI=(-?[\d.]+)", line)] if m]
    return f"{sum(vals)/len(vals):.0f} dBm" if vals else "n/a"


checks = [
    ("Raqib transmits telemetry", count("RAQIB", r"\[TX OK\]")),
    ("Markaz accepts Raqib telemetry (decrypted)", count("MARKAZ", r"RAQIB received #")),
    ("Haris sends HELLO", count("HARIS", r"HARIS HELLO sent")),
    ("Markaz accepts Haris HELLO", count("MARKAZ", r"HARIS HELLO accepted")),
    ("Markaz sends status to Haris", count("MARKAZ", r"HARIS sent status")),
    ("Haris accepts Markaz status (decrypted)", count("HARIS", r"HARIS status=")),
    ("Haris sends receipt", count("HARIS", r"HARIS receipt sent")),
    ("Markaz gets Haris receipt ACK", count("MARKAZ", r"HARIS receipt ACK")),
]
print(f"--- {DUR}s capture ---")
ok = True
for name, n in checks:
    print(f"{'PASS' if n else 'FAIL'}  {name}: {n}")
    ok &= n > 0
print(f"Signal: Markaz<-Raqib {rssi('MARKAZ', 'telemetry')}, Markaz<-Haris {rssi('MARKAZ', 'hello|ack')}, "
      f"Haris<-Markaz {rssi('HARIS', 'alert')}")
bad = [(n, line) for n in L for line in L[n] if re.search(r"REJECT|RX ERROR|FAILED|failed|refused|MISSING", line)]
for n, line in bad[:10]:
    print(f"WARN {n}: {line}")
print("RESULT:", "ALL LINKS OK" if ok else "PROBLEM DETECTED")
if not ok:
    for n in L:
        print(f"\n== last lines {n} ==")
        print("\n".join(L[n][-15:]))
