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
                           │
                           ▼
                    reflector_wire.c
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
       audio_dsp.c (ADC input conditioning)
```

## Потоки (FreeRTOS tasks)

| Task | Пріоритет | Призначення |
|---|---:|---|
| `wifi` | IDF | обробка Wi-Fi-подій |
| `reflector_tcp` | 6 | TCP-контроль, handshake, keepalive |
| `reflector_udp` | 6 | прийом UDP-аудіо, heartbeat |
| `audio_tx` | 7 | I2S or 16 kHz ADC → PCM → 16 kHz Opus → reflector |
| `audio_rx` | 7 | reflector → 16 kHz Opus decode → I2S or PCM → DAC |
| `web` | IDF | HTTP-сервер |
| `cli` | 3 | UART-консоль |
| `display` | 2 | оновлення екрана |
| `dtmf` | 5 | детектор DTMF у RX-потоці |

## Потоки даних

### TX (передача в ефір)

```
SA818 audio ──ADC 16 kHz──► PCM 16 kHz ──►
   Opus 16 kHz, 20 ms/320 samples ──►
   reflector_udp ──UDP──► SvxReflector
```

Для K4VP HT локальний звук надсилається, поки відкритий SQL і немає
віддаленого передавання. PTT SA818 керується окремим активним низьким GPIO.
Якщо протягом 60 секунд немає локальної передачі або мовця з рефлектора,
вузол автоматично вибирає ТГ 0; список моніторингу, заданий у конфігурації,
продовжує надсилатися рефлектору.
Коли в моніторованій групі починається передавання, вузол вибирає цю групу
на рефлекторі; активність інших груп не продовжує її таймер. Локальна
передача в режимі ТГ 0 вибирає налаштовану ТГ за замовчуванням.

### RX (прийом з рефлектора)

```
SvxReflector ──UDP──► reflector_udp ──Opus 16 kHz──► opus_codec ──PCM 16 kHz──►
   DAC ──► SA818 input
```

On the DAC/ADC backend, decoded PCM is sent directly to the DAC ring buffer,
without an additional lossy codec round trip. Before playback, decoded PCM is
conditioned with a 120 Hz high-pass, a 3.8 kHz low-pass, the configured volume,
and a soft limiter to reduce rumble, out-of-band energy, and harsh clipping.
8-bit DAC playback additionally uses low-level dithering to reduce quantization
distortion.
The Opus encoder and decoder in this firmware use mono 16 kHz PCM
(320 samples/20 ms). Opus packets can be decoded at a different supported
sample rate.

The KV4P radio-input path applies DC removal, a 300 Hz-class high-pass,
a 3.4 kHz low-pass, signal limiting, and frame-level noise gating. Low-energy frames are smoothly attenuated before Opus encoding instead of
being transmitted as continuous radio noise; the gate opens quickly and
releases gradually to preserve quiet syllables.

Decoded reflector frames use the same smoothed low-energy gate before PTT and
DAC output, preventing noise-only packets from reaching the radio without
abruptly cutting off quiet speech.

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
- UDP wire format SvxReflector: `reflector_wire.c` (host unit tests).
- ADC and radio-playback conditioning: `audio_dsp.c` (standalone host tests).
- Нова плата: додати `board_profile_t` у `board.c`.
- Новий протокол: реалізувати `reflector_transport_t` (v3/TLS).
