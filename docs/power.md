# Power and consumption estimates

Moved out of PROGRESS.md. All numbers are estimates; add measured values next to them once measured.

## Dynamic frequency scaling (DFS) details (phase 3, deferred)

- [ ] **Dynamic frequency scaling (DFS)**: ESP-IDF power management, downclock when idle and raise automatically when Wi-Fi is on; off by default, enabled by a YAML option. Expected (estimate) about 15 mA → 9–11 mA (40 MHz).
  - Deferred (2026-12-07, user decision): the estimated benefit is low, so it is not scheduled. If done, put it in the shared `ltc_device` so both firmwares benefit; the native build is easier to control (no ESPHome component holding power locks, adjustable tick), and after it is done, measure current on each and compare.
  - Change the RMT clock source to XTAL (the APB source holds a power management lock, so the CPU cannot downclock); 40 MHz ÷ 4 keeps the 10 MHz resolution.
  - Compare `min_freq_mhz` 40 / 20 / 10 MHz (the C3 allows integer division of XTAL; the temperature sensor uses XTAL / RC and is unaffected).
  - To measure: extra jitter on the frame-end ISR timestamp (interrupt latency while switching frequency is up to about 40 µs); whether other ESPHome components hold the lock.
  - Do together: put the per-frame path (RMT ISR, frame encoding) in IRAM; enable the temperature sensor only while reading; evaluate lowering the FreeRTOS tick (1000 Hz).
  - Turn off peripheral clocks that are enabled unnecessarily (datasheet: at 80 MHz idle, 13 mA with all off, 18 mA with all on).

## Estimated numbers (pending measurement; add the measured value next to each once measured)

| Item | Estimate | Basis |
|---|---|---|
| 80 MHz low-power average current | about 15 mA free-running; about 16 mA with sync windows and overhead; about 20 mA with a steady LED | C3 datasheet 80 MHz idle 13–18 mA; LED is a calculated value |
| 40 MHz (DFS) | about 9–11 mA | Estimate (not in the datasheet) |
| DFS 10–20 MHz + peripheral clocks + IRAM | about 6–8 mA | Multi-layer estimate |
| Sync window (3 s / 10 min) | about 0.4 mA average | Wi-Fi receive about 80 mA |
| Hybrid online for 30 min at boot | a dozen or so mAh each time | Estimate |
| line output divider | about 0.3 mA; mic negligible | 4.7k + 1k |
| Residual drift vs longest sync interval (7.5 ms budget per node) | 1 ppm ≈ 2 h, 0.5 ppm ≈ 4 h, 0.2 ppm ≈ 10 h, 0.087 ppm ≈ 24 h | 1 ppm ≈ 86 ms per day |
| Reference: Tentacle Sync E mkII / mkI | about 8 / 11 mA | 400 mAh, 50 / 35 h |
