#!/usr/bin/env python3
"""Per-second level of each mic in a recording from r5cap_ring_read (standard library only,
runs on the board). Shows: DC (mean), noise (std), peak above DC, and whether it clipped.

Usage: python3 mic_check.py rec.wav
What to look for:
  - A channel whose std stays at ~0-1 or whose peak never rises when you clap: dead / unplugged mic.
  - DC far from ~2000 or drifting: bias / wiring problem.
  - One channel's peaks much smaller than the other's: weak mic, gain, or it is far/blocked.
  - Peaks at the same value every clap ("CLIP"): too loud / gain too high.
"""
import array
import math
import sys
import wave


def main():
    w = wave.open(sys.argv[1])
    fs = w.getframerate()
    raw = array.array("h", w.readframes(w.getnframes()))
    if sys.byteorder == "big":
        raw.byteswap()
    ch = [raw[0::2], raw[1::2]]
    n = len(ch[0])
    print(f"{n / fs:.1f} s at {fs} Hz")
    print(" sec |   ch0 mean   std  peak       |   ch1 mean   std  peak")
    maxes = [max(c) for c in ch]
    for s in range(n // fs):
        cols = []
        for c, cmax in zip(ch, maxes):
            seg = c[s * fs:(s + 1) * fs]
            mean = sum(seg) / len(seg)
            std = math.sqrt(sum((v - mean) ** 2 for v in seg) / len(seg))
            peak = max(abs(v - mean) for v in seg)
            clip = "CLIP" if max(seg) >= cmax - 2 and peak > 500 else "    "
            cols.append(f"{mean:7.0f} {std:6.1f} {peak:5.0f} {clip}")
        print(f" {s:3d} | " + " | ".join(cols))
    for i, c in enumerate(ch):
        q = c[:fs]
        mean = sum(q) / len(q)
        std = math.sqrt(sum((v - mean) ** 2 for v in q) / len(q))
        print(f"ch{i}: first-second noise std {std:.1f} counts, overall range {min(c)}..{max(c)}")


if __name__ == "__main__":
    main()
