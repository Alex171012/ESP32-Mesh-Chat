/* config.h — пины, тайминги, лимиты. MESH_PROTOCOL, ARCHITECTURE §4. */
#ifndef MESH_CONFIG_H
#define MESH_CONFIG_H

/* Радио */
#define MESH_ESPNOW_CHANNEL     1
#define MESH_ESPNOW_SSID        "mesh"
#define MESH_ESPNOW_PASS        ""
/* TX power в единицах 0.25 dBm: 40 = 10 dBm.
 * ESP32-C3 SuperMini (клон): антенна вплотную к кварцу, на полной мощности
 * ESP-NOW фреймы не проходят (проверено на железе 2026-12-18: при 10 dBm
 * связь в обе стороны, RSSI -47..-51; на максимуме — полный ноль). */
#define MESH_ESPNOW_TX_POWER    40

/* Тайминги (MESH_PROTOCOL §5, ARCHITECTURE §4) */
#define MESH_HELLO_PERIOD_MS    10000
/* Быстрый старт: первые HELLO идут пачкой, дальше — раз в 10 с.
 * Убирает долгое "слепое" окно после включения / подключения клиента. */
#define MESH_HELLO_BURST_COUNT  3
#define MESH_HELLO_BURST_PERIOD_MS 1500
/* Пауза между ответными HELLO (защита от шторма при одновременном старте) */
#define MESH_HELLO_REPLY_GAP_MS 1000
#define MESH_ONLINE_TIMEOUT_MS  30000
#define MESH_ACK_TIMEOUT_MS     5000
#define MESH_DEDUP_SWEEP_MS     1000
#define MESH_NODE_SWEEP_MS      5000

/* TTL по умолчанию (MESH_PROTOCOL §4) */
#define MESH_DEFAULT_TTL        4

/* LED — проверено на H1: GPIO8, это RGB-диод (PIN_RGB_LED в
 * variants/esp32c3/pins_arduino.h). digitalWrite(8, …) мигает видимо.
 * [ПРОВЕРИТЬ] поведение RGB-контроллера при ID_CONFLICT — мигание может
 * потребовать rgbLedWrite() вместо digitalWrite(). */
#define MESH_LED_PIN            8

/* Serial-линк (SERIAL_API §2–3) */
#define MESH_SERIAL_BAUD        115200
#define MESH_SERIAL_LINE_MAX    512

/* Лимиты (SERIAL_API §3.2, §4.1) */
#define MESH_TEXT_LIMIT         179
#define MESH_NAME_LIMIT         24

#endif /* MESH_CONFIG_H */
