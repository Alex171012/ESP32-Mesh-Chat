# INSTRUCTIONS — как запускать, проверять и прошивать

Практическая инструкция по текущему состоянию проекта. Для теории —
`README.md` и `docs/WORKFLOW.md`; для этапов — `docs/stages/README.md`.

> **Сейчас:** ветка `serial-only`. Клиент (этапы 1–8) готов, BLE-история
> в тэге `ble-baseline`. **Следующий шаг — H2s**: serial-шлюз по USB
> (`protocol/SERIAL_API.md`).

---

## 0. Подготовка окружения (один раз на сессию)

`pio`, `git` и `gcc` **не в PATH** по умолчанию. Перед любой командой:

```powershell
$env:Path = [Environment]::GetEnvironmentVariable("Path","Machine") + ";" + [Environment]::GetEnvironmentVariable("Path","User")
$env:PYTHONIOENCODING = "utf-8"
Set-Location "C:\Users\Aleksandr\Desktop\Project_ESPchat"
```

Без `PYTHONIOENCODING=utf-8` PlatformIO падает с `UnicodeEncodeError`
на русской локали.

| Инструмент | Где лежит | Нужно? |
|---|---|---|
| PlatformIO | `C:\Users\Aleksandr\.platformio\penv\Scripts\pio.exe` | да (полный путь) |
| MinGW g++ | winget `BrechtSanders.WinLibs.POSIX.UCRT` | да (для `pio test`) |
| Git | в PATH | да |
| **Python (для сервера клиента)** | **bundled DSH-runtime**, НЕ в системном PATH | см. §5.1 |
| Node.js | системного нет; bundled в DSH-runtime | нет (сервер на Python) |

**Важно:** системного `python`/`node` **нет**. `python` в PATH — это
заглушка Microsoft Store («Python was not found»). Рабочий Python 3.12 и
Node 24 лежат **внутри DSH-runtime** (`C:\Users\Aleksandr\.dsh\dsh-runtimes\…`)
и в обычный PATH не видны. Для сервера клиента — см. §5.1.

---

## 1. Тесты логики (L1 + L2) — без железа

Проверяют `mesh_core`: пакеты, TTL, дедупликацию, петли, маршрут,
сценарий 1→2→3, отсутствие шторма.

```powershell
Set-Location "C:\Users\Aleksandr\Desktop\Project_ESPchat\firmware"
& "C:\Users\Aleksandr\.platformio\penv\Scripts\pio.exe" test `
    -e native_packet -e native_relay -e native_nodes -e native_sim
```

**Ожидаемый результат:**

```text
native_packet  test_packet  PASSED
native_relay   test_relay   PASSED
native_nodes   test_nodes   PASSED
native_sim     test_sim     PASSED
29 test cases: 29 succeeded
```

**Куда смотреть:**
- каждый тест — `firmware/test/<имя>/<имя>.cpp`
- логика — `firmware/lib/mesh_core/`
- если упал — строка `test_xxx.cpp:NN` указывает на конкретный assert

**Ловушка:** окружения разделены (`native_packet`, `native_relay`, …),
потому что у каждого test-файла свой `main()`. Общее `-e native` даёт
`multiple definition of main`.

---

## 2. Сборка прошивки — без прошивания

```powershell
Set-Location "C:\Users\Aleksandr\Desktop\Project_ESPchat\firmware"
& "C:\Users\Aleksandr\.platformio\penv\Scripts\pio.exe" run -e esp32c3
```

**Ожидаемый результат:** `SUCCESS`, примерно `RAM 15%`, `Flash 90%`.

Артефакты — `firmware/.pio/build/esp32c3/firmware.bin`.

---

## 3. Прошивка платы ⚠️ требует согласования

**Прошивка плат — отдельное согласование каждый раз**
(`ESP32_C3_Mesh_Chat_Project_Plan.md` §9.3). Не выполнять без разрешения.

```powershell
# Плата должна быть на COM5. Если другой порт — подставить свой.
Set-Location "C:\Users\Aleksandr\Desktop\Project_ESPchat\firmware"
& "C:\Users\Aleksandr\.platformio\penv\Scripts\pio.exe" run -e esp32c3 -t upload --upload-port COM5
```

**Ожидаемый результат:** `Hash of data verified`, `SUCCESS`,
`Hard resetting via RTS pin...`.

**Если порт не тот:** список портов —

```powershell
[System.IO.Ports.SerialPort]::GetPortNames()
# или
& "C:\Users\Aleksandr\.platformio\penv\Scripts\pio.exe" device list
```

На этой машине: **COM5** — плата (`USB VID:PID=303A:1001`, USB-JTAG
ESP32-C3). COM3/COM4 — Bluetooth-порты Windows, их не трогать.

---

## 4. Логи платы (Serial)

```powershell
Set-Location "C:\Users\Aleksandr\Desktop\Project_ESPchat\firmware"
& "C:\Users\Aleksandr\.platformio\penv\Scripts\pio.exe" device monitor --port COM5 --baud 115200
```

Выход — `Ctrl+C`. **Монитор держит порт** — перед прошивкой его надо
закрыть.

**Ожидаемый лог при старте:**

```text
[boot] ESP32-C3 Mesh Chat
[node] id=0xXXXX session=0xYYYY
[espnow] init ok
[serial] ready node=0xXXXX
{"t":"ready","node":59144,"session":4660}
```

Потом каждые 10 с узел шлёт `HELLO` (в лог ничего не пишет).
Строка `{"t":"ready",...}` — это уже JSON для клиента (SERIAL_API §4.2),
ее обязан игнорить/парсить фильтр `{`.

**Куда смотреть:**
- `setup()` — `firmware/src/main.cpp` (~строка 410)
- если логи **не видны** — в `platformio.ini` должны стоять флаги
  `-DARDUINO_USB_MODE=1 -DARDUINO_USB_CDC_ON_BOOT=1` (без них `Serial`
  идёт в UART0 GPIO20/21, куда ничего не подключено)
- `ESP-ROM:...` и `Guru Meditation` — вывод ROM/паники, видны всегда

**Если `Guru Meditation Error` и перезагрузка:**

| Ошибка | Причина | Что делать |
|---|---|---|
| `Instruction access fault`, `MEPC=0`, до `[boot]` | несовместимый NimBLE | нужен `NimBLE-Arduino@^2.3.0` (1.4.x падает на ESP-IDF 5.4) |
| Нет `[boot]`, но LED мигает | Serial не в USB | проверить флаги `ARDUINO_USB_MODE=1` |
| `Load access fault` | битая сборка | `Remove-Item .pio\build\esp32c3 -Recurse` и пересобрать |

---

## 5. Веб-клиент (H2s — следующий шаг)

### 5.1. Запуск сервера

Web Serial требует **защищённого контекста** — `file://` не годится
(`SERIAL_API.md` §1). Нужен `http://localhost`.

**Проще всего:** двойной клик по `start.cmd` в корне проекта — поднимет
сервер и откроет клиент (`?mock=0`). Скрипт ищет Python в PATH
(`py -3`, затем `python`); bundled Python из DSH-runtime — только запасной
вариант для машин без Python в PATH. Вручную то же самое:

```powershell
py -3 -m http.server 5500 --directory "C:\Users\Aleksandr\Desktop\Project_ESPchat\web"
# или, если py нет: python -m http.server 5500 --directory "...\web"
```

(Альтернатива — bundled Node с `http.server`; Live Server в VS Code —
тоже работает.)

Проверка: `http://localhost:5500/` → 200, title «Mesh Chat».

**Удобнее — поднять как фоновую задачу DSH** (переживает команды и
доступен в браузере), либо оставить окно с командой выше открытым.

### 5.2. Открыть клиент

В **Chrome/Edge** (не Firefox/Safari — нет Web Serial):

- `http://localhost:5500/` — **заглушка** (`mock.js`): три узла, потери,
  маршрут. Работает **без платы**, для проверки интерфейса.
- `http://localhost:5500/?mock=0` — **реальный serial** (`serial.js`,
  этап 10 реализован): подключение к платам по USB (COM), выбор порта в
  диалоге Web Serial. Диалог сначала фильтрует VID 303A; если пусто —
  повторный клик «Подключить» покажет все COM-порты.
- `http://localhost:5500/?demo=1` — демо-режим: лента наполнена примерами.
- `http://localhost:5500/?diag=1` — подсветка рамками (отладка адаптива).

### 5.3. Что проверяем на H2s (одна плата, USB)

1. В Serial видно `[serial] ready` + строка `{"t":"ready",...}`.
2. В Chrome → `?mock=0` → кнопка «Подключить по USB» (жест пользователя —
   автоподключение невозможно, `SERIAL_API.md` §1).
3. В диалоге выбрать COM-порт платы (USB VID:PID `303A:1001`).
4. Обмен `ping`/`pong` (ожидаемо единицы–десятки мс).
5. Логи платы (`[boot]`, `[node]`, ...) не ломают парсер — фильтр `{`.
6. ESP-NOW в проверке не участвует — других плат нет.

**Куда смотреть (после реализации этапа 10):**
- статус линка — `web/js/ui/status.js` → `renderConnection`
- пинг/порт — блок «Пинг / Порт / Время сессии»
- команды клиента → шлюза — `web/js/app.js`
- приём на плате — `firmware/src/serial_gateway.cpp` (построчный парсер
  до `\n`), отправка — `serial_gateway_send_json`

**Порядок H2s:**
1. Написать этап 10 — реальный `serial.js` (Web Serial: `requestPort`,
   115200 8N1, построчный `protocol.js`, `ping/pong`, обработка
   `connect`/`disconnect` без автооткрытия чужого порта).
2. Написать `serial_gateway.*` (парсер `\n`, фильтр `{`, `ready` при старте).
3. Удалить NimBLE из `platformio.ini`/`sdkconfig.defaults`, выключить BT.
4. Подключиться, проверить `ready` + `ping/pong` + `nodes` + `get_name`.
5. Закоммитить + создать `docs/stages/client-10-serial.md`.

---

## 6. Быстрая сводка команд

```powershell
# подготовка
$env:Path = [Environment]::GetEnvironmentVariable("Path","Machine") + ";" + [Environment]::GetEnvironmentVariable("Path","User")
$env:PYTHONIOENCODING = "utf-8"
Set-Location "C:\Users\Aleksandr\Desktop\Project_ESPchat"
$pio = "C:\Users\Aleksandr\.platformio\penv\Scripts\pio.exe"

# тесты (всегда, перед коммитом кода)
Set-Location firmware
& $pio test -e native_packet -e native_relay -e native_nodes -e native_sim

# сборка (без прошивания)
& $pio run -e esp32c3

# прошивка ⚠️ только с согласования
& $pio run -e esp32c3 -t upload --upload-port COM5

# логи
& $pio device monitor --port COM5 --baud 115200

# клиент (системного python нет — bundled DSH-runtime)
$py = "C:\Users\Aleksandr\.dsh\dsh-runtimes\dsh-primary-runtime\dependencies\python\python.exe"
& $py -m http.server 5500 --directory ..\web
# → http://localhost:5500/

# git
Set-Location ..
git add -A
git commit -q -F ".git\COMMIT_MSG_TMP.txt"
Remove-Item ".git\COMMIT_MSG_TMP.txt"
git push origin main
```

---

## 7. Что дальше (карта)

| # | Что | Зависит от | Статус |
|---|---|---|---|
| 1 | **H2s**: реальный `serial.js` + `serial_gateway` по USB | плата 1 | ⬜ **сейчас** |
| 2 | ESP-NOW вживую: прямая передача, RSSI | плата 2 | ⬜ |
| 3 | BLE + ESP-NOW одновременно (самый рискованный) | плата 2 | ⬜ |
| 4 | H3: демо 1→2→3, показ маршрута | плата 3 | ⬜ |
| 5 | Этап 9 клиента закрыт | п.1 | ⬜ |

**Перед H2:** нужна ли вторая плата? **Нет** — H2 делается на одной.

**Ловушка H3** (`TEST_PLAN` §4): если узел 3 слышит узел 1 напрямую,
маршрут будет прямым и ретрансляция не покажется. Заложить в сценарий
заранее: разнести платы физически или запретить прямой канал.

---

## 8. Частые проблемы

| Симптом | Причина | Решение |
|---|---|---|
| `pio: not recognized` | PATH не восстановлен | §0 |
| `UnicodeEncodeError` | нет `PYTHONIOENCODING` | §0 |
| `'gcc' is not recognized` | нет MinGW в PATH | §0 (winget уже ставил) |
| `Not a PlatformIO project` | не в `firmware/` | `Set-Location firmware` |
| `multiple definition of main` | все тесты в одном env | использовать 4 env по отдельности |
| Логи платы пустые | Serial в UART0 | `-DARDUINO_USB_MODE=1 -DARDUINO_USB_CDC_ON_BOOT=1` |
| `serial` не предлагает порт | `file://` или не Chrome / кабель charge-only | `http://localhost` + Chrome + data-кабель |
| Порт занят | клиент/монитор держит COM | закрыть порт в клиенте и `device monitor` |
| Пуш падает `Win32 error 5` | нет полного доступа DSH | `WORKFLOW.md` §3.3 |
| Плата не прошивается | монитор держит порт | закрыть `device monitor` |
