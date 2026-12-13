# Збірка та прошивка

## Вимоги

- **ESP-IDF v5.2+** (рекомендовано v5.3 або v5.4).
- Python 3.8+, CMake, ninja, git.
- USB-UART (CP210x/CH340) або вбудований USB-JTAG.

## Встановлення ESP-IDF

```bash
mkdir -p ~/esp && cd ~/esp
git clone -b v5.3.2 --recursive https://github.com/espressif/esp-idf.git
cd esp-idf
./install.sh esp32,esp32s3
. ./export.sh
```

## Збірка

```bash
cd opensvx
idf.py set-target esp32        # або esp32s3
idf.py menuconfig              # OpenSVX → параметри
idf.py build
```

## Прошивка

```bash
idf.py -p /dev/ttyUSB0 flash monitor
```

Якщо плата не входить у bootloader: затисніть **BOOT (GPIO0)** і натисніть
**EN/RST**, відпустіть BOOT.

## Перший запуск

1. Відкрийте serial-лог (115200 8N1).
2. Знайдіть рядок:
   ```
   I (xxxx) opensvx: web password: XXXXXXXXXXXX  (change it!)
   ```
3. Підключіться до Wi-Fi (AP `OpenSVX-XXXX`) або налаштуйте STA через CLI:
   ```
   cfg wifi <ssid> <password>
   cfg server <host> <port>
   cfg auth <callsign> <auth_key>
   cfg tg <tg>
   reboot
   ```
4. Відкрийте `http://<ip>/` і увійдіть (`admin` / пароль із логу).

## OTA

- Web UI → *Оновлення* → виберіть `.bin` (ESP-IDF app image).
- Або:
  ```bash
  curl -b cookie.txt -H 'X-OSVX-Request: 1' \
       --data-binary @build/opensvx.bin http://<ip>/api/ota
  ```
- Після перезавантаження застосунок сам підтверджує образ
  (`esp_ota_mark_app_valid_cancel_rollback`). Якщо новий образ не стартував —
  bootloader відкотиться.

## Налагодження

```bash
idf.py monitor          # лог
idf.py size             # розмір
idf.py partition-table  # розкладка флеша
```

## Часті проблеми

| Симптом | Причина / рішення |
|---|---|
| `region overflowed` | зменшіть `ota_0/ota_1` у `partitions.csv` |
| немає звуку | перевірте I2S GPIO у `docs/BOARD_PROFILES.md` |
| не підключається до рефлектора | перевірте `cfg server`, порт 5300/TCP+UDP |
| `auth failed` | невірний `auth_key` (пароль вузла на рефлекторі) |
| забули пароль web | recovery AP: утримуйте BOOT 5 с протягом 60 с після старту |
