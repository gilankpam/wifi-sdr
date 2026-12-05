#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Check wsdr_hop runs (src/wsdr_hop.cpp): step timing, where each bank landed, noise floor.

  tools/hop_check.py REF_PREFIX [RUN_PREFIX ...]

REF_PREFIX is a `--mode full` run on the same channels. Its step means (8192-bin PSDs) give each channel's
signature: narrow steady lines (the adapter's own comb at n x 40 MHz, external carriers) found at that
channel's offsets and at no other channel's. A bank lands on the channel whose signature lines stand
highest above the bank's local median. Channels with no line of their own cannot be checked this way
("n/a"); pick centres whose offsets to the 40 MHz comb differ (FINDINGS).
"""
import json
import statistics as st
import sys

import numpy as np
from scipy.ndimage import median_filter

H = 8192
REC = np.dtype([("step", "<i4"), ("idx", "<i4"), ("seq", "<i4"), ("flags", "<i4"), ("psd", "<f4", H)])


def load(prefix):
    ev = [json.loads(line) for line in open(prefix + ".jsonl")]
    return ev, np.fromfile(prefix + ".hpsd", dtype=REC)


def pct(v, p):
    v = sorted(v)
    return v[min(len(v) - 1, int(round(p / 100 * (len(v) - 1))))] if v else float("nan")


def excess(db):
    return db - median_filter(db, 129, mode="wrap")


def lines_of(ev, rec, fs):
    """Per channel: narrow lines in its step-mean PSD (bin -> dB over the local median)."""
    ch_of = {e["step"]: e["ch"] for e in ev if e["ev"] == "step"}
    by = {}
    for r in rec[rec["flags"] == 1]:
        by.setdefault(ch_of[int(r["step"])], []).append(r["psd"])
    f = np.fft.fftfreq(H, 1 / fs)
    ok = (np.abs(f) > 0.3e6) & (np.abs(f) < fs / 2 - 0.3e6)
    out = {}
    for ch, v in by.items():
        ex = excess(np.mean(v, axis=0))
        out[ch] = {int(k): float(ex[k]) for k in np.nonzero(ok & (ex > 8))[0]
                   if ex[k] == ex[max(0, k - 3):k + 4].max()}
    return out


def own(lines, a, b):
    """a's strongest lines (up to 6) that b does not have."""
    o = {k: e for k, e in lines.get(a, {}).items() if not any(abs(k - j) <= 3 for j in lines.get(b, {}))}
    return sorted(o, key=o.get, reverse=True)[:6]


def score(db, lines):
    out = []
    for k in lines:
        win = np.take(db, range(k - 64, k + 65), mode="wrap")
        out.append(np.take(db, range(k - 2, k + 3), mode="wrap").max() - np.median(win))
    return float(np.mean(out))


def landing(db, lines, new, old):
    """'new' / 'old' / '?' by the lines one channel has and the other lacks; None when neither has any."""
    ln, lo = own(lines, new, old), own(lines, old, new)
    if not ln and not lo:
        return None
    sn = score(db, ln) if ln else 0.0
    so = score(db, lo) if lo else 0.0
    # (5.2 dB: what the max of 5 noise bins reads over the median, one frame)
    if sn > so + 3 and (ln and sn > 8):
        return "new", sn - so
    if so > sn + 3 and (lo and so > 8):
        return "old", sn - so
    return "?", sn - so


def floors_by_ch(ev):
    cfg = next(e for e in ev if e["ev"] == "cfg")
    chans = [c["ch"] for c in cfg["chans"]]
    ch_of = {e["step"]: e["ch"] for e in ev if e["ev"] == "step"}
    if not ch_of:  # live: step k sits on chans[k % n]
        ch_of = {e["step"]: chans[e["step"] % len(chans)] for e in ev if e["ev"] == "floor"}
    out = {}
    for e in ev:
        if e["ev"] == "floor" and e["step"] in ch_of:
            out.setdefault(ch_of[e["step"]], []).append(e["db"])
    return out


def main():
    ref_ev, ref_rec = load(sys.argv[1])
    fs = next(e for e in ref_ev if e["ev"] == "cfg")["fs"]
    lines = lines_of(ref_ev, ref_rec, fs)
    ref_floor = floors_by_ch(ref_ev)
    f = np.fft.fftfreq(H, 1 / fs)
    print(f"reference {sys.argv[1]}: narrow lines per channel (offset MHz: dB over the local median)")
    for ch in sorted(lines):
        top = sorted(lines[ch], key=lines[ch].get, reverse=True)[:6]
        print(f"  ch {ch}: " + ", ".join(f"{f[k] / 1e6:+.3f}: {lines[ch][k]:.0f}" for k in top))
    for prefix in sys.argv[1:]:
        report(prefix, lines, ref_floor)


def report(prefix, lines, ref_floor):
    ev, rec = load(prefix)
    cfg = next(e for e in ev if e["ev"] == "cfg")
    chans = [c["ch"] for c in cfg["chans"]]
    print(f"\n== {prefix}: mode {cfg['mode']}, {cfg['fs'] / 1e6:.0f} MS/s, dwell {cfg['dwell_banks']} banks, "
          f"gap {cfg['gap_ms']} ms")
    steps = [e for e in ev if e["ev"] == "step"]
    land = {}  # (kind, bank index) -> [("new" | "old" | "?", margin)]
    na = [0]

    def tally(key, db, want, prev):
        res = landing(db, lines, want, prev) if prev is not None else None
        if res is None:
            na[0] += 1
            return
        land.setdefault(key, []).append(res)

    if steps:
        timed = [s for s in steps if s["dead_us"] >= 0]
        print(f"  steps {len(steps)}, faults {sum(1 for s in steps if s['error'])}, start retries "
              f"{sum(s['retries'] for s in steps)}, stale banks {sum(s['stale'] for s in steps)}, "
              f"stray packets {sum(s.get('strays', 0) for s in steps)}, "
              f"FastRetune used {sum(s['fast'] for s in steps)}")
        for s in steps:
            if s["error"]:
                print(f"    fault at step {s['step']} (ch {s['ch']}): {s['error']}")
        parts = ["dead_us", "prev_tail_us", "prev_halt_us", "prev_cancel_us", "prev_restore_us", "prev_gap_us",
                 "tune_us", "pre_us", "load_us", "cfg_us", "post_us", "arm_us", "first_bank_us"]
        for group in ([s for s in timed if not s["cross"]], [s for s in timed if s["cross"]]):
            if not group:
                continue
            print(f"  {'cross-band' if group[0]['cross'] else 'same-band'} steps ({len(group)}): median / p95, ms")
            for p in parts:
                v = [s[p] / 1000 for s in group]
                print(f"    {p[:-3]:14s} {st.median(v):8.2f} {pct(v, 95):8.2f}")
        ch_of = {s["step"]: s["ch"] for s in steps}
        for r in rec[rec["flags"] == 0]:
            step = int(r["step"])
            tally(("step bank", int(r["idx"])), r["psd"], ch_of[step], ch_of.get(step - 1))
    hops = [e for e in ev if e["ev"] == "hop"]
    if hops:
        live = next(e for e in ev if e["ev"] == "live")
        print(f"  live: {live['hops']} hops, {live['banks']} banks, stale {live['stale']}, end_max "
              f"{live['end_max_us']} us (budget {cfg['period_us'] - 20:.1f}), write retries "
              f"{live['write_retries']}, error '{live['error']}'")
        hu = [h["hop_us"] / 1000 for h in hops]
        nb = [h["last_seq"] - h["first_seq"] + 1 for h in hops]
        print(f"  hop register traffic: median {st.median(hu):.2f} ms, p95 {pct(hu, 95):.2f}, max {max(hu):.2f};"
              f" banks {min(nb)}..{max(nb)}")
        to_of = {h["step"]: h["to"] for h in hops}
        from_of = {h["step"]: h["from"] for h in hops}
        for r in rec[rec["flags"] == 2]:
            hop = int(r["step"])
            tally(("hop bank", int(r["idx"])), r["psd"], to_of[hop], from_of[hop])
        for r in rec[rec["flags"] == 0]:
            step = int(r["step"])
            if step > 0:
                tally(("after hop", int(r["idx"])), r["psd"], to_of[step - 1], from_of[step - 1])
    if land:
        print(f"  landing, by lines the new channel has and the previous lacks (or the reverse): new / old / unclear,"
              f" median margin new - old (dB); {na[0]} banks with no such line")
        for key in sorted(land):
            v = land[key]
            print(f"    {key[0]} {key[1]:2d}: {sum(x[0] == 'new' for x in v)} / {sum(x[0] == 'old' for x in v)} / "
                  f"{sum(x[0] == '?' for x in v)}  of {len(v)}, margin {st.median(x[1] for x in v):+.1f}")
    else:
        print("  landing: n/a (no pair of consecutive channels here differs in its narrow lines)")
    fl = floors_by_ch(ev)
    print("  noise floor (median over bins of the 10th-percentile PSD, dB): this run / reference, delta")
    for ch in sorted(fl):
        if ch in ref_floor:
            a, b = st.median(fl[ch]), st.median(ref_floor[ch])
            print(f"    ch {ch}: {a:7.2f} / {b:7.2f}  {a - b:+.2f}  (n {len(fl[ch])}, "
                  f"range {min(fl[ch]):.2f}..{max(fl[ch]):.2f})")


if __name__ == "__main__":
    main()
