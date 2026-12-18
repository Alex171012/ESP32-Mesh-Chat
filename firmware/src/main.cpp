/* main.cpp — setup/loop, склейка модулей. ARCHITECTURE §2–4.
 *
 * Одна прошивка на три платы. Роль шлюза включается, когда клиент
 * открывает USB-порт (ARCHITECTURE §5, SERIAL_API).
 *
 * Правило: никаких delay() в цикле — всё на millis() (ARCHITECTURE §4).
 */
#include <Arduino.h>
#include <WiFi.h>
#include <esp_wifi.h>
#include <esp_mac.h>
#include <Preferences.h>

#include "config.h"
#include "espnow_link.h"
#include "serial_gateway.h"

#include "../lib/mesh_core/packet.h"
#include "../lib/mesh_core/msg_id.h"
#include "../lib/mesh_core/relay.h"
#include "../lib/mesh_core/dedup_cache.h"
#include "../lib/mesh_core/node_table.h"

using namespace mesh;

/* ---- Состояние узла ---- */
static uint16_t  g_node_id = 0;
static uint16_t  g_session = 0;
static uint32_t  g_seq = 0;
static char      g_name[MESH_NAME_LIMIT + 1] = {0};
static bool      g_name_assigned = false;

static DedupCache g_dedup;
static NodeTable  g_nodes;

/* Таймеры (ARCHITECTURE §4) */
static uint32_t g_last_hello = 0;
static uint8_t  g_hello_burst_sent = 0;   /* сколько HELLO уже ушло пачкой */
static uint32_t g_last_hello_reply_ms = 0; /* троттлинг ответных HELLO */
static uint32_t g_last_dedup_sweep = 0;
static uint32_t g_last_node_sweep = 0;
static uint32_t g_last_radio_log = 0;     /* периодический [radio]-лог */
/* Диагностические счётчики discovery (лог раз в 10 с, не JSON) */
static uint32_t g_hello_tx = 0;
static uint32_t g_hello_rx = 0;
static uint32_t g_pkt_rx = 0;             /* пакеты, дошедшие до разбора */
static uint32_t g_pkt_bad = 0;            /* отброшенные десериализацией */

/* Ожидание ACK: msg_id → время отправки.
 * MESH_PROTOCOL §7.2 п.7: один повтор DATA через тайм-аут с тем же msg_id. */
struct PendingAck {
    bool     used;
    MsgId    id;
    uint32_t sent_ms;
    uint16_t dst;
    bool     ack_req;
    bool     retried;   /* повтор уже был — следующий тайм-аут = failed */
    char     text[MESH_TEXT_LIMIT + 1];
};
static const int kMaxPending = 8;
static PendingAck g_pending[kMaxPending];

/* ---- Вспомогательные функции ---- */

static void loadNameFromNvs() {
    Preferences prefs;
    if (!prefs.begin("mesh", true)) { g_name[0] = 0; g_name_assigned = false; return; }
    String v = prefs.getString("name", "");
    prefs.end();
    if (v.length() == 0) { g_name[0] = 0; g_name_assigned = false; return; }
    strncpy(g_name, v.c_str(), MESH_NAME_LIMIT);
    g_name[MESH_NAME_LIMIT] = 0;
    g_name_assigned = true;
}

static void saveNameToNvs(const char* n) {
    strncpy(g_name, n, MESH_NAME_LIMIT);
    g_name[MESH_NAME_LIMIT] = 0;
    g_name_assigned = true;
    Preferences prefs;
    if (prefs.begin("mesh", false)) {
        prefs.putString("name", g_name);
        prefs.end();
    }
}

static void clearNameInNvs() {
    g_name[0] = 0;
    g_name_assigned = false;
    Preferences prefs;
    if (prefs.begin("mesh", false)) {
        prefs.remove("name");
        prefs.end();
    }
}

static uint16_t nodeIdFromMac() {
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    /* Младшие 2 байта — node_id (MESH_PROTOCOL §1.1) */
    uint16_t id = (uint16_t)(mac[4] | ((uint16_t)mac[5] << 8));
    if (id == 0x0000) id = 0x0001;
    if (id == 0xFFFF) id = 0xFFFE;
    return id;
}

static uint16_t makeSession() {
    return (uint16_t)(esp_random() & 0xFFFF);
}

static uint32_t nextSeq() {
    return ++g_seq;
}

/* node_id → MAC для unicast: ESP-NOW peer MAC = station MAC получателя.
 * В v1 используется broadcast для прохождения через посредника.
 * [ПРОВЕРИТЬ] на железе: как получить MAC соседа из node_id. */
static void macForNode(uint16_t node, uint8_t mac[6]) {
    (void)node;
    memset(mac, 0xFF, 6);   /* placeholder: реальный MAC узнаём из HELLO */
}

static void sendJson(const char* json) {
    serial_gateway_send_json(json);
}

static void sendStatus(const MsgId& id, const char* state,
                       const uint8_t* path, uint8_t path_len,
                       uint32_t rtt_ms) {
    if (!serial_gateway_connected()) return;
    char json[512];
    char path_str[256] = {0};
    size_t po = 0;
    path_str[po++] = '[';
    for (uint8_t i = 0; i < path_len && po < sizeof(path_str) - 8; i++) {
        if (i) path_str[po++] = ',';
        uint16_t hop = (uint16_t)(path[i*2] | ((uint16_t)path[i*2+1] << 8));
        po += snprintf(&path_str[po], sizeof(path_str) - po, "%u", hop);
    }
    path_str[po++] = ']';
    path_str[po] = 0;

    /* id = node(16) | session(16) | seq(32) → 16 hex-символов, как в
     * SERIAL_API §4.2 ("0a1b002a00000007"). Раньше session выпадал и id
     * статуса не совпадал с id сообщения (Review P1-4). */
    char id_str[17];
    snprintf(id_str, sizeof(id_str), "%04x%04x%08x",
             (unsigned)id.node, (unsigned)id.session, (unsigned)id.seq);
    if (rtt_ms > 0) {
        snprintf(json, sizeof(json),
                 "{\"t\":\"status\",\"id\":\"%s\",\"state\":\"%s\","
                 "\"path\":%s,\"rtt_ms\":%u}",
                 id_str, state, path_str,
                 (unsigned)rtt_ms);
    } else {
        snprintf(json, sizeof(json),
                 "{\"t\":\"status\",\"id\":\"%s\",\"state\":\"%s\","
                 "\"path\":%s}",
                 id_str, state, path_str);
    }
    sendJson(json);
}

/* ---- Отправка DATA ---- */

/* Собрать и отправить DATA. При out_id != nullptr вернуть присвоенный msg_id
 * (нужен для корреляции accepted ↔ sent/delivered, Review P1-4). */
static bool sendData(uint16_t dst, const char* text, bool ack_req, MsgId* out_id) {
    Packet p;
    memset(&p, 0, sizeof(p));
    p.hdr.version = kVersion;
    p.hdr.type = TYPE_DATA;
    p.hdr.ttl = MESH_DEFAULT_TTL;
    p.hdr.flags = FLAG_BROADCAST | (ack_req ? FLAG_ACK_REQ : 0);
    p.hdr.dst = dst;
    p.hdr.src = g_node_id;
    p.hdr.session = g_session;
    p.hdr.seq = nextSeq();
    p.hdr.hop_count = 0;
    p.hdr.path_len = 0;

    size_t tlen = strlen(text);
    if (tlen > MESH_TEXT_LIMIT) tlen = MESH_TEXT_LIMIT;
    p.body.data.text_len = (uint8_t)tlen;
    memcpy(p.body.data.text, text, tlen);

    uint8_t buf[kMaxPacket];
    size_t n = serialize(p, buf, sizeof(buf));
    if (n == 0) return false;

    uint8_t mac[6];
    macForNode(dst, mac);
    bool ok = (dst == 0x0000)
        ? espnow_link_send_broadcast(buf, n)
        : espnow_link_send(mac, buf, n);

    if (!ok) return false;

    MsgId id = msgIdOf(p);
    if (out_id) *out_id = id;
    if (ack_req) {
        /* Запоминаем для ожидания ACK + одного повтора (§7.2 п.7) */
        for (int i = 0; i < kMaxPending; i++) {
            if (!g_pending[i].used) {
                g_pending[i].used = true;
                g_pending[i].id = id;
                g_pending[i].sent_ms = millis();
                g_pending[i].dst = dst;
                g_pending[i].ack_req = ack_req;
                g_pending[i].retried = false;
                strncpy(g_pending[i].text, text, MESH_TEXT_LIMIT);
                g_pending[i].text[MESH_TEXT_LIMIT] = 0;
                break;
            }
        }
    }
    sendStatus(id, "sent", nullptr, 0, 0);
    return true;
}

/* Повторная отправка того же DATA с тем же msg_id (один раз, §7.2 п.7).
 * Дедупликация на приёмнике защитит от дубликата в чате. */
static bool resendPending(PendingAck& slot) {
    Packet p;
    memset(&p, 0, sizeof(p));
    p.hdr.version = kVersion;
    p.hdr.type = TYPE_DATA;
    p.hdr.ttl = MESH_DEFAULT_TTL;
    p.hdr.flags = FLAG_BROADCAST | (slot.ack_req ? FLAG_ACK_REQ : 0);
    p.hdr.dst = slot.dst;
    p.hdr.src = slot.id.node;
    p.hdr.session = slot.id.session;
    p.hdr.seq = slot.id.seq;
    p.hdr.hop_count = 0;
    p.hdr.path_len = 0;
    size_t tlen = strlen(slot.text);
    if (tlen > MESH_TEXT_LIMIT) tlen = MESH_TEXT_LIMIT;
    p.body.data.text_len = (uint8_t)tlen;
    memcpy(p.body.data.text, slot.text, tlen);
    uint8_t buf[kMaxPacket];
    size_t n = serialize(p, buf, sizeof(buf));
    if (n == 0) return false;
    uint8_t mac[6];
    macForNode(slot.dst, mac);
    bool ok = (slot.dst == 0x0000)
        ? espnow_link_send_broadcast(buf, n)
        : espnow_link_send(mac, buf, n);
    if (ok) sendStatus(slot.id, "sent", nullptr, 0, 0);
    return ok;
}

/* ---- Обработка входящих ESP-NOW ---- */

/* forward declaration — onAck определена ниже onEspNowRecv,
 * sendHello — выше onEspNowRecv (нужен для ответного HELLO). */
static void onAck(const Packet& ack);
static void sendHello();

static void onEspNowRecv(const uint8_t* data, size_t len,
                         const uint8_t* src_mac, int8_t rssi) {
    (void)src_mac;
    g_pkt_rx++;
    Packet in;
    if (!deserialize(data, len, in)) { g_pkt_bad++; return; }

    RelayContext ctx = { g_node_id, &g_dedup, millis() };
    Packet out;
    Decision d = evaluate(in, ctx, out);

    if (d == DEC_DROP) return;

    /* Я получатель: обработать локально */
    if (d == DEC_LOCAL || d == DEC_LOCAL_RELAY) {
        if (in.hdr.type == TYPE_ACK) {
            /* Подтверждение доставки → клиенту (MESH_PROTOCOL §6.3) */
            onAck(in);
        } else if (in.hdr.type == TYPE_DATA) {
            /* Сообщение от другого узла → клиенту по serial */
            if (serial_gateway_connected() && in.hdr.src != g_node_id) {
                char json[1024];
                const NodeEntry* src = g_nodes.find(in.hdr.src);
                /* Экранируем имя и текст: `"` в них ломает JSON всего кадра */
                char src_name_esc[64];
                serial_gateway_json_escape(
                    (src && src->name[0]) ? src->name : "",
                    src_name_esc, sizeof(src_name_esc));
                char text_esc[512];
                serial_gateway_json_escape((const char*)in.body.data.text,
                                        text_esc, sizeof(text_esc));
                char path_str[256] = {0};
                size_t po = 0;
                path_str[po++] = '[';
                for (uint8_t i = 0; i < in.hdr.path_len; i++) {
                    if (i) path_str[po++] = ',';
                    uint16_t hop = (uint16_t)(in.body.data.path[i*2] |
                                               ((uint16_t)in.body.data.path[i*2+1] << 8));
                    po += snprintf(&path_str[po], sizeof(path_str) - po, "%u", hop);
                }
                path_str[po++] = ']';
                path_str[po] = 0;

                char msg_id_str[17];
                snprintf(msg_id_str, sizeof(msg_id_str), "%04x%04x%08x",
                         (unsigned)in.hdr.src, (unsigned)in.hdr.session,
                         (unsigned)in.hdr.seq);
                snprintf(json, sizeof(json),
                         "{\"t\":\"msg\",\"id\":\"%s\",\"src\":%u,"
                         "\"src_name\":\"%s\",\"dst\":%u,\"text\":\"%s\","
                         "\"path\":%s,\"hops\":%u,\"rssi\":%d,\"ts\":%u}",
                         msg_id_str,
                         (unsigned)in.hdr.src,
                         src_name_esc,
                         (unsigned)in.hdr.dst,
                         text_esc,
                         path_str,
                         (unsigned)in.hdr.hop_count,
                         (int)rssi,
                         (unsigned)millis());
                sendJson(json);
            }

            /* Отправить ACK, если запрашивали (MESH_PROTOCOL §6.2) */
            if (in.hdr.flags & FLAG_ACK_REQ) {
                Packet ack;
                buildAck(in, g_node_id, ACK_OK, ack);
                uint8_t abuf[kMaxPacket];
                size_t an = serialize(ack, abuf, sizeof(abuf));
                if (an > 0) {
                    uint8_t mac[6];
                    macForNode(in.hdr.src, mac);
                    espnow_link_send_broadcast(abuf, an);
                }
            }
        }
    }

    /* Пересылка */
    if (d == DEC_RELAY || d == DEC_LOCAL_RELAY) {
        if (prepareRelay(out, g_node_id)) {
            uint8_t buf[kMaxPacket];
            size_t n = serialize(out, buf, sizeof(buf));
            if (n > 0) espnow_link_send_broadcast(buf, n);
        }
    }

    /* HELLO → обновить таблицу узлов */
    if (in.hdr.type == TYPE_HELLO) {
        g_hello_rx++;
        bool unknown = (g_nodes.find(in.hdr.src) == nullptr);
        char nm[MESH_NAME_LIMIT + 1] = {0};
        memcpy(nm, in.body.hello.name, in.body.hello.name_len);
        g_nodes.onHello(in.hdr.src, nm, true, rssi, millis());
        /* Ответный HELLO неизвестному узлу: рукопожатие за ~0.2 с
         * вместо ожидания своего 10-секундного периода. Троттлинг
         * защищает от шторма при одновременном старте. */
        if (unknown) {
            uint32_t now2 = millis();
            if (g_last_hello_reply_ms == 0 ||
                now2 - g_last_hello_reply_ms >= MESH_HELLO_REPLY_GAP_MS) {
                g_last_hello_reply_ms = now2;
                g_last_hello = now2;
                if (g_hello_burst_sent < MESH_HELLO_BURST_COUNT)
                    g_hello_burst_sent++;
                sendHello();
            }
        }
    }
}

/* ---- Отправка HELLO ---- */

static void sendHello() {
    Packet p;
    memset(&p, 0, sizeof(p));
    p.hdr.version = kVersion;
    p.hdr.type = TYPE_HELLO;
    p.hdr.ttl = 1;
    p.hdr.flags = 0;
    /* dst=0x0000 = «всем» (MESH_PROTOCOL §1.1, §2.1). 0xFFFF зарезервирован
     * и старым кодом ошибочно использовался здесь: isRecipient() его не
     * признавал получателем и HELLO уходил в ретрансляцию (Review P1-2). */
    p.hdr.dst = 0x0000;
    p.hdr.src = g_node_id;
    p.hdr.session = g_session;
    /* seq обязан расти каждый HELLO (§1.3): раньше переиспользовался g_seq
     * без инкремента — один msg_id на сессию. */
    p.hdr.seq = nextSeq();
    p.hdr.hop_count = 0;
    p.hdr.path_len = 0;

    size_t nlen = strlen(g_name);
    if (nlen > MESH_NAME_LIMIT) nlen = MESH_NAME_LIMIT;
    p.body.hello.name_len = (uint8_t)nlen;
    memcpy(p.body.hello.name, g_name, nlen);

    /* Соседи — те, кого мы знаем как прямых */
    uint8_t nc = 0;
    for (int i = 0; i < NodeTable::kCapacity && nc < kMaxPath; i++) {
        const NodeEntry* e = g_nodes.at(i);
        if (e && e->neighbor) {
            p.body.hello.neighbors[nc*2]     = (uint8_t)(e->id & 0xff);
            p.body.hello.neighbors[nc*2 + 1] = (uint8_t)((e->id >> 8) & 0xff);
            nc++;
        }
    }
    p.body.hello.neighbor_count = nc;

    uint8_t buf[kMaxPacket];
    size_t n = serialize(p, buf, sizeof(buf));
    if (n > 0) {
        g_hello_tx++;
        if (!espnow_link_send_broadcast(buf, n))
            Serial.println("[hello] tx FAILED");
    }
}

/* ---- Обработка ACK ---- */

static void onAck(const Packet& ack) {
    MsgId id = unpackMsgId(ack.body.ack.msg_id);
    for (int i = 0; i < kMaxPending; i++) {
        if (!g_pending[i].used || g_pending[i].id != id) continue;
        uint32_t rtt = millis() - g_pending[i].sent_ms;
        const char* state = (ack.body.ack.status == ACK_OK) ? "delivered" : "failed";
        sendStatus(id, state, ack.body.ack.path, ack.body.ack.path_len, rtt);
        g_pending[i].used = false;
        return;
    }
}

/* ---- Колбэк serial-команд (SERIAL_API §4) ---- */

static void onSerialCmd(const SerialCommand& cmd) {
    switch (cmd.type) {
    case SERIAL_CMD_SEND: {
        MsgId gw_id = {0, 0, 0};
        bool ok = sendData(cmd.dst, cmd.text, cmd.ack, &gw_id);
        /* Принято шлюзом — сразу (SERIAL_API §4.2).
         * Review P1-4: возвращаем client_id вместе с полным msg_id
         * (node+session+seq), чтобы клиент сопоставил несколько
         * одновременных отправок. Без cid — старый формат для совместимости. */
        if (serial_gateway_connected()) {
            char json[192];
            if (!ok) {
                if (cmd.cid[0]) {
                    char cid_esc[80];
                    serial_gateway_json_escape(cmd.cid, cid_esc, sizeof(cid_esc));
                    snprintf(json, sizeof(json),
                             "{\"t\":\"status\",\"id\":\"local\",\"client_id\":\"%s\","
                             "\"state\":\"failed\"}", cid_esc);
                } else {
                    snprintf(json, sizeof(json),
                             "{\"t\":\"status\",\"id\":\"local\",\"state\":\"failed\"}");
                }
            } else if (cmd.cid[0]) {
                char cid_esc[80];
                serial_gateway_json_escape(cmd.cid, cid_esc, sizeof(cid_esc));
                snprintf(json, sizeof(json),
                         "{\"t\":\"status\",\"id\":\"%04x%04x%08x\","
                         "\"client_id\":\"%s\",\"state\":\"accepted\"}",
                         (unsigned)gw_id.node, (unsigned)gw_id.session,
                         (unsigned)gw_id.seq, cid_esc);
            } else {
                snprintf(json, sizeof(json),
                         "{\"t\":\"status\",\"id\":\"local\",\"state\":\"accepted\"}");
            }
            sendJson(json);
        }
        break;
    }
    case SERIAL_CMD_NODES: {
        /* Список узлов: соседи и mesh раздельно (SERIAL_API §4.2).
         * Review P2-10: запятая обязана идти по факту первой выведенной
         * записи, а не по индексу слота; snprintf возвращает требуемую
         * длину, поэтому off нельзя двигать без проверки переполнения. */
        char json[1024];
        size_t off = snprintf(json, sizeof(json), "{\"t\":\"nodes\",\"list\":[");
        if (off >= sizeof(json)) off = sizeof(json) - 1;
        bool first = true;
        for (int i = 0; i < NodeTable::kCapacity; i++) {
            const NodeEntry* e = g_nodes.at(i);
            if (!e) continue;
            char name_esc[64];
            serial_gateway_json_escape(e->name, name_esc, sizeof(name_esc));
            if (off >= sizeof(json) - 10) break;
            int r = snprintf(&json[off], sizeof(json) - off,
                "%s{\"id\":%u,\"name\":\"%s\",\"neighbor\":%s,"
                "\"online\":%s,\"rssi\":%d,\"last_seen_ms\":%u}",
                first ? "" : ",",
                (unsigned)e->id, name_esc,
                e->neighbor ? "true" : "false",
                e->online ? "true" : "false",
                (int)e->rssi,
                (unsigned)(millis() - e->last_seen_ms));
            if (r < 0) break;
            if ((size_t)r >= sizeof(json) - off) break; /* не влезло — режем */
            off += (size_t)r;
            first = false;
        }
        if (off < sizeof(json) - 3) {
            snprintf(&json[off], sizeof(json) - off, "]}");
        } else {
            /* Нет места даже под закрытие: усекаем хвост корректно. */
            json[sizeof(json) - 3] = ']';
            json[sizeof(json) - 2] = '}';
            json[sizeof(json) - 1] = 0;
        }
        sendJson(json);
        break;
    }
    case SERIAL_CMD_PING: {
        char json[64];
        snprintf(json, sizeof(json), "{\"t\":\"pong\",\"id\":%u}",
                 (unsigned)cmd.ping_id);
        sendJson(json);
        break;
    }
    case SERIAL_CMD_GET_NAME: {
        char json[128];
        if (g_name_assigned) {
            char name_esc[64];
            serial_gateway_json_escape(g_name, name_esc, sizeof(name_esc));
            snprintf(json, sizeof(json),
                     "{\"t\":\"name\",\"name\":\"%s\",\"assigned\":true}", name_esc);
        } else {
            snprintf(json, sizeof(json),
                     "{\"t\":\"name\",\"name\":null,\"assigned\":false}");
        }
        sendJson(json);
        break;
    }
    case SERIAL_CMD_SET_NAME: {
        if (strlen(cmd.name) > MESH_NAME_LIMIT) {
            sendJson("{\"t\":\"err\",\"code\":\"name_too_long\"}");
            break;
        }
        saveNameToNvs(cmd.name);
        char json[128];
        char name_esc[64];
        serial_gateway_json_escape(g_name, name_esc, sizeof(name_esc));
        snprintf(json, sizeof(json),
                 "{\"t\":\"name\",\"name\":\"%s\",\"assigned\":true}", name_esc);
        sendJson(json);
        break;
    }
    case SERIAL_CMD_CLEAR_NAME: {
        clearNameInNvs();
        sendJson("{\"t\":\"name\",\"name\":null,\"assigned\":false}");
        break;
    }
    case SERIAL_CMD_HELLO: {
        /* Явный запрос идентификации при открытии порта без перезагрузки
         * (Review P2-7): клиент шлёт {"t":"hello"} после open(). */
        serial_gateway_send_ready();
        break;
    }
    default:
        break;
    }
}

/* ---- Колбэк ESP-NOW отправки ---- */
static void onEspNowSend(const uint8_t* mac, int status) {
    (void)mac;
    (void)status;
}

/* ---- setup / loop ---- */

void setup() {
    Serial.begin(115200);
    delay(100);
    Serial.println("\n[boot] ESP32-C3 Mesh Chat");
    /* Причина последнего сброса — чтобы в логе сразу было видно,
     * паника это была, внешний сброс (кнопка/DTR-глюк) или питание.
     * Enum esp_reset_reason_t (IDF 5): 0 UNKNOWN, 1 POWERON, 2 EXT,
     * 3 SW, 4 PANIC, 5 INT_WDT, 6 TASK_WDT, 7 WDT, 8 DEEPSLEEP,
     * 9 BROWNOUT, 10 SDIO, 11 USB, 12 JTAG, 13 EFUSE,
     * 14 PWR_GLITCH, 15 CPU_LOCKUP. */
    const char* rst = "UNKNOWN";
    switch (esp_reset_reason()) {
        case ESP_RST_POWERON:    rst = "POWERON";    break;
        case ESP_RST_EXT:        rst = "EXT(button)";break;
        case ESP_RST_SW:         rst = "SW";         break;
        case ESP_RST_PANIC:      rst = "PANIC";      break;
        case ESP_RST_INT_WDT:    rst = "INT_WDT";    break;
        case ESP_RST_TASK_WDT:   rst = "TASK_WDT";   break;
        case ESP_RST_WDT:        rst = "WDT";        break;
        case ESP_RST_DEEPSLEEP:  rst = "DEEPSLEEP";  break;
        case ESP_RST_BROWNOUT:   rst = "BROWNOUT";   break;
        case ESP_RST_SDIO:       rst = "SDIO";       break;
        case ESP_RST_USB:        rst = "USB";        break;
        case ESP_RST_JTAG:       rst = "JTAG";       break;
        case ESP_RST_EFUSE:      rst = "EFUSE";      break;
        case ESP_RST_PWR_GLITCH: rst = "PWR_GLITCH"; break;
        case ESP_RST_CPU_LOCKUP: rst = "CPU_LOCKUP"; break;
        default: break;
    }
    Serial.printf("[boot] reset reason: %s\n", rst);

    pinMode(MESH_LED_PIN, OUTPUT);
    digitalWrite(MESH_LED_PIN, LOW);

    g_node_id = nodeIdFromMac();
    g_session = makeSession();
    loadNameFromNvs();

    Serial.printf("[node] id=0x%04X session=0x%04X\n", g_node_id, g_session);

    /* Радио */
    if (!espnow_link_init(onEspNowRecv, onEspNowSend)) {
        Serial.println("[espnow] init FAILED");
        while (true) { delay(1000); }
    }
    Serial.println("[espnow] init ok");

    /* Serial-шлюз: ready уходит в порт (SERIAL_API §4.2) */
    serial_gateway_init(g_node_id, g_session, onSerialCmd);

    /* Первый HELLO сразу + пометка пачки быстрого старта */
    sendHello();
    g_last_hello = millis();
    g_hello_burst_sent = 1;
}

void loop() {
    uint32_t now = millis();

    /* HELLO: пачка быстрого старта, дальше каждые 10 с (MESH_PROTOCOL §5) */
    uint32_t hello_period =
        (g_hello_burst_sent < MESH_HELLO_BURST_COUNT)
            ? (uint32_t)MESH_HELLO_BURST_PERIOD_MS
            : (uint32_t)MESH_HELLO_PERIOD_MS;
    if (now - g_last_hello >= hello_period) {
        g_last_hello = now;
        if (g_hello_burst_sent < MESH_HELLO_BURST_COUNT) g_hello_burst_sent++;
        sendHello();
    }

    /* Чистка кэша дубликатов — раз в секунду */
    if (now - g_last_dedup_sweep >= MESH_DEDUP_SWEEP_MS) {
        g_last_dedup_sweep = now;
        g_dedup.sweep(now);
    }

    /* Проверка online/offline — каждые 5 с */
    if (now - g_last_node_sweep >= MESH_NODE_SWEEP_MS) {
        g_last_node_sweep = now;
        g_nodes.sweep(now);
    }

    /* Диагностика радио раз в 10 с: фактический канал + счётчики.
     * Разделяет случаи: канал ушёл / send_cb не срабатывает / rx=0. */
    if (g_last_radio_log == 0 || now - g_last_radio_log >= MESH_HELLO_PERIOD_MS) {
        g_last_radio_log = now;
        uint32_t att = 0, acc = 0, cok = 0, cfail = 0, rx = 0;
        espnow_link_stats(&att, &acc, &cok, &cfail, &rx);
        uint8_t ch = 0;
        wifi_second_chan_t sch = WIFI_SECOND_CHAN_NONE;
        esp_wifi_get_channel(&ch, &sch);
        Serial.printf("[radio] ch=%u tx_att=%u tx_acc=%u cb_ok=%u cb_fail=%u "
                      "rx_cb=%u pkt_rx=%u pkt_bad=%u hello_tx=%u hello_rx=%u\n",
                      (unsigned)ch, (unsigned)att, (unsigned)acc,
                      (unsigned)cok, (unsigned)cfail, (unsigned)rx,
                      (unsigned)g_pkt_rx, (unsigned)g_pkt_bad,
                      (unsigned)g_hello_tx, (unsigned)g_hello_rx);
    }

    /* Тайм-аут ожидания ACK — 5 с + один повтор с тем же msg_id (§7.2 п.7,
     * Review P2-9 частично: полный source-routing ACK требует MAC соседей,
     * повтор — обязательный минимум). */
    for (int i = 0; i < kMaxPending; i++) {
        if (!g_pending[i].used) continue;
        if (now - g_pending[i].sent_ms > MESH_ACK_TIMEOUT_MS) {
            if (!g_pending[i].retried) {
                g_pending[i].retried = true;
                g_pending[i].sent_ms = now;
                if (!resendPending(g_pending[i])) {
                    sendStatus(g_pending[i].id, "failed", nullptr, 0, 0);
                    g_pending[i].used = false;
                }
            } else {
                sendStatus(g_pending[i].id, "failed", nullptr, 0, 0);
                g_pending[i].used = false;
            }
        }
    }

    serial_gateway_poll();

    /* Мигание LED при ID_CONFLICT — [ПРОВЕРИТЬ] на железе */
    delay(1);   /* маленькая пауза, чтобы не занимать CPU на 100% */
}
