# Accuracy: principles, error sources and simulation

## Time domains

- **local**: each chip's own `esp_timer` (µs), driven by the 40 MHz crystal on the module. The RMT uses the same crystal, so correcting the local ppm is the same as correcting the LTC output speed.
- **net**: the shared reference clock.
  - AP mode: the phone hotspot's TSF (8-byte timestamp in the beacon, filled in by the phone's Wi-Fi hardware at the moment of transmission).
  - espnow mode: the base's `esp_timer`.

All nodes align only to net, so how accurate the reference clock itself is does not affect how well the nodes agree with each other.

## Sync flow (`SyncClock`)

1. **Sync window**: the radio is on and collects `(local receive time, net time)` sample pairs at 10 Hz.
2. **First window (≥ 8 s)**: a robust linear regression (3×MAD outlier rejection) gives the initial ppm.
3. **Early window end**: a window does not always run for its maximum length. A normal window ends after 12 samples and at least 1.5 s (long enough to hear one of the once-per-second settings broadcasts). A window that has to measure the frequency itself (no anchor and no temperature model yet, for example the first window after boot) ends after 20 samples spanning 8.5 s. This saves radio time and shortens the first lock.
4. **Every window**: using the current ppm, take the median of the samples to get the offset at the window midpoint, which gives one anchor.
5. **Between anchors**: `ppm = (Δnet / Δlocal − 1)`. With a 10 minute interval and a 20 µs anchor error, the ppm error is about 0.03 ppm.
6. **Temperature model**: the average temperature of each anchor interval is stored in `TempRateModel` together with the ppm. With at least 3 points and a temperature range ≥ 2 °C it fits a line; with at least 6 points and a range ≥ 8 °C it fits a parabola; otherwise it only updates the offset and keeps the existing slope.
7. **Free-run**: every 5 seconds it reads the temperature, re-anchors at that moment and switches to the ppm for that temperature, keeping the phase continuous.
8. A deviation > 50 ms (AP restart, base change) is treated as a jump: the anchor is rebuilt and the next window measures the ppm again. On the AP timeline the step is an AP restart: the group's origin moves by it so the timecode continues (#11, `OriginEpoch`).

### v0.3.0 temperature model changes

- **No extrapolation**: beyond ±2 °C outside the learned temperature range, the ppm is held at the edge value (clamped) instead of following the curve, so the curve cannot drift wildly at temperatures it never learned.
- **Intervals with fast temperature change are not used**: if the smoothed chip temperature changes by more than 3 °C within one anchor interval, the interval is skipped and does not update the model (the temperature is still changing, so the average temperature does not match the average ppm).
- **Storage format v2**: the model in flash also stores the learned temperature range; saves in the old format are ignored and learned again.

## Output (`Engine` + `PhaseController`)

- The RMT queues 5 frames at a time. At the end of each frame the ISR takes a timestamp, converts it to net and compares it with the ideal frame start.
- The controller first adds the "queued but not yet played correction" to the error (Smith predictor), then applies a PI correction; each frame length changes by at most ±2 %.
- When the error exceeds half a frame, it changes the frame number directly (startup, reference change) and corrects the remainder slowly.
- Lock decision: the phase error must stay < 0.5 ms for 60 consecutive frames to count as locked (LED on); an error > 2 ms or an invalid clock drops the lock.
- Fractional ticks accumulate across frames, so there is no rounding error over long runs.

## Error budget

| Source | Size (estimate) | How it is handled |
|---|---|---|
| Software timestamp jitter when receiving the beacon | tens to hundreds of µs, occasionally several ms | median, MAD rejection, long baseline |
| Receive-complete time difference caused by different beacon lengths | a few µs to tens of µs (depends on beacon length and rate) | the same for all nodes with the same phone, so it cancels out |
| Restart gap between RMT transactions | about 10 µs | absorbed by the PI integral term |
| Crystal factory tolerance | ±10–40 ppm | calibrated out |
| Crystal temperature coefficient | about 0.1–0.5 ppm per °C (depends on the cut) | periodic sync or the temperature model |
| Crystal aging | about 1–3 ppm per year | recalibrate the offset at every boot of the day |
| Constant delay from different boards / wiring | a few µs to tens of µs | `output_offset_us` |

## 24-hour simulation (`test/test_sim.cpp`)

**Assumptions (not measured values):**

- node crystal: `ppm(T) = 17 − 0.15 (T−25) + 1.1e-4 (T−25)³` (AT-cut-like curve)
- the crystal temperature follows the ambient with a 5 minute time constant; ambient goes 20 → 30 → 20 °C, plus small ±1 °C fluctuations
- temperature sensor: a fixed offset of 3 °C above the crystal (already corrected), 0.3 °C noise, 0.25 °C resolution
- beacon: every 100 ms; transmitter CSMA delay 0–500 µs; transmit / receive callback delay is exponentially distributed (mean 40 / 50 µs), with a 3 % chance of an extra 1–5 ms; 5 % packet loss
- RMT: gap between transactions 8–12 µs, ISR timestamp jitter 0–6 µs

(This is the worse case of espnow mode; in AP mode the timestamp is filled in by hardware, so the transmitter jitter does not exist.)

**Results:**

| Scenario | Max \|error\| within 24 h |
|---|---|
| A: sync every 10 minutes, temperature compensation, 10 °C swing | 0.14 ms |
| B1: calibrate once, no temperature compensation, 10 °C swing | 60.3 ms |
| B2: calibrate once, temperature compensation (using the curve learned in A) | 3.9 ms |
| B3: calibrate once, no temperature compensation, constant 25 °C | 0.3 ms |

15 ms per day is 0.17 ppm, which is TCXO class. The simulation shows that either "periodic sync" or "a temperature curve learned in advance" can reach this, but the simulation does not include:

- the real TSF behavior of a phone SoftAP
- non-linearity and self-heating of the temperature sensor (the temperature is not sampled during a sync window)
- crystal temperature hysteresis and supply voltage changes
- the real receive delay distribution in promiscuous mode

So measure your own combination with the method in [verify.md](verify.md).

## Test baselines (main-line LTC, provisional)

These are reference thresholds for testing, not formal acceptance; the values are adjusted at run time to match the actual situation. They are **checked together with** the AR baselines of the audio reference track, but each uses an equivalent conversion and the same numbers are not forced on both: the LTC metric is a 24 h accumulation while a hardware test records only a few hours, so it is converted into the equivalent thresholds that the same recording can check.

**Conversion** (1 ppm ≈ 86.4 ms per day; in the worst case the two units drift in opposite directions, so each gets half)

| Metric | 24 h | Converted to a 4 h recording | Converted to speed |
|---|---|---|---|
| Between two units | ≤ 15 ms | calibrate once (`resync_interval: 0s`): ≤ 2.5 ms and linear | the two relative to each other ≤ 0.17 ppm |
| Each unit | ≤ 7.5 ms | ≤ 1.25 ms | residual ≤ 0.087 ppm |
| Periodic sync (default 10 min) | does not accumulate | peak-to-peak ≤ 15 ms (expected within 1 ms), and no trend | — |

| ID | Item | Pass condition (provisional) | Functional test |
|---|---|---|---|
| LT-1 | LTC correctness | decodes correctly at every fps; decodable frames during the recording ≥ 99.9 %, no timecode jump | 1, 3 |
| LT-2 | Lock time | boot to lock ≤ 30 s (AP already on) | 2 |
| LT-3 | Multi-unit sync (periodic sync) | 4 h recording peak-to-peak ≤ 15 ms with no trend | 3 |
| LT-4 | Multi-unit sync (calibrate once) | 4 h recording ≤ 2.5 ms and linear; extrapolated to 24 h ≤ 15 ms | 3 (separate recording) |
| LT-5 | Flash write does not interrupt | offset jump around the "Saved temperature model" time ≤ 1 ms, no dropped frames | 3 |
| LT-6 | Hybrid switching | online ↔ low power ↔ plug in USB to go online: LTC is not interrupted, no timecode jump | 4 |
| LT-7 | Settings sync | a node in low power applies the new settings within one sync interval; they are kept after power off and on | 5 |
| LT-8 | OTA | update succeeds, locks normally after reboot | 6 |
| LT-9 | AP restart | locks again within one sync interval; afterwards the units still meet LT-3 with each other and the timecode continues (#11) | 3 (extra) |
| LT-10 | Output level (unified measurement) | mic about 15 mV p-p, line about 0.6 V p-p (±3 dB) | 7 |
| LT-11 | Microphone passthrough (unified measurement) | R track noise floor differs by ≤ 1 dB between node off / free-run / syncing | 8 |
| LT-12 | Power consumption (unified measurement) | low-power mode with the steady LED ≤ 20 mA (record the measured value) | phase 2 |

**Checked together**: the same 4 h recording can check LT-3, LT-5 and AR-2 – AR-5 (LTC on the L track, reference audio on the R track); in the unified measurement round, LT-10 – LT-12 and AR-11 – AR-12 also use the same recording setup.
