#!/bin/bash
# usage: txrx.sh <build> <tag> <rxfreq> [txchan] [txmode] [extra rx args...]
S=${WORK:-/tmp/wsdr-bench}; B=$S/b-$1  # b-<build>/ holds wsdr_rxtest + wsdr_txprobe; runs/ the output; T=$2; F=$3; CH=${4:-36}; M=${5:-cw}; shift 5 2>/dev/null; EXTRA="$*"
cd ~/wifi-sdr
timeout 60 $B/wsdr_rxtest --pid 0xb812 --bus 1 --port 1 --freq $F --rate 2 --gapped --seconds 9 $EXTRA --dump $S/runs/$T.cs16 > $S/runs/$T.rx.log 2>&1 &
RX=$!
for i in $(seq 100); do grep -q '"state":"streaming"' $S/runs/$T.rx.log && break; sleep 0.1; done
sleep 1
timeout 20 $B/wsdr_txprobe $M --pid 0xb812 --bus 7 --port 1 --channel $CH --gain 0 --seconds 3 --log $S/runs/$T.txregs.jsonl > $S/runs/$T.tx.log 2>&1
echo "tx exit $?"
timeout 10 $B/wsdr_txprobe reset --pid 0xb812 --bus 7 --port 1 >> $S/runs/$T.tx.log 2>&1; echo "reset exit $?"
wait $RX; echo "rx exit $?"
grep -E '"ev":"(dump|rxtest)"' $S/runs/$T.rx.log; grep -v '^devourer' $S/runs/$T.tx.log | tail -5
