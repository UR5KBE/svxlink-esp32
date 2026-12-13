# svxlink-esp32

Open-source ESP-IDF firmware project for an ESP32-WROOM-32S radio node using an SA818/SA868 module. The intended target is the K4VP HT v1.7b wiring shown in the supplied schematic.

## Status

**Early development; this repository does not yet contain a working SvxReflector client.** The current ESP-IDF app is a build scaffold, not a radio node, and is not useful to flash for radio operation.

The planned first target is a SvxReflector v2 node using login/password authentication and Opus audio:

- Wi-Fi network connection
- Reflector control connection and authentication
- Opus audio uplink/downlink
- SA818/SA868 UART setup
- Audio routing between the radio module and ESP32
- PTT control with transmit disabled by default and bounded transmit duration

The current code provides protocol-v2 TCP/UDP framing, authentication payload
serialization, challenge parsing, and an ESP-IDF mbedTLS HMAC-SHA1 helper. It
does not yet implement the connection state machine, Opus processing, or radio
control.

## Hardware

The supplied diagram shows an ESP32-WROOM-32S and an SA818/SA868 module with analog audio conditioning and a transistor PTT stage. GPIO assignments and the audio sampling method must be verified against the actual K4VP HT v1.7b board before a firmware release.

## Build and CI

GitHub Actions runs the portable protocol tests and builds an ESP32 scaffold
with ESP-IDF 5.3.2 on pushes to `main`, pull requests, or manual dispatch.
Successful runs publish `svxlink-esp32-scaffold` for 14 days. The artifact only
checks that the ESP-IDF project and protocol components compile; it does not
provide radio or reflector functionality.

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
