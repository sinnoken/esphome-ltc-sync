# Flashing and updating

Which file to use, how to flash it, and how updates affect stored settings. How releases are made: [dev/models.md](../dev/models.md#releases).

## Files per release

| File | Use |
|---|---|
| `ltc-node-esphome-esp32c3-<tag>.factory.bin` | ESPHome build, first flash (offset 0) |
| `ltc-node-esphome-esp32c3-<tag>.ota.bin` | ESPHome build, OTA update |
| `ltc-node-idf-esp32c3-<tag>.bin` | Native ESP-IDF build, full image (offset 0x0) |
| `ltc-node-idf-esp32c3-<tag>.app.bin` | Native build, app partition only |
| `manifest-esphome.json`, `manifest-idf.json` | [ESP Web Tools](https://esphome.github.io/esp-web-tools/) manifests, listing the full images above per chip |

## Flashing

Connect USB to the computer and use [web.esphome.io](https://web.esphome.io) with the `.factory.bin`, or `esptool.py --chip esp32c3 write_flash 0x0 <full image>`. Web flashing: <https://sinnoken.github.io/esphome-ltc-sync/> (Chrome / Edge, flashes directly over USB); the page is published by the `Pages` workflow for the latest stable release (the Release workflow also updates it when it publishes a stable release, a pre-release does not), and the page exists only after the pages workflow has been run once.

## Full install and settings

A full image (ESPHome `.factory.bin`, the native `.bin` at offset 0x0) rewrites the whole flash, including the area that stores settings, so stored settings (synced settings, power mode, role and time source, temperature model; the native build's settings file) may be erased and must be set again after flashing.

## Updating

Use the incremental files: the ESPHome build by OTA (`.ota.bin`); native build with `.app.bin` (written at 0x10000, settings are kept).

## Switching between the ESPHome and native builds

This needs a full install and the settings must be reset (the two store settings differently and do not reuse each other's).
