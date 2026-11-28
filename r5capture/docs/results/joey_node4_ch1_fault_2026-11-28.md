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
