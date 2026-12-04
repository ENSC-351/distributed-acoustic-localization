"""Confidence experiments (docs/writeup/confidence.md). Python standard library only.

Runs the node's DSP (pipeline_cli, node settings) and reports the confidence of every window.

  python3 confidence_check.py <pipeline_cli> rec <base> <spacing m> [mark sign]
      Real recording <base>.wav (+ <base>.txt for the skew). If <base>.labels exists,
      matches windows to prompts and prints mean |error| per confidence bin. mark sign = -1
      flips the labels (Madden's 2026-11-28 marks were mirrored). Also prints the share of
      window energy per frequency band.
  python3 confidence_check.py <pipeline_cli> synth <clap|tone> <delay samples> <spacing m> [echo delay]
      10 synthetic bursts with a known integer delay: white-noise "clap" or 3.5 kHz tone,
      optionally plus an echo 2 ms later (0.9x) with a different delay.
"""
import cmath
import math
import os
import random
import statistics as st
import struct
import subprocess
import sys
import tempfile
import wave

FS = 20000
NODE = ["hp=500", "threshold=300", "holdoff_ms=300", "pre_ms=2", "post_ms=5", "min_ptr=3"]
BANDS = [(500, 1500), (1500, 2640), (2640, 4000), (4000, 10000)]
WINDOW = 140          # 7 ms, the node's window (2 ms before the trigger + 5 ms after)
MATCH_S = 1.5         # a window belongs to the latest prompt up to this long before it


def run_pipeline(cli, frames, spacing, skew_us):
    with tempfile.NamedTemporaryFile("w", suffix=".csv", delete=False) as f:
        f.writelines(f"{a},{b}\n" for a, b in frames)
        path = f.name
    try:
        out = subprocess.run([cli, path, f"fs={FS}", f"spacing={spacing}", f"skew_us={skew_us}"] + NODE,
                             capture_output=True, text=True, check=True).stdout
    finally:
        os.unlink(path)
    wins = []
    for line in out.splitlines():
        if line.startswith("#") or not line.strip():
            continue
        t = float(line.split()[0])
        status = line.split("theta")[0].split(None, 1)[1].strip()
        theta = float(line.split("theta")[1].split()[0])
        conf = float(line.split("conf")[1].split()[0])
        ptr = float(line.split("p/rms")[1].split()[0])
        wins.append({"t": t, "status": status, "theta": theta, "conf": conf, "ptr": ptr})
    return wins


def band_shares(frames, times):
    tot = [0.0] * len(BANDS)
    for t in times:
        s = int((t - 0.002) * FS)
        x = [a for a, _ in frames[s:s + WINDOW]]
        m = sum(x) / len(x)
        x = [v - m for v in x]
        for k in range(1, WINDOW // 2):
            f = k * FS / WINDOW
            power = abs(sum(x[n] * cmath.exp(-2j * math.pi * k * n / WINDOW) for n in range(WINDOW))) ** 2
            for i, (lo, hi) in enumerate(BANDS):
                if lo <= f < hi:
                    tot[i] += power
    total = sum(tot)
    return "  ".join(f"{lo}-{hi} Hz {100 * v / total:4.1f}%" for (lo, hi), v in zip(BANDS, tot))


def print_windows(wins):
    for w in wins:
        print(f"  {w['t']:7.3f}  {w['status']:38s} theta {w['theta']:6.1f}  conf {w['conf']:.2f}  p/rms {w['ptr']:4.1f}")
    ok = [w for w in wins if w["status"] == "ok"]
    print(f"windows {len(wins)}, accepted {len(ok)}, refused {len(wins) - len(ok)}")
    if ok:
        c = [w["conf"] for w in ok]
        print(f"accepted confidence: min {min(c):.2f}, median {st.median(c):.2f}, max {max(c):.2f}, "
              f"at 1.00: {sum(v >= 0.995 for v in c)} of {len(c)}")


def recording(cli, base, spacing, sign):
    w = wave.open(base + ".wav")
    n = w.getnframes()
    v = struct.unpack(f"<{2 * n}h", w.readframes(n))
    frames = [(v[2 * i], v[2 * i + 1]) for i in range(n)]
    skew_us = "17.52"
    if os.path.exists(base + ".txt"):
        for line in open(base + ".txt"):
            if line.startswith("ch1_offset_ticks="):
                skew_us = f"{int(line.split('=')[1]) / 25.0:.2f}"   # 25 MHz R5 timer
    wins = run_pipeline(cli, frames, spacing, skew_us)
    print(f"{os.path.basename(base)}: spacing {spacing} m, skew {skew_us} us, {' '.join(NODE)}")
    print_windows(wins)
    print("energy in the windows (channel A): " + band_shares(frames, [x["t"] for x in wins]))
    if not os.path.exists(base + ".labels"):
        return
    prompts = sorted((tuple(float(x) for x in l.split()) for l in open(base + ".labels")
                      if l.strip() and l[0] != "#"), key=lambda p: p[1])
    used, rows = set(), []
    for x in wins:
        before = [p for p in prompts if p[1] <= x["t"] + 0.05 and x["t"] - p[1] < MATCH_S]
        if not before or before[-1] in used:
            continue
        used.add(before[-1])
        if x["status"] == "ok":
            rows.append((x["conf"], x["ptr"], abs(x["theta"] - sign * before[-1][0])))
    print(f"matched to prompts and accepted: {len(rows)}, mean |error| {st.mean(r[2] for r in rows):.1f} deg")
    for lo, hi, name in [(0, 0.9, "conf < 0.90"), (0.9, 0.995, "0.90-0.99"), (0.995, 2, "conf 1.00")]:
        e = [r[2] for r in rows if lo <= r[0] < hi]
        if e:
            print(f"  {name:12s} n {len(e):3d}  mean |error| {st.mean(e):5.1f} deg")
    rows.sort(key=lambda r: r[1])
    h = len(rows) // 2
    for part, name in [(rows[:h], "lower"), (rows[h:], "upper")]:
        print(f"  p/rms {name} half ({part[0][1]:.1f}-{part[-1][1]:.1f}): n {len(part)}, "
              f"mean |error| {st.mean(r[2] for r in part):.1f} deg")


def synthetic(cli, kind, delay, spacing, echo):
    random.seed(1)
    n = FS * 12
    src = [0.0] * n
    for k in range(10):
        t0 = int((1.5 + k) * FS)
        for i in range(int(0.006 * FS)):
            env = math.exp(-i / (0.0012 * FS))
            s = math.sin(2 * math.pi * 3500 * i / FS) if kind == "tone" else random.gauss(0, 1)
            src[t0 + i] += 600 * env * s
    frames = []
    for i in range(n):
        a = src[i]
        b = src[i - delay] if i >= delay else 0.0
        if echo is not None and i >= 40:
            a += 0.9 * src[i - 40]
            b += 0.9 * src[i - 40 - echo]
        frames.append((int(round(2048 + a + random.gauss(0, 3))), int(round(2048 + b + random.gauss(0, 3)))))
    true = math.degrees(math.asin(max(-1.0, min(1.0, -343.0 * delay / FS / float(spacing)))))
    print(f"synthetic {kind}, delay {delay} samples, spacing {spacing} m, echo {echo}: true theta {true:.1f}")
    wins = run_pipeline(cli, frames, spacing, 0)
    print_windows(wins)
    print("energy in the windows (channel A): " + band_shares(frames, [x["t"] for x in wins]))


def main():
    if len(sys.argv) < 5:
        print(__doc__)
        return 2
    cli, mode = sys.argv[1], sys.argv[2]
    if mode == "rec":
        recording(cli, sys.argv[3], sys.argv[4], float(sys.argv[5]) if len(sys.argv) > 5 else 1.0)
    else:
        synthetic(cli, sys.argv[3], int(sys.argv[4]), sys.argv[5], int(sys.argv[6]) if len(sys.argv) > 6 else None)
    return 0


if __name__ == "__main__":
    sys.exit(main())
