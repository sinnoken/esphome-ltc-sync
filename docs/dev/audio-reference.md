# Audio Reference Track Mode (Planned)

A node gets one more use: the sender broadcasts program audio / director talkback over ESP-NOW (two tracks in one send), and the camera records a mix of the two tracks on the R channel as a **reference track** (L stays LTC as before). A recorder that has a timecode input can instead record L / R as one track each. Audio quality is not the point; it only needs to be clearly audible and identical on every camera.

> Status: step 1 (host-side audio core) and step 2 (firmware: the base sends a test signal, the receiver decodes SBC and outputs PDM) are implemented but not yet verified on hardware; step 3 (analog) is not done. See "Implementation Status" at the end. Most numbers in the design sections below are estimates.

## Principles

- **One product, the same XIAO ESP32C3, no added module**: no external DAC, no chip change. Audio goes out on the C3's built-in I2S PDM output, through a resistor-capacitor filter, to the R channel.
- **LTC first**: audio mode must not affect LTC timing or accuracy (the 15 ms / 24 h targets stay).
- **The user chooses**: audio mode needs the radio always on, which raises power use a lot (estimated 80 mA or more); with it off, the node stays in the normal low-power LTC mode. The default is the node's own larger battery (see "Power and Grounding" below).

## Two Modes

| | LTC mode (current) | Audio reference track mode |
|---|---|---|
| Time source | AP beacon, ESP-NOW base, or a connected AP (`source: ap` / `espnow` / `wifi`), synced periodically | The audio packets themselves, synced continuously |
| L channel | LTC | LTC (unchanged) |
| L / R | L = LTC, R = microphone pass-through | See "Output Mode per Node" below: in mode 1 the R channel can carry the two-track mix on top; in mode 2 L / R = the two broadcast tracks |
| Radio | On only in the sync window (hybrid: while online, and always on with `power_mode: always_online`) | Always on |
| Sender | Not needed (phone hotspot) | ESP-NOW base with an audio input |

## How Time Is Aligned

- **The sender is the ESP-NOW base**: it already broadcasts the time, and now the same packet also carries audio. The common time follows the base's clock; each packet is stamped with the common time of its first sample.
- **The receiver keeps using `SyncClock`**: it pairs the Wi-Fi hardware receive timestamp (`rx_ctrl.timestamp`) with the time in the packet as a sample; the base sends the real transmit time in a second stage, which avoids queueing jitter. Audio arrives every 10–20 ms, which is continuous sync with many more samples than AP mode.
- **LTC stays on the real common time** and is not delayed with the audio.
- **Audio is played out a fixed D later** (for example 40–60 ms, covering the chosen codec's frame length, jitter, and redundancy). All receivers use the same D, so the reference track is identical on every camera. It is late by D relative to LTC, which is a known constant; in post, shift the whole track earlier by D if needed (the reference track is only for comparison and does not affect aligning the main recording by LTC). A4 measurements suggest D of about 60–80 ms if redundancy is offset by 2–3 packets.

## Speed Correction (Without Extra Hardware)

The C3 has no APLL, so the I2S clock cannot be trimmed at the ppm level. The rate difference is therefore corrected before output with **software fine resampling**:

- `SyncClock` gives the speed ratio between local time and common time, and the resampler interpolates by that ratio (the difference is only tens of ppm, so linear interpolation is enough).
- The phase error (the sample that should be playing versus the one actually playing) uses the same PI controller as the main line, converging slowly with very small speed changes.
- This is still "the time model decides, the output layer only converts", the same layering as the main line.

## Suggested Defaults (Provisional, 2026-12-06)

Chosen from the functional test A1–A4 measurements (`local/test-results/2026-12-06.md` (local only, not in the repo)); use these as the starting point for implementation:

| Item | Default | Basis |
|---|---|---|
| Codec | SBC, 48 kHz, dual channel (the two tracks independent), bitpool 20, 8 subbands, 16 blocks | C3 encode and decode about 10% each (A1); timing detail error about ±1 µs (A2) |
| Tracks | Two tracks (276 kbps); the base may choose one track (about 144 kbps, estimated) | When the node's L channel outputs LTC, only the R channel carries audio; each node picks track 1 or 2 |
| Packing | 7 frames per packet (18.7 ms), 644 B | ESP-NOW v2 limit 1470 B |
| Protection | Redundancy: each packet carries the previous 1 packet (1,320 B) | Random 5% loss goes to about 0.2%, a continuous 20 ms loss to about 1% (A3, A4); including packets further back gives little benefit and only adds delay |
| PHY rate | 11M | Airtime about 13% (1M with protection needs 70–80%, A3) |
| Delay D | About 50 ms (one packet 19 ms + redundancy 19 ms + jitter and processing margin) | One D for all nodes; the reference track is always D later than real time; LTC is not delayed |
| Sync | Two-stage timestamp + hardware receive time | About 5 µs under all loads (R5, A3, A4) |
| Frames that cannot be recovered | **Must be concealed, never muted** (silence sounds unnatural); candidates: repeat the previous frame with a crossfade, or smoothing (fade out then fade in) | Espressif's standard SBC decoder has no packet loss concealment, so we write our own |

Analog-to-analog delay (estimated, not measured separately; SBC, 7 frames per packet, redundancy wait not included):

| Stage | Time | Source |
|---|---|---|
| ADC module digital filter | About 0.5 ms | Datasheet |
| I2S input buffer (DMA) | About 2–5 ms | Depends on buffer settings |
| Filling one packet (7 frames) | 18.7 ms | Design value |
| SBC encoder delay (73 samples) + encoding | About 2 ms | Measured (A1, A2) |
| Over the air (11M, including queueing) | About 2–4 ms on average, up to 30 ms occasionally | Measured (R5, send to callback) |
| Decode | About 0.6 ms | Measured (A1, largest single frame) |
| Output buffer + RC filter | About 2–5 ms | Depends on buffer settings |
| Total | About 28–35 ms | |

- The largest part is filling one packet; with 2 frames per packet it drops to about 15 ms, but the packet count is 3.5 times higher and the estimated airtime rises to 20–25%.
- Delay D (about 50 ms) = the table above + one more packet of redundancy wait (18.7 ms) + jitter margin; the occasional 30 ms transmission tail eats into the margin, so the implementation must count packets that arrive after D.
- Opus with 20 ms frames and about 6.5 ms of lookahead gives about 35–40 ms analog to analog.

Fallback: when the 2.4 GHz band at the venue is crowded and airtime must be as low as possible, use Opus 96 kbps, 20 ms, with the same previous-1-packet redundancy (about 8% at 11M, with built-in packet loss concealment; node decode about 25%, timing detail about ±7 µs).

## Codecs (Candidates, Compare During Implementation)

The sender sends **two tracks** at once (for example director talkback + program audio) in one packet, one stream. The content may often be music, so the need is low overhead, low delay, and acceptable music quality. The current preference is **SBC**; the others are kept for comparison:

| Codec | Bitrate (two tracks) | Encoding delay | S3 decode load (official library) | Source | Role |
|---|---|---|---|---|---|
| **SBC** (required by A2DP) | About 200–350 kbps, adjustable | A few ms | 8.14%, 0.21 KB | Espressif `esp_audio_codec`, built-in PLC | Current first choice |
| aptX (subband + ADPCM) | About 350–384 kbps, fixed | About 2 ms | Very light (estimated) | Open source LGPL (libfreeaptx / FFmpeg), needs porting; cannot be called aptX | Fallback: when lower delay is needed |
| LC3 (LE Audio) | About half of SBC | 7.5 / 10 ms per frame | 17.5%, 1.36 KB | Official library, built-in PLC | Quality upgrade |
| Opus | 32–96 kbps | Frame length + lookahead | 5.86%, 26.6 KB (sine-wave test; real music is heavier) | Official library or ESPHome `micro-opus` | When bandwidth is tight |
| IMA-ADPCM | About 128 kbps at 16 kHz | Almost 0 | 2.43%, 0.11 KB | Write our own or use the official library | Last resort |
| 16-bit PCM | About 512 kbps at 16 kHz | 0 | 0 | No codec | When bandwidth allows and simplest is wanted |

- The numbers come from the `esp_audio_codec` table on the ESP32-S3 (all tested with sine waves except MP3 / FLAC); the C3 must be measured ourselves, see "C3 Measurements" below.
- The two tracks are **two independent programs**, not a stereo sound field: SBC uses dual channel mode (not joint stereo), and Opus uses multistream or turns joint stereo off.
- Higher-bitrate options (high-quality SBC, aptX, PCM) need ESP-NOW v2 (ESP-IDF 5.4 and later, up to 1470 bytes) with the rate set to 6 Mbps; the redundancy of the previous frame also counts toward the packet size.
- **Compare with "interference to others" as one of the main criteria**: ESP-NOW occupies one channel about 20 MHz wide (the 2.4 GHz band has only about 83 MHz and three non-overlapping channels 1 / 6 / 11), and the width cannot be reduced. What can be adjusted is the **airtime share** (bitrate, PHY rate, per-packet overhead) and the **transmit power** (lower it when the base is near the cameras). Venues often have 2.4 GHz wireless microphones, and crowding out the main recording is worse than the reference track breaking up.
- AAC has long delay (about 21 ms per frame) and large memory; aptX Adaptive / LL, LDAC, and LHDC are proprietary; none of them are considered.

### C3 Measurements (2026-12-06)

XIAO ESP32C3, 160 MHz, Wi-Fi off, 2 channels; CPU is the share of real time spent. The full table and conditions are in local/test-results/2026-12-06.md A1 (local record 2026-12-06, not in the repo).

| Codec | Setting | Encode CPU | Decode CPU | Memory | Conclusion |
|---|---|---|---|---|---|
| SBC | 48k, bitpool 12–32, 2.7 ms frame | 8–10% | 8.5–10% | 4 KB | Easy |
| IMA-ADPCM | 16–48k | 1.8–5.3% | 1.4–4.2% | 0.2 KB | Easy |
| Opus | 48k, 20 ms, 32–96 kbps | 36–42% | 24–26% | 56 KB | Feasible; 10 ms frames cost about 1.4 times more |
| LC3 | 48k / 32k, 10 ms / 7.5 ms | 133–182% | 41–77% | 24–34 KB | **Not usable on the C3** (encoding is slower than real time) |

- LC3 is dropped on the C3 (probably because there is no floating-point unit); the remaining candidates are SBC, Opus, and ADPCM (PCM depending on bandwidth).
- Espressif's SBC decoder has PLC only for mSBC (16 kHz mono); the standard SBC used for two-channel music has none, so packet loss must be concealed ourselves, or handled with redundancy / resending.
- Waveform SNR can only compare settings of the same codec; a low SNR for Opus or LC3 does not mean it sounds bad; subjective quality is not tested, and fidelity is judged by the LTC timing detail in A2.
- The above was measured with Wi-Fi off; the load with Wi-Fi receive on has not been measured yet.

### Timing Detail (2026-12-06, A2)

The project's own 25 fps LTC square wave is placed on the L channel and passed through the codec, and the time of each edge is compared (a stress test, not the product path: in audio mode LTC is generated locally by the RMT and does not go through the codec). Details are in local/test-results/2026-12-06.md A2 (local record 2026-12-06, not in the repo).

- SBC from bitpool 20 (48 kHz two channels, 276 kbps) has an edge error of about ±1 µs, nearly transparent; bitpool 12 adds about 8 µs of spread.
- Opus needs about 96 kbps (48 kHz, 20 ms) to be clean (1 extra edge in 3 seconds); 64 kbps has a few, and 32 kbps breaks down. Low-bitrate perceptual codecs do not preserve sharp transients.
- ADPCM keeps all edges (at the ±10 µs level).
- Any packet loss ruins the timing detail of that frame, with or without PLC; a complete reference track needs redundancy or resending, and PLC is only for how it sounds.
- All edge errors are far below the 15 ms budget; this item tests transient fidelity, not sync.

### Decode Load (the Main Limit on the Spec)

Taking Opus as the example (one of the heaviest candidates); all public data is for the ESP32-S3 (240 MHz, dual core, with floating-point and DSP instructions), and the C3 (160 MHz single-core RISC-V, fixed-point only) must be measured ourselves:

| Source | Platform | Content | Data |
|---|---|---|---|
| Espressif `esp_audio_codec` | ESP32-S3 | Opus decode, 48 kHz stereo | Memory 26.6 KB, CPU 5.86% |
| ESPHome `micro-opus` benchmark | ESP32-S3, floating point + DSP | CELT (music) 30 s clip | About 4.9 s to decode on one core (about 16% of real time) |
| Same | ESP32-S3 | CELT / SILK decode | About 8% / about 2% CPU |

- Rough estimate (not measured): the clock is 1/3 lower and there is no DSP or floating point, so 48 kHz stereo CELT on the C3 is about 2–3 times the S3 number, about 10–50% (depending on the library).
- Audio mode already uses more power because the radio is always on, so the CPU can run at 160 MHz and does not need to keep the 80 MHz of low-power mode.
- Ways to reduce the load (largest first): lower the decoder output sample rate (decode straight to 24 / 16 kHz), 20 ms long frames (fewer calls per second), SILK for voice content, and finally fall back to ADPCM (almost no CPU).
- For the measured result see "C3 Measurements (2026-12-06)" above: Opus 48 kHz 20 ms decode is about 24–26%, inside the rough estimate; the load with Wi-Fi on is still to be measured (experiment 1 of the experiment plan).

## Output Mode per Node (Software Switch, All Passive Parts)

| Mode | L channel (Tip) | R channel (Ring) | Suits |
|---|---|---|---|
| **1 (default)** | LTC mic or LTC line | Microphone pass-through, optionally with the two broadcast tracks mixed on top | Ordinary cameras |
| **2** | Broadcast track 1 | Broadcast track 2 (no microphone connected) | A recorder with its own timecode input; this node has no LTC |

- **Pick the mode once when connecting the equipment**: what decides the mode is whether this unit needs LTC, not whether a microphone is plugged in (a camera with no microphone that still needs LTC + reference audio is still mode 1). There is no microphone insertion detection and no automatic switching; like the mic / line level, it is chosen at setup and not switched during recording.
- How switching works: only one output pin drives a signal at a time, and the others are set to high impedance (the same as the existing mic / line switch). The mode, the LTC level, and whether the R channel gets the mixed audio on top are all **per-node settings** (HA / web page / YAML, stored in flash, not synced over ESP-NOW).
- The microphone **always passes through on the Ring wire**, with no left / right selection: common camera microphones send the same signal on both sides, so Ring carries the whole microphone. A mono microphone that sends only Tip is handled with a "mono to stereo" adapter cable, with no circuit change.
- No switch IC or relay is added: the microphone's plug-in power is still supplied by the camera over Ring, and the microphone keeps recording (R channel) when the node has no power.
- In mode 2 the two channels have different levels: the L channel has a fixed output impedance (R3 1 kΩ) and about 15 mV p-p; the R channel is current injection, and into a recorder line input (about 10 kΩ or more) it is about 70 mV. Adjust the gain on the recorder for each channel, or adjust the resistor values when measuring.

## Hardware (Small Carrier Board Change, Passive Parts Only)

- One more GPIO is used for the I2S PDM output, sharing the R channel with the microphone pass-through by "current injection" (passive mixing), with no resistor to ground on the R channel:

![Audio reference track: PDM through two RC stages, 1 µF, and 470 kΩ injected into the R channel](../img/audio-reference.png)

(The figure is generated by [`tools/draw_schematics.py`](../../tools/draw_schematics.py); to change the circuit, change the script and redraw.)

**On the PCB since `hw-carrier-revA`** (#24): GPIO7 (D5) → R10 1.8 kΩ → C3 10 nF → R11 18 kΩ → C4 1 nF → C5 1 µF → R12 470 kΩ → Ring, footprints only (**not fitted**, do-not-place in the JLCPCB files). R12 sits next to the Ring trace, so unfitted the Ring line is the plain passthrough plus one via and an open pad. Fit all 6 to use audio; see [hardware/README.md](../../hardware/README.md) and the [Rev A wiring diagram](../img/wiring-xiao-esp32c3-carrier-revA.png). The L-channel tap below is not on the PCB.

  - Both RC stages sit before the 470 kΩ, about 8.8 kHz / 8.8 kHz; the second stage has ten times the impedance, so it does not load the first, and the 1 µF + 470 kΩ after it does not change the cutoff frequency.
  - The attenuation comes from the 470 kΩ against the camera input impedance: about 3.3 V × 2.2k / 470k ≈ 15 mV p-p, matching the mic level of LTC. Camera input impedances differ (commonly about 2–10 kΩ), so the reference level can differ by two or three times; adjust the 470 kΩ when measuring.
  - The microphone only sees an added load of 470 kΩ or more; the 1 µF (non-polarized, or electrolytic with the positive side toward the camera, rated ≥ 10 V) blocks the average DC of about 1.65 V when PDM is idle, and also lets plug-in power reach the microphone as usual.
  - When audio mode is off, the PDM pin is set to high impedance and the R channel is exactly as it is today.
  - 6 passive parts in total; they are on a different channel from the LTC set (220 kΩ, 1 kΩ ∥ 22 nF, 1 µF), each channel has its own set, and they share only ground and supply decoupling.
- **L channel audio tap (mode 2)**: one more tap on the LTC node, using the C3's sigma-delta (SDM) output for track 1. A 1.8 kΩ / 10 nF first stage goes in front, connected through 220 kΩ to the LTC node; R3 1 kΩ ∥ C2 22 nF also serves as the second low-pass stage (about 7 kHz). Only 3 passive parts are added, and with the SDM pin at high impedance the effect on LTC is almost nil. The SDM needs the CPU to update at the sample rate; the load is still to be measured.

![L channel: the LTC mic / line tap and the audio tap share R3, C2, C1](../img/audio-l-tap.png)

- The carrier board is currently optional; functional testing is first done on perfboard. The R-channel network above is reserved (unfitted) on `hw-carrier-revA`; the L-channel tap is not on the PCB.

### The Real Audio Quality Bottleneck Is the Circuit, Not the Codec

The distortion of the candidate codecs at reasonable bitrates is far below the analog problems below. Priority order:

1. **Supply noise turns directly into sound**: the PDM high level is the 3.3 V supply, so ripple on the supply modulates the output as is. In audio mode the radio is always on, and the receive and decode current pulses every 10–20 ms may form a hum at 50 Hz and its harmonics. Countermeasures: add a large capacitor close to the XIAO 3.3 V pin; attenuate the R channel divider strongly to mic level (the noise shrinks in proportion, but the SNR stays the same, worst case estimated at a little over 40 dB); decide on more filtering after measuring the hum.
2. **LTC crosstalk onto the R channel**: the LTC on the L channel is a square wave with steep edges, and it couples to the R channel through the jack and cable capacitance as a beep around 2.4 kHz. The existing circuit already slows the edges with C2 (22 nF against an output impedance of about 1 kΩ), and the LTC level is only mic level (about 15 mV p-p); the amount of crosstalk still has to be measured. On the PCB, route L / R traces apart with ground between them.
3. **Grounding**: camera, node, and microphone share ground; if the node is powered from the camera USB, a ground loop can also form. Countermeasures: join the audio ground and digital ground at a single point; keep analog traces away from the XIAO antenna and USB.
4. **Filter order**: a first-order RC does not attenuate the high-frequency quantization noise of PDM enough, which may alias or disturb the camera preamp. Use two RC stages instead (still passive parts), with a cutoff of about 8–10 kHz (a 16 kHz sample rate only needs up to 8 kHz).
5. **Level**: a camera mic preamp has high gain and amplifies any noise. For cameras that can use a line input, use line level (the same approach as the mic / line software switch) and set the camera gain low.

Countermeasures to consider after measuring (not done now; decided by the measured noise source):

- Silence gate: when no packet is received or the decoded level is below a threshold, set the PDM / SDM pin to high impedance, so supply noise does not enter the R channel through PDM (this also fixes the higher microphone noise floor when the audio is mixed on top).
- Software compression / limiting: push the reference audio close to full scale to raise the effective SNR.
- Split the decoding done every 20 ms into smaller pieces and spread them out, so the current pulses do not form a hum at 50 Hz and its harmonics.
- Add a small amount of dither near silence, to avoid sigma-delta idle tones.
- A larger capacitor on 3.3 V (low-ESR electrolytic or polymer, no tantalum).
- Change C2 to 10 nF: the LTC rise time falls within the SMPTE recommended range, and the second stage of the L channel audio widens to about 16 kHz.

Verification: see experiment 3 of the "Experiment Plan" below (closed-loop measurement, including silence noise floor, hum spectrum, and LTC crosstalk).

## Power and Grounding

The principle in [`docs/manual/hardware.md`](../manual/hardware.md) is that the node uses its own battery: taking power from the camera USB / D-tap while also connecting audio easily forms a ground loop and records hum. Audio mode uses a lot of power, which is a trade-off against this principle:

| Approach | Advantage | Drawback |
|---|---|---|
| **Own larger battery (default)** | No ground loop; no added module | Limited runtime: 1000 mAh is about 10 hours (estimated, at about 85 mA) |
| Power from the camera + a 1:1 isolation transformer in the audio path | No need to watch the battery | One more module (transformer size and cost), against "the fewer modules the better" |
| Power from the camera, no isolation | Simplest | High hum risk; use only if testing confirms there is no ground loop |

- In audio mode the node still **only receives and does not transmit** (only the base transmits), so there is no transmit interference, only the continuous receive current.
- The actual current and hum are confirmed in the unified round of measurements after the firmware and circuit are stable.

## Relation to `docs/manual/hardware.md`

- Audio mode is a **branch added on top**: the L channel LTC (R1 / R2 tap, R3, C2, C1) and the R channel microphone pass-through are both unchanged.
- The L channel uses a "voltage divider" (R3 1 kΩ to ground, fixed output impedance, level independent of the camera); the R channel already has the microphone and cannot have a resistor to ground, so it uses "current injection" (470 kΩ in series), and the level varies with the camera input impedance.
- "No active parts in the microphone path" still holds: when the node has no power, the PDM branch is only a load of 470 kΩ or more.
- Only mic level exists today; into a recorder line input (about 10 kΩ or more) the reference audio is about 70 mV, which is small but audible; add a line tap if there is a need.
- The R-channel branch is in the carrier Rev A wiring diagram (`docs/manual/hardware.md`, drawn by `tools/draw_schematics.py`), marked not fitted.

## Base Audio Input

Besides the output side, the quality of the base's audio capture also limits the whole chain. The user's source is **line-in** (the analog output of a mixer / recorder).

| Approach | What to add | Quality | Base chip | Clock |
|---|---|---|---|---|
| Built-in ADC | RC for bias and attenuation | Fine for voice, noisy for music (the 12-bit built-in ADC gives about 10 effective bits; the base transmits all the time, so 3.3 V noise is higher) | Any | The base's own |
| **S3 as USB host, connected to an off-the-shelf USB sound card / audio interface / a recorder's USB audio mode** | Off-the-shelf gear, no soldering | Good, analog conversion is outside and away from the radio | S2 / S3 / P4 | The device's own crystal; the base learns the speed difference and converts to common time |
| I2S ADC module (PCM1808, ES8388, etc.) | 1 module | Good | C3 is enough | Provided by the base, naturally aligned |

> Note (2026-12-21): "naturally aligned" holds only when the base drives the ADC clock (ADC in slave mode). Ready-made modules with their own crystal in I2S master mode (e.g. the PCM1808 module at hand, 48 kHz / 256 Fs) run on an independent clock: the base must measure the capture rate and resample or time-stamp (#43). Planned wiring: [wiring-xiao-esp32c3-base-pcm1808.png](../img/wiring-xiao-esp32c3-base-pcm1808.png).

- USB audio: for UAC 1.0 there is Espressif's official host-side driver `usb_host_uac` (S2 / S3 / P4); UAC 2.0 has only the community `usb_host_uac2` (0.2.0, tested with only one device). The sound card needs a **stereo line-in** (cheap ones mostly have only a mono microphone input), and the host side must supply 5 V on VBUS itself.
- Most mainstream gear in the film and video world can act as a USB sound card, so a USB host is the route closest to off-the-shelf equipment; I2S ADC modules are not mainstream in this field, but their behavior is the most predictable.
- The following modules are **not suitable**: PCM5102A (a DAC, for output; can serve as a high-quality reference for measurement), ADS1219 (a precision measurement ADC, at most 1 kHz sampling), M5Stack Audio (ES8388, but the jack is made as a mono microphone input, and a line signal may be too large).
- Not decided yet; to be decided from the source equipment when audio mode is implemented.

## Radio

- Low bitrate (for example Opus two tracks at 32–48 kbps, about 80–120 bytes per 20 ms packet): keep the default 1 Mbps; airtime is about 10% or less and the range is best.
- High bitrate (SBC about 200–350 kbps, aptX, PCM): use ESP-NOW v2 and set the rate to 6 Mbps or more (`esp_now_set_peer_rate_config`) to bring airtime down, at the cost of shorter range.
- The A3 measurements favor 11M with redundancy (SBC red1 about 14% and Opus red1 about 10% airtime); SBC with protection at 1M takes 70–80%. See local/test-results/2026-12-06.md A3 (local record 2026-12-06, not in the repo).
- Fixed channel; broadcast, no encryption, no pairing.
- **Range is not measured**: RF range depends on the antenna and the result is roughly predictable; if it is not enough at a venue, switch to a physical antenna (the XIAO ESP32C3 comes with a U.FL external antenna) rather than tuning parameters.

## Test Criteria (Provisional)

These are reference thresholds for testing, not formal acceptance; the values are adjusted at run time as the real situation requires. They are verified together with the main line's LT criteria, each by an equivalent conversion (see [accuracy.md](accuracy.md#test-baselines-main-line-ltc-provisional)). For how to measure, see the "Experiment Plan" below.

| ID | Item | Pass condition (provisional) | Experiment |
|---|---|---|---|
| **Latency and sync** | | | |
| AR-1 | End-to-end delay D | Within ≤ 1 ms of the set value | 2 |
| AR-2 | Delay stability | 4 h continuous, D peak-to-peak ≤ 1 ms, no trend | 2 |
| AR-3 | Sync between receivers | Audio offset between two nodes ≤ 1 ms peak-to-peak (4 h) | 2 |
| AR-4 | Audio alignment with LTC | On one node, audio relative to LTC is fixed at D ± 1 ms (4 h) | 2 |
| AR-5 | Long run | No accumulated drift in 4 h; no audible pitch change or clicks from resampling | 2 |
| AR-6 | Start time | Sound is present and aligned within ≤ 30 s after the stream starts | 2 |
| AR-7 | Recovery after an interruption | Sound within ≤ 5 s after the base returns; no pop on recovery; no LTC timecode jump | 2 |
| **Performance** | | | |
| AR-8 | Node decode | CPU ≤ 40%, remaining heap ≥ 30 KB (Wi-Fi, ESPHome, LTC all running) | 1 |
| AR-9 | Base encode | Two-track encode CPU ≤ 50% | 1 |
| AR-10 | LTC unaffected | In audio mode LTC still passes the main line's LT-1, LT-3, LT-5 (see [accuracy.md](accuracy.md#test-baselines-main-line-ltc-provisional)), with phase jitter within budget | 1, 2 |
| **Audio quality** | | | |
| AR-11 | SNR | SNR of a full-scale signal ≥ 40 dB (PDM + RC, through the real output stage) | 3 |
| AR-12 | Silence noise floor | With the reference audio silent, the R channel noise floor differs by ≤ 1 dB from when audio mode is off | 3 |
| **Resending and redundancy** | | | |
| AR-13 | Random loss | With 5% artificial random loss, residual loss ≤ 0.1% | 3 |
| AR-14 | Burst loss | A burst of 5 lost packets is fully recovered or smoothly concealed, with no pop | 3 |
| AR-15 | Airtime | Airtime share of the chosen setting ≤ 20% | 3 |
| **Integration** | | | |
| AR-16 | Full camera chain | The L channel LTC recorded by the camera decodes, and the R channel reference audio is clearly audible | 4 |
| AR-17 | Interference | A 2.4 GHz wireless microphone at the same site does not drop out because of this | 5 |

## Experiment Plan

The focus is: **latency and sync, encode / decode performance, SNR, resending, redundancy**. Range and antenna are not measured (see "Radio"). Do them in order; the first two can be done in the functional test phase, and the last three are physical measurements, done in one unified round after audio mode is implemented and the circuit is stable.

### Experiment 1: Encode / Decode Performance (Functional Test Phase)

- **Node decode**: on the XIAO C3 with Wi-Fi receive on, run the `esp_audio_codec` SBC, then compare Opus, LC3, and ADPCM (port aptX if needed), decoding 48 / 32 / 16 kHz two channels, and record CPU and remaining memory. Condition: CPU within about 30–40%, leaving margin for RMT, Wi-Fi, and ESPHome; also confirm that LTC phase jitter is unaffected.
- **Base encode**: encode two tracks with the same codecs and sample rates on the base candidate chips (C3, S3) and record CPU; decide whether the base can use a C3.
- Also record the maximum per-frame processing time (not only the average); it sets the lower bound for buffering and delay D.

### Experiment 2: Latency and Sync (Functional Test Phase)

The key to the measurement method: **the L channel LTC of the same node is the scale of the common time**. The base's test signal places a click at a known common time; recording the node's L (LTC) and R (audio) shows directly how much later the audio is than the common time, with no separate output signal needed from the base. If an absolute reference is needed, the base's `pps_pin`, which outputs one pulse per second, can be recorded too.

| Item | How to measure | Target (provisional) |
|---|---|---|
| **End-to-end delay D** | Position of the click relative to LTC | Equal to the set D (for example 40–60 ms) |
| **Delay stability** | Change of D over several hours | Jitter far below 1 ms, no drift over time |
| **Sync between receivers** | Record the R channels of two nodes as stereo and compare; digital method: A's output pin to B's GPIO with a common ground, B records the edges in hardware | Offset between them far below 1 ms |
| **Audio alignment with LTC** | On one node, the R channel click against the L channel LTC | Fixed at D, no drift over hours |
| **Long-term drift** | Record continuously for ≥ 4 hours and look at the trend of the three items above | No accumulation; resampling has no audible flaws (pitch, clicks) |
| **Start time** | Node boot / stream start to sound, and to lock | Record only (seconds level) |
| **Recovery after an interruption** | Turn the base off for a few seconds and back on, reboot the base (session changes) | Record the recovery time; no pop on recovery, no LTC timecode jump |
| **Effect of the protection method on delay** | The D added by each of resending / redundancy / interleaving from experiment 3 | Record, and weigh it when choosing the setting |

### Experiment 3: Closed-Loop Parameter Sweep (Unified Hardware Test Phase)

> The radio part was already done first in local/test-results/2026-12-06.md A3 (local record 2026-12-06, not in the repo) (without analog measurement):
> - Sync is not affected by the stream or protection (about 5 µs).
> - Both resending and redundancy bring random loss of 5% down below 1% and 20% down to 3–7%, but do nothing for burst loss (which needs time spreading).
> - At 11M, SBC with redundancy is about 14% airtime and Opus about 10%; SBC with protection at 1M takes 70–80%.
> - Direction: 11M with redundancy; next step is to test time spreading and delay D.

```
Computer ──USB commands──► base ──ESP-NOW──► node ──analog out──► audio interface line-in ──► computer analysis
  └──────────────USB read node stats (loss, CPU, memory)◄──────────────┘
```

- **The signal source is inside the base** (sine, sweep, a short piece of music stored in flash), so the measurement covers only "transport, decode, output"; the base audio input is measured separately.
- **The computer sweeps parameters automatically**: codec, bitrate, frame length, PHY rate, and the loss protection method (see below); each combination is recorded for a few seconds, analyzed, and logged. When connected to the computer through the Claude desktop app, the sweep and analysis can be handed to Claude.
- **Per-combination measurements**: SNR, THD+N, spectrum (50 Hz hum, LTC crosstalk on the R channel, PDM high-frequency residue), noise floor at silence; loss rate and burst length, decode CPU, remaining memory (node stats); airtime share (computed from packet size and rate); actual delay D (compare the sent and recorded signals).
- **Loss protection methods** (broadcast has no retransmission at the MAC layer, so "resending" has to be done ourselves):
  - No protection (baseline).
  - **Resending**: blindly send the same packet 2 times (or N times), a few ms apart, to avoid the same interference pulse.
  - **Redundancy**: each packet carries the previous 1 frame (or previous k frames); or the codec's built-in FEC (such as Opus in-band FEC).
  - **Interleaving**: spread adjacent frames over different packets, so a burst loss becomes scattered gaps, which concealment handles better.
  - For each method compare: residual loss rate (frames that cannot be recovered), concealments per minute, added airtime, added delay D.
- **Artificial loss**: a desk environment loses almost no packets, so the differences between protections would not show; the node therefore gets a test packet dropper that drops by two models, random (for example 1–5%) and burst (for example 3–10 packets at a time), and the methods above are compared again.
- **How to choose**: among the settings that pass the thresholds for SNR, residual loss rate, and CPU, pick the one with the **smallest airtime**. SNR is expected to rise with bitrate up to a point and then stop (after that the bottleneck is the analog output); the lowest bitrate at that knee is the default.
- **Calibrate the measurement tool first**: connect the audio interface's own output back to its own input, and measure its noise floor and distortion as the measurement ceiling. Use only line-in, not the microphone input.
- **Control group**: send the same signal through an I2S DAC (for example a PCM5102A module) and compare with PDM + RC; a difference of less than about 10 dB shows that no DAC is needed.
- **Limit**: the node only receives and does not transmit, so at a venue it cannot report losses in real time to let the base lower the bitrate automatically; this result is therefore the default chosen in advance (reporting over Wi-Fi while the hybrid is online can be considered later).

### Experiment 4: Real End-to-End Chain (Unified Hardware Test Phase)

The node is connected to a camera that records as usual; copy the video file to a computer, extract the audio track, analyze SNR and the noise spectrum, and confirm that the L channel LTC decodes. This includes the camera preamp, plug-in power, and grounding.

### Experiment 5: Interference Check

In an environment with a 2.4 GHz wireless microphone, run again with the setting chosen in experiment 3, record the loss rate, and confirm that the wireless microphone does not drop out because of it; if needed, lower the bitrate or transmit power, or change the channel. No range / antenna measurement (see "Radio").

## Implementation Status

> Decided 2026-12-07: loss concealment uses "repeat the previous packet with a crossfade", and delay D is set to 60 ms (the default in `audio_core.h` has been changed).


### Step 1: Audio Core (2026-12-07, Host Tests Only, Not on Hardware)

[`components/ltc_gen/audio_core.h`](../../components/ltc_gen/audio_core.h) (header-only, no ESP-IDF dependency, no codec, handles int16 PCM); test [`test/test_audio.cpp`](../../test/test_audio.cpp), included in `make test`. The codecs are connected later on the device. All parameters (sample rate, channels, frames per packet, redundancy count, D, concealment method and length) are settings, not constants.

Contents:

- **Packet format** (`#pragma pack`, little-endian, magic `LTA1` + version): a 36 B header (session, seq, index of the first sample as `uint64`, samples per packet, frame count, channel count, codec, flags; since version 2 (#2) the hash of `sync_group`, receivers drop other groups' packets) + one `u16` length per redundancy copy + this packet's payload + the redundancy copies of the previous 1…3 packets. `packet_build` / `packet_parse` check each length, and the total must match exactly; `Packetizer` keeps the payloads of the previous packets and increments seq and the sample index. The default (7 frames SBC 644 B + 1 redundancy copy) = 1326 B (1322 B before #2), confirmed with a `static_assert` to be within ESP-NOW v2's 1470 B, plus a separate assert that 2 redundancy copies (1970 B) do not fit.
- **Sample timeline**: index 0 = net time `origin`; `index_to_net` / `net_to_index` use integer arithmetic, so there is no accumulated error over 24 h, and there is a fractional version to work with `SyncClock::to_net()`. The play time of each packet = `index_to_net(first_sample) + D`.
- **Jitter buffer**: keyed by block number; the primary packet and the redundancy copies go through the same `put()`, the first to arrive wins, and duplicates are ignored. Outcome per block: on time (`on_time`), late (arrived after it was already concealed, `late`), lost (slid out of the window and still not there, `lost`). Statistics: received, duplicate, recovered by redundancy (`recovered`), `late`, `lost`, `primary_over_d` (the primary packet arrived after its play time, counted even if redundancy recovered it), minimum margin and maximum lateness (for choosing D). Packets that arrive before the stream starts are kept.
- **Loss concealment (no muting)**: `Concealer` holds back the last `xfade` samples of every block (delay = `xfade` samples, default 144 = 3 ms), so there is always room to crossfade between real and concealed audio. The concealed content repeats the previous real block, built as an **overlap-add loop** (loop period = block − `xfade`, and each wrap-around is a crossfade of `xfade`), so there are no hard edges; when a real block returns, the concealment plays on for `xfade` more samples and crossfades into the real block (the time position does not shift). Two methods are selectable:
  - `REPEAT_XFADE`: the first loss keeps the original volume; during consecutive losses each block is multiplied by `decay` (0.7), and when it reaches `floor_gain` (0.03, about -30 dB) it stays there.
  - `FADE_OUT_IN`: from the start of the loss it fades to `floor_gain` within `xfade`, holds until the next real block, and crossfades in.
  - Neither **goes down to 0**: after 20 consecutive lost blocks (373 ms) there is still a signal at noise-floor level.
- **Speed correction**: `Resampler` (linear interpolation, Q32 fractional position, ring FIFO) resamples by a ratio (about 1 ± 200 ppm). `Playout` hands the difference between "the index being played" (resample position minus the concealment delay) and "the index that should be played" `net_to_index(t − D)` to `ltc_core::PhaseController` (used as a rate-limited PI) and changes the ratio; the gain is expressed as a time constant (`loop_bw` = 1 /s, critically damped, independent of the setting and of the length of each render). An error above 10 ms realigns (`resync`) instead of sliding slowly. Optional feedforward: `set_feedforward(SyncClock::rate())`.

Host test results (output of `make test`; all pass, compiled with `-Wall -Wextra` with no warnings, about 8 seconds):

| Item | Result |
|---|---|
| Packet | Round trip is correct for 0–3 redundancy copies; truncation, one extra byte, wrong magic / version, and `red_count` or length out of range are all rejected |
| Resampler | 1 kHz through ±100, +33 ppm: frequency differs from expected by < 0.01 ppm, SNR against the best-fit sine 63.8 dB (the limit of linear interpolation); at ratio 1.0 it matches sample for sample |
| Phase convergence (10 minutes, DAC +30 / -50 / +150 ppm, sync noise 0 or 5 µs) | Error < 1 sample within 2.4–8.2 s; after 60 s the maximum error is 0.00 (no noise) / 0.057 (5 µs noise) samples; the mean ratio equals -DAC ppm exactly; no concealment, no resync, no buffer overflow; with 5 µs noise the peak-to-peak jitter of the ratio is about 44 ppm (0.08 cent of pitch, inaudible) |
| Phase error of the first 100 samples | Slides back slowly within 17.8 s, exact afterwards |
| Timing | A click every 2 seconds in silence: the click appears at `index_to_net(i) + D`, maximum error 0.06 samples (DAC 0 / +30 / -50 ppm); the same (0.04) under a channel with loss + jitter |

Steps at the concealment boundary (1 kHz and 4 kHz sine, amplitude 12000, crossfade 144 samples; each number is the maximum adjacent-sample difference of the output ÷ that of a clean sine, where 1.0 = no crease at all):

| Case | REPEAT_XFADE | FADE_OUT_IN |
|---|---|---|
| 1 kHz: 1, 2, 5, 20 consecutive lost blocks | 1.035 (all) | 1.035 (all) |
| 1 kHz: random 8% loss | 1.045 | 1.045 |
| 4 kHz: all cases | ≤ 1.012 | ≤ 1.012 |
| Reference: mute the lost block directly | 6.6 (step 10392, clean 1570) | |
| RMS of a block when 1 block is lost (clean 8466) | 7003 (83%) | 3168 (37%) |
| RMS with 5 / 20 consecutive losses | 1755 / 236 | 244 / 234 |

The boundary steps are equally small for both (about 3.5% more than a clean sine); the difference is only in volume: with `REPEAT_XFADE` the first loss is almost inaudible and only consecutive losses slowly get quieter; with `FADE_OUT_IN` every loss has a dip of about -8 dB (the dip still has a `floor_gain`-level signal, not zero). The recommended default is `REPEAT_XFADE`, to be finalized after listening on hardware (see Open Decisions below).

End-to-end simulation (120 s, 1 kHz stereo, 7 × 128 samples per packet, 1 redundancy copy, DAC +30 ppm, sync noise 5 µs; channel model: a packet is delivered 3–4 ms after its samples are complete, random loss, the A4 burst loss model (20 ms on average, about 5% of the time), and 2% of packets get 0–30 ms of extra delay):

| Channel | D | Recovered (of blocks whose primary did not arrive) | Concealed (of all blocks) | Primary arrived after D | Minimum margin |
|---|---|---|---|---|---|
| Clean | 50 ms | — | 0% | 0% | 27.3 ms |
| Random 5% (channel lost 4.9%) | 50 ms | 97.1% | 0.14% | 0% | 8.7 ms |
| Random 5%, no redundancy | 50 ms | 0% | 4.88% | 0% | — |
| Burst loss 20 ms (channel lost 5.8%) | 50 ms | 58.9% | 2.40% | 0% | 8.7 ms |
| Burst loss 20 ms, no redundancy | 50 ms | 0% | 5.85% | 0% | — |
| Jitter tail 0–30 ms | 50 / 60 / 80 ms | 100% / 100% / 100% | 0 / 0 / 0% | 0.17 / 0 / 0% | 8.7 / 18.7 / 38.7 ms |
| Random 5% + burst 20 ms + jitter | 50 ms | 74.4% | 2.77% (late 0.14%, lost 2.63%) | 0.16% | 3.6 ms |
| Same | 60 ms | 75.0% | 2.70% | 0% | 10.1 ms |
| Same | 80 ms | 75.6% | 2.63% | 0% | 10.4 ms |

- The maximum step of the output is 0–4% larger than a clean sine (including resampling and concealment).
- **Margin of D**: with D = 50 ms, the margin of the primary packet = D − one packet 18.7 ms − concealment delay 3 ms − transport ≈ 25 ms, but the **redundancy copy** is sent only with the next packet, so its margin is only about 7–9 ms (minimum margin 8.7 ms); with a long jitter tail, redundancy comes too late. With D = 60 ms the margin is about 18 ms, and in the 0–30 ms jitter tail test no primary packet arrives after D. So D of about 50 ms is usable under the jitter measured in A3 / A4 (2–4 ms on average, occasionally 30 ms), but tight; if hardware shows a long tail, raise D to 60 ms.
- With burst loss, redundancy recovers only about 59% (a loss of 20 ms on average is more than one packet, and the next packet is often in the same run), and concealment catches the rest (2.4%); doing better needs time spreading (offset by 2–3 packets, but 1470 B cannot hold it, see "Protection" above).


### Step 2: Firmware (2026-12-07, Compiled, Not on Hardware)

The base sends a **test signal** (there is no line-in yet); the receiver takes ESP-NOW, decodes SBC, and outputs from I2S PDM through step 1's `Playout` (jitter buffer, `REPEAT_XFADE` concealment, resampling, phase control). A bare XIAO ESP32C3 is enough to test it, with no analog circuit. The code is in [`components/ltc_gen/ltc_audio.{h,cpp}`](../../components/ltc_gen/ltc_audio.h) (depends only on ESP-IDF and `esp_audio_codec`, shared by the ESPHome and native versions); the pure logic (test signal, DAC clock estimate, click position) is added in `audio_core.h` with host tests.

**Option**: `audio: off | on` (per node, default `off`, stored in flash, changing it reboots automatically; the HA "Audio" dropdown; native config key `audio`, Kconfig `LTC_AUDIO`). The same option does different things by role: **base `on` = send**, **receiver `on` = receive and play** (`receive` / `send` are also accepted and both equal `on`). It does not affect any LTC setting or mode. The pins are board settings: `audio_pin` (PDM output; the default in `ltc-node.yaml` and the two `boards/` configs is GPIO7 = D5; set -1 to only decode and collect stats with no output), `audio_click_pin` (for testing, none by default).

| Item | How it works |
|---|---|
| Test signal | Stereo 48 kHz: L = 1 kHz, R = 440 Hz, both at -12 dBFS; at every sample index that is a multiple of 48000, both channels get a 4-sample full-scale pulse (click, once per second). The signal is a function of the sample index (table lookup, no sin computed), so it is reproducible |
| Timeline | Sample 0 of the `Timeline` = base net time 0 (when it is its own clock = the base's esp_timer; when following the AP = the AP TSF timeline). So the click falls on whole seconds of net time, and its play time = the whole second + D. If the LTC start point (`start_timecode`, jam, time) is not on a whole second, the click differs from the LTC second boundary by a constant "start point mod 1 second" (default `start_timecode` 00:00:00:00 with no jam gives 0) |
| Encoding | The SBC encoder of `esp_audio_codec` 2.6.2 called directly (only SBC is linked, no other codec registered): 48 kHz, dual channel, bitpool 20, loudness, 8 subbands, 16 blocks; 7 frames per packet (896 samples, 18.7 ms, main payload 644 B), redundancy carries the previous 1 packet, packet 1326 B (1322 B before #2) |
| Send timing | The base's own `ltc_audio_tx` task: it encodes and sends only after the net time of a packet's last sample has passed (simulating line-in filling a packet), so on average one packet every 18.7 ms, following net time; if it falls behind or the timeline jumps by more than 4 packets, it restarts at a new block boundary (new session, the receiver starts over) |
| Radio | The broadcast peer is set to 11M (`esp_now_set_peer_rate_config`, same as A3 / A4). With audio on, **only one ESP-NOW packet is in flight at a time**: beacon, audio, and settings share one "sending" flag, and the send callback records the transmit time as a beacon's only when the callback matches a beacon (so the two-stage timestamp is not confused by an audio packet's callback); a beacon waits at most 3 ms, and if it cannot send it skips that one (the sequence number does not advance). So with audio on, beacon and settings are also at 11M |
| Receive dispatch | `recv_cb_` first checks length ≥ 32 and magic `LTA1` and hands it to audio (copied into a 4-slot queue; the Wi-Fi task does not decode), and everything else goes as before (beacon / settings differ in length and magic, so `BeaconPairer` is unaffected) |
| Receiver sync | The radio is always on; the sync window still uses the beacon (or AP TSF), but **one window every 10 seconds** (it ends early once 12 samples are collected, in about 1.5 s), and the radio is not turned off after success. This was chosen because it changes the schedule least: it reuses the same window state machine and only changes "whether to turn the radio off after success" and the time of the next window; on failure (following the base) it retries after 10 seconds without turning the radio off. Power: the radio is always on, estimated at about 80 mA or more (a design-time estimate, not measured); temperature compensation does not sample while the radio is on anyway, so the temperature model is not updated in audio mode |
| Decoding | The `ltc_audio_rx` task: first handles the packets in the queue (older ones decoded first, decoding only the blocks the jitter buffer still wants), and records per-frame decode time (average, maximum) per packet; it finds the click in the decoded L channel and records its offset against a multiple of 48000 (= codec delay, the same on every node) |
| Output | I2S PDM TX, DAC single-wire mode, mono (`I2S_PDM_TX_SLOT_DAC_DEFAULT_CONFIG(16, MONO)`; the C3 has `SOC_I2S_SUPPORTS_PDM_TX` and PCM→PDM), 48 kHz, no PDM clock output; it currently outputs track 1 (L, 1 kHz). DMA 6 × 240 frames (30 ms), each write 240 frames (5 ms), `auto_clear`: sends 0 when there is no data |
| Output clock | At each completed DMA buffer (`on_sent` callback) it records the esp_timer time and the cumulative frame count; `DacClock` computes the actual sample rate over the longest span (the C3 I2S divider is fractional and not exactly 48000), and the time anchor is low-pass filtered to remove interrupt latency jitter; for each 240-frame block to write, the play time of its first frame = the local time estimated by `DacClock` → converted to net time with a clock snapshot and given to `Playout::render()`; feedforward ratio = `SyncClock` speed × 48000 / actual sample rate, and the PI corrects only the remaining phase. The DMA callback means "moved into the FIFO"; from there to the pin there is a small fixed delay (`OUTPUT_LATENCY_US`, currently 0, calibrated in step 3) |
| Underrun | On `on_send_q_ovf` (all buffers empty) it restarts DMA (preloading 30 ms of silence first) and resets `DacClock`; `Playout` catches the phase back up by itself (realign if over 10 ms) |
| Click marker pin (optional) | `audio_click_pin`: for each output block it works out which frame the "sample index that is a multiple of 48000" falls in, and raises the pin for 1 ms at that moment using esp_timer. This is the moment the receiver considers the click played (not including codec delay and the analog path); one pin from each of two receivers to a logic analyzer is enough to measure AR-3 |
| Priority | The LTC real-time task stays at `configMAX_PRIORITIES - 3` (the highest application task); the audio tasks are fixed at 10 (below LTC, Wi-Fi, and lwIP, above the ESPHome main loop at 1). RMT and the existing interrupt paths are unchanged; I2S uses GDMA with the default (low) interrupt priority |
| Memory (receiver) | `Playout<8, 896, 2, 2048>` about 43 KB (the boot log "playout N B" prints the actual size) (jitter buffer 8 slots, 3 behind and 5 ahead; with D = 60 ms a packet arrives about 2–3 slots before play, so 5 leaves margin; the resampling FIFO went from 4096 down to 2048 frames, and host tests confirm no overflow on start or realign); packet queue 4 × 1.5 KB; task stack 12 KB (`render()` has two 3.5 KB block arrays); SBC decoder about 1 KB. All allocated only with `audio: on` |
| Memory (base) | Test signal table 9.6 KB, packetizer 3 KB, SBC encoder, task stack 6 KB |

**Build (local Mac, ESP-IDF 5.5.6 / ESPHome 2026.10)**: all three build with no warnings. `ltc-node.yaml` (C3) static RAM 130,576 B (about 129,256 B before audio; the audio buffers are allocated from the heap only with `audio: on`), flash 1,076,904 B (about +78 KB: SBC codec, I2S driver); `examples/ltc-master.yaml` (classic ESP32) still builds as before; the native app is 0xFA820 B, **with only 2% left in the 1 MB app partition** (see Open Decisions).

**Statistics** (printed at INFO with the `stats:` line each time when `log_stats` is set; one DEBUG line every 10 seconds when it is not):

```
audio rx: playing | packets 3210 (queue drop 0, bad 0, before sync 12) | blocks 3200 played, 3 concealed (0.09%), recovered 2, late 0, lost 1, primary>D 0 | margin min 18.3 ms | decode 512 us/frame avg, 640 max | phase +0.03 smp, ratio -12.3 ppm, resync 0 | dac +1.25 ppm, underrun 0 | click +73 smp | heap free 81234, min 70000
audio tx: sent 532, failed 0, restarts 0, encode errors 0 | packet 1326 B | encode 480 us/frame avg, 700 max | heap free 100000, min 90000
```

(The numbers are a format example, not measurements.) `primary>D` is the "count of packets that arrived after delay D" (#4), and `margin min` is the minimum margin; `decode` is the decode time per frame (128 samples = 2.67 ms), and dividing by 2667 µs gives the CPU share (the 40% of AR-8 ≈ 1067 µs); decode and encode times are reset with every printed line, and the other counters accumulate from the start of the stream (they restart on a session change). `before sync` counts packets received and dropped before the clock was locked.

**How to test (bare XIAO, 2–3 boards)**: the automated steps are in `tools/hwtest.py --batch F3` (AU1–AU4, [functional-tests.md](functional-tests.md)).

1. Firmware: the test build of `ltc-node.yaml` (`local/hwtest.yaml`, AP credentials, `log_stats: 10s`, `usb_keeps_online: false`). For audio, start with `cpu_frequency: 160MHZ` (the decode load at 80 MHz is a thing to test; the `decode` in the stats line will tell us).
2. A: Role `base`, Audio `on` (after connecting to the phone hotspot it follows the AP timeline and broadcasts on the AP channel). B (and C): Time Source `espnow` (or `ap` / `auto`, as long as it is on the same timeline as the base), Audio `on`.
3. Check the log: A shows "Audio: sending the test signal" and `audio tx: sent N`; B shows "Audio: receiving", "Audio: the radio stays on, sync window every 10 s", "Audio: stream XXXXXXXX", then `audio rx: playing`; `concealed`, `late`, `lost`, `underrun`, and `queue drop` should be near 0, `resync` should not increase, `phase` should be within ±1 sample, and `click` is a fixed small offset (codec delay). B's `stats:` line should still show `locked yes`, with phase rms about the same as with audio off (AR-10).
4. Click timing: add `audio_click_pin: GPIO4` (D2, or another free pin) on both B and C, connect both pins to a logic analyzer, and measure the difference of the rising edges (AR-3, expected far below 1 ms). To measure D itself (AR-1): connect `pps_pin` (the LTC second boundary) on the same board too; the click pin should be 60 ms later (plus "LTC start point mod 1 second", 0 by default); the click in the real audio is later still by the number of samples in the `click` field (codec delay) and the RC filter delay, to be measured when recording in step 3.
5. Optional: connect GPIO7 to a simple RC low-pass (for example 1 kΩ + 100 nF) to headphones or an oscilloscope, and listen to / watch the 1 kHz tone and the click once per second.

Without an AP: use the native firmware for the base (role base, `channel`, `audio on`) or an ESPHome base without an AP name and with `channel:` set (it runs its own radio on that channel 30 s after boot; the former `examples/ltc-master.yaml`); an ESPHome receiver needs `source: auto` (formerly `espnow`), `power_mode: low_power`, `usb_keeps_online: false`, and `channel:` equal to the base's, otherwise Wi-Fi while online scans channels and cannot hear the base.

**Known limits**:

- The receiver must be on the same timeline as the base: when the base is its own clock, the receiver must follow the base (`espnow`, or `auto` following the base); when the base follows the AP, `ap` / `espnow` / `auto` all work. A `ap` receiver + a base that is its own clock receives packets but never aligns (a phase error above 10 ms keeps realigning).
- When the hybrid switches online ↔ low power, goes online on USB, the base changes timeline (following the AP ↔ its own clock), or the base reboots, audio drops briefly and restarts (new session); LTC is not affected.
- With audio on, beacon and settings packets also go at 11M (the same broadcast peer), so the range is shorter than at 1M; a beacon is occasionally skipped because audio is being sent (one of the 10 Hz).
- Only track 1 (L) is output, mono; track selection, mode 2 (L / R two tracks), R channel mixing, and other analog matters are left to step 3.
- `OUTPUT_LATENCY_US` (DMA callback to pin) and the PDM / RC delay are not yet calibrated: this only affects the absolute value of D, is the same on every node, and does not affect sync between nodes.
- Whether 80 MHz (the `ltc-node.yaml` default) can keep up is unknown; test at 160 MHz first and look at `decode` and `underrun` in the stats line.
- The hardware receive timestamp `rx_ctrl.timestamp` is not used: the receive time is the esp_timer at the start of `recv_cb_` (same as for beacons), used only for statistics (margin, lateness); play time depends only on net time and is unaffected.

### Open Decisions

- Native app partition: after adding audio only about 22 KB is left; before the next feature, switch to a larger partition (for example `CONFIG_PARTITION_TABLE_SINGLE_APP_LARGE=y`, NVS location unchanged), and the release merged bin changes with it.
- CPU frequency in audio mode: `ltc-node.yaml` defaults to 80 MHz; after measuring `decode`, decide whether to use 160 MHz while audio is on (or scale up at run time).

- Concealment method: `REPEAT_XFADE` is recommended (see above), to be finalized after listening to the hardware output; both share one implementation, so changing the setting is enough.
- D: 50 ms (tight margin, see above) or 60 ms; decide after measuring `margin_min_us` / `primary_over_d` on hardware.
- The current concealment uses plain loop repetition for periodic signals (sine, sustained tones) with no pitch alignment; how it sounds on voice / music is untested, and a correlation search can be added later to align the crossfade phase more accurately.
- The SBC decoder is stateful (filter memory): a redundancy copy is decoded only when the primary packet did not arrive, and the first decoded block boundary has a short transient; `ingest_packet` already decodes in time order (older first), and hardware must confirm whether this transient is audible.
- Step 2: connected to the device (see "Step 2" above), awaiting hardware verification.

## Reference Projects (per README, verified 2026-12-03)

| | WillyBilly06 `esp-now-audio-source` / `sink` | `hapbeat/hapbeat-espnow-rx` |
|---|---|---|
| Codec | IMA-ADPCM, 48 kHz stereo, 2 ms per frame | ADPCM or Opus (selectable), 4–10 ms per frame |
| Drift | Exponential average tracks the offset; drops frames if delay grows too large, replays the previous frame if nothing is received | Says only that the jitter buffer corrects it, with no mechanism described |
| Multi-node sync | Not described | Not described |
| Worth borrowing | Packets decode independently; crossfade after filling in a frame to avoid pops | The trade-offs of several codec modes; loss statistics |
| License | Not stated in the README | MIT |

Both aim only at low latency and do no multi-node alignment; the difference here is the time core.

## To Confirm

- [x] Memory and CPU of decoding the chosen codec on the C3 (Wi-Fi not included): SBC / ADPCM / Opus are feasible, LC3 is not, see local/test-results/2026-12-06.md A1 (local record 2026-12-06, not in the repo) (only these four were tested)
- [x] ~~Decode the audio output to a Mac to listen / assess perceived quality~~: not done (decided by the user on 2026-12-06: subjective quality is not tested, the reference track only needs to be comparable)
- [x] Redo the Opus loss test (no data sent on loss): Opus 64 kbps with 5% loss using PLC misses 589 / adds 618 edges; PLC only sounds plausible and carries no timing, see local/test-results/2026-12-06.md A2 (local record 2026-12-06, not in the repo)
- [x] Time-spreading protection against burst loss (later resends, carrying earlier packets, interleaving) and the trade-off with delay D: measured in A4; final choice is to carry the previous 1 packet, D about 50 ms (see "Suggested Defaults"), and frames that cannot be recovered use loss concealment
- [x] Precision and time base of the ESP-NOW receive hardware timestamp (`rx_ctrl.timestamp`): about 4–8 µs of jitter against the send callback time, but it is not on the esp_timer time base, see local/test-results/2026-12-06.md R5 (local record 2026-12-06, not in the repo)
- [x] Whether the base's transmit completion time can be obtained at µs level (the precondition for two-stage correction): yes; in the same test the callback time and the hardware receive stamp differ by jitter ≤ 42 µs, see local/test-results/2026-12-06.md R5 (local record 2026-12-06, not in the repo)
  - Implementation limit: the send callback does not say which send it belongs to, so the base can have only one send in flight at a time (wait for the previous callback before sending the next, which is also Espressif's recommendation) for the two-stage transmit time to match the packet; copies from blind resending must also follow this order, with a defined rule for which copy's transmit time is used. Verification: see local/test-results/2026-12-06.md R5 (local record 2026-12-06, not in the repo).
- [ ] The conversion between `rx_ctrl.timestamp` and esp_timer must be updated continuously and offset jumps detected (R5 saw jumps of about 1.5 ms between phases, cause to be found)
- [ ] Circuit: power hum (packet rate 50 Hz and harmonics), LTC crosstalk onto the R channel, noise floor and level after the two-stage RC filter; whether the C3 PDM can output two channels
- [ ] How to make the chosen codec "two independent tracks": SBC dual channel mode, whether Opus multistream is usable
- [ ] Whether LTC phase jitter in audio mode is still within budget (RMT and I2S interrupts coexisting)
- [ ] How the base takes audio input (see "Base Audio Input"; decided by the user's source equipment, and for USB audio, check whether it is UAC 1.0 or 2.0)
- [ ] Whether the ESP32-C5 can run ESP-NOW on 5 GHz (if so, it avoids 2.4 GHz wireless microphones directly)
- [ ] SBC decode load on the node with Wi-Fi always receiving (including ESPHome and RMT), and whether it keeps up at 80 MHz
- [ ] SBC loss concealment (required, no muting): compare two approaches and pick one at implementation time
  - Repeat: fill with the previous frame (or previous few frames), with a short crossfade (about 2–5 ms) at the seams; with several consecutive lost frames, attenuate frame by frame, and fade to silence only after about 60 ms.
  - Smoothing: fade out before the gap and fade in after it, filling the middle with a low-volume continuation; simpler, but the gap is more noticeable.
  - How to compare: A1's benchmark plus artificial loss, looking at the waveform SNR after concealment and the A2 LTC edges (objective comparison only; subjective quality is not tested).
