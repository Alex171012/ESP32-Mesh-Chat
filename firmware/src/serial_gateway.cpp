/* serial_gateway.cpp — реализация проводного шлюза. SERIAL_API §3.
 * Строки JSON + '\n' по USB-CDC 115200. Логи уживаются на том же порту:
 * всё, что не начинается с '{', обе стороны игнорируют (SERIAL_API §3.3).
 */
#include "serial_gateway.h"
#include "config.h"
#include <Arduino.h>
#include <string.h>

static SerialCmdCb g_on_cmd = nullptr;
static uint16_t   g_node = 0;
static uint16_t   g_sess = 0;

/* Строка до '\n', макс. MESH_SERIAL_LINE_MAX (защита от переполнения) */
static char     g_line[MESH_SERIAL_LINE_MAX + 1];
static size_t   g_line_len = 0;
static bool     g_line_overflow = false;

/* Буфер разбора — статический: processLine вызывается только из poll
 * (loopTask), один общий буфер безопасен. */
static char g_parse[MESH_SERIAL_LINE_MAX + 1];

/* ---- Минимальный разбор JSON без библиотеки (как было в ble_gateway) ---- */

static bool jsonGetString(const char* json, const char* key, char* out, size_t cap) {
    char pattern[32];
    snprintf(pattern, sizeof(pattern), "\"%s\"", key);
    const char* p = strstr(json, pattern);
    if (!p) return false;
    p = strchr(p + strlen(pattern), ':');
    if (!p) return false;
    p++;
    while (*p == ' ' || *p == '\t') p++;
    if (*p != '"') return false;
    p++;
    size_t i = 0;
    while (*p && *p != '"' && i + 1 < cap) {
        if (*p == '\\' && p[1]) p++;   /* простой escape */
        out[i++] = *p++;
    }
    out[i] = 0;
    return true;
}

static bool jsonGetUInt(const char* json, const char* key, uint32_t* out) {
    char pattern[32];
    snprintf(pattern, sizeof(pattern), "\"%s\"", key);
    const char* p = strstr(json, pattern);
    if (!p) return false;
    p = strchr(p + strlen(pattern), ':');
    if (!p) return false;
    p++;
    while (*p == ' ' || *p == '\t') p++;
    char* end = nullptr;
    unsigned long v = strtoul(p, &end, 10);
    if (end == p) return false;
    *out = (uint32_t)v;
    return true;
}

static bool jsonGetBool(const char* json, const char* key, bool* out) {
    char pattern[32];
    snprintf(pattern, sizeof(pattern), "\"%s\"", key);
    const char* p = strstr(json, pattern);
    if (!p) return false;
    p = strchr(p + strlen(pattern), ':');
    if (!p) return false;
    p++;
    while (*p == ' ' || *p == '\t') p++;
    if (strncmp(p, "true", 4) == 0) { *out = true; return true; }
    if (strncmp(p, "false", 5) == 0) { *out = false; return true; }
    return false;
}

static void processLine(const char* line) {
    /* Пустые и не-JSON (логи) — игнор, без ошибок */
    const char* s = line;
    while (*s == ' ' || *s == '\t' || *s == '\r') s++;
    if (*s != '{') return;

    size_t n = strlen(s);
    if (n > MESH_SERIAL_LINE_MAX) {
        serial_gateway_send_json("{\"t\":\"err\",\"code\":\"malformed\"}");
        return;
    }
    memcpy(g_parse, s, n + 1);
    const char* json = g_parse;

    SerialCommand cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.type = SERIAL_CMD_NONE;

    char type[16] = {0};
    if (!jsonGetString(json, "t", type, sizeof(type))) return;

    if (strcmp(type, "send") == 0) {
        cmd.type = SERIAL_CMD_SEND;
        uint32_t v = 0;
        if (jsonGetUInt(json, "dst", &v)) cmd.dst = (uint16_t)v;
        jsonGetString(json, "text", cmd.text, sizeof(cmd.text));
        cmd.ack = true;
        jsonGetBool(json, "ack", &cmd.ack);
        /* Корреляция для нескольких одновременных отправок (Review P1-4):
         * клиент шлёт "cid", шлюз возвращает его как "client_id". */
        if (!jsonGetString(json, "cid", cmd.cid, sizeof(cmd.cid)))
            jsonGetString(json, "client_id", cmd.cid, sizeof(cmd.cid));
    } else if (strcmp(type, "hello") == 0 || strcmp(type, "get_info") == 0) {
        cmd.type = SERIAL_CMD_HELLO;
    } else if (strcmp(type, "nodes") == 0) {
        cmd.type = SERIAL_CMD_NODES;
    } else if (strcmp(type, "ping") == 0) {
        cmd.type = SERIAL_CMD_PING;
        uint32_t v = 0;
        jsonGetUInt(json, "id", &v);
        cmd.ping_id = v;
    } else if (strcmp(type, "get_name") == 0) {
        cmd.type = SERIAL_CMD_GET_NAME;
    } else if (strcmp(type, "set_name") == 0) {
        cmd.type = SERIAL_CMD_SET_NAME;
        jsonGetString(json, "name", cmd.name, sizeof(cmd.name));
    } else if (strcmp(type, "clear_name") == 0) {
        cmd.type = SERIAL_CMD_CLEAR_NAME;
    } else {
        return;
    }

    if (g_on_cmd) g_on_cmd(cmd);
}

bool serial_gateway_init(uint16_t node_id, uint16_t session,
                         SerialCmdCb on_cmd) {
    g_on_cmd = on_cmd;
    g_node = node_id;
    g_sess = session;
    g_line_len = 0;
    g_line_overflow = false;
    Serial.printf("[serial] ready node=0x%04X session=0x%04X\n", node_id, session);
    char ready[96];
    snprintf(ready, sizeof(ready),
             "{\"t\":\"ready\",\"node\":%u,\"session\":%u}",
             (unsigned)node_id, (unsigned)session);
    serial_gateway_send_json(ready);
    return true;
}

bool serial_gateway_connected() {
    return true;
}

void serial_gateway_send_ready() {
    char ready[96];
    snprintf(ready, sizeof(ready),
             "{\"t\":\"ready\",\"node\":%u,\"session\":%u}",
             (unsigned)g_node, (unsigned)g_sess);
    serial_gateway_send_json(ready);
}

void serial_gateway_json_escape(const char* in, char* out, size_t cap) {
    size_t o = 0;
    for (size_t i = 0; in[i] && o + 2 < cap; i++) {
        char c = in[i];
        if (c == '"' || c == '\\') {
            out[o++] = '\\';
            out[o++] = c;
        } else if ((unsigned char)c < 0x20) {
            out[o++] = ' ';
        } else {
            out[o++] = c;
        }
    }
    out[o] = 0;
}

void serial_gateway_send_json(const char* json) {
    if (!json) return;
    Serial.println(json);
}

void serial_gateway_poll() {
    while (Serial.available() > 0) {
        int c = Serial.read();
        if (c < 0) break;
        if (c == '\r') continue;   /* обрежем \r\n до \n */
        if (c == '\n') {
            if (g_line_overflow) {
                g_line_overflow = false;
                g_line_len = 0;
                serial_gateway_send_json("{\"t\":\"err\",\"code\":\"malformed\"}");
                continue;
            }
            g_line[g_line_len] = 0;
            if (g_line_len > 0) processLine(g_line);
            g_line_len = 0;
            continue;
        }
        if (g_line_overflow) continue;
        if (g_line_len < MESH_SERIAL_LINE_MAX) {
            g_line[g_line_len++] = (char)c;
        } else {
            g_line_overflow = true;   /* строка длиннее лимита — доедаем до \n */
        }
    }
}
