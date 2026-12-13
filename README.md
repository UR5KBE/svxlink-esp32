# svxlink-esp32

## [Flash firmware from browser](https://ruslankozodoy-debug.github.io/svxlink-esp32/)

Open-source ESP-IDF firmware project for an ESP32-WROOM-32S radio node using an SA818/SA868 module. The intended target is the K4VP HT v1.7b wiring shown in the supplied schematic.

## Status

**Recovery firmware status:** the first build starts an `SVXLink-ESP32`
configuration AP and web interface. Radio and reflector startup are temporarily
disabled until the boot-loop hardware issue is resolved with live field testing.

The planned first target is a SvxReflector v2 node using login/password authentication and Opus audio:

- Wi-Fi network connection
- Reflector control connection and authentication
- Opus audio uplink/downlink
- SA818/SA868 UART setup
- Audio routing between the radio module and ESP32
- PTT control with transmit disabled by default and bounded transmit duration

The firmware provides:

- Wi-Fi station mode with an open `SVXLink-ESP32` configuration AP when no SSID is saved
- HTTP configuration UI at `http://<device-ip>/` or `http://192.168.4.1/`
- SvxReflector v2 login/password authentication with HMAC-SHA1
- TCP control messages and UDP v2 audio packets
- Opus 16 kHz mono encode/decode
- SA818/SA868 UART setup
- ADC/DAC analog audio bridge
- PTT GPIO control
- Configurable GPIO, frequency, CTCSS, talk group, volume, and bitrate

## Hardware

The supplied diagram shows an ESP32-WROOM-32S and an SA818/SA868 module with analog audio conditioning and a transistor PTT stage. GPIO assignments and the audio sampling method must be verified against the actual K4VP HT v1.7b board before a firmware release.

Default K4VP HT v1.7/v1.7b GPIO values are: PTT 18, SQL 32, UART TX/RX 17/16,
power-down 19, DAC TX 25, and ADC RX 34. All values can be changed in the web interface before the node
is restarted.

## Firmware updates

The node web interface accepts a raw `svxlink_esp32.bin` file at
`/api/ota`. The firmware partition table contains two OTA slots.

GitHub Pages can flash a new board directly with a compatible browser:

**[Open the SVXLink ESP32 browser flasher](https://ruslankozodoy-debug.github.io/svxlink-esp32/)**

1. Open the repository's GitHub Pages flash page.
2. Connect the ESP32 over USB.
3. Select **Connect and flash**.

## Build and CI

GitHub Actions runs the portable protocol tests and builds the ESP32 firmware
with ESP-IDF 5.3.2 on pushes to `main`, pull requests, or manual dispatch.
successful runs publish `svxlink-esp32-firmware` for 14 days.

Run the portable tests locally (no ESP-IDF required) with:

```sh
sh tests/run-native.sh
```

Build locally with ESP-IDF 5.3.2:

```sh
. "$HOME/esp/esp-idf/export.sh"
idf.py set-target esp32
idf.py build
```

The attached `svxlink_esp32.bin` is a prebuilt ESP-IDF image, not source code;
it is not included in this repository.

## License

MIT. See [LICENSE](LICENSE).
