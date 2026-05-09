# Perdolinque — кастомные команды для Meshtastic

Патч добавляет в прошивку Meshtastic модуль управления через два виртуальных
чата: **`setup`** (команды) и **`trace`** (лента трассировок).

Команды отправляются обычным текстовым сообщением в соответствующий канал
из мобильного приложения Meshtastic. На каждую команду устройство отвечает
синтетическим сообщением в этот же чат — никаких изменений в клиентском
приложении не требуется.

## Список команд

### Канал `setup`

| Команда | Что делает |
|---|---|
| `mac_aabbccddeeff` | Меняет MAC и пересоздаёт `node_num`, `user_id`, `long_name`, `short_name`, ключи Curve25519. Сохраняется в NVS. |
| `mac_rnd` | То же, но MAC случайный (locally-administered, unicast). |
| `tx_off` | Полностью блокирует передачу по LoRa (приём остаётся). |
| `tx_on` | Разблокирует передачу. |
| `traceoff` | Перестать отвечать на чужие TraceRoute-запросы (своих ответов в эфир не будет). |
| `traceon` | Снова отвечать на TraceRoute. |

### Канал `trace`

| Команда | Что делает |
|---|---|
| `on` | Включает мониторинг (по умолчанию вкл.) |
| `off` | Выключает мониторинг. |

Каждый пролетающий мимо `TRACEROUTE_APP`-пакет (который устройство видит
и может расшифровать) превращается в текстовую запись:

```
TRACE-REQ  <from> -> <to> via [hop1,hop2,...]
TRACE-RESP <from> -> <to> via [...] back [...]
```

Имена резолвятся через NodeDB (short_name → long_name → `0xXXXXXXXX`).

## Поведение при изменении MAC

В оригинальной прошивке начальная конфигурация считается из MAC:

```
node_num   = (mac[2]<<24) | (mac[3]<<16) | (mac[4]<<8) | mac[5]
owner.id   = "!%08x" % node_num
long_name  = "Meshtastic %04x" % (node_num & 0xFFFF)
short_name = "%04x" % (node_num & 0xFFFF)
```

Команда `mac_*` повторяет это вычисление и дополнительно вызывает
`crypto->generateKeyPair(...)` для Curve25519. Старые ключи теряются —
после смены MAC устройство недоступно по PKI для всех, кто его уже добавил
до этого. После смены рекомендуется перезагрузка для пересоздания BLE-имени.

## Что **не** меняется

- Физический MAC чипа (читается из efuse) — менять там нечего, идентичность
  ноды определяется сохранёнными прокол-полями.
- Каналы пользователя кроме автоматически созданных `setup`/`trace`.
- Состояние `tx_off` / `traceoff` / мониторинга `trace` **не сохраняется**
  при ребуте — это намеренно (kill-switch не должен переживать перезагрузку).

---

## Сборка

### Требования

- WSL2 Ubuntu (или нативный Linux/macOS) с Python 3.10+
- ~3 ГБ свободного места под тулчейн ESP32-S3 PlatformIO
- Git с инициализированными подмодулями

### Установка PlatformIO

```bash
sudo apt install -y python3-venv python3-pip git
python3 -m venv ~/.pio-venv
~/.pio-venv/bin/pip install -U platformio
```

### Сборка

Из WSL2 (где быстрая FS) — лучше копировать репозиторий в нативную FS,
сборка идёт **в разы быстрее**, чем из `/mnt/d`:

```bash
cp -r /mnt/d/workspace/perdolinque/firmware /tmp/firmware-build
cd /tmp/firmware-build
~/.pio-venv/bin/pio run -e heltec-wireless-tracker
```

Готовый бинарник лежит в:

```
.pio/build/heltec-wireless-tracker/firmware.bin
```

Доступные env'ы для конкретной платы Heltec Wireless Tracker:

| Env | Версия платы |
|---|---|
| `heltec-wireless-tracker` | V1.1 (рекомендуется, актуально продаётся) |
| `heltec-wireless-tracker-V1-0` | V1.0 (старая) |
| `heltec-wireless-tracker-v2` | V2 (новая, с FEM) |

Для других плат смотрите `variants/` или вывод `pio run --list-targets`.

### Извлечение бинарника на Windows

```bash
cp /tmp/firmware-build/.pio/build/heltec-wireless-tracker/firmware.bin \
   /mnt/d/workspace/perdolinque/firmware/firmware.bin
cp /tmp/firmware-build/.pio/build/heltec-wireless-tracker/bootloader.bin \
   /mnt/d/workspace/perdolinque/firmware/bootloader.bin
cp /tmp/firmware-build/.pio/build/heltec-wireless-tracker/partitions.bin \
   /mnt/d/workspace/perdolinque/firmware/partitions.bin
```

---

## Прошивка из Windows

PlatformIO в Windows ставить не нужно — достаточно `esptool` через Python.

### Установка esptool

```powershell
python -m pip install --user esptool
```

### Прошивка через esptool (PowerShell)

Подключите устройство, узнайте COM-порт (`Get-PnpDevice -Class Ports`).
Допустим, `COM10`:

```powershell
cd D:\workspace\perdolinque\firmware
python -m esptool --chip esp32s3 --port COM10 --baud 921600 write-flash `
  0x0000   .\bootloader.bin `
  0x8000   .\partitions.bin `
  0x10000  .\firmware.bin
```

Если устройство не входит в bootloader автоматически — зажмите **BOOT**,
нажмите и отпустите **RESET**, отпустите **BOOT**, повторите команду.

### Прошивка одной командой через PIO в WSL (если есть USB-passthrough)

С `usbipd-win` можно прокинуть COM-порт в WSL и шить прямо `pio run -t upload`.
Но без passthrough прошивать удобнее с Windows-стороны через esptool.

---

## Тестирование

### Serial-монитор

```powershell
python -m serial.tools.miniterm COM10 115200
```

или из WSL: `~/.pio-venv/bin/pio device monitor -p COM10 -b 115200`.

При старте в логах должно быть:

```
INFO  | Perdolinque: created channel 'setup' at index N
INFO  | Perdolinque: created channel 'trace' at index N+1
```

Если в `WARN`-строке есть `no free channel slot`, значит у вас уже 8/8
каналов занято — освободите один в клиенте.

### Через мобильный клиент

1. Подключите устройство к Meshtastic-приложению по BLE.
2. В списке каналов появятся `setup` и `trace`.
3. Откройте `setup`, отправьте `mac_rnd` — придёт ответ
   `setup OK: MAC=... id=!xxxxxxxx ...`
4. После подтверждения смены MAC — перезагрузите устройство.

### Проверочные сценарии

**MAC и идентичность:**
```
mac_021122334455
→ setup OK: MAC=021122334455 id=!22334455 short=4455 long='Meshtastic 4455'.
   Keys regenerated. Reboot recommended.
```

**Tx-killswitch:**
```
tx_off
→ setup OK: TX disabled
```
После этого ваше устройство ловит чужие пакеты, но в эфир ничего не уходит.
Проверить можно по логам соседней ноды — TraceRoute к вам не возвращается.

**Игнор TraceRoute:**
```
traceoff
→ setup OK: traceroute responses disabled
```
Чужие `TraceRoute → ваш-узел` теперь не получают reply.

**Лента трассировок:**
Откройте чат `trace`. Пусть соседняя нода делает `traceroute` к третьему узлу,
который в радиусе вашего слышания. В чате появится строка вида:
```
TRACE-REQ Alice -> Bob via [Carl]
TRACE-RESP Bob -> Alice via [Carl] back [Carl]
```

---

## Дисклеймеры / тонкости

- Команды на `setup`-канал летят и в эфир тоже (сначала `handleReceived`,
  потом `Router::send`), потому что сама архитектура Meshtastic такая.
  Если эфир критичен — задайте `setup`-каналу собственный PSK через клиент,
  тогда повторно их никто кроме вас не расшифрует. Альтернатива — сначала
  отправить `tx_off`, и потом все последующие команды останутся локально.
- Каналы `setup`/`trace` создаются автоматически при первом старте прошивки,
  если у вас < 8 каналов. PSK по умолчанию `[0x01]` — стандартный default,
  поменяйте в клиенте на свой.
- При смене MAC текущий BLE-pairing сохраняется до перезагрузки. После
  ребута имя BLE-устройства будет соответствовать новому `short_name`.
