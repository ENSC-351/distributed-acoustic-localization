# Node DSP: from samples to a direction

How each node turns two microphone signals into a bearing, why each step is there, how it
was tuned, and what we measured. Code: `dsp/` (library), `node/src/dspLink.c` (the node's
DSP thread), `dsp/tools/` (offline tools). Related: `confidence.md`, `r5-sampling.md`,
`dsp/ROADMAP.md`.

## Summary

| | Value |
|---|---|
| Input | 2 mics, 6.5 cm apart, 20,000 frames/s, 12-bit, from the R5 sampler |
| Pipeline | 500 Hz high-pass → energy trigger (300× the noise floor) → 7 ms window → cross-correlation → parabolic peak → skew correction → `θ = asin(−c·τ/d)` |
| Output | EVENT to the master: θ (−90…+90°), confidence, event time (CLOCK_REALTIME), flags |
| Detector vs Tyler's Python reference | identical triggers, windows and DC on all 8 of his recordings |
| Synthetic 3-node simulation | bearings within ~1°, positions within 1.5 cm |
| Real claps at marked angles (Madden's node) | **11.6° mean error** with the spacing calibrated to 4.6 cm (20.5° with the tape-measured 6.5 cm) |
| Real table taps, same node | 21.7° (vibration through the table distorts them) |
| Resolution limit | 1 sample = 50 µs ≈ **15°** near the front at 6.5 cm; interpolated below that |

---

## 1. The problem

A sound from the side reaches one mic slightly before the other. That time difference of
arrival (**TDOA**, τ) gives the angle:

```
        sound
          \  θ
           \
   mic A ●──────● mic B        extra path to the far mic = d · sin θ
         └─ d ─┘               τ = d · sin θ / c   →   θ = asin(c·τ / d)
```

At d = 6.5 cm and c = 343 m/s, τ is at most **189 µs** (sound from the side). The DSP must:
1. **find** the sounds worth locating in a continuous stream (a clap, not background noise);
2. **measure τ** to a few microseconds from two noisy, sampled signals;
3. **refuse** when the measurement can't be trusted, rather than send a wrong direction.

## 2. The pipeline on the node

```
 R5 ring ──► AudioCapture ──► high-pass ──► detector ──► estimator ──► event queue ──► netClient ──► master
             (blocks of 128,   500 Hz,       energy        xcorr,       16 slots,
              R5 tick → wall    2nd order     trigger,      peak,        never blocks
              clock)                          7 ms window   refusals
```

- One **DSP thread** (`dspLink.c`) runs everything from capture to the queue; the
  networking thread only takes finished events from the queue, so the network can never
  stall the DSP, and vice versa.
- Every block from capture is processed in order. A lost block or a block with disturbed
  timing is a **discontinuity**: no window may span it (section 4.5).
- Every 10 s the node prints a summary: blocks processed, windows detected, directions sent,
  refusals by reason, events dropped.
- Settings come from environment variables (`/etc/default/acoustic-node` on a deployed node):
  spacing, channel swap, method, thresholds, window, filter.

## 3. High-pass filter (`dsp/src/highpass.c`)

A second-order Butterworth high-pass at **500 Hz**, one state per channel, applied before
both detection and estimation.

**Why:** low frequencies (hum, footsteps, HVAC, the mics' own low-frequency noise) have long
wavelengths. They make the correlation peak **broad and flat**, so its position is uncertain
and often lands outside the physical range. A clap's useful energy is roughly 500 Hz–5 kHz.
On Joey's 27 cm clap recording, adding the 500 Hz high-pass gave fewer out-of-range peaks and
sharper peaks.

Detail: the output is re-centred at 2048 so it still looks like ADC samples to the detector.
Side effect: clipping in the raw input is no longer visible after filtering, so the clip
check uses the raw samples.

## 4. Impact detector (`dsp/src/detector.c`)

A streaming C port of Tyler's Python `detector.py`. Samples go in block by block; aligned
two-channel windows come out.

### 4.1 Energy

```
energy[n] = moving average over 0.5 ms of ( (a[n] − dcA)² + (b[n] − dcB)² )
```

Both channels combined, so a sound triggers once for the pair, not once per mic. The short
moving average smooths single-sample spikes without delaying the onset much.

### 4.2 Noise floor (calibration)

For the first **1 s** after start there are no triggers: the detector measures each
channel's DC level and the typical energy of the room (the **noise floor**). Everything
after is judged relative to it, so the same threshold works in a quiet lab and a louder
room, as long as the room doesn't change.

### 4.3 Trigger state machine

```
ARMED ──energy > 300 × floor──► trigger: cut a window
  ▲                                │
  │                                ▼
WAIT_REARM ◄── 300 ms ── HOLDOFF (ignore everything)
  │ energy ≤ 0.5 × threshold
  └──────────────────────► ARMED
```

- **Threshold 300×** the floor: claps are thousands of times above the floor
  (trig/floor 3,800–11,000 in our recordings), background sounds are not.
- **Holdoff 300 ms:** a clap rings and echoes for tens of ms; without holdoff each clap
  produced many windows.
- **Re-arm** only once the energy has fallen back, so a long sound doesn't retrigger.

### 4.4 The window

**2 ms before** the trigger to **5 ms after** (140 samples per channel):
- the pre-trigger part catches the true onset, which starts before the energy crosses the
  threshold;
- 5 ms after keeps the **direct sound** and mostly excludes **reflections**. Sound travels
  1.7 m in 5 ms, so echoes off walls and tables arrive later. Shortening the window from
  20 ms to 7 ms removed most echo-caused refusals.

**Both channels are cut at the same sample indices.** Neither is shifted; the delay between
them is exactly what the estimator must measure.

**DC removal:** the median of each channel's pre-trigger samples is subtracted. The median
isn't moved by the start of the clap.

### 4.5 Discontinuities

If a block was lost or flagged as late, any window that would contain it is emitted as
`GAP`/`INCOMPLETE` and not estimated, and the energy average restarts. A window with a hole
in it would give a wrong delay; refusing it costs one event.

### 4.6 Verified against the reference

`dsp/tools/compare_detector.py` runs the C detector and Tyler's Python detector on his 8 test
recordings at 4 different block sizes: **identical** triggers, window boundaries and DC
values. The block size can't change the result, which matters because the stream arrives
in blocks.

## 5. TDOA estimator (`dsp/src/tdoa.c`)

### 5.1 Cross-correlation

```
r[k] = Σ a[n] · b[n + k]        for every lag k (shift in samples)
```

The lag with the highest score is where the two signals line up best, which is the delay
in samples. One lag = 1/20,000 s = 50 µs. The window is short (140 samples), so the direct
O(n²) computation is about 20,000 multiply-adds per window, which is trivial.

**GCC-PHAT** (`DSP_METHOD=phat`) is also implemented: it normalises every frequency to equal
weight, which sharpens the peak in reverberant rooms. On our real claps it did **worse**,
because it also boosts frequencies that hold only noise, so plain cross-correlation is the
default.

### 5.2 Physical search range

The delay can't exceed d/c = 189 µs = **3.8 samples**. The estimator searches only
−3.8…+3.8 lags (plus 1 lag of tolerance, shifted by the channel skew): about −5…+5.

It also finds the **global** best lag over all lags. If the strongest match lies **outside**
the physical range, the window is **refused**: that peak can't come from a single direct
sound. It means an echo, noise, a periodic signal, or a dead channel. Taking the best
in-range peak anyway would report a confident-looking wrong angle. (`DSP_OUT_OF_RANGE=accept`
does that; tested: it added 5 wrong directions on table taps and nothing useful on claps, so
it's off.)

### 5.3 Sub-sample peak: parabolic interpolation

At 6.5 cm, one lag ≈ 15°, which is far too coarse. Fit a parabola through the best lag and
its two neighbours (y0, y1, y2) and take its vertex:

```
δ = ½ · (y0 − y2) / (y0 − 2·y1 + y2)       (clamped to ±0.5)
lag = p + δ
```

Example: lags 1, 2, 3 score 0.6, 1.0, 0.8 → δ = +0.17 → lag 2.17 instead of 2. On clean
synthetic data this is accurate to ~2° (it reads slightly short at ±60°). Finer methods
(upsampled correlation) are on the roadmap.

### 5.4 Channel skew

The ADC converts mic A, then mic B, **17.52 µs later** in the same frame. So sample n of B
was taken later than sample n of A, which looks like a delay. The R5 measures this at start-up
and publishes it; the estimator corrects it:

```
τ = lag / fs + skew
```

Without it every angle would be off by ~5–6°. It's corrected in exactly one place, so it
can't be applied twice.

### 5.5 Angle and conventions

```
θ = asin(−c·τ / d)       clamped to [−90°, 90°] (flag CLAMPED if it had to be)
```

- θ = 0 is broadside (straight out from the middle of the pair); positive is toward mic B.
- Two mics can't tell front from back: every event carries `PROTO_EVENT_THETA_MIRROR`; the
  triangle layout (all nodes facing the centre) resolves it.
- Unit tests pin the sign, the channel swap and the skew direction, so a convention can't
  silently flip.

### 5.6 Refusals (never sent, counted in the summary)

| Status | Meaning | Typical cause |
|---|---|---|
| low energy | a channel is nearly silent | quiet sound, dead mic |
| strongest peak outside physical range | best match is at an impossible delay | echo, noise, a dead channel (Joey's ch1) |
| weak correlation peak | peak / RMS of the correlation < 3 | noise-like window |
| delay outside physical range | refined delay beyond d/c + tolerance | interpolation past the edge |
| no peak / bad input | | defensive |

**Design rule: refusing is better than guessing.** A wrong line pulls the master's
intersection; a missing line doesn't.

### 5.7 Quality numbers sent along

- **confidence** = 1 − second peak / main peak (in range). Used by the master as the line's
  weight. At 6.5 cm it is almost always 1.00 and carries no information; see `confidence.md`.
- **peak-to-RMS**: used for refusal (< 3), printed in verbose mode.
- **flags**: mirror (always), clipping (if the raw input hit the ADC limit).

## 6. How it was tuned

The library defaults came from synthetic data; the node defaults were retuned on real
recordings with `pipeline_cli`, which runs exactly the node's code offline:

| Setting | Library default (synthetic) | Node default (real claps) | Why it changed |
|---|---|---|---|
| High-pass | off | 500 Hz | low-frequency noise broadened the peak |
| Threshold | 12× | **300×** | at 12×, 216 windows on a 9-clap recording, almost all noise |
| Holdoff | 50 ms | **300 ms** | one clap's ringing retriggered |
| Window | 5 + 15 ms | **2 + 5 ms** | echoes in the long window caused out-of-range refusals |
| Min peak/RMS | 7 | **3** | at 7, real claps were refused as weak |

Window and peak/RMS were changed together: with threshold and holdoff tuned, 1 of 9 claps gave
a direction; with the 2 + 5 ms window and min peak/RMS 3, 6 of 9.

Clap recording on Joey's node (9 claps): 216 windows / 1 direction before tuning →
9 windows, 0 false triggers, 6 directions after.

## 7. Measured results

### 7.1 Accuracy at marked angles (Madden's node, 2026-11-28)

5 sounds at each of −90, −60, −30, 0, +30, +60, +90° at ~1 m (`node/board/record_marks.sh`),
analysed with the node's own code (`dsp/tools/analyze_marks.py`):

| Recording | Spacing used | Mean \|error\| | RMS | Max |
|---|---|---|---|---|
| Claps in the air | 6.5 cm (tape measure) | 20.5° | 25.9° | 56.1° |
| Claps in the air | **4.6 cm (fitted)** | **11.6°** | 15.7° | 37.9° |
| Taps on the table | 6.5 cm | 26.8° | 34.2° | 66.6° |
| Taps on the table | 4.6 cm | 21.7° | 28.2° | 65.1° |

Per-mark means, claps at 4.6 cm (true −90…+90): −56.2, −63.3, −22.2, +8.7, +37.7, +77.7, +86.7.

What we learned:
- **The mics act as if 4.6 cm apart**, not 6.5 cm (fit of delay vs sin(angle)). Likely the
  acoustic centres of the mic modules differ from where we measured. Calibrating the spacing
  per node halves the error. The 11.6° is **optimistic**, since it was fitted on the same
  recording.
- **Table taps don't follow the geometry:** vibration through the table reaches both mics
  almost at once, compressing the delays. Sounds in the air do follow a sine. Nodes must not
  sit on the surface being struck.
- **Claps clip** the mic amplifiers (peaks ~3,300 counts, well below 4,095): the waveform is
  flattened, the peak position less precise, and the mic A side saturates (−90 reads −56).
- An early "sign reversed" result was the **tape marks being mirrored**, not the wiring
  (confirmed by scratching one mic: only ch0 responded).

### 7.2 A hardware fault the DSP exposed (Joey's node 4)

About half of its windows were refused as "strongest peak outside physical range". A raw
recording showed ch1 flat at ~2,003 with only 44 distinct values in 44 s: mic B's signal
never reached the ADC. Correlating a real signal against a flat line gives random peaks, so
**the refusals were correct**; no DSP setting could fix it. The refusal counters pointed
straight at the hardware.

### 7.3 Synthetic end to end

`dsp/tools/run_triangle_sim.sh`: three simulated nodes, sounds at known positions, through
the real node and master code: bearings within ~1°, position error mean 1.5 cm at 6.5 cm
spacing (0.6 cm at 27 cm). This checks the code and the geometry, not the acoustics.

### 7.4 Where the remaining error comes from

| Source | Size | Fix |
|---|---|---|
| Effective spacing ≠ measured | 20.5° → 11.6° when calibrated | calibrate per node (marked-angle recording) |
| Resolution: 1 sample ≈ 15° at 6.5 cm | interpolation error grows with noise | wider spacing (27 cm: ~3.6° per sample), upsampled correlation |
| Clipping | distorts the peak, saturates one side | lower amplifier gain |
| Reflections | out-of-range peaks, shifted peaks | short window (done), onset-aligned window |
| Table vibration | taps 21.7° vs claps 11.6° | isolate nodes from the struck surface |
| Front/back | mirror | triangle layout (done), third mic |

## 8. Robustness options (branch `madden/node-after-pr3`, not on `main`)

Implemented and unit tested, but **not deployed** (Joey's node was rolled back):
- **Per-channel normalisation:** each channel's energy divided by its own noise power, so a
  noisy mic can't dominate the trigger.
- **Rolling noise floor:** median trackers follow the room (2× change in ~10 s) instead of a
  floor fixed at start-up.
- **Band-pass:** an 8 kHz low-pass after the 500 Hz high-pass.

Measured: **no accuracy gain** on our recordings and fewer noise windows only at low
thresholds; on Joey's faulty node, normalisation amplified the dead channel. On this branch
the node turns them on by default (`DSP_NORMALIZE=1`, `DSP_FLOOR_ADAPT_S=10`,
`DSP_LOWPASS_HZ=8000`); set them to 0 to match `main`.

## 9. Tests and tools

| | What |
|---|---|
| `dsp/tests/test_tdoa.c` | Known delays (integer and fractional), sign and swap conventions, skew, refusals, out-of-range peaks, PHAT |
| `dsp/tests/test_detector.c` | Triggers, holdoff, re-arm, windows across block boundaries, gaps, DC, clipping flags, normalisation and adaptive floor |
| `compare_detector.py` | C vs Python detector, identical on 8 recordings × 4 block sizes |
| `pipeline_cli` | The node's DSP offline on a recording, every setting on the command line |
| `analyze_marks.py`, `fit_marks.py` | Accuracy per mark; fit of effective spacing and offset |
| `confidence_check.py` | Confidence on real and synthetic recordings |
| `run_triangle_sim.sh` | 3 nodes + master end to end on synthetic sounds |
| `DSP_REPLAY=file ./node …` | Node runs on a recording instead of the mics |

About 9,000 host test checks in total across the project. Recordings: `data/recordings/`.

## 10. Text for the report

> Each node runs a streaming pipeline on the samples from the R5: a 500 Hz high-pass filter
> removes low-frequency noise that broadens the correlation peak; an energy detector (a C port
> of our Python reference, verified identical on all its test recordings) triggers when the
> combined energy of both channels exceeds 300 times a noise floor measured at start-up, and
> cuts a 7 ms window (2 ms before the trigger, 5 ms after) that keeps the direct sound and
> excludes most reflections. The estimator cross-correlates the two channels over the
> physically possible delays (±189 µs at 6.5 cm), refines the peak between samples with
> parabolic interpolation, subtracts the measured 17.5 µs between the two ADC conversions, and
> converts the delay to a bearing with θ = asin(−c·τ/d). Windows whose strongest correlation
> lies at an impossible delay, or whose peak is weak, are refused rather than sent. We tuned
> thresholds and window length on real clap recordings and measured accuracy at marked
> angles: 11.6° mean error for claps after calibrating the effective microphone spacing
> (4.6 cm rather than the measured 6.5 cm), and worse for taps on the table the node stands
> on, because vibration through the table reaches both microphones almost at once. The main
> remaining limits are the short spacing (one sample is about 15°), amplifier clipping and
> reflections.

## 11. Demo

### 45-second spoken version

> "Each node listens with two mics 6.5 cm apart. A clap reaches one mic up to 190
> microseconds before the other, and that delay gives the direction. First a 500 Hz
> high-pass removes rumble. Then a detector watches the energy of both mics against the
> room's noise floor; when a clap is 300 times louder, it cuts a 7 ms window, short enough to
> keep the direct sound and leave out echoes. Then cross-correlation slides one mic's signal
> against the other to find the delay, we interpolate between samples because one sample is
> about 15 degrees, correct for the 17.5 microseconds between the two ADC readings, and
> convert to an angle. If the best match is at a delay that's physically impossible, we
> refuse instead of guessing. That's how we found a dead microphone on one node. Measured at
> marked angles: about 12 degrees average error per node after calibrating the spacing."

### Live

```
sudo journalctl -u acoustic-node -f        # summary every 10 s: windows, directions, refusals by reason
```
For every window: stop the service and run the node by hand with `DSP_VERBOSE=1` (prints θ,
confidence, peak/RMS, lag and the refusal reason per clap). Clap on the mic A side, the mic B
side and in front: θ goes negative, positive, near 0.

### Likely questions

| Question | Answer |
|---|---|
| Why cross-correlation? | It uses the whole waveform, not just one edge, so it's robust to noise; it's the standard TDOA method. |
| Why not GCC-PHAT? | Implemented; worse on our claps because it amplifies noise-only frequencies. |
| Why a 7 ms window? | Long enough for the clap's onset, short enough to exclude most reflections (sound travels 1.7 m in 5 ms). |
| Why 300× the noise floor? | Measured: claps are 3,800–11,000× the floor, so 300× gives no false triggers with margin. |
| How do you get below one sample? | Parabolic interpolation through the peak and its neighbours. |
| Why is the error ~12°? | Short spacing (15° per sample), clipping, reflections, and a 4.6 cm effective spacing; calibrating spacing took it from 20.5° to 11.6°. |
| What's the 17.5 µs? | The ADC reads mic B after mic A; the R5 measures it and we subtract it. |
| What happens when it's wrong? | Most bad windows are refused (impossible delay, weak peak) and never reach the master. |
| How would you improve it? | Wider spacing, calibrated spacing per node, lower mic gain, upsampled correlation, onset-aligned windows. |

## Glossary

| Term | Meaning |
|---|---|
| TDOA | Time difference of arrival between the two mics (τ) |
| Lag | Shift in samples between the channels; 1 lag = 50 µs at 20 kHz |
| Cross-correlation | Score of how well the two signals match at each lag |
| Broadside | θ = 0: straight out from the middle of the mic pair |
| Noise floor | Typical energy of the room with no event, measured at start-up |
| Holdoff | Time after a trigger during which new triggers are ignored |
| Skew | Time between the two ADC conversions of one frame (17.52 µs) |
| Refusal | A window the estimator won't turn into a direction, with a reason |
| Effective spacing | The mic spacing the measured delays actually fit (4.6 cm on Madden's node) |
