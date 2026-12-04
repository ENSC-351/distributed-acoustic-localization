# R5 sampling: how it works, why, and what we measured

Real-time sampling of the two microphones on the MCU Cortex-R5F core of the BeagleY-AI.
Code: `r5capture/` (firmware in `zephyr_app/` + `fw/`, Linux side in `linux/`, tests in
`test/`). Deeper notes: `r5capture/docs/study/` (sections 03–11).

## Summary (the numbers to remember)

| | Value |
|---|---|
| Rate in use | **20,000 frames/s** per mic (1 frame = one sample of each mic) |
| Clean maximum measured | 24,000 frames/s (0 late), 25,000 fails (777 late) |
| Late frames / ADC errors in every recording and node run | **0 / 0** |
| Worst frame start vs schedule at 20 k | 9.5 µs (of a 50 µs period) |
| Mic B sampled after mic A | 17.52 µs, constant, measured at start-up |
| SPI | MCU_SPI0 hardware controller, ~1.23 MHz, one 19-bit word per conversion |
| Timer | MCU_TIMER0, 25 MHz (40 ns ticks), 1,250 ticks per frame |
| Block | 128 frames = 6.4 ms, published through a lock-free ring at `0xA1F00000` |
| Best Linux sampler, for comparison | gaps up to 41.6 µs (bit-banged, under load, 30 s); 154 µs (hardware SPI, reserved core, 2 min) |

---

## 1. Why sampling needed its own core

### What the direction estimate needs

A node finds the direction from the **time difference** between its two mics. At 6.5 cm
spacing the whole range of possible delays is **±189 µs**, and near the front
**1 µs ≈ 0.3°**. So the estimate depends on knowing, to about a microsecond:
- **when each sample was taken** (a steady, known rate), and
- **the offset between the two channels** (the ADC converts one after the other).

### What Linux gives

Linux is a general-purpose OS. The scheduler, interrupts, other processes, and the system
calls between SPI transfers all take time it does not promise to bound:

| Linux sampler | Measured |
|---|---|
| Course style (one `ioctl` per sample + sleep) | jitter of tens of µs to ms |
| Joey's block sampler, bit-banged SPI, real-time priority | 17,177/s per mic; gaps between blocks mean 3.8 µs, **max 41.6 µs** under load; ~0.4–1 % of time not sampled |
| Joey's sampler, hardware SPI, reserved CPU core | 12,765/s; **max gap 154 µs** in 2 min |

### What a timing error costs (from our simulations)

| Timing problem | Effect on the angle |
|---|---|
| A gap that hits **both** channels the same way | small (≤ 1° in simulation): the delay between the mics is unchanged, only part of the sound is lost |
| A **wrong channel offset** (skew), constant | **~3.5° per 10 µs**: a 50 µs error ≈ 16°, on every estimate |
| **Jitter** of 2–10 µs between samples | 0.7–1.4° spread |
| A gap or late sample **between** the two channels of one frame | wrong delay → wrong angle, and nothing flags it |

So the dangerous errors are the ones that make the timing **unknown**: an offset you can't
correct, or a late sample you don't know about. Our rule: **the R5 must either sample on time
or report that it didn't.**

### What the R5 gives

The MCU R5F is a separate real-time core on the same chip, with its own memory and no
Linux. On it we control everything that runs: a hardware timer starts every frame, nothing
can interrupt the loop, and every frame is checked against the schedule. Linux just reads
the results.

## 2. The whole path

```
 MCU R5F (Zephyr 4.5.0, our firmware)                      Linux (A53)
 ┌──────────────────────────────────────────────┐          ┌──────────────────────────────┐
 │ capture loop, interrupts OFF, code+data TCM  │          │ remoteproc: loads the ELF     │
 │  wait for frame time (MCU_TIMER0, 25 MHz)    │          │                               │
 │  MCP3208 ch0 ┐ MCU_SPI0 (hardware SPI)       │          │ r5cap_ctl: start/stop/diag ───┼─► control page
 │  MCP3208 ch1 ┘ 19-bit word each              │          │                               │
 │  store frame in the current ring slot        │  ring    │ AudioCapture (R5 backend):    │
 │  every 128 frames: publish block + R5 tick ──┼─────────►│  reads blocks, R5 tick →      │
 │  check for a command once per block          │ 0xA1F0.. │  CLOCK_REALTIME → detector →  │
 └──────────────────────────────────────────────┘          │  TDOA → event → master        │
                                                           └──────────────────────────────┘
```

Boot: the `acoustic-node` service runs `r5_start.sh` (power on MCU_SPI0, load the firmware
with remoteproc if the core is offline, `r5cap_ctl start 20000 1250000 irqoff`), waits for
chrony to sync, then starts the node program.

## 3. The frame loop (`zephyr_app/src/capture_main.c`)

```c
irq_lock();                                   // no interrupts while sampling
next = now();
for (;;) {
    next += period;                           // 1250 ticks = 50 µs at 20 kHz
    if (now() > next + period) {              // fell more than a whole frame behind:
        missed = (now() - next) / period;     //   count the frame slots that never happened
        next += missed * period;              //   and skip them, keeping the schedule
    }
    while (now() < next) { }                  // busy-wait for this frame's start time
    if (now() - next > lateThreshold || missed)
        CAPTURE_markLate(missed);             // flag the block, count it, record when
    CAPTURE_tick();                           // convert ch0, ch1; store; publish at 128
}
```

Design points:
- **Schedule-based, not sleep-based.** `next += period` means a slightly late frame doesn't
  shift every later frame; the schedule never drifts.
- **Busy-wait instead of a timer interrupt.** An interrupt has entry latency and jitter; a
  tight loop polling the counter starts within a few hundred ns.
- **Lateness is measured against the schedule.** The first version only compared each frame
  with the previous one, so a loop that was steadily slightly too slow reported **0 late
  while delivering 18,900/s instead of 21,000**. We caught it by comparing delivered
  blocks/s with the expected rate, and fixed it with `CAPTURE_markLate()`.
- **Never silent.** A late frame sets `R5CAP_BLOCK_LATE_TICK` on its block and increments
  `lateTicks`; the time and size of the last 32 late events go to a diagnostics page.
- **Commands are polled** from shared memory once per block (every 6.4 ms), so nothing needs
  an interrupt.

Inside `CAPTURE_tick()` (`fw/capture.c`, portable): take the time; at frame 0 of a block,
mark the slot "being written"; convert each channel; write the samples straight into the
ring slot (no copy); after 128 frames, publish the block with its first tick and flags.

## 4. Talking to the ADC (`zephyr_app/src/hal_r5_mcspi.c`)

The MCP3208 is a 12-bit, 8-channel SPI ADC. One conversion = send a command, clock out the
result.

| Method | Per conversion | Clean rate per mic |
|---|---|---|
| R5 bit-banging GPIO pins | ~100 µs (each register access ~0.7 µs, ~6 per clock bit) | ~4,000 |
| **R5 driving the MCU_SPI0 controller** | ~20 µs | 24,000 max, 20,000 used |
| Linux bit-banging (`spi-gpio`), reference | ~28 µs | 17,177, with gaps |

- **The controller shifts the bits in hardware**; the R5 only writes the word, waits for
  "done", reads the result: about 5 register accesses per conversion.
- **Linux sets up the pins and power** (device-tree overlay by Joey, `mcspi_power_on.sh`);
  the R5 then programs the controller's registers directly. No Linux driver touches it.
- **Reference clock 48 MHz**, found by measuring the shift time at two dividers (asking for
  1 MHz gave 826 kHz, which exposed the wrong assumption of 50 MHz). Divider → ~1.23 MHz.
- **19-bit trick:** the 24-bit command starts with 5 padding zeros the chip ignores, so we
  send one 19-bit word instead: same result, 21 % fewer clocks.
- **Channel offset:** mic B is converted 17.52 µs (438 ticks) after mic A in every frame.
  The firmware measures it at start-up (fastest of 8 timed batches) and writes it to the
  ring header; the estimator subtracts it. Constant, so it costs no accuracy.
- **ADC limit:** one converter shared by both mics. At 3.3 V the datasheet guarantees 1 MHz
  (at 2.7 V) and 2 MHz (at 5 V); ~1.23 MHz is in between. Above the rating nothing errors,
  readings just get less accurate.

## 5. Making it fast enough: the optimisation steps

Every step measured on the board (clean = 0 late frames):

| Step | Clean rate per mic | What and why |
|---|---|---|
| R5 bit-bangs GPIO | ~4,000 | ~150 register accesses per conversion × 0.7 µs |
| MCU_SPI0 hardware | ~12,000 | ~5 accesses per conversion |
| + instruction cache on | ceiling 15.7 k → 18.6 k | the boot code marked DRAM non-cacheable, so every instruction came from DDR |
| + heartbeat paused while sampling | 12,000 (late ~11/s → 0–2) | a 10 Hz thread's wake-ups were longer than half a frame |
| + **interrupts off** | 16,000 | late frames exactly every 20.0 ms → a 50 Hz interrupt (32–42 µs each) |
| + hot variables in TCM | 20,000 | each variable access was an uncached DRAM round trip |
| + capture stack in TCM | **24,000** | each function call pushed and popped to DRAM |

- **TCM** (tightly coupled memory) is 32 KB of RAM inside the R5, ~1 cycle per access. We
  put the sampling code, its variables and its thread stack there (2.1 KB) with our own
  linker section `.r5fast` at 0x1000, clear of the boot code at 0x0.
- **Data cache stays off.** Turning it on froze the firmware (device registers became
  cacheable, so the timer and mailbox were read stale). With it off, every write to the ring
  goes straight to RAM, which is what Linux needs.
- **Why we stopped at 24 k and run 20 k:** the remaining overhead is ~15 % of a frame, the
  ADC itself caps us around 30 k per mic, and accuracy is now limited by mic spacing, clipping
  and reflections, not the sample rate. 20 k gives timing margin (worst start 9.5 µs of 50).

## 6. Getting samples to Linux: the shared-memory ring

- 1 MB at `0xA1F00000`, reserved from Zephyr by our device-tree overlay; Linux maps it
  uncached through `/dev/mem`.
- Header (rate, channels, tick rate, channel offsets, `writeSeq`, `state`, `lateTicks`,
  `adcErrors`), then per-slot metadata (`seq`, flags, first tick), then the sample slots.
- **Seqlock, writer never waits:** the R5 marks a slot "being written", fills it, then
  publishes its block number, with memory barriers between the steps. The reader copies a
  slot and checks the number before and after; if it changed, the copy is thrown away and
  counted. A slow reader loses whole blocks and is told how many; the R5 never slows down.
- **Bug found by a stress test** (12 readers, 2-slot ring, on the board): a reader could read
  an old `writeSeq`, then `STOPPED`, and miss the last block. Fixed by reading `state` before
  `writeSeq`.

## 7. Turning R5 ticks into wall-clock time (`audio/`, `r5_clock.c`)

The master compares event times across nodes, so each block needs a `CLOCK_REALTIME`
timestamp. Every block carries the R5 timer tick of its first frame. Linux can read the same
MCU_TIMER0 counter, so it repeatedly reads (R5 tick, CLOCK_REALTIME) pairs, fits the rate
and offset, and converts block ticks to wall time. Median error in tests **0.7 µs**. It
detects clock steps (chrony corrections) with a tolerance that grows with time since the
last pair, and falls back to block arrival times if the mapping fails. chrony keeps the
nodes within ~1.4 µs of the master.

## 8. Running our own firmware on the R5

- Linux **remoteproc** loads the ELF into the R5's memory and releases it from reset
  (`/sys/class/remoteproc/remoteproc2`, `79000000.r5f`).
- **Zephyr 4.5.0**: older versions put everything in the 32 KB TCM (OpenAMP sample 44 KB
  too big). 4.5.0 adds a boot "springboard" at 0x0 that jumps to DRAM. We found the two
  upstream commits and checked our ELF against TI's working firmware before loading.
- The **resource table and RPMsg** come from Zephyr's OpenAMP sample (unchanged); it also
  gives a shell on the R5 (`/dev/ttyRPMSG0`), our main debugging window.
- **Zephyr timer-driver bug:** posted register writes made a read-modify-write drop the
  compare-enable bit, so `k_sleep()` never returned. Found from register dumps
  (`TCLR=0x3`), worked around in `timer_fix.c`.
- **Crash recorder** (`fatal.c`): any fault writes PC, LR and fault registers to shared
  memory, read with `r5cap_ctl crash`.

## 9. How we tested it

| Level | What |
|---|---|
| PC unit tests | Portable core with a simulated MCP3208 and a hand-set clock: command encoding (all 4096 values), late-frame flagging to the exact tick, ADC errors, block publishing, 32-bit wrap |
| Ring tests | Real reader against the real writer in threads; mutation tests (each half of the protocol removed must fail); stress mode on the ARM board |
| Board | Rate sweeps (delivered blocks/s vs expected, late count, worst start); per-frame profiling; recordings analysed offline; 0 late frames in every run |
| End to end | Claps and marked-angle recordings through the node's DSP; node runs report `lateTicks=0`, `adcErrors=0`, `blocks_skipped=0` |

Wrong turns worth telling: "shared memory is cached" (the data cache was off; turning it on
broke everything), "bit-banging will take 26 µs" (100 µs), "the per-block yield causes late
frames" (it was a 50 Hz interrupt), "21,000 clean" (18,900 delivered), "put variables in
BTCM" (not reachable from this core; the crash recorder showed the faulting address).

## 10. Limitations and open items

- On the TI 6.1 kernel the R5 **cannot be stopped** (no shutdown handshake in the firmware),
  so reloading needs a reboot; the 7.2 kernel can stop it.
- Interrupts are off while sampling: the R5 does nothing else, and commands wait up to one
  block (6.4 ms).
- The SPI clock is above the 2.7 V guaranteed figure; not yet compared for noise at 1.0 MHz.
- No anti-aliasing filter before the ADC.
- Channel DC levels differ between mics (e.g. ~1,945 vs ~2,391 on Madden's board); the DSP
  removes DC, so it doesn't affect the delay.

## 11. Text for the report

> Direction finding depends on microsecond timing between the two microphones: at 6.5 cm the
> full delay range is ±189 µs and 1 µs is about 0.3°. Our best Linux samplers still had
> unpredictable gaps (up to 41.6 µs with real-time priority, 154 µs on a reserved core), so we
> moved sampling to the SoC's MCU Cortex-R5F core with our own Zephyr 4.5.0 firmware, loaded
> by Linux through remoteproc. A busy-wait loop on a 25 MHz hardware timer starts each frame
> on a fixed schedule with interrupts disabled, and both channels are read back to back
> through the MCU_SPI0 hardware controller. Every frame is checked against the schedule: a
> late frame is counted and its block flagged, never hidden. Moving the hot code's variables
> and stack into tightly coupled memory, enabling only the instruction cache, and disabling
> interrupts raised the clean rate from about 4,000 to 24,000 frames per second; we run at
> 20,000. Blocks of 128 frames reach Linux through a lock-free shared-memory ring (a seqlock
> where the R5 never waits), each tagged with its R5 timer tick, which Linux maps to wall-clock
> time with a median error of 0.7 µs. In every recording and node run, the R5 reported 0 late
> frames and 0 ADC errors.

## 12. Demo

### 60-second spoken version

> "To find a direction, a node measures the time difference between two mics 6.5 cm apart.
> The whole range is about ±190 microseconds, and one microsecond is about a third of a
> degree, so we need to know exactly when every sample was taken. Linux can't promise that:
> our best Linux sampler still had gaps of up to 154 microseconds. So the sampling runs on the
> chip's real-time R5 core, with our own Zephyr firmware. A hardware timer starts each frame
> on a fixed schedule, 20,000 times a second, with interrupts off, and the R5 reads both mics
> through the hardware SPI controller. If a frame is ever late, it's counted and its block is
> flagged, so nothing goes wrong silently. The samples go to Linux through shared memory with
> a lock-free protocol, so the R5 never waits for Linux. To get there we went from 4,000 to
> 24,000 samples per second by moving the hot code's data into the R5's internal memory,
> turning on the instruction cache and turning off interrupts. In every run: zero late frames,
> zero ADC errors."

### Live, on a node (read-only, safe while the node service runs)

```
sudo /opt/acoustic-node/r5cap_ctl status      # rate=20000, irqoff=yes; ring writeSeq climbing, lateTicks=0, adcErrors=0
                                              #   (run it twice: writeSeq grows by ~156 per second)
sudo /opt/acoustic-node/r5cap_ctl diag        # lateEvents=0, maxOvershootUs = worst frame start
cat /sys/class/remoteproc/remoteproc2/state   # "running": Linux sees the R5 as a remote processor
sudo journalctl -u acoustic-node -n 20        # node summary every 10 s: blocks, windows, directions
```
Don't run `r5cap_ctl start/stop` or `r5_start.sh` during the triangle demo: restarting
capture interrupts the node.

Optional, from a PC on the USB network: `sudo ./r5cap_stream` on the board and
`python3 tools/live_spectrum.py` on the PC show the mics live (clap and watch both channels).

### Likely questions

| Question | Answer |
|---|---|
| Why not a real-time Linux kernel? | Better, but still not a guarantee on a multi-core SoC with shared buses; a dedicated core with interrupts off is deterministic by construction, and we can prove it with the late counter. |
| Why busy-wait instead of a timer interrupt? | Interrupt entry adds latency and jitter; polling the counter starts each frame within a few hundred ns. The R5 has nothing else to do. |
| What if a frame is late anyway? | It's counted, timestamped in the diagnostics page, and its block is flagged; the DSP can skip it. In practice: 0. |
| How do the R5 and Linux share data safely? | A seqlock ring in uncached shared memory with memory barriers; the reader checks a sequence number before and after copying. |
| Why is the data cache off? | The two cores' caches aren't coherent, and turning it on made device registers cacheable and froze the firmware. TCM gives the speed instead. |
| Why 20 k and not 24 k? | Timing margin and ADC accuracy; accuracy is now limited by spacing, clipping and reflections, not the rate. |
| How do you know the channel offset? | The firmware measures it at start-up (17.52 µs) and publishes it; the estimator subtracts it. A 10 µs error there would cost ~3.5°. |
| How do you know it works? | PC tests with a simulated ADC and clock, mutation and stress tests on the ring, rate sweeps on the board, and 0 late / 0 ADC errors in every recording. |
| What would you do next? | A shutdown handshake (reload without reboot), compare noise at 1.0 vs 1.23 MHz, an anti-aliasing filter, a third mic. |

## Glossary

| Term | Meaning |
|---|---|
| Frame | One sample of every mic (here: ch0 then ch1) |
| Block | 128 frames, published together (6.4 ms at 20 k) |
| Late frame | A frame that started more than the threshold after its scheduled time, or a skipped slot |
| Skew / channel offset | Time between the ch0 and ch1 conversions in a frame (17.52 µs) |
| TCM | Tightly coupled memory: fast RAM inside the R5 |
| remoteproc | Linux framework that loads and starts firmware on other cores |
| RPMsg / OpenAMP | Messaging between Linux and the R5 (we use it for the debug shell) |
| McSPI | The SoC's hardware SPI controller (MCU_SPI0) |
| Seqlock | Lock-free protocol: writer bumps a sequence number, reader checks it before and after |
