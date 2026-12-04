# Bearing confidence: theory, measurements, and why it carries no information at 6.5 cm

Measurements made 2026-11-29/30 with the node's own DSP code (`dsp/tools/pipeline_cli`,
node settings: 500 Hz high-pass, threshold 300, holdoff 300 ms, 2 + 5 ms window,
min peak/RMS 3). Reproduce with `dsp/tools/confidence_check.py` (section 9).

## Summary

- Each node sends a **confidence** in [0, 1] with every bearing:
  `1 − second_peak / main_peak` of the cross-correlation, searched only over physically
  possible delays. The master uses it as the line's weight in the weighted least-squares
  intersection; the GUI draws less certain lines wider.
- **In theory** it detects *ambiguity*: several delays that fit the data almost equally
  well (echoes, tonal sounds, spatial aliasing, noise). Synthetic tests confirm this: a
  3.5 kHz tone gives 0.25 and a clap with a strong echo 0.12–0.23, against 0.7–1.0 for a
  clean burst.
- **With our 6.5 cm spacing** the physical delay range is only ±3.8 samples. Real claps
  carry 79 % of their energy below 2.64 kHz, where repeated correlation peaks are more than
  7.6 samples apart and cannot fall inside that range. Result on real claps: **31 of 34
  windows scored exactly 1.00**. It cannot rank estimates, and fusion ends up weighting
  every node equally.
- **Our real errors are biases** (effective spacing, clipping, one sample ≈ 15°, table
  vibration). A sharp peak in a slightly wrong place still scores 1.00. Peak-to-RMS doesn't
  predict error either (12.1° vs 11.0° mean error, lower vs upper half).
- **At 27 cm** (Joey's recording) the score does vary (0.26–0.76 on accepted claps,
  0.02–0.23 on refused windows), so the method starts to carry information. But one clearly
  wrong bearing scored 0.69, and with 6 accepted claps that's too few to say it predicts
  error.
- **Conclusion:** keep the field, the weighting and the GUI, since they work and are tested.
  The quality control that matters in our configuration is **refusal** (weak peak, delay
  outside the physical range, low energy). A useful confidence needs wider spacing or a
  score calibrated against true angles.

---

## 1. Background: lags and cross-correlation

**A lag is a shift in samples.** The ADC samples each mic 20,000 times per second, so
1 lag = 1/20,000 s = **50 µs**. If a clap reaches mic B 2 samples after mic A, sliding B
back by 2 lines the two up: the lag is 2 (100 µs).

**Cross-correlation** tries every shift k and scores how well the channels match:

```
r[k] = Σ a[n] · b[n + k]        (large when the shapes line up at shift k)
```

The best-scoring shift is the delay. From delay to angle:

```
τ = lag × 50 µs (+ the known 17.5 µs ADC channel skew)
θ = asin(−c·τ / d)        c = 343 m/s, d = mic spacing
```

At d = 6.5 cm:

| Lag | Time | Extra path to the far mic | Angle |
|---|---|---|---|
| 0 | 0 µs | 0 cm | 0° |
| 1 | 50 µs | 1.7 cm | 15.3° |
| 2 | 100 µs | 3.4 cm | 31.8° |
| 3 | 150 µs | 5.1 cm | 52.3° |
| 3.8 | 189 µs | 6.5 cm | 90° |

The largest physically possible delay is d/c = 189 µs = **3.8 lags**. The estimator only
searches −3.8 … +3.8 plus 1 lag of tolerance, i.e. **about −5 … +5 (11 lags)**. One lag is
~15°, so the peak is refined between lags by a parabolic fit through the best lag and its
two neighbours.

## 2. What the confidence is and where it goes

**Computed on the node** in `dsp/src/tdoa.c` (after finding the main peak p):

```c
// second-highest local maximum in the allowed range, excluding p-1, p, p+1
out->confidence = 1.0 - second / r[p];     // clamped to >= 0
if (second >= 0.8 * r[p]) flags |= DSP_TDOA_FLAG_AMBIGUOUS;
```

```
 clear:  one dominant peak               ambiguous: two similar peaks
    █                                       █       █
   ███                                     ███     ███
  █████    second = 0 → conf = 1.0        █████   █████   second = 0.9 → conf = 0.1
```

It is a heuristic, **not a probability**. The header and the wire protocol both say so.

**Carried** in every EVENT message (`f32` at byte 24, `common/include/common/protocol.h`).

**Used on the master** (`master/src/fusion.c`): the weight of each bearing line is
`max(confidence, 0.05)`. `Locate_intersect()` finds the point minimising
Σ weight × (perpendicular distance to the line)². A line with weight 0.5 pulls half as hard;
the 0.05 floor means no line is ever ignored entirely.

**Shown in the GUI** (`web/public/javascripts/dal_ui.js`): the heat-map width of a line is
`5° / max(confidence, 0.3)` (lower confidence → wider band); per-node values below 0.5 are
shown red; the fix shows the mean. In Demo mode the confidence is random 0.6–1.0 and
labelled "random in demo".

**Other quality checks run before confidence matters**, and these do refuse:

| Check | Rule | Result |
|---|---|---|
| Low energy | channel RMS ≤ min | refused |
| Strongest peak outside physical range | global best lag outside ±5 | refused (echo, noise, dead channel) |
| Weak peak | peak / RMS of the correlation < 3 | refused |
| Delay outside range | refined delay > d/c + tolerance | refused |
| Ambiguous flag | second ≥ 0.8 × main | computed, **not sent** to the master |
| Clipping flag | ADC limit reached | sent, **not used** by the master |

## 3. Why it is a good idea in theory

A delay estimate fails badly when **more than one lag matches well**, because picking the
wrong peak gives a completely wrong angle. Causes:

- **Reflections (multipath):** an echo is a delayed copy of the whole sound and makes its
  own correlation peak at its own delay.
- **Tonal (narrowband) sounds:** the correlation of a tone repeats every period (section 4),
  giving several equal peaks.
- **Spatial aliasing:** above c/(2d) the mics cannot tell delay τ from τ ± one period;
  both are physically possible.
- **Noise:** random bumps compete with the real peak.

In every case the correlation has two or more strong peaks, and the second-peak ratio
measures exactly that. It's cheap, since the correlation is already computed, and it's
standard practice in time-delay estimation.

**Why weighting helps fusion.** For least squares, the statistically best weight for each
line is 1 / (variance of that line). If confidence tracked each node's error, the master
would trust good lines more, an unreliable node would pull the answer less, and the GUI
would show honestly which lines are uncertain. Node → protocol → fusion → GUI was built
and unit tested end to end for this.

## 4. Why correlation peaks repeat, and when the repeats cancel

### 4.1 A tone matches itself again after one period

A 1 kHz tone sampled at 20 kHz has 20 samples per cycle. Shift one copy against the other:

- shift 0: crests on crests → best match
- shift 10 (half a cycle): crests on troughs → worst match
- shift 20 (one cycle): crests on crests again → **as good as shift 0**

So the correlation of a tone repeats every **fs / f lags**:

| Frequency | Spacing of the repeat peaks |
|---|---|
| 500 Hz | 40 lags |
| 1 kHz | 20 lags |
| 2 kHz | 10 lags |
| 2.64 kHz | 7.6 lags |
| 4 kHz | 5 lags |

### 4.2 What fits in our window

A second peak counts only if it is inside the 11-lag window and at least 2 lags from the
main peak:

```
main peak at an edge (sound from the side):    P . . . . . . . . . .   repeat can be ≤ 10 lags away
main peak in the middle (sound from the front): . . . . . P . . . . .  repeat must be ≤ 5 lags away
```

So a repeat peak can appear only for components above **~2 kHz** (sound from the side)
or **~4 kHz** (sound from the front). Inside the strict physical range (7.6 lags wide), a
repeat fits once the period is shorter than 7.6 lags:

```
fs / f < 2·(d/c)·fs   ⇔   f > c / (2d) = 343 / (2 × 0.065) = 2.64 kHz
```

That is the **spatial aliasing limit**. Above it, the repeat peak is a genuinely possible
second direction: exactly the ambiguity the confidence is meant to catch.

### 4.3 Broadband sounds: repeats cancel

Any sound is a sum of tones, and its correlation is a **sum of one cosine per frequency**,
weighted by how strong that frequency is:

```
r(lag) = Σ_f  power(f) · cos(2π f (lag − true lag) / fs)
```

- At the **true lag**, every cosine is cos(0) = +1: all frequencies agree and add up fully.
- At any **other lag**, each frequency is at a different point of its own cycle (their
  periods differ). Some contribute +, some −, and the sum largely **cancels**.

Three tones (1, 1.5, 2 kHz), normalised sum:

| Lag | 1 kHz | 1.5 kHz | 2 kHz | Sum / 3 |
|---|---|---|---|---|
| 0 | +1 | +1 | +1 | **+1.00** |
| 10 | −1 | 0 | +1 (its repeat) | **0.00** |
| 13 | −0.59 | +0.99 (its repeat) | −0.31 | **+0.03** |
| 20 | +1 (its repeat) | −1 | +1 | **+0.33** |

46 equal tones, 500 Hz – 5 kHz:

| Lag | 0 | 1 | 2 | 3 | 5 | 7 | 10 | 13 | 20 |
|---|---|---|---|---|---|---|---|---|---|
| r | **+1.00** | +0.59 | −0.11 | −0.33 | +0.05 | −0.18 | −0.08 | 0.00 | 0.00 |

The result is one peak about fs / bandwidth ≈ 4 lags wide, then small ripples. The more
frequencies, the sharper and more isolated the peak. Cancellation is partial (ripples of
0.1–0.3 remain), but a second *local maximum* rarely survives.

What does **not** cancel:
- a **narrowband** sound (nothing to cancel its repeats);
- an **echo** (all its frequencies are in step at the echo's delay, so it is a real second
  peak);
- strong energy **above the aliasing limit** (repeats land inside the window).

## 5. Experiments

### E1: Real claps, 6.5 cm (Madden's node, marked angles, 2026-11-28)

Recording `marks_002638` (in `data/recordings/claps_marks_madden_2026-11-28.npz`); labels
flipped (the tape marks were mirrored), effective spacing 4.6 cm.

| | Value |
|---|---|
| Windows / accepted / refused | 34 / 34 / 0 |
| Confidence of accepted windows | min 0.61, median 1.00; **31 of 34 at 1.00** |
| Matched to a prompt | 32, mean \|error\| 11.6° |
| Mean \|error\| at confidence 1.00 | 11.6° (n = 29) |
| Mean \|error\| at confidence < 0.90 | 17.3° (n = 2, too few to conclude) |
| Peak/RMS lower half (4.6–6.1) | 12.1° (n = 16) |
| Peak/RMS upper half (6.3–8.8) | 11.0° (n = 16) |

The 29 claps at 1.00 cover the whole error range, so the score can't separate good
estimates from bad ones.

### E2: Frequency content of the windows

Share of window energy above 500 Hz, channel A, 7 ms windows:

| | 500–1500 Hz | 1500–2640 Hz | 2640–4000 Hz | 4–10 kHz |
|---|---|---|---|---|
| Real claps, 6.5 cm (E1) | 42.8 % | 35.8 % | 9.6 % | 11.8 % |
| Real claps, 27 cm (E4) | 46.7 % | 23.5 % | 11.3 % | 18.5 % |
| Synthetic white-noise burst (E3) | 6.3 % | 13.4 % | 12.5 % | 67.7 % |

Real claps through our mics are **79 % below the 2.64 kHz aliasing limit**, so at 6.5 cm
their repeat peaks fall outside the window. This is why the real claps score 1.00 while
the synthetic white burst (80 % above 2.64 kHz) scores lower (E3).

### E3: Synthetic cases (known delay, 10 bursts each)

| Case | Spacing | Delay | Accepted | Confidence (median, range) | Angles |
|---|---|---|---|---|---|
| White-noise burst | 6.5 cm | 2 | 10/10 | 0.88 (0.69–1.00) | all −31.8 to −31.9 (true −31.8) |
| 3.5 kHz tone | 6.5 cm | 2 | 10/10 | **0.25** | all correct |
| Burst + echo (0.9×, 2 ms later, delay −3) | 6.5 cm | 2 | 9/10 | **0.19** (0.12–0.23) | −30.3 to −32.2 |
| White-noise burst | 27 cm | 9 | 10/10 | 0.77 (0.69–0.81) | all −34.9 (true −34.9) |
| 3.5 kHz tone | 27 cm | 9 | 10/10 | **0.25** | all correct |
| Burst + echo (delay −12) | 27 cm | 9 | 9/10 | **0.17** (0.16–0.22) | −34.7 to −35.6 |

- The score **does detect ambiguity**: tone and echo cases drop to about 0.2, against
  0.7–1.0 for a clean burst, at both spacings.
- In these cases the estimator still chose the right peak (the window and the burst's
  decay favour the direct sound). So low confidence means **"risky"**, not "wrong".

### E4: Real claps, 27 cm (Joey's node, 2026-11-26)

Recording `claps_232349` (in `data/recordings/claps_joey_2026-11-26.npz`): 3 claps on the
mic A side, 3 on the mic B side, 3 in front. Amplifiers clipped on every clap.

| Time (s) | Clap | Status | θ | Confidence | Peak/RMS |
|---|---|---|---|---|---|
| 9.4 | A side | ok | −32.2 | 0.58 | 5.0 |
| 12.3 | A side | ok | −36.8 | 0.70 | 5.4 |
| 15.3 | A side | refused: peak outside range | – | 0.02 | 2.4 |
| 21.5 | B side | refused: peak outside range | – | 0.23 | 4.0 |
| 24.4 | B side | ok | +53.8 | 0.76 | 4.0 |
| 27.4 | B side | ok | +59.0 | 0.62 | 4.3 |
| 33.7 | front | ok | **−90.0 (wrong)** | 0.69 | 3.3 |
| 36.5 | front | refused: weak peak | – | 0.07 | 2.9 |
| 39.6 | front | ok | +14.0 | 0.26 | 4.0 |

- The score now **varies** (0.26–0.76 accepted, none at 1.00), and refused windows have
  low confidence. The method starts to carry information at this spacing.
- It is **not yet a reliable predictor**: the clearly wrong front clap scored 0.69, the
  better front clap 0.26. Six accepted claps, all clipped, are too few to say more.

## 6. Why it is obsolete in our configuration

1. **The window is too narrow.** 11 lags, minus the 3 around the main peak. Claps are
   mostly below 2.64 kHz, whose repeat peaks are more than 7.6 lags apart, and the rest
   cancel (section 4.3). No second peak → confidence 1.00 (E1: 31 of 34).
2. **Our errors are biases, which it cannot see.** Effective spacing (6.5 cm measured,
   4.6 cm effective), clipping, coarse lags, table vibration: all of these move the single
   peak without creating a second one. A sharp peak in the wrong place scores 1.00 (E1).
3. **Refusal already handles the ambiguous cases.** Echoes, noise and dead channels mostly
   show up as "strongest peak outside the physical range" or "weak peak" and are never sent.
   With 3 nodes, removing a bad line is better than sending it with a low weight, since a
   low-weight line still pulls the fix.
4. **Equal weights are close to optimal here.** Our nodes have the same hardware, spacing
   and code, so their error spread is similar, and 1/variance weights ≈ equal weights. The
   one node that really was worse (Joey's ch1 fault) showed up as refusals, not as low
   confidence.

Note the precise claim: the formula is correct and does detect ambiguity (E3). It is
obsolete **for our geometry and our kind of error**, not broken.

## 7. What would make it useful

1. **Wider spacing (≥ ~20 cm).** The window grows to ±17 lags, the aliasing limit drops to
   635 Hz, and the score varies on real claps (E4).
2. **A combined score:** peak-to-RMS, peak sharpness (curvature from the parabolic fit),
   detector SNR, a clipping penalty, and the gap to the second peak.
3. **An agreement check:** a second estimator (e.g. onset-time difference per channel,
   which survives clipping). Agree → high confidence; disagree → low.
4. **Calibrate it** on the marked-angle recordings: bin by score, measure each bin's real
   error, map score → expected error in degrees, and weight lines by 1/error² in fusion.
5. **Use the flags in fusion:** reduce the weight when AMBIGUOUS or CLIPPING is set (the
   ambiguous flag would also need to be sent).

## 8. Text for the report

> Each node attaches a confidence to its bearing: one minus the ratio of the second-highest
> to the highest cross-correlation peak within the physically possible delay range. In theory
> this detects ambiguous delays caused by echoes, tonal sounds or spatial aliasing, and the
> master uses it as the weight of each bearing line in a weighted least-squares intersection.
> Synthetic tests confirmed that it works as designed: a 3.5 kHz tone and a clap with a strong
> echo scored about 0.2, a clean burst 0.7–1.0. With our 6.5 cm mic spacing, however, the
> physical delay range is only ±3.8 samples. Real claps carry 79 % of their energy below the
> 2.64 kHz aliasing limit, so their repeated correlation peaks lie outside that range, and 31
> of 34 real claps scored exactly 1.00. The score therefore cannot rank estimates, and fusion
> weights all nodes almost equally. Our measured errors (about 12° per node) come from
> systematic biases (effective mic spacing, amplifier clipping, one-sample resolution of
> about 15°) that do not create a second peak. Quality control in our system therefore relies
> on refusing estimates (weak peak, delay outside the physical range, low energy). On a 27 cm
> recording the score did vary (0.26–0.76), so wider spacing or a score calibrated against
> known angles would make confidence useful.

Short version for the "not working well" table:

> Confidence is not meaningful at 6.5 cm: the physical delay range (±3.8 samples) is too
> narrow for a second correlation peak, so 31 of 34 real claps scored 1.00 and fusion weights
> lines equally. The score does drop for tones and echoes (synthetic tests) and varies at
> 27 cm spacing; refusals are what filter bad estimates in our setup.

## 9. Demo

**Spoken (about 40 s):**

> "Each node sends a confidence with its bearing. It compares the best match between the two
> mics with the second-best one. If two delays fit almost equally, which happens with echoes
> or pure tones, the bearing is ambiguous and confidence drops. The master weights each line
> by it, and the GUI draws uncertain lines wider. We tested it: on a synthetic tone or echo it
> drops to about 0.2, so it works. But on our real claps it was 1.00 for 31 of 34, because our
> mics are only 6.5 cm apart: the largest possible delay is under 4 samples, and a clap's
> repeated correlation peaks are further apart than that. Our real errors are biases like
> clipping and the effective mic spacing, which don't create a second peak. So what protects
> us is refusing bad estimates. At 27 cm the score does vary, so wider spacing would make it
> useful."

**Showing it live:**
- GUI: per-node confidence under the map (real nodes show 1.00; Demo mode shows random
  values labelled as such).
- Node log with `DSP_VERBOSE=1`: every window prints `confidence` and `peak/rms`; refusals
  print the reason.
- Offline: `python3 dsp/tools/confidence_check.py <pipeline_cli> synth tone 2 0.065` vs
  `... synth clap 2 0.065`.

**Likely questions:**

| Question | Answer |
|---|---|
| Is it a probability? | No. It's a heuristic ratio; calibrating it against true angles is future work. |
| Why not use peak-to-RMS instead? | Measured: it barely predicts error either (12.1° vs 11.0°). It is used as a refusal threshold (< 3). |
| Why keep it if it's always 1? | The field, weighting and GUI work and are tested, so a better score drops in without changing the protocol or the master. |
| Why do claps give one peak? | Each frequency repeats at a different spacing; they only all line up at the true delay, and elsewhere they mostly cancel. |
| What is 2.64 kHz? | c/(2d): above it, half a wavelength is shorter than the mic spacing, and two delays are physically possible. |
| Does low confidence mean wrong? | Not necessarily: in the synthetic tone and echo cases the angle was still right. It means risky. |

## 10. Reproduce

```
cd dsp
gcc -O2 -std=c11 -Iinclude tools/pipeline_cli.c src/*.c -lm -o /tmp/pipeline_cli
# real recordings (WAV + .txt + .labels from node/board/record_marks.sh / record_claps.sh)
python3 tools/confidence_check.py /tmp/pipeline_cli rec <dir>/marks_002638 0.046 -1
python3 tools/confidence_check.py /tmp/pipeline_cli rec <dir>/claps_232349 0.27
# synthetic: kind, delay (samples), spacing (m), optional echo delay
python3 tools/confidence_check.py /tmp/pipeline_cli synth clap 2 0.065
python3 tools/confidence_check.py /tmp/pipeline_cli synth tone 2 0.065
python3 tools/confidence_check.py /tmp/pipeline_cli synth clap 2 0.065 -3
python3 tools/confidence_check.py /tmp/pipeline_cli synth clap 9 0.27
```
The WAV files are on the NFS share (`myApps/integration/`); the same recordings are in
`data/recordings/*.npz`.
