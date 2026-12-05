#!/bin/bash
# The measurement set behind FINDINGS "Sweep steps in milliseconds" (8812BU on USB 3; ~1.5 h).
# Usage: evidence/fast-retune/run.sh OUTDIR   (then tools/hop_check.py OUTDIR/full40 OUTDIR/fast40 ...)
set -u
O=${1:?outdir}; mkdir -p "$O"; H=${H:-build/wsdr_hop}
run() { n=$1; shift; echo "== $n: $*"; $H "$@" --out "$O/$n" 2>&1 | grep -v "devourer \[I\]" | tail -2; }
M40=38,53,103,147; M20=41,103,57,151
run full40 --mode full --rate 1 --steps 200;   run full20 --mode full --rate 2 --steps 200
run fast40 --mode fast --rate 1 --steps 1000;  run fast20 --mode fast --rate 2 --steps 200
run fastd40 --mode fast --rate 1 --steps 1000 --drain-ms 2 --gap-ms 0
run fastd20 --mode fast --rate 2 --steps 200 --drain-ms 2 --gap-ms 0
run fastt40 --mode fast --rate 1 --steps 1000 --drain-ms 2 --gap-ms 0 --depth 64
run fastt20 --mode fast --rate 2 --steps 200 --drain-ms 2 --gap-ms 0 --depth 64
run live40b --mode live --igi-kick 1 --rate 1 --steps 1000
run live20 --mode live --igi-kick 1 --rate 2 --steps 1000
for m in full fast; do run mk40_$m --mode $m --rate 1 --chans $M40 --steps 60; run mk20_$m --mode $m --rate 2 --chans $M20 --steps 60; done
run mk40_fastd --mode fast --rate 1 --chans $M40 --steps 60 --drain-ms 2 --gap-ms 0
run mk40_fastt --mode fast --rate 1 --chans $M40 --steps 60 --drain-ms 2 --gap-ms 0 --depth 64
run mk20_fastt --mode fast --rate 2 --chans $M20 --steps 60 --drain-ms 2 --gap-ms 0 --depth 64
run mk40_live --mode live --igi-kick 1 --rate 1 --chans $M40 --steps 60
run mk20_live --mode live --igi-kick 1 --rate 2 --chans $M20 --steps 60
run x40_full --mode full --rate 1 --chans 6,36 --steps 100; run x40_fast --mode fast --rate 1 --chans 6,36 --steps 100
run x40_fastt --mode fast --rate 1 --chans 6,36 --steps 100 --drain-ms 2 --gap-ms 0 --depth 64
run st20_full --mode full --rate 2 --chans $M20 --steps 40
run st20_live --mode live --igi-kick 1 --rate 2 --chans $M20 --steps 80 --edge-banks 40 --hi-banks 40 --settle-banks 40
run st40_full --mode full --rate 1 --chans $M40 --steps 40
run st40_live --mode live --igi-kick 1 --rate 1 --chans $M40 --steps 80 --edge-banks 60 --hi-banks 60 --settle-banks 60
for i in 1 2 3; do for m in full fast; do run il20_$m$i --mode $m --rate 2 --steps 40; done
  run il20_live$i --mode live --igi-kick 1 --rate 2 --steps 40; done
run mix40 --mode mixed --rate 1 --steps 240; run mix20 --mode mixed --rate 2 --steps 240
run mixd40 --mode mixed --rate 1 --steps 240 --drain-ms 2 --gap-ms 0
run regs40 --mode full --rate 1 --steps 4 --dump
