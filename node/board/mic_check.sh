#!/bin/bash
# Quick health check of a node's microphones on the R5 sampler (10 s).
#   sudo ./mic_check.sh
# 0-3 s: stay quiet. 3-10 s: clap a few times at ~1 m in front, then once near each mic.
# Prints per-second level of each channel (mic_check.py). Needs r5cap_ring_read, r5cap_ctl.
[ "$(id -u)" = 0 ] || { echo "run with sudo"; exit 1; }
cd "$(dirname "$0")" || exit 1
OUT=/tmp/mic_check_$(date +%H%M%S)
./r5cap_ctl status | grep -q 'running rate' || ./r5_start.sh || exit 1
./r5cap_ctl status
echo "recording 10 s: QUIET for 3 s, then clap a few times (front, then near each mic)"
./r5cap_ring_read 10 > $OUT.wav 2> $OUT.txt || { cat $OUT.txt; exit 1; }
grep -E 'blocks_skipped|late|adc_errors' $OUT.txt
python3 mic_check.py $OUT.wav
echo "saved $OUT.wav (copy it off the board as yourself for a closer look)"
