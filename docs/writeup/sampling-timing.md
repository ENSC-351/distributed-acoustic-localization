# Sampling timing: timers, schedules and clocks

How every sample gets a known time: the R5's hardware timer paces the frames, every frame
is checked against its schedule, blocks are stamped with timer ticks, Linux converts ticks
to wall-clock time, and chrony keeps all boards on one clock. Code: `r5capture/zephyr_app/src/`
(`capture_main.c`, `hal_r5_timer.c`, `timer_fix.c`), `r5capture/fw/capture.c`,
`audio/src/audio_capture_r5.c`, `audio/src/r5_clock.c`. Related: `r5-sampling.md`, `dsp.md`.

## Summary

| Clock / time | Value | Used for |
|---|---|---|
| MCU_TIMER0 (R5 system timer) | 25 MHz = **40 ns per tick**, 32-bit, free-running | pacing every frame, stamping every block |
| Frame period at 20,000/s | **1,250 ticks = 50 µs** | schedule |
| Late threshold | half a period (625 ticks = 25 µs) | flagging late frames |
| Worst frame start at 20 k | 9.5 µs after schedule (0 late) | measured margin |
| Mic B after mic A, same frame | **438 ticks = 17.52 µs**, constant | corrected in the estimator |
| Block | 128 frames = 160,000 ticks = 6.4 ms | unit of publishing and timestamping |
| R5 tick → CLOCK_REALTIME | pairs read once a second, rate fitted over ~1 min; median error 0.2 µs in host simulation | event times |
| Node clock vs master (chrony) | ~1.4 µs | comparing times across boards |

---

## 1. Three questions about time

To turn sound into a direction and then a location, three different things must be known:

1. **When within a node was each sample taken?** The spacing between samples must be steady
   and known, and the offset between the two mics exact. This sets the **direction**
   (microseconds matter: 1 µs ≈ 0.3° at 6.5 cm).
2. **When in wall-clock time did a sound happen at a node?** Every event needs a timestamp
   the master can compare with other nodes' events.
3. **Do all boards agree on wall-clock time?** Otherwise timestamps from different nodes
   can't be compared.

Each question has its own mechanism: (1) the R5 timer and frame schedule, (2) tick stamping
and clock mapping on Linux, (3) chrony.

## 2. The R5 timer (`hal_r5_timer.c`)

**MCU_TIMER0** is a hardware counter in the MCU domain, also used as Zephyr's system timer.
It counts at **25 MHz** (measured on the board: ~25,050 counts per 1 ms busy-wait) and never
stops or resets while the firmware runs.

```c
uint64_t R5HAL_nowTicks(void)
{
    uint32_t low = sys_read32(TIMER_TCRR);      // the counter register (base + 0x3C)
    if (low < lastLow) high += 1ull << 32;      // 32-bit counter wrapped (every ~172 s)
    lastLow = low;
    return high | low;                          // 64 bits: never wraps in practice
}
```

- **32 → 64 bits:** the counter wraps every 2³² / 25 MHz ≈ 172 s. The firmware notices the
  wrap (new value smaller than the last) and adds 2³². This works because it's read far more
  often than every 172 s.
- **Why a hardware counter:** reading it costs ~0.7 µs (one peripheral register access) and
  it doesn't depend on any software running on time.
- **A driver bug on the way:** Zephyr's timer driver lost the compare-enable bit (posted
  register writes raced a read-modify-write), so the counter counted but never interrupted
  and every `k_sleep()` hung. Found from register dumps, fixed in `timer_fix.c`. The sampling
  loop doesn't need the interrupt, but the rest of the firmware (boot, RPMsg, heartbeat) does.

## 3. The frame schedule (`capture_main.c`)

### 3.1 The loop

```c
period = 25,000,000 / rate;          // 1250 ticks at 20,000 frames/s (rounded to whole ticks)
lateThreshold = period / 2;          // 625 ticks = 25 µs
irq_lock();                          // nothing can interrupt the loop
next = now();
for (;;) {
    next += period;                  // the schedule: frame k starts at start + k·period
    if (now() > next + period) {     // more than a whole frame behind
        missed = (now() - next) / period;
        next += missed * period;     // skip the lost slots, stay on the same grid
    }
    while (now() < next) { }         // busy-wait for this frame's start
    if (now() - next > lateThreshold || missed) CAPTURE_markLate(missed);
    CAPTURE_tick();                  // convert ch0, ch1; store; publish every 128 frames
}
```

### 3.2 Why it's built this way

**A schedule, not a delay.** "Sleep 50 µs after each frame" would add each frame's own
processing time and jitter to the next, and the errors accumulate: the rate drifts. With
`next += period`, frame k is always due at `start + k × period`. A frame that starts a little
late doesn't move any later frame, so **the sample grid never drifts**.

**Busy-wait, not a timer interrupt.** An interrupt has entry latency and jitter (saving
registers, the interrupt controller, the kernel's handler). A tight loop polling the counter
notices the start time within about one register read (< 1 µs). The R5 has nothing else to
do while sampling, so spending its time waiting costs nothing.

**Interrupts off.** With interrupts on, late frames appeared exactly every 20.0 ms: a 50 Hz
interrupt (the kernel tick) stealing 32–42 µs each time. `irq_lock()` removed them. Commands
from Linux are polled from shared memory once per block instead, so nothing needs an
interrupt.

**Whole ticks.** The period is an integer number of ticks, so the real rate is
25 MHz / period: exactly 20,000.0 at 1,250 ticks; 24,000 requested becomes 1,041 ticks =
24,015/s. The ring header publishes the period in ticks, so Linux always knows the true rate.

### 3.3 Never late silently

A frame counts as **late** if it starts more than half a period after its scheduled time, or
if whole slots were skipped. Then:
- `lateTicks` in the ring header goes up by the number of frames lost (at least 1);
- the block holding that frame gets `R5CAP_BLOCK_LATE_TICK`;
- the diagnostics page records the time and size of the last 32 late events and the worst
  lateness (`r5cap_ctl diag`).

On Linux, a flagged block becomes `timingDisturbed`, and the detector treats it as a
**discontinuity**: no window may contain it.

**A bug this design fixed.** The first version compared each frame only with the previous
one ("more than 1.5 periods apart?"). A loop that was **steadily** a little too slow never
tripped that check: each gap was only slightly long. It reported **0 late frames while
delivering 18,900 frames/s instead of 21,000**. We caught it by comparing delivered
blocks/s with the expected rate (a number that can't lie), and fixed it by measuring every
frame against the schedule (`CAPTURE_markLate`).

### 3.4 Measured

Madden's board, interrupts off, SPI ~1.23 MHz (sweep, `r5capture/docs/results/sweep_atcm_stack.txt`):

| Rate | Blocks/s delivered (expected) | Late frames | Worst frame start |
|---|---|---|---|
| 20,000 | 157.0 (156.2) | 0 | 9.5 µs |
| 22,000 | 172.3 (171.9) | 0 | 8.7 µs |
| 24,000 | 188.0 (187.5) | 0 | 12.0 µs |
| 25,000 | 195.7 (195.3) | 777 | 40.0 µs |

At 16,000 the worst start was 1.6 µs. In every recording and node run since: `lateTicks=0`.

## 4. Inside a frame: the channel offset

The MCP3208 has **one** converter, so the two mics are read one after the other:

```
frame k:   |-- ch0 conversion --|-- ch1 conversion --|  ...wait...  | frame k+1
           ^ t = start + k·period
                                ^ ch1 sampled 17.52 µs later
```

To the estimator this looks like an extra 17.52 µs delay on mic B. Uncorrected, that would
be ~5° on every bearing near the front. The firmware **measures** it at start-up
(`measureChannelOffsets()` in `fw/capture.c`):
- time batches of frames that convert 1 channel and batches that convert 2;
- the difference per frame is how much later the second channel starts;
- keep the **fastest** of 8 batches (one an interrupt didn't stretch), after a warm-up.

Result: **438 ticks = 17.52 µs**, written to the ring header (`channelOffsetTicks`) before the
first block. Joey measured 17.45 µs independently. It's constant because the SPI clock and
the code path are fixed, and it's subtracted in exactly one place (the estimator's skew).
Getting it wrong by 10 µs would cost about 3.5° on every estimate.

## 5. From ticks to wall-clock time (`audio_capture_r5.c`, `r5_clock.c`)

### 5.1 Every block carries its tick

When the R5 starts a block it stores the tick of the block's first frame (`firstTick`) in
the block's metadata. Frame f of the block was sampled at `firstTick + f × period` (plus the
channel offset for mic B). So within a node, every sample's time is known in R5 ticks
**exactly**, regardless of when Linux reads the block.

### 5.2 Mapping ticks to CLOCK_REALTIME

The master needs times in Linux wall-clock time (CLOCK_REALTIME, kept in sync by chrony).
Linux can read the **same** MCU_TIMER0 counter through `/dev/mem` (physical 0x04800000,
offset 0x3C). So it builds a mapping from simultaneous readings:

```
read CLOCK_REALTIME → read timer → read CLOCK_REALTIME
pair = (timer value, midpoint of the two REALTIME reads)   keep the tightest of 5 tries
```

- **Pairs every second** (every 100 ms for the first few, until the rate is fitted). Up to
  64 pairs (~1 minute) are kept.
- **Rate fit:** `ns per tick = (realtime_newest − realtime_oldest) / (tick_newest − tick_oldest)`
  once the pairs span ≥ 2 s. This follows the timer's real frequency (it's ~0.2 % off
  nominal) and chrony's slow adjustments. A fitted rate more than 1 % from 40 ns is rejected.
- **Conversion:** `time(tick) = realtime_newest + (tick − tick_newest) × ns_per_tick`.
- **Extending Linux's 32-bit reads:** Linux reads only the 32-bit counter; it picks the
  64-bit value closest to the newest block's tick (`R5Clock_extendTick`).
- **Checked before use:** at start-up the timer must advance at about 25 MHz over 2 ms and
  agree with the newest block's tick within 5 s; otherwise Linux doesn't trust it.

### 5.3 Clock steps

If chrony **steps** CLOCK_REALTIME (a jump instead of a slow adjustment), a new pair lands
far from the prediction. The rule: a pair more than **1 ms + 1 % of the time since the
previous pair** off the fit means a step. The history is cleared and the fit restarts from
the new pair (the rate is kept).

**A bug in the first version:** the tolerance was a fixed 1 ms. Before the rate is fitted,
the timer's 0.2 % rate error alone is 2 ms after 1 s, so the code saw a "clock step" at
every pair and never fitted the rate. The tolerance now grows with the time since the last
pair.

### 5.4 Fallback: arrival times

If Linux can't read the timer, it uses **block arrival times**: when a block is first seen
is an upper bound on when it ended. It keeps the smallest (arrival − end) over the history,
at the nominal rate. Precise only to the polling interval (~1 ms), but times stay sane.

### 5.5 How precise it is

- Host tests (`audio/tests/test_audio_r5.c`, simulated timer, including a timer 2,000 ppm
  off nominal): block-time error **median 0.2 µs**. The worst cases (~95 µs) come from the
  VM delaying the simulated timer's thread, which is a test artefact.
- On the board, the pair read itself takes about 1 µs (two clock reads and a register read),
  which bounds a single pair's precision; the fit over many pairs averages it down.

### 5.6 The event time

Each event's `t_event_ns` is the CLOCK_REALTIME of the **window's first sample** (2 ms before
the trigger), computed from the block tick. It doesn't depend on when Linux happened to read
the block, how long the DSP took, or network delay. The event also carries `t_send_ns` so the
master can measure latency.

## 6. Across boards: chrony

- The master runs a chrony server; every node syncs to it over the 192.168.10.x network.
- `chronyc tracking` on a node showed it within about **1.4 µs** of the master.
- The node service waits for chrony to sync (`chronyc waitsync`) before starting the node, so
  no event is sent with an unsynchronised time.
- Through the clock mapping above, a node's R5 ticks become master-comparable times, at the
  microsecond level.

**What the master uses today:** fusion groups the reports of one sound by their **arrival
time at the master** (a 150 ms window), which works because sounds in a demo are seconds
apart. The precise `t_event_ns` is there for latency measurement, debugging, and the next
step: grouping by event time and comparing arrival times **between** nodes (inter-node TDOA,
which needs exactly this µs-level common clock).

## 7. Where each microsecond goes

| Source | Size | Affects | How handled |
|---|---|---|---|
| Frame start jitter | ≤ 9.5 µs worst, typically < 2 µs | sample spacing | schedule + busy-wait + interrupts off; > 25 µs is flagged |
| Channel offset | 17.52 µs, constant | every bearing (~5°) | measured at start-up, subtracted once |
| Timer rate error | ~0.2 % | tick → ns | rate fitted from pairs |
| Pair read | ~1 µs | event times | tightest of 5, averaged by the fit |
| chrony | ~1.4 µs node vs master | cross-node comparison | waitsync before start |
| Linux reading late | ms | nothing | times come from ticks, not from when Linux reads |

The key design idea: **time is attached where the sample is taken** (on the R5, in ticks of a
hardware counter) and carried with the data. Everything Linux does later (polling, DSP,
networking) can be late without making any timestamp wrong.

## 8. Text for the report

> Every sample's time is set by hardware. The R5's MCU_TIMER0 counts at 25 MHz (40 ns per
> tick) and is extended to 64 bits in firmware. The capture loop keeps a fixed schedule,
> frame k at start + k·period, and busy-waits on the counter with interrupts disabled, so
> each frame starts within a few microseconds of its slot without the schedule drifting. Any
> frame more than half a period late is counted and its block flagged; at 20,000 frames/s
> the worst start measured was 9.5 µs after schedule and no frame has been late in any run.
> The firmware measures the constant 17.52 µs between the two channels' conversions at
> start-up and publishes it for the estimator. Each 128-frame block carries the timer tick of
> its first frame, so sample times are known exactly in R5 ticks. Linux reads the same
> hardware timer between two CLOCK_REALTIME reads once a second, fits the timer's rate, detects
> clock steps, and converts ticks to wall-clock time (median error 0.2 µs in simulation).
> chrony keeps each node within about 1.4 µs of the master, so event times from different
> nodes are directly comparable, independent of when Linux happened to read the samples.

## 9. Demo

### 40-second spoken version

> "Every sample's time comes from hardware. The R5 has a 25 MHz timer, so 40 nanoseconds
> per tick. The sampling loop keeps a fixed schedule: frame number k is due at start plus k
> times 50 microseconds. It busy-waits on the timer with interrupts off, so frames start
> within a few microseconds of their slot, and the schedule can't drift. If a frame is ever
> more than 25 microseconds late, it's counted and flagged. In every run, zero. The two mics
> are read 17.5 microseconds apart; the R5 measures that and we correct it. Each block is
> stamped with its timer tick, Linux reads the same timer to convert ticks to wall-clock
> time, and chrony keeps every board within about a microsecond and a half of the master.
> So timestamps are set when the sound is sampled, not when Linux gets around to reading it."

### Live (read-only, safe while the node runs)

```
sudo /opt/acoustic-node/r5cap_ctl status     # rate, irqoff, ring writeSeq and lateTicks=0
sudo /opt/acoustic-node/r5cap_ctl diag       # lateEvents=0, maxOvershootUs (worst frame start)
chronyc tracking                             # "System time": offset from the master
```

### Likely questions

| Question | Answer |
|---|---|
| Why not a timer interrupt per frame? | Interrupt entry adds latency and jitter; polling the counter starts within a register read. The R5 has nothing else to do. |
| What if the loop falls behind? | The schedule skips the lost slots and stays on the same grid; the frames are counted as late and the block flagged. |
| Why measure lateness against the schedule? | Comparing with the previous frame missed a steady slowdown: it reported 0 late while delivering 18,900 instead of 21,000 frames/s. |
| How does Linux know the R5's time? | It reads the same hardware counter through /dev/mem between two clock reads, once a second, and fits the rate. |
| What if chrony jumps the clock? | A pair far off the fit (1 ms + 1 % of the time since the last pair) is a step: the fit restarts. |
| What's the 17.52 µs? | The time between the two ADC conversions in a frame, measured by the firmware at start-up and subtracted by the estimator. |
| How accurate are event times? | Within a node, exact in ticks; to wall-clock, ~µs (median 0.2 µs in simulation); between nodes, chrony's ~1.4 µs. |
| Does the master use the precise times? | Today it groups by arrival time (sounds are seconds apart); the µs times are for latency, debugging and future inter-node TDOA. |

## Glossary

| Term | Meaning |
|---|---|
| Tick | One count of MCU_TIMER0: 40 ns |
| Frame | One sample of each mic; due at start + k·period |
| Late frame | Starts more than half a period after its slot, or a skipped slot |
| Channel offset / skew | Time from mic A's conversion to mic B's in a frame (17.52 µs) |
| CLOCK_REALTIME | Linux wall-clock time, synchronised by chrony |
| Pair | A simultaneous reading of the R5 timer and CLOCK_REALTIME |
| Clock step | A jump in CLOCK_REALTIME (instead of a gradual adjustment) |
| chrony | NTP implementation keeping the boards' clocks in sync |
