# SvxReflector protocol v2 — робочий опис

Джерело фактів: відкритий проєкт **SvxLink / SvxReflector**
(<https://github.com/sm0svx/svxlink>, GPL-2.0-or-later), файли
`src/svxlink/reflector/ReflectorMsg.h`, `ReflectorClient.*`,
`src/svxlink/svxlink/ReflectorV2Logic.*`, `src/async/core/AsyncMsg.h`,
`AsyncFramedTcpConnection.cpp`. Нижче — **опис формату**, а не копія коду.

## Транспорт

- **TCP** — контрольні повідомлення (типово порт `5300`).
- **UDP** — аудіо та heartbeat (той самий порт).

### TCP-кадрування

Кожен кадр:

```
+----------------+---------------------------+
| uint32 BE len  |  payload (len байт)       |
+----------------+---------------------------+
```

`payload = uint16 BE type + тіло повідомлення`.

### Серіалізація полів (`Async::Msg`)

| Тип | Кодування |
|---|---|
| `uint8/int8` | 1 байт |
| `uint16/int16` | 2 байти, **big-endian** |
| `uint32/int32/float` | 4 байти, **big-endian** |
| `uint64/int64/double` | 8 байт, **big-endian** |
| `std::string` | `uint16 len` + `len` байт (UTF-8) |
| `std::vector<T>` | `uint16 count` + `count` елементів |
| `std::set<T>` | як `vector` (count + елементи) |

Порядок полів = порядок у `ASYNC_MSG_MEMBERS(...)`.

## Повідомлення TCP

| Type | Назва | Поля (порядок) | Напрям |
|---:|---|---|---|
| 1 | `MsgHeartbeat` | — | обидва |
| 5 | `MsgProtoVer` | `u16 major, u16 minor` | C→S |
| 6 | `MsgProtoVerDowngrade` | `u16 major, u16 minor` | S→C |
| 10 | `MsgAuthChallenge` | `vector<u8> challenge` (20 байт) | S→C |
| 11 | `MsgAuthResponse` | `string callsign, vector<u8> digest` (20) | C→S |
| 12 | `MsgAuthOk` | — | S→C |
| 13 | `MsgError` | `string msg` | обидва |
| 100 | `MsgServerInfo` | `u16 reserved, u16 client_id, vector<string> nodes, vector<string> codecs` | S→C |
| 101 | `MsgNodeList` | `vector<string> nodes` | S→C |
| 102 | `MsgNodeJoined` | `string callsign` | S→C |
| 103 | `MsgNodeLeft` | `string callsign` | S→C |
| 104 | `MsgTalkerStart` | `u32 tg, string callsign` | S→C |
| 105 | `MsgTalkerStop` | `u32 tg, string callsign` | S→C |
| 106 | `MsgSelectTG` | `u32 tg` | C→S |
| 107 | `MsgTgMonitor` | `set<u32> tgs` | C→S |
| 108 | `MsgNodeInfo` (v1/v2 legacy) | залежить від версії | C→S |
| 111 | `MsgNodeInfoV2` | `string json` | C→S |
| 113 | `MsgTxStatus` | список статусів TX | S→C |
| 114 | `MsgStartUdpEncryption` | — | S→C |

> v2 використовує `MsgNodeInfoV2` (type 111, лише JSON). Структурований
> `MsgNodeInfo` (type 108) — старіший варіант.

## Авторизація (v2)

1. Клієнт відкриває TCP і надсилає `MsgProtoVer(2, 0)`.
2. Сервер надсилає `MsgAuthChallenge` з 20 випадковими байтами.
3. Клієнт обчислює `digest = HMAC-SHA1(key = auth_key, data = challenge)`
   (20 байт) і надсилає `MsgAuthResponse(callsign, digest)`.
4. Сервер перевіряє digest і надсилає `MsgAuthOk`.
5. Сервер надсилає `MsgServerInfo` (client_id, список нод, кодеки).
6. Клієнт надсилає `MsgNodeInfoV2` (JSON), `MsgSelectTG`, `MsgTgMonitor`.
7. Клієнт шле UDP-heartbeat, щоб сервер запам'ятав UDP-адресу.

`auth_key` — це пароль вузла в конфігурації рефлектора (не плутати з
паролем веб-інтерфейсу).

## UDP (protocol v2)

Заголовок `ReflectorUdpMsgV2`:

```
+--------+-----------+--------+-------------------+
| u16    | u16       | u16    | payload           |
| type   | client_id | seq    |                   |
+--------+-----------+--------+-------------------+
```

| Type | Назва | Payload |
|---:|---|---|
| 1 | `MsgUdpHeartbeat` | — |
| 101 | `MsgUdpAudio` | `vector<u8> opus` → `u16 len + bytes` |
| 102 | `MsgUdpFlushSamples` | — |
| 103 | `MsgUdpAllSamplesFlushed` | — |
| 104 | `MsgUdpSignalStrengthValues` | список RX |

Приклад аудіо-дейтаграми (Opus-кадр `N` байт):

```
00 65 | 12 34 | 00 07 | 00 N | <N байт Opus>
type    cli      seq     len
```

## Аудіо

- **Opus**, 1 канал. У цій прошивці кодек працює з PCM 16000 Гц, 16 біт.
- Кадр **20 мс** = 320 PCM-семплів на вході та виході кодека. Opus-пакет
  можна декодувати з іншою підтримуваною частотою PCM.
- Цільовий бітрейт за замовчуванням 24 кбіт/с (`OPUS_SET_BITRATE`, VBR).
- Складність кодування Opus встановлена на рівні 5 для кращої якості голосу
  на ESP32.
- Після `MsgTalkerStop` можуть ще надходити UDP-пакети — це нормально.

## Версії

- **v2** — TCP + UDP без шифрування UDP (ціль OpenSVX v0.1).
- **v3** — TLS на TCP, AES-128-GCM для UDP (IV = rand + client_id + counter,
  AAD = counter/client_id, tag 8 байт). Реалізація v3 — у планах.

## Джерела

- SvxLink: <https://github.com/sm0svx/svxlink>
- Документація SvxReflector: <https://www.svxlink.org/>
- Manpage: `svxreflector(1)`, `svxreflector.conf(5)`
