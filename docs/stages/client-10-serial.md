# Этап 10 — serial-шлюз по USB (Web Serial + `serial_gateway`)

Самодостаточное задание. Ветка `serial-only`, контракт —
`protocol/SERIAL_API.md`. BLE-история в тэге `ble-baseline`.
Код пока не тронут: `ble_gateway.*`, `ble.js`, NimBLE ждут замены.

## Цель

Плата отвечает по USB-CDC строками JSON (`\n`), клиент подключается
по Web Serial. Критерии: в порту `{"t":"ready",...}`, `ping/pong`
единицы–десятки мс, логи не ломают парсер, порт один на всех.

## Что прочитать

1. `protocol/SERIAL_API.md` (§1–4, §6) — транспорт, `ready`, фильтр `{`.
2. `docs/ARCHITECTURE.md` (§3, §5) — `serial_gateway`, поток данных.
3. `docs/INSTRUCTIONS.md` (§4–5, H2s) — как проверять.
4. `docs/TEST_PLAN.md` (§4, H2s) — критерии.

## Что сделать

### 10а. Прошивка (`firmware/src/serial_gateway.*`)

- Построчный парсер: накапливать до `\n`, обрезать `\r`, игнорить пустые
  и не-`{` строки (это логи).
- Лимит строки 512 байт, иначе `{"t":"err","code":"malformed"}`.
- Те же команды: `send/nodes/ping/get_name/set_name/clear_name`
  (текст ≤179 байт, иначе `text_too_long`; имя ≤24 байт, иначе
  `name_too_long`).
- При старте и при открытии порта слать
  `{"t":"ready","node":<id>,"session":<sess>}\n`.
- Все исходящие — `Serial.println(json)` (ровно одна строка + `\n`).
- Никаких `delay()` в loop, только `millis()`-таймеры и неблокирующее
  чтение (`while (Serial.available())`).
- Доделать `Preferences` (NVS) для имени заодно.
- Удалить `ble_gateway.*`, NimBLE из `platformio.ini`,
  BT-флаги из `sdkconfig.defaults`, добавить `btStop()` /
  `esp_bt_controller_mem_release`.

### 10б. Клиент (`web/js/transport/serial.js` + `protocol.js`)

- Новый `serial.js` с тем же контрактом, что `mock.js`:
  `connect/disconnect/send/getNodes/getName/setName/clearName/ping`,
  события `msg/status/nodes/link/name/err`.
- `connect()` — только по клику: `navigator.serial.requestPort()`,
  `open({baudRate:115200})`, `TextDecoder`-ридер, деление по `\n`,
  парс только строк с `{`.
- `disconnect()` — закрыть ридер/райтер/порт; обработать события
  `connect`/`disconnect` порта (предложить «Переподключить», без
  автооткрытия чужого порта).
- `link` вместо `ble`: `{connected, port}`.
- Упростить `protocol.js` до построчного парсера (старые SOF/CRC —
  только в тэге).
- `config.js`: baud 115200, `?mock=0` → serial.
- `status.js`: показывать порт + пинг вместо MTU.

## Проверка (H2s, одна плата)

1. В мониторе: `[serial] ready` + строка `{"t":"ready",...}`.
2. Закрыть монитор (порт один!), открыть `http://localhost:5500/?mock=0`.
3. «Подключить по USB» → выбрать COM → `ready` в шапке, `link: connected`.
4. `ping/pong` — единицы–десятки мс; `nodes`; `get/set/clear_name`.
5. Набрать `{"t":"ping","id":7}` руками в терминале → `{"t":"pong","id":7}`.
6. `send` на одной плате → `accepted → sent → failed` (~5 с, «нет соседей»).

## Ловушки

- Порт держит только один: клиент ИЛИ монитор ИЛИ upload. «Порт занят» —
  закрыть лишнее, это норма USB-CDC.
- DTR/RTS перезагружают плату при открытии порта — клиент должен ждать
  `ready` заново и обновлять сессию.
- Charge-only кабель не даст порта — нужен data-кабель.
- `file://` и не-Chromium не дадут Web Serial — только `http://localhost`
  + Chrome/Edge на десктопе.

## Готово, когда

- [ ] `ready` + `ping/pong` + `nodes` + имя по USB работают
- [ ] Логи не ломают парсер (фильтр `{` с обеих сторон)
- [ ] NimBLE/BLE удалены из сборки, BT выключен
- [ ] `docs/stages/README.md` и `TODO_NOW.md` обновлены, коммит+пуш
