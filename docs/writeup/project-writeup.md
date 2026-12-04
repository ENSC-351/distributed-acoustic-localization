# Distributed Acoustic Localization — Project Write-up

ENSC 351, Fall 2026. Team: Madden, Joey, Tyler, Jack, Zur.
Repository: `ENSC-351/distributed-acoustic-localization` (branch `main`).

> **Before submitting:** replace every `[TODO …]` (photos, screenshot, triangle result), check
> the author column, then delete this note.

## 1. System explanation

**What it does.** Three or four BeagleY-AI sensor nodes sit at the corners of a triangle. When
something makes a sharp sound inside it (a clap, a tap, a dropped marble), every node estimates
the *direction* the sound came from, sends it over Ethernet to a master board, and the master
intersects the directions to locate the sound. A web page shows the nodes, their bearing
lines and the located impact live.

![System diagram](system-diagram.svg)

`[TODO photo: one sensor node (BeagleY-AI, MCP3208, two microphones)]`
`[TODO photo: the triangle of nodes on the table]`
`[TODO screenshot: web GUI with bearing lines and a located sound]`

**How it does it.**

1. **Sampling on the real-time core.** Each node has two microphones 6.5 cm apart on an
   MCP3208 ADC. A direction estimate depends on microsecond timing between the two channels
   (at 6.5 cm the whole delay range is ±189 µs, and 1 µs ≈ 0.3°), which Linux cannot
   guarantee: our best Linux sampler, on a reserved CPU core, still had gaps of up to 154 µs.
   So sampling runs on the SoC's MCU Cortex-R5F core, under our own Zephyr RTOS firmware: a
   hardware timer starts every frame (20,000 frames/s per mic), interrupts are off while
   sampling, hot code and data run from tightly coupled memory, and both channels are read
   back to back over the hardware SPI controller. Linux loads the firmware with remoteproc
   and reads the samples from a lock-free shared-memory ring (a seqlock: the R5 never waits
   for Linux). Every block carries its R5 timer tick; Linux reads the same timer to convert
   ticks to wall-clock time.
2. **Detecting and estimating on Linux.** The node program filters both channels (500 Hz
   high-pass), detects an impact when the combined energy rises far above the measured noise
   floor, cuts a 7 ms window, and cross-correlates the two channels. The correlation peak
   (refined between samples by parabolic interpolation), minus the known 17.5 µs between the
   two ADC conversions, gives the time difference of arrival, and `θ = asin(c·τ/d)` the
   bearing. Windows that cannot be a real direction (weak peak, delay outside the physical
   range) are refused rather than sent.
3. **Networking and fusion.** Each direction goes to the master as a binary EVENT over TCP,
   with heartbeats that report whether the node's DSP is alive. chrony keeps every node's
   clock within about 1.4 µs of the master. The master accepts all nodes on one thread,
   buffers events, groups the reports of one sound (150 ms window) and finds the point
   closest to all bearing lines (least squares). A Node.js relay pushes the result to the web
   page.
4. **Deployment.** A systemd service on each node loads the R5 firmware, waits for clock sync
   and starts the node at boot; the node layout is read from a file on the master.

**Measured results.** R5 sampling: 20,000 frames/s with **0 late frames and 0 ADC errors in
every run**, including with Linux loading memory on three cores. The C detector reproduces
the team's Python reference exactly on all of its test recordings. Synthetic three-node
simulation: bearings within about 1°, positions within 1.5 cm. Real claps at marked angles on
one node: mean error **11.6°** after calibrating the effective mic spacing.
`[TODO: triangle result, e.g. "N claps inside the triangle located within X cm"]`

**What is not working well, and what we did about it.**

| Problem | What we found / did |
|---|---|
| Accuracy is modest (about 12° per node) | Measured with a guided test at marked angles. The mics act as if 4.6 cm apart, not 6.5 cm, and loud claps clip the amplifiers. We calibrate the spacing per node; wider spacing (about 6× better at 27 cm) and finer peak interpolation are the next steps. |
| Taps on the table the node sits on give distorted directions | Recordings showed the vibration travelling through the table reaches both mics almost at once (delays compressed, not a sine of the angle). Sounds in the air work properly; nodes must not sit on the struck surface. |
| One node (Joey's) refuses about half its sounds | Raw recordings showed its second channel carries no audio (flat, two-level jumps): a hardware fault in that microphone channel, being fixed. The software correctly refuses those windows. |
| The Linux-only sampler had gaps | The reason the sampler was moved to the R5 core (see above). |
| The R5 cannot be stopped on one kernel version | On the TI 6.1 image the firmware has no shutdown handshake, so reloading needs a reboot; the 7.2 kernel can stop and restart it. |
| Confidence is not meaningful at 6.5 cm | With only ±4 possible lags it is nearly always 1.0; fusion therefore weights all lines almost equally. |
| Two microphones cannot tell front from back | Every event is flagged as mirrored; the triangle layout (all nodes facing the centre) resolves it. |

**Impact on society.** Locating sounds helps with safety and monitoring (finding where a
gunshot, a fall or breaking glass happened; wildlife and machine monitoring). The same system
can also be used for surveillance: it listens continuously, and our nodes send audio-derived
data unencrypted on the local network. A real product would need encryption, should keep only
events rather than audio, and should be clearly disclosed to the people in the space.

## 2. Feature table

H = host (laptop/VM), T = target (BeagleY-AI), O = other (explained in notes).
Completeness: 5 = done and well tested … 1 = research only.

| Description | H/T | Comp | Code | Author(s) | Notes |
|---|---|---|---|---|---|
| Real-time sampler on the MCU R5F core (timer-paced, interrupts off, TCM) | T (R5F) | 4.5 | C (Zephyr), linker script | Madden, Joey | Our Zephyr 4.5.0 firmware, cross-compiled for Cortex-R5F; the RPMsg part is Zephyr's OpenAMP resource-table sample (unchanged), the capture code is ours. 20 kHz, 0 late frames in every run. Cannot be stopped without a reboot on the TI 6.1 kernel. Includes a fix for a timer posted-write bug and a crash recorder. |
| Lock-free shared-memory ring R5 → Linux (seqlock) + Linux reader | T | 5 | C | Madden | Stress tests (12 readers on 4 cores) found and fixed a real end-of-capture race. Unit tests on host and board. |
| Hardware SPI on MCU_SPI0 (device tree overlay, power-on script) | T | 5 | DTS, shell | Joey | Moves the ADC from the course's bit-banged SPI to the McSPI controller the R5 drives. |
| MCP3208 ADC HAL (spidev) | T | 5 | C | Joey | Used by the Linux sampler and the mic test tools. |
| AudioCapture library: Linux reserved-core sampler + R5 backend | T | 4.5 | C | Joey (Linux sampler), Madden (R5 backend, clock mapping) | Same API for both; R5 ticks → CLOCK_REALTIME (median 0.7 µs in tests). The Linux sampler is the fallback but has small gaps. |
| Impact detector, Python reference (energy trigger, windows) | H | 5 | Python | Tyler | numpy; with unit tests and synthetic test set. |
| Impact detector, streaming C port on the node | T | 4.5 | C | Madden | Identical triggers and windows to the Python reference on all its recordings; tuned on our real clap recordings (threshold, holdoff, window). |
| TDOA / direction estimator (cross-correlation, GCC-PHAT, refusals) | T | 4 | C | Madden | Parabolic sub-sample peak. Works; about 12° mean error per node on real claps. Confidence not useful at 6.5 cm. |
| Node DSP link: capture → detector → estimator → event queue | T | 4.5 | C | Madden | Settings via environment variables; replay mode for testing without hardware. |
| Wire protocol + common library (framing, timing, shutdown) | T | 5 | C | Jack | Binary HELLO / EVENT / HEARTBEAT / BYE with version check. |
| Node networking (connect, reconnect, heartbeats, events) | T | 5 | C | Jack | Never blocks the DSP; reports DSP alive/dead. |
| Master networking (all nodes on one thread, stale and duplicate connections) | T | 5 | C | Zur, Jack | Replaces a node's old connection on a duplicate HELLO. |
| Master EventBuffer + localizer thread | T | 4.5 | C | Zur | Thread-safe ring with timed wait (CLOCK_MONOTONIC); drops the oldest when full. |
| Fusion and triangulation (group reports, least-squares intersection) | T | 4 | C | Madden, Tyler | New code; node layout from a file (Tyler). Groups reports by arrival time at the master. `[TODO: rate after the triangle test]` |
| Web GUI (map, bearing lines, located sound, history, Live/Demo) | T + O | 4.5 | JS 73 %, CSS 21 %, HTML 6 % | Madden, Tyler | Node.js + socket.io relay on the master (T), page in a browser (O). UDP command server and page structure from our Assignment 3; redesigned by Tyler (dark map, history, Live/Demo). |
| Node boot service, static build, deployment docs | T | 4.5 | systemd, shell | Jack | Loads the R5, waits for chrony sync, starts the node; static build for older Debian images. |
| Time synchronisation (chrony, master as server) | T | 5 | config, shell | Jack | Nodes within about 1.4 µs of the master. |
| Mic test and recording tools (live level meter, live spectrum, recorders) | T + H | 4.5 | C 65 %, Python 27 %, shell 8 % | Joey, Madden | `audio_meter`, `r5cap_stream` + matplotlib plot, guided clap / marked-angle recorders, channel check. |
| Test and analysis tools (host unit tests, replay, 3-node simulation, angle analysis) | H | 5 | C 83 %, Python 15 %, shell 2 % | Madden | About 9,000 host test checks; synthetic and real recordings in `data/recordings/`. |
| Detector robustness: per-channel normalisation, rolling noise floor, band-pass | T | 3 | C | Madden | Implemented and unit tested (`1d843eb`), then reverted; not used in the demo (no measurable gain on our recordings, and it amplified a faulty channel on one node). |

`[TODO: check every author entry with the team]`

## 3. Extra hardware and software used

**Hardware.**
- MCP3208 12-bit, 8-channel SPI ADC, one per node.
- Two electret microphone modules per node `[TODO: model / amplifier]`, 6.5 cm apart.
- 4–5 BeagleY-AI boards (3–4 nodes and a master), an Ethernet switch and cables.

**Software and libraries.**
- **Zephyr RTOS 4.5.0** and the **Zephyr SDK 1.0.1** toolchain: the firmware is cross-compiled
  for the Cortex-R5F. We had to move to 4.5.0 because earlier versions lacked this board's
  memory layout (we found the two needed upstream commits).
- **OpenAMP / RPMsg** (in Zephyr) and the Linux **remoteproc** driver, to load and talk to the R5.
- **Device tree overlay** for the MCU_SPI0 pins (no kernel module was written; the kernel's own
  McSPI, remoteproc and RPMsg drivers are used).
- **chrony** for clock synchronisation between boards.
- **Node.js** with **socket.io** 2.5 for the web relay.
- **numpy** and **matplotlib** (host-side analysis and live spectrum plot; numpy also
  installed on a board offline from Debian packages).
- **CMake** with an aarch64 cross-compile toolchain file; **systemd** for the node service.

**Beyond the course.** Programming the second, real-time processor (its own RTOS, memory
map, MPU and caches); lock-free cross-core shared memory with barriers; hardware SPI from
bare registers; signal processing (cross-correlation, sub-sample interpolation, filtering);
microsecond clock mapping between processors; time sync across boards; and a measurement
workflow (marked-angle recordings, offline replay) to tune the system on real data.
