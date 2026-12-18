# ESP32-C3 Mesh Chat

Текстовая чат-сеть на трёх платах **ESP32-C3 SuperMini** без интернета,
Wi-Fi-роутера и сотовой связи. Связь между платами — **ESP-NOW**, связь
компьютера с платой — **USB (Web Serial)**. Все платы прошиты одной и
той же прошивкой; та, к которой подключён клиент по USB, временно
работает как шлюз.

Клиент — веб-приложение, открываемое в Chromium (Windows/Linux/macOS).
Это статические HTML/CSS/JS: сборка не нужна, но нужен локальный сервер
(`http://localhost`), потому что `file://` не является защищённым контекстом.

> **Статус (ветка `serial-only`, 2026-12-18):** BLE удален (история в тэге
> `ble-baseline`). Serial-шлюз и `serial.js` реализованы (этап 10 / H2s ✅),
> `mesh_core` — 35/35 тестов. Две платы ESP32-C3 SuperMini вживую видят друг
> друга и обмениваются сообщениями по ESP-NOW (discovery + broadcast ✅);
> транспорт заменён на USB, потому что одно радио C3 — BLE+ESP-NOW
> конфликтуют. На SuperMini мощность TX ограничена 10 dBm
> (`MESH_ESPNOW_TX_POWER`): у этого клона антенна вплотную к кварцу, и на
> полной мощности ESP-NOW кадры не проходят (см. MESH_PROTOCOL §5).

---

## Документы

| Документ | Содержание |
|---|---|
| [PROJECT_PLAN](ESP32_C3_Mesh_Chat_Project_Plan.md) | Основной план: цели, этапы, критерии готовности, риски |
| [MESH_PROTOCOL](protocol/MESH_PROTOCOL.md) | Формат пакетов, ID, TTL, дедупликация, маршрут, ACK |
| [SERIAL_API](protocol/SERIAL_API.md) | USB-строки JSON, `ready`, правила поведения |
| [ARCHITECTURE](docs/ARCHITECTURE.md) | Схема, границы модулей, потоки данных |
| [TEST_PLAN](docs/TEST_PLAN.md) | Три уровня проверок, критерии готовности |
| [WEB_CLIENT_PLAN](docs/WEB_CLIENT_PLAN.md) | План клиента: структура, этапы, ограничения платформ |
| [WORKFLOW](docs/WORKFLOW.md) | Репозиторий, правила коммитов, начало работы в новом чате |

Читать в этом порядке. `WORKFLOW.md` — первым, если начинается новый чат.
`docs/INSTRUCTIONS.md` — если нужно запустить и проверить.

---

## Структура репозитория

```text
Project_ESPchat/
├── firmware/
│   ├── platformio.ini        ← окружения: native (тесты) + esp32c3 (прошивка)
│   ├── sdkconfig.defaults    ← пустой (BT выключен намеренно)
│   ├── lib/mesh_core/        ← логика БЕЗ Arduino и ESP-IDF (packet, relay, …)
│   ├── src/                  ← main, serial_gateway, espnow_link, config
│   └── test/                 ← test_packet, test_relay, test_nodes, test_sim
├── web/
│   ├── index.html
│   ├── css/                  ← base, layout, components
│   ├── js/
│   │   ├── ui/               ← chat, nodes, route, status
│   │   └── transport/        ← serial.js и mock.js
│   └── serve.cmd             ← локальный сервер (см. docs/INSTRUCTIONS.md §5.1)
├── protocol/                 ← SERIAL_API, MESH_PROTOCOL
├── docs/                     ← WORKFLOW, TEST_PLAN, ARCHITECTURE, WEB_CLIENT_PLAN
│   └── stages/               ← client-01…08 (самодостаточные задания)
├── ESP32_C3_Mesh_Chat_Project_Plan.md
└── README.md
```

---

## Репозиторий

Проект ведётся в публичном репозитории
[Alex171012/ESP32-Mesh-Chat](https://github.com/Alex171012/ESP32-Mesh-Chat).
Работа идёт в ветке `main`.

**Правило:** коммит и пуш после каждого логического блока — законченного
изменения, а не каждого сохранения файла. Пуш сразу после коммита
обязателен: непушенные коммиты легко потерять.

**Порядок коммита** (PowerShell не поддерживает heredoc, поэтому
сообщение пишется в файл):

```powershell
Set-Location "C:\Users\Aleksandr\Desktop\Project_ESPchat"
git add -A
git commit -q -F ".git\COMMIT_MSG_TMP.txt"
Remove-Item ".git\COMMIT_MSG_TMP.txt"
git push origin main
```

**Вывод git идёт в stderr.** PowerShell показывает его как
`NativeCommandError` — это не ошибка. Признак успеха — `exit code: 0`.

**Перед коммитом** проверять, что не попали секреты и реальные
MAC-адреса: репозиторий публичный, а `node_id` выводится из MAC.
Подробно — в [WORKFLOW](docs/WORKFLOW.md) §3.2.

Инструменты: Git 2.56.0.4 (`C:\Program Files\Git\cmd`), GitHub CLI 2.104.0
(`C:\Program Files\GitHub CLI\gh.exe`), вход через `gh auth login`.

---

## Окружение

Проверено на текущей машине (Windows 11):

- PlatformIO Core **6.2.0**
- Платформа Espressif 32 **8.0.0**, компилятор riscv32-esp **14.2.0**
- Arduino-ядро 3.3.12
- Сборка тестового проекта для ESP32-C3 — **успешно**

### Важные особенности запуска

**`pio` не прописан в PATH.** Вызывать по полному пути:

```powershell
$env:PYTHONIOENCODING = "utf-8"
& "C:\Users\Aleksandr\.platformio\penv\Scripts\pio.exe" run
```

Переменная `PYTHONIOENCODING=utf-8` **обязательна**: на русской локали без
неё PlatformIO падает с `UnicodeEncodeError`.

**Тулчейн лежит вне проекта** — в `C:\Users\Aleksandr\.platformio`
(≈4,2 ГБ). Агенту нужен доступ и к этой папке, иначе сборка невозможна.

**Файлы конфигурации писать без BOM.** PowerShell 5.1 в режиме
`Set-Content -Encoding UTF8` добавляет BOM, из-за чего PlatformIO выдаёт
`InvalidProjectConfError`. Использовать
`[System.IO.File]::WriteAllText()` с `UTF8Encoding($false)`.

| Что | Состояние |
|---|---|
| Git | 2.56.0.4, в PATH |
| GitHub CLI | 2.104.0, вход выполнен |
| PlatformIO Core | 6.2.0, **не в PATH** |
| VS Code | расширения: C/C++, PlatformIO IDE |
| Python | системного **нет**; рабочий — bundled в DSH-runtime (для сервера клиента) |
| Node.js | системного **нет**; bundled в DSH-runtime — серверу не нужен |
| USB-serial | **обнаружен**: COM5 (USB-JTAG `303A:1001`) |
| МинGW g++ | установлен (winget) — нужен для `pio test -e native*` |

**Платы:** 2 подключены (COM5 `0xE808` и COM7 `0xB0F8`), прошиты одной
прошивкой, видят друг друга по ESP-NOW и обмениваются сообщениями.

---

## Порядок работы (где мы сейчас)

Выполнено:

1. ✅ Локальный сервер и каркас клиента — **без железа**.
2. ✅ Интерфейс на заглушке: сценарий 1→2→3, статусы, панель узлов (этапы 1–8).
3. ✅ Скелет прошивки и `platformio.ini`.
4. ✅ `mesh_core` реализован и покрыт тестами — **35/35 PASSED**.
5. ✅ Сценарий 1→2→3 проверен в симуляторе (`test_sim`).
6. ✅ H1: плата прошита, Serial работает, `espnow` поднимается
   (BLE-история в тэге `ble-baseline`).
7. ✅ H2s: serial-шлюз по USB + `serial.js` (этап 10).
8. ✅ Две платы вживую по ESP-NOW: discovery + broadcast в обе стороны
   (2026-12-18; на SuperMini TX power ограничен 10 dBm, см. MESH_PROTOCOL §5).

Дальше (ветка `serial-only`):

9. ⬜ Три платы: демонстрация 1→2→3 (H3).

Клиент и прошивка независимы: связаны только контрактом
[SERIAL_API](protocol/SERIAL_API.md). Подробнее —
[WEB_CLIENT_PLAN](docs/WEB_CLIENT_PLAN.md) §8,
[TEST_PLAN](docs/TEST_PLAN.md).

### Как запускать и проверять

Подробная инструкция — [docs/INSTRUCTIONS.md](docs/INSTRUCTIONS.md).
Кратко:

- **Тесты (без железа):** `pio test -e native_packet -e native_relay -e native_nodes -e native_sim` из `firmware/`.
- **Сборка прошивки:** `pio run -e esp32c3` из `firmware/`.
- **Прошивка платы:** `pio run -e esp32c3 -t upload --upload-port COM5` (требует согласования!).
- **Логи платы:** `pio device monitor --port COM5 --baud 115200`.
- **Клиент:** сервер поднять (Python из DSH-runtime, `docs/INSTRUCTIONS.md` §5.1), затем `http://localhost:5500/`.

---

## Ключевые решения

- **Source routing.** Путь накапливается в пакете, ACK идёт по обратному
  пути. Даёт показ маршрута и не удваивает трафик.
- **ID сообщения** = `node_id + session_id + seq`. Не хэш текста и времени:
  часы узлов не синхронизированы, а одинаковый текст может отправляться
  повторно.
- **Одна прошивка на все платы.** `node_id` берётся из MAC, имя хранится в
  NVS. Отдельной сборки под шлюз нет.
- **Логика отделена от железа.** `lib/mesh_core/` не включает Arduino —
  иначе её нельзя протестировать на ПК.
- **Имя привязано к плате, не к приложению.** Пересел на другой
  компьютер — имя то же. Личность живёт в устройстве.
- **Без фрагментации в v1.** Клиент ограничивает ввод 179 байтами и
  показывает счётчик. Подробнее — [SERIAL_API](protocol/SERIAL_API.md) §3.2.
- **Гибридная адресация.** По умолчанию «всем», плюс выбор конкретного
  узла. Групп в v1 нет: членство хранить негде.
- **Клиент — веб.** Закрывает Windows, Linux, macOS по USB; iOS/Android-веб
  не требуются,провод снимает single-radio риск C3.

---

## Ограничения платформы

| Браузер | Статус |
|---|---|
| Chrome/Edge, Windows | ✅ Работает (Web Serial) |
| Chrome, Linux | ✅ Работает (нужна группа `dialout`) |
| Chrome, macOS | ❓ `[ПРОВЕРИТЬ]` — проверить на Mac |
| Chrome, Android | ❌ Web Serial отсутствует |
| Safari / iOS | ❌ Web Serial отсутствует |
| Firefox | ❌ Web Serial отсутствует |

Web Serial требует защищённого контекста: `file://` не подходит,
открытие `index.html` двойным кликом не заработает. Нужен
`http://localhost` или HTTPS.

Порт один на всех: перед прошивкой/монитором закрыть его в клиенте
(иначе «порт занят»). Нужен data-кабель.

Подключение требует клика пользователя — автоподключение при загрузке
страницы невозможно. Подробнее — в [SERIAL_API](protocol/SERIAL_API.md) §1
и [WEB_CLIENT_PLAN](docs/WEB_CLIENT_PLAN.md) §2.
