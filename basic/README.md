# Basic Example   
LoRa sender or receiver, with an optional NimBLE gateway.

On Bluetooth-capable targets, new configurations enable NimBLE by default.
For an existing configuration, run `pio run -e esp32dev -t menuconfig` and
enable **Component config > Bluetooth**, selecting the NimBLE host. Build and
upload the application afterwards. ESP32-S2 has no Bluetooth; when NimBLE is
disabled, the original periodic sender and logging receiver remain available.

In **Application Configuration**, choose the direction:

- **As the sender**: writes to BLE characteristic `0xABF1` are sent over
  LoRa instead of the periodic "Hello World" message.
- **As the receiver**: received LoRa packets are sent as notifications on
  characteristic `0xABF1`.

Connect to `ESP_NIMBLE_SERVER` using BLE service `0xABF0` and subscribe to the
characteristic for receiver mode. As in the NimBLE example, writes have CR
and LF removed, and notifications append CRLF. Each write is one LoRa packet,
up to 255 bytes; notifications may be split according to the negotiated BLE
MTU. Packets received without a subscriber are not retained.

# MeshCore companion firmware
With **Application Configuration > MeshCore companion firmware** enabled
(`CONFIG_MESHCORE_COMPANION`, on by default in `sdkconfig.defaults` for
Bluetooth-capable targets) the device runs a [MeshCore](https://github.com/meshcore-dev/MeshCore)
companion node instead of the sender/receiver above: the MeshCore phone app
(iOS/Android) connects over BLE and uses the SX126x as its radio. The BLE
gateway and the sender/receiver setting are not used in this mode.

What it implements (see MeshCore `docs/packet_format.md`, `payloads.md`,
`companion_protocol.md`):

- the mesh layer: flood/direct routing, path return, ACKs, duplicate
  suppression, duty-cycle budget and optional repeating of other nodes' packets;
- adverts, contacts, direct text messages, group channels (text and datagrams),
  requests/login, trace and path discovery;
- the companion protocol over the Nordic UART BLE service
  (`6E400001-B5A3-F393-E0A9-E50E24DCCA9E`), one frame per write/notification,
  with the same pairing as MeshCore (static PIN, default `123456`);
- Ed25519 identity, contacts, channels and settings persisted in NVS.

Use it:

1. Build and flash (`pio run -e esp32dev -t upload`). If you already have a
   generated `sdkconfig.esp32dev`, delete it (or enable the companion in
   menuconfig, `FREERTOS_HZ=1000` and `BT_NIMBLE_NVS_PERSIST`) so the new
   defaults apply.
2. In the MeshCore app add a device and pick `MeshCore-<name>`; enter the PIN
   when asked. The app then configures frequency, bandwidth, spreading factor
   and the name, and sends adverts.

Notes:

- Radio defaults (869.618 MHz, 62.5 kHz, SF8, CR 4/5, the MeshCore EU/UK narrow
  preset) are used until the app changes them; see *MeshCore companion* in
  menuconfig. Choose the region your hardware and licence allow.
- `ESP32_OTA_4M.csv` has a dedicated `mcstore` NVS partition (320 KB) for the
  contact table; without it the 16 KB default NVS partition is used and
  `MESHCORE_MAX_CONTACTS` should be 24 or less.
- BLE bonds survive reboots (`BT_NIMBLE_NVS_PERSIST`). Changing the PIN in the
  app applies after a reboot.
- There is no battery sensing, so the app shows 0 mV. Exporting/importing the
  private key from the app is off unless `MESHCORE_ALLOW_KEY_EXPORT` is set.
- Not implemented: the USB/WiFi transports, GPS, buzzer and sensors.

## Status display (ILI9341, optional)
With **MeshCore companion > ILI9341 SPI display** (`CONFIG_MESHCORE_DISPLAY`, on in
`sdkconfig.defaults`; set it to `n` if no display is wired) a 240x320 SPI TFT shows
three screens that rotate every few seconds: **status** (name, phone link or - while no phone
is connected - the BLE pairing PIN, radio settings, RSSI/SNR, contacts, packet counters, uptime),
**messages** (the latest direct and
channel messages with sender, hops and age) and **heard** (recent adverts). A new
message switches to the message screen for a while. The display is output only; reading
the full conversation and replying stays in the phone app.

- Wiring (esp32dev defaults, all changeable in menuconfig): MOSI 13, SCLK 14, CS 27,
  DC 26, RST 25, backlight 33, plus 3V3 and GND. The display uses the SPI host the radio
  does not use (the radio is on SPI3, so the display takes SPI2/HSPI).
- Colours, mirroring and orientation vary between modules. The default is landscape
  (320x240) with the picture rotated 90 degrees counter-clockwise relative to the
  portrait view, i.e. *Swap X and Y*, *Mirror X* and *Mirror Y* all on; portrait is
  swap off, mirror X on, mirror Y off. If red/blue are swapped toggle *BGR*, for a negative
  picture toggle *Invert colours*, for a mirrored or wrongly rotated picture change the
  swap/mirror options. The settings are only checked to compile - tune them on your module.
- LVGL's built-in fonts are ASCII only. Text is transliterated (the Danish letters become
  `ae`, `o`, `aa`, other Latin-1 letters lose their accents) and anything else, such as
  emoji, shows as `?`.
- A button on GPIO 0 (the BOOT button of most dev boards; configurable) shows the next
  screen. The first press stops all automatic screen changes - the rotation, the jump to
  a new message and the jump to the PIN when the phone disconnects - until the next
  reboot. With a backlight timeout, a press on a dark screen only wakes it.
- *Do not show message text* hides message content on the screen, and *backlight timeout*
  switches the backlight off when idle (a message or a phone connection change wakes it).
- LVGL, `esp_lvgl_port` and `esp_lcd_ili9341` are fetched by the IDF component manager
  into `managed_components/` on the first build, so that build needs network access.
  Builds without the display do not need them. It needs a chip with two SPI hosts
  (not the ESP32-C3).

Protocol tests that run on the host (no hardware): see `tools/host-tests/README.md`.

# Configuration   
![config-app](https://user-images.githubusercontent.com/6020549/162125873-556d92c4-60aa-46fb-9f6e-d2ff38858f58.jpg)

### Build as a receiver   
<img width="659" height="486" alt="Image" src="https://github.com/user-attachments/assets/da168fef-21da-42e5-b944-51ad28ca3c0e" />   
When using Arduino environment as a transmitter, use Ra01S-TX in ArduinoCode.   

### Built as a transmitter   
![config-basic-1](https://github.com/user-attachments/assets/2b40f2e0-d951-4659-b6aa-4b3618f74df5)   
When using Arduino environment as a receiver, use Ra01S-RX in ArduinoCode.   

