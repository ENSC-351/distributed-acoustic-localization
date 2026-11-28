# Joey's board (node 4): channel 1 carries no audio (2026-11-28)

Symptom in the triangle: about half the windows refused with "strongest peak outside physical
range" (node/board-setup.md: 18 windows, 9 refused, in the first two minutes). Settings in
`/etc/default/acoustic-node`: spacing 0.065 m (matches the ruler), `DSP_SWAP_MICS=1`,
`DSP_THRESHOLD=150`. Raising the threshold to 300 did not help.

Recording `joey_131514.wav/.txt` (`record_claps.sh`, 44 s, 9 claps; on the NFS share):
sampling clean (0 skipped, 0 late, 0 ADC errors).

| | ch0 | ch1 |
|---|---|---|
| Noise in silence (std) | 28-34 counts | 1.4-1.7 counts |
| Background sounds | visible (peaks 70-360) | none (peak 4 every second) |
| Claps at 12 s and 33 s | heard (peak ~1310) | not heard (peak 14, 6) |
| Other claps | full swings, clipping at 1585 / 3307 | flat at ~2003 with isolated single-sample spikes to ~3720 |
| Distinct values in 44 s | thousands | 44 |

ch1 is not an audio signal: a fixed level (the input's bias) with single-sample glitches,
probably crosstalk when ch0 swings. Mic B's sound is not reaching ADC channel 1 (disconnected
or dead mic/amplifier, or wired to another input). Correlating ch0 against it gives random
peaks: the refusals are correct, and the few accepted angles are not meaningful. No DSP
setting can fix it.

Replaying it through the node's DSP with node 4's settings: 9 windows, 7 "directions" (random).

## Fix (hardware)
1. Check mic B's signal, power and ground wiring to MCP3208 CH1 (pin 2).
2. Swap test: feed mic A's output into CH1. Signal on ch1 → ADC fine, mic B/amplifier faulty;
   still flat → ADC input or wiring.
3. ch0 clips on every clap: lower the gain or clap further away.
Then re-record (`record_claps.sh`) and check both channels look alike.

## Second recording (`joey_133337`, same procedure, NO hardware changed)
| | First (131514) | Second (133337) |
|---|---|---|
| ch1 hears every clap | no (missed 2 of 9) | yes |
| ch1 noise in silence (std) | 1.5 | 1.4 (still no room sound; ch0 24-27) |
| ch1 distinct values | 44 | 529 (ch0 1,326) |
| ch1 values | bias + 1 spike | 865,516 at the bias (1990-2020), 13,580 below, ~860 at 3000+; almost nothing in between: near two-level |
| Normalised ch0-ch1 correlation per clap | 0.19-0.38 | 0.14-0.74 |
| Node DSP (node 4 settings, threshold 300) | 7/9 random | 8/10: A side −25, −40; B side +50, +39, +59; front +23, +12, +11 |

Nothing was changed between the two recordings, so the difference is the claps (probably
louder or closer to mic B), not a fix. ch1 is faulty in both: no room sound, and on loud
sounds it jumps between two levels. The sides come out right in the second recording, so
`DSP_SWAP_MICS=1` is correct for this wiring, but the angles stay coarse and some claps will
be refused until ch1 is fixed. Next: swap the
two mic modules. Fault moves to ch0 → mic B module (gain pot, AO vs DO pin, capsule); stays on
ch1 → CH1 wiring/input. ch0 still clips on every clap.
