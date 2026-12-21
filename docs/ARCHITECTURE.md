# Архітектура OpenSVX

```
                    ┌─────────────────────────────┐
                    │           app_main          │
                    └──────────────┬──────────────┘
        ┌───────────────┬──────────┼──────────┬───────────────┐
        ▼               ▼          ▼          ▼               ▼
   settings        wifi_mgr     board       cli            display
   (NVS/JSON)      (STA/AP)   (GPIO map)  (UART0)         (SPI LCD)
        │               │          │
        │               │          ▼
        │               │        ptt.c ──► GPIO PTT/SQL/LED
        │               │          │
        │               │          ▼
        │               │       sa818.c ──► UART2 трансивер
        │               │
        ▼               ▼
   web_server ◄──────► reflector.c ◄──────► TCP/UDP (SvxReflector v2)
        │                 │
        │                 ▼
        │             opus_codec.c
        │                 │
        ▼                 ▼
      ota.c            audio.c (I2S + черги)
        │                 │
        └─────────┬───────┘
                  ▼
               dtmf.c (Goertzel)
```

## Потоки (FreeRTOS tasks)

| Task | Пріоритет | Призначення |
|---|---:|---|
| `wifi` | IDF | обробка Wi-Fi-подій |
| `reflector_tcp` | 6 | TCP-контроль, handshake, keepalive |
| `reflector_udp` | 6 | прийом UDP-аудіо, heartbeat |
| `audio_tx` | 7 | I2S PCM or 16 kHz ADC → IMA ADPCM → PCM → 48 kHz Opus → reflector |
| `audio_rx` | 7 | reflector → 48 kHz Opus decode → I2S PCM or 16 kHz IMA ADPCM → DAC |
| `web` | IDF | HTTP-сервер |
| `cli` | 3 | UART-консоль |
| `display` | 2 | оновлення екрана |
| `dtmf` | 5 | детектор DTMF у RX-потоці |

## Потоки даних

### TX (передача в ефір)

```
SA818 audio ──ADC 16 kHz──► IMA ADPCM frame ──► PCM 16 kHz ──►
   resample 48 kHz ──► Opus 20 ms/960 samples ──►
   reflector_udp ──UDP──► SvxReflector
```

Для K4VP HT локальний звук надсилається, поки відкритий SQL і немає
віддаленого передавання. PTT SA818 керується окремим активним низьким GPIO.

### RX (прийом з рефлектора)

```
SvxReflector ──UDP──► reflector_udp ──Opus──► opus_codec ──PCM 48 kHz──►
   resample 16 kHz ──► IMA ADPCM frame ──► PCM 16 kHz ──► DAC ──► SA818 input

On the DAC/ADC backend, IMA ADPCM is an internal 16 kHz radio-side frame
format (320 samples/20 ms); the analog ADC/DAC remains PCM. Each ADPCM frame
has a 4-byte little-endian predictor/index header and 4-bit IMA nibbles.
SvxReflector continues to carry only mono 48 kHz Opus frames (960 samples/20 ms).
```

Якщо надходить аудіо від іншого вузла, локальний TX блокується
(напівдуплекс), поки не прийде `MsgTalkerStop` + flush.

## Конфігурація

- `settings.c` зберігає один JSON-блоб у NVS (namespace `opensvx`, ключ `cfg`).
- Структура `opensvx_config_t` — дзеркало JSON; поля з валідацією.
- Override GPIO: якщо поле в конфігу >= 0, воно перекриває профіль плати.
- Секрети (пароль веб, auth_key) зберігаються окремо й не віддаються в API.

## Безпека

- Веб-пароль: PBKDF2-HMAC-SHA256, випадкова сіль 16 байт, 10000 ітерацій.
- Сесія: випадковий 32-байтовий токен у RAM, cookie `OSVXSESSION`,
  `HttpOnly; SameSite=Strict`.
- CSRF: для зміни стану обов'язковий заголовок `X-OSVX-Request: 1`.
- OTA: перевірка `0xE9`, проєкту, чипа, версії; rollback через `otadata`.
- Recovery AP: тільки локально, з підтвердженням у вікні 60 с.
- Немає прихованих бекдорів і «магічних» паролів.

## Розширення

- Новий кодек: `opus_codec.c` (інтерфейс `opus_codec_*`).
- Нова плата: додати `board_profile_t` у `board.c`.
- Новий протокол: реалізувати `reflector_transport_t` (v3/TLS).
