# Changelog

All notable changes to OpenSVX are documented here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/) and the project
uses [Semantic Versioning](https://semver.org/).

## [0.1.0] — unreleased

First functional bring-up release. Built and booted on an ESP32-D0WD-V3
(4 MB flash) with the `kv4p_v1` profile.

### Current test firmware: 0.2.0-test19

* Split SvxReflector TCP/UDP framing into a standalone, host-tested module.
* Serialize connection restarts through the reflector task and protect shared
  status snapshots and connection state.
* Split ADC input conditioning into a host-tested DSP module; initialize its
  DC estimate from the first sample to avoid a startup transient.
* Make audio worker shutdown/restart wait for all tasks and expose queue,
  transport, ADC, and codec error counters in the status page.
* Add a 120 Hz high-pass, 3.8 kHz low-pass, soft limiter, and 8-bit DAC dithering
  playback to the radio; expose local transmit audio levels in status.
* Add UDP sequence-gap Packet Loss Concealment, duplicate filtering, and a
  larger playback queue to reduce intermittent receiver dropouts.
* Improve reflector-to-radio voice with a 120 Hz high-pass, 3.8 kHz low-pass,
  softer peak control, and low-level dithering for the 8-bit DAC.
* Add radio-input low-pass filtering and a frame-level noise gate to suppress
  noise transmitted from the radio ADC while keeping voiced frames.
* Apply frame-level noise gating also after Opus decoding, before PTT and DAC,
  so low-energy reflector audio does not become continuous radio noise.
* Smooth the capture and playback noise gates across frames with a fast
  opening and gradual release to avoid robotic syllable cutoffs.

### Added

* SvxReflector protocol v2 client over plain TCP/UDP:
  * `MsgProtoVer(2,0)` handshake, HMAC-SHA1 challenge/response auth,
    `MsgServerInfo`, `MsgNodeInfoV2`, `MsgSelectTG`, `MsgTgMonitor`,
    heartbeats, `MsgTalkerStart/Stop`, node list tracking.
  * Opus 48 kHz mono, 20 ms frames, sequence numbers and UDP client id.
* SA818/SA868 driver over UART (9600 8N1):
  * `AT+DMOCONNECT`, `AT+DMOSETGROUP`, volume, filters, tail, RSSI.
  * GPIO power-down (PD) handling and configuration at boot.
* Audio engine:
  * I2S backend for codec boards (48 kHz).
  * DAC/ADC backend for kv4p-style boards: ADC continuous at 48 kHz,
    6:1 decimation to 8 kHz, direct 8-bit DAC output paced at 8 kHz.
  * Opus encode/decode, squelch/PTT logic, TX tail, DTMF detection.
* DTMF control: `*<tg>#` selects a talkgroup.
* Wi-Fi station with automatic recovery AP (`OpenSVX-XXXXXX`), generated
  AP password, DHCP server at 192.168.4.1.
* Web UI (embedded HTML/CSS/JS) with login, status, configuration, OTA and
  password tabs. PBKDF2-HMAC-SHA256 password storage, session cookies,
  CSRF header, login rate limiting.
* OTA firmware upload to the inactive partition.
* Optional SPI display (ST7735/ST7789 family) with 5x7 font.
* Serial console: `status`, `tg`, `monitor`, `volume`, `callsign`, `board`,
  `sa818`, `save`, `reboot`, `factory`.
* Data-driven board profiles: `esp32dr_simple`, `kv4p_v1`
  (also 1.7/1.7b), `kv4p_v2_0c`, `kv4p_v2_0d`, `generic`, plus per-GPIO
  overrides.
* Documentation: clean-room notes, protocol description, architecture,
  build instructions, board profiles, licensing, third-party notices.

### Fixed

* Opus component was not linked (`esp-opus` missing from `REQUIRES`).
* Embedded web asset symbols used the wrong `_binary_*` names.
* DAC continuous mode cannot run below ~19.6 kHz and conflicts with the
  ADC DMA engine on ESP32; switched to `dac_oneshot` at 8 kHz.
* ADC continuous minimum sample rate on ESP32 is 20 kHz; sample at 48 kHz
  and decimate.
* Factory reset now also erases stored web credentials so the first-boot
  password is regenerated.

### Known limitations

* Protocol v3 (TLS) and encrypted UDP are not implemented.
* SA818/SA868 and the SPI display are not yet tested on real hardware.
* OTA image is not signed.
* No audio AGC/noise suppression beyond a fixed volume gain.
