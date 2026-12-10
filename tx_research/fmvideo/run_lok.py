#!/usr/bin/env python3
"""TX (8-1) lok/other txprobe mode + RX (2-1) capture, radiated ch 161.
usage: run_lok.py OUTPREFIX RX_RATE RX_IGI TX_SECONDS -- <wsdr_txprobe args after the mode...>
The TX opens first and waits on stdin; the RX starts; when the RX streams, the TX arms."""
import json, os, subprocess, sys, time, threading

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
out, rate, igi, secs = sys.argv[1], sys.argv[2], sys.argv[3], float(sys.argv[4])
txargs = sys.argv[sys.argv.index("--") + 1:]

tx = subprocess.Popen([f"{ROOT}/build/wsdr_txprobe", *txargs, "--pid", "0xb812", "--bus", "8",
                       "--port", "1", "--channel", "161", "--seconds", str(secs),
                       "--wait-stdin", "--log", out + "-tx.jsonl"],
                      cwd=ROOT, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                      stderr=subprocess.STDOUT, text=True)
txlines = []
for line in tx.stdout:
    txlines.append(line)
    if '"ev":"ready"' in line:
        break
else:
    print("".join(txlines)); sys.exit("TX never got ready")

rx = subprocess.Popen([f"{ROOT}/build/wsdr_probe", "stream", "--pid", "0xb812", "--bus", "2",
                       "--port", "1", "--channel", "161", "--rate", rate, "--igi", igi, "--nocca",
                       "--seconds", str(secs + 2.5), "--out", out],
                      cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
rxlines = []
started = threading.Event()
def rd():
    for l in rx.stdout:
        rxlines.append(l)
        if "stream.tick" in l:
            started.set()
threading.Thread(target=rd, daemon=True).start()
if not started.wait(20):
    tx.stdin.close(); tx.wait(); rx.wait()
    print("".join(rxlines)); sys.exit("RX never streamed (TX not armed)")
time.sleep(0.5)
tx.stdin.write("g"); tx.stdin.flush()
for line in tx.stdout:
    txlines.append(line)
tx.wait(); rx.wait()
with open(out + "-tx.out", "w") as f:
    f.write("".join(txlines))
for l in [x for x in txlines if x.startswith("{")]:
    if '"ev":"lok.step"' not in l:
        print("TX", l.rstrip()[:600])
nsteps = sum('"ev":"lok.step"' in l for l in txlines)
print("TX lok.step lines:", nsteps)
for l in rxlines:
    if '"ev":"stream"' in l:
        print("RX", l.rstrip()[:300])
