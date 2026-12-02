# Meshcore_ESP32-SX1262

A [MeshCore](https://github.com/meshcore-dev/MeshCore) **companion node** for an ESP32-WROOM with an
SX1262 LoRa module, written in C on ESP-IDF. The MeshCore phone app (iOS / Android) connects
over Bluetooth LE and uses the device as its LoRa radio; an optional 240x320 (ILI9341) display
shows status, messages and nearby nodes.

> Status: experimental. The mesh, chat and companion-protocol logic is tested on the host against
> an independent implementation of the MeshCore formats; the radio driver, BLE pairing and NVS
> storage need real hardware.

## What is in here

| Path | Contents |
|------|----------|
| [`basic/`](basic) | The firmware (PlatformIO / ESP-IDF project): MeshCore mesh layer, companion protocol, BLE, display. See [`basic/README.md`](basic/README.md) for features, configuration, wiring and notes. |
| [`components/ra01s/`](components/ra01s) | SX126x SPI driver (SX1262 / SX1268 / LLCC68) with the radio pin configuration in menuconfig. |
| [`basic/tools/host-tests/`](basic/tools/host-tests) | Host tests for the protocol logic (`python run_tests.py`). |

## Quick start

```
cd basic
pio run -e esp32dev                 # build (the first build with the display on needs network access)
pio run -e esp32dev -t menuconfig   # radio pins, MeshCore options, display pins
pio run -e esp32dev -t upload       # flash, including the partition table
```

Then add a device named `MeshCore-<name>` in the MeshCore app and enter the pairing PIN
(default `123456`, shown on the display while no phone is connected).

## Credits and licences

- The SX126x driver and the project skeleton come from
  [nopnop2002/esp-idf-sx126x](https://github.com/nopnop2002/esp-idf-sx126x) (MIT, see [`LICENSE`](LICENSE));
  the git history of that project is kept in this repository.
- The protocol follows [MeshCore](https://github.com/meshcore-dev/MeshCore) (MIT). This is an independent
  C implementation, not a fork of its C++ firmware.
- Ed25519 is [orlp/ed25519](https://github.com/orlp/ed25519) (zlib licence, vendored in
  `basic/main/ed25519/` with its `license.txt`).
- The display uses LVGL, `esp_lvgl_port` and `esp_lcd_ili9341`, fetched by the IDF component manager
  at build time under their own licences.
