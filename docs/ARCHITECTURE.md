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
| `audio_tx` | 7 | I2S mic → Opus → reflector |
| `audio_rx` | 7 | reflector → Opus decode → I2S |
| `web` | IDF | HTTP-сервер |
| `cli` | 3 | UART-консоль |
| `display` | 2 | оновлення екрана |
| `dtmf` | 5 | детектор DTMF у RX-потоці |

## Потоки даних

### TX (передача в ефір)

```
MIC ──I2S──► audio_tx ──PCM 20мс──► opus_codec ──Opus──►
   reflector_udp ──UDP──► SvxReflector
```

PTT вмикається, коли відкритий SQL (або VOX) і немає вхідного аудіо.
Для SA818 PTT — це команда по UART, для решти плат — GPIO.

### RX (прийом з рефлектора)

```
SvxReflector ──UDP──► reflector_udp ──Opus──► opus_codec ──PCM──►
   audio_rx ──I2S──► codec ──► динамік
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
