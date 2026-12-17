# OpenSVX — відкритий SvxReflector-клієнт для ESP32

**[Прошити ESP32 через браузер](https://ur5kbe.github.io/svxlink-esp32/)** · [Завантажити opensvx.bin для OTA](https://ur5kbe.github.io/svxlink-esp32/firmware/opensvx.bin)

**OpenSVX** — це відкрита (clean-room) реалізація клієнта **SvxReflector** для
ESP32, призначена для радіоаматорів. Проєкт не містить коду з пропрієтарних
прошивок: протокол і поведінка реалізовані за публічною документацією
відкритого проєкту [SvxLink](https://www.svxlink.org/) та шляхом
black-box спостережень.

> **Чому не «копія»?** Прошивка `svxlink_esp32.bin` (© UT3FT) розповсюджується
> без вихідного коду. Копіювати її машинний код у відкритий проєкт не можна —
> це порушує авторське право. Ідеї, формат протоколу та поведінка не є
> об'єктом авторського права, тому їх можна реалізувати самостійно. Деталі —
> у [`docs/CLEANROOM.md`](docs/CLEANROOM.md).

## Можливості (v0.1)

- **SvxReflector protocol v2** (TCP-контроль + UDP/Opus-аудіо):
  - версія протоколу, авторизація HMAC-SHA1 за викликом;
  - вибір TG, моніторинг TG, heartbeat;
  - автоматичне перепідключення з backoff;
  - Opus моно, 20 мс кадри (8 кГц для ADC/DAC, 48 кГц для I2S).
- **Універсальна конфігурація плат** (таблиця профілів + override через NVS/web).
- **SA818 / SA868** трансивер по UART (AT-команди).
- **Web UI + REST API** з авторизацією (cookie, PBKDF2-HMAC-SHA256).
- **OTA** через web (перевірка ESP-IDF image, rollback).
- **DTMF**-керування (детектор Goertzel) і сигнали (Roger, CTCSS).
- **Дисплей** ILI9341 / ST7735 (SPI).
- **UART CLI** для діагностики.
- **Recovery AP** (BOOT/GPIO0) для відновлення доступу.

## Швидкий старт

```bash
# 1. ESP-IDF v5.2+ (інструкція: docs/BUILD.md)
. $IDF_PATH/export.sh

# 2. Збірка
cd opensvx
idf.py set-target esp32
idf.py build

# 3. Прошивка
idf.py -p /dev/ttyUSB0 flash monitor
```

При першому запуску AP: `OpenSVX` / `OpenSvx1`, вебвхід: `admin` /
`OpenSvx1`. Змініть пароль вебдоступу після входу. Уже збережені облікові
дані вебвходу зберігаються після оновлення.

## Структура

```
main/
  app_main.c        — ініціалізація та життєвий цикл
  board.c           — профілі плат і GPIO
  settings.c        — конфігурація (NVS + JSON)
  wifi_mgr.c        — Wi-Fi STA/AP, scan, SNTP
  ptt.c             — PTT, SQL, LED
  sa818.c           — SA818/SA868 UART-драйвер
  audio.c           — I2S + черги Opus
  opus_codec.c      — обгортка Opus
  reflector.c       — SvxReflector v2 клієнт
  web_server.c      — HTTP API + вбудований UI
  ota.c             — OTA
  dtmf.c            — DTMF-детектор і команди
  display.c         — ILI9341/ST7735
  cli.c             — UART CLI
docs/               — протокол, архітектура, clean-room, збірка
tools/              — mock-рефлектор і генератор web-асетів
```

## Документація

- [`docs/PROTOCOL.md`](docs/PROTOCOL.md) — формат SvxReflector v2.
- [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) — будова прошивки.
- [`docs/CLEANROOM.md`](docs/CLEANROOM.md) — як забезпечена юридична чистота.
- [`docs/BOARD_PROFILES.md`](docs/BOARD_PROFILES.md) — GPIO та профілі плат.
- [`docs/BUILD.md`](docs/BUILD.md) — збірка й прошивка.
- [`docs/LICENSING.md`](docs/LICENSING.md) — вибір ліцензії (TBD).

## Статус

Це **фундамент v0.1**: архітектура, протокол і основні модулі. Частина
апаратних деталей (I2S/дисплей на конкретній платі) потребує перевірки на
реальному залізі. Див. `TODO` у коді та [`CHANGELOG.md`](CHANGELOG.md).

## Прошивка через браузер

**[Відкрити флешер OpenSVX](https://ur5kbe.github.io/svxlink-esp32/)**.
Для OTA завантажте `opensvx.bin` з цієї сторінки та виберіть його у
вебінтерфейсі вузла на вкладці «Оновлення».

## Ліцензія

Проєкт розповсюджується за ліцензією MIT. Див. [`LICENSE`](LICENSE).

## Подяки

- [SvxLink / SvxReflector](https://github.com/sm0svx/svxlink) — відкритий
  проєкт, чия документація й протокол зробили цю роботу можливою.
- Спільноті радіоаматорів за тестування та зворотний зв'язок.
