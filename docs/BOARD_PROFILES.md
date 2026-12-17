# Профілі плат і GPIO

OpenSVX має таблицю профілів у `main/board.c`. Будь-яке поле можна
перекрити через web (`/api/config`) або CLI — тоді значення з NVS має
пріоритет над профілем.

У вебінтерфейсі піни налаштовуються у розділі «Налаштування» → «GPIO
плати». «Профіль плати» залишає стандартне значення вибраного профілю;
зміни GPIO набирають чинності після перезавантаження пристрою.

Для профілю K4VP HT v1 SQL GPIO32 (активний низький рівень) запускає
відправлення аудіо ADC GPIO34 на рефлектор, не активуючи PTT радіо.
При отриманні й декодуванні аудіо з рефлектора GPIO18 активує PTT
низьким рівнем (у спокої — високий),
а GPIO25 виводить звук. PTT вимикається через 350 мс після останнього
декодованого кадру або при втраті з'єднання. На вкладці «Статус» видно
стан SQL, PTT і причину останнього перезапуску.

Перед підключенням радіомодуля перевірте GPIO і полярність на конкретній
платі, спочатку без випромінювання; конфігурація профілю не замінює
перевірку схеми. Причина перезапуску в попередній версії не встановлена.

## Підтверджені GPIO (з аналізу заліза ESP32DR)

З логу цільової прошивки (`board=%s variant=%s PTT=GPIO%d SQL=GPIO%d
RX_LED=GPIO%d TX_LED=GPIO%d`) для плати **esp32dr**:

| Сигнал | GPIO |
|---|---:|
| PTT | **32** |
| SQL | **33** |
| RX LED | **2** |
| TX LED | **4** |

Це єдині піни, які ми вважаємо підтвердженими. Решта — типові для
ESP32DR/ESP32 і позначені як «перевірити на залізі».

## Профіль `esp32dr_simple`

| Параметр | Значення |
|---|---|
| codec | WM8978 |
| I2S BCK / WS / DOUT / DIN / MCLK | 18 / 23 / 27 / 14 / -1 |
| I2C SDA / SCL | 21 / 22 |
| SA818 UART TX / RX / H-L | 17 / 16 / 5 |
| BOOT (recovery) | 0 |
| display | none (увімкнути в конфігу) |

## Профіль `generic`

Усі необов'язкові піни = `-1`. PTT/SQL/LED задаються користувачем.
Підходить для власних плат.

## Override через CLI

```
cfg gpio ptt 32
cfg gpio sql 33
cfg gpio rxled 2
cfg gpio txled 4
cfg gpio i2s_bck 18
cfg gpio i2s_ws 23
cfg gpio i2s_dout 27
cfg gpio i2s_din 14
cfg gpio i2c_sda 21
cfg gpio i2c_scl 22
cfg gpio trx_tx 17
cfg gpio trx_rx 16
cfg gpio trx_hl 5
cfg gpio boot 0
cfg display ili9341
cfg display_sck 18
cfg display_mosi 23
cfg display_dc 27
cfg display_cs 14
cfg display_rst 13
```

## Override через JSON

```json
{
  "board": "esp32dr_simple",
  "gpio": {
    "ptt": 32, "sql": 33, "rx_led": 2, "tx_led": 4,
    "i2s_bck": 18, "i2s_ws": 23, "i2s_dout": 27, "i2s_din": 14,
    "i2c_sda": 21, "i2c_scl": 22,
    "trx_tx": 17, "trx_rx": 16, "trx_hl": 5, "boot": 0
  }
}
```

## Активні рівні

- `sq_active_high` — SQL замикається на землю (типово `false`).
- `ptt_active_high` — полярність PTT задається профілем плати; для kv4p це `false`.
- `led_active_high` — LED активні високим (типово `true`).

Рівні задаються профілем у `main/board.c`, не через JSON.

## Дисплей

- ILI9341 (240×320) і ST7735 (128×160) по SPI.
- Піни SCK/MOSI/DC/CS/RST/backlight — у конфігу.
- Якщо піни не задані, дисплей не стартує (у лог буде попередження).
