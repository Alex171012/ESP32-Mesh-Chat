/* serial_gateway.h — проводной шлюз USB-CDC, строки JSON + '\n'.
 * SERIAL_API §2–4. Отвечает за обмен с веб-клиентом.
 * Замена ble_gateway (тэг ble-baseline): без NimBLE/GATT/MTU.
 */
#ifndef MESH_SERIAL_GATEWAY_H
#define MESH_SERIAL_GATEWAY_H

#include <stdint.h>
#include <stddef.h>

/* Команды, пришедшие от клиента (разобранные JSON) */
enum SerialCmdType : uint8_t {
    SERIAL_CMD_NONE = 0,
    SERIAL_CMD_SEND,       /* dst, text, ack */
    SERIAL_CMD_NODES,
    SERIAL_CMD_PING,       /* id */
    SERIAL_CMD_GET_NAME,
    SERIAL_CMD_SET_NAME,   /* name */
    SERIAL_CMD_CLEAR_NAME
};

struct SerialCommand {
    SerialCmdType type;
    uint16_t   dst;
    char       text[180];
    char       name[25];
    uint32_t   ping_id;
    bool       ack;
};

/* Колбэки, которые main.cpp подключает к своей логике */
typedef void (*SerialCmdCb)(const SerialCommand& cmd);

/* Инициализация шлюза. Шлет {"t":"ready",...} в порт. Всегда true
 * (ошибки USB-CDC на C3 не диагностируются, порт общий с логами). */
bool serial_gateway_init(uint16_t node_id, uint16_t session,
                         SerialCmdCb on_cmd);

/* Клиент считается подключенным всегда: USB-держатель один (ОС),
 * JSON уходит и в монитор — фильтр '{' на принимающей стороне. */
bool serial_gateway_connected();

/* Отправить JSON клиенту: одна строка + '\n' */
void serial_gateway_send_json(const char* json);

/* Экранировать строку для вставки внутрь JSON-строкового литерала. */
void serial_gateway_json_escape(const char* in, char* out, size_t cap);

/* Периодическое обслуживание (вызывать из loop): неблокирующее чтение
 * Serial до '\n', игнор строк, не начинающихся с '{'. */
void serial_gateway_poll();

#endif /* MESH_SERIAL_GATEWAY_H */
