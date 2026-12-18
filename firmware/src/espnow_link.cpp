/* espnow_link.cpp — реализация ESP-NOW. ARCHITECTURE §2.
 * Единственный файл, включающий esp_now.h / WiFi.h.
 *
 * API соответствует Arduino-ядру 3.x (ESP-IDF 5.x): колбэки ESP-NOW
 * принимают структуры esp_now_recv_info_t / esp_now_send_info_t.
 */
#include "espnow_link.h"
#include "config.h"
#include <Arduino.h>
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <esp_mac.h>
#include <string.h>

static EspNowRecvCb g_on_recv = nullptr;
static EspNowSendCb g_on_send = nullptr;
static uint8_t g_self_mac[6] = {0};

/* Счётчики диагностики радио (Review P1-1): приём растёт только при живом
 * эфире — разделительный диагноз. */
static uint32_t g_tx_attempts = 0;
static uint32_t g_tx_accepted = 0;
static uint32_t g_tx_send_ok = 0;
static uint32_t g_tx_send_fail = 0;
static uint32_t g_rx_ok = 0;

/* Приём: RSSI берём из rx_ctrl — это поле битовое (signed rssi: 8) */
static void recv_cb(const esp_now_recv_info_t* info,
                    const uint8_t* data, int len) {
    if (!g_on_recv || !data || len <= 0) return;

    int8_t rssi = 0;
    const uint8_t* src = nullptr;
    if (info) {
        if (info->rx_ctrl) rssi = (int8_t)info->rx_ctrl->rssi;
        src = info->src_addr;
    }
    g_rx_ok++;
    g_on_recv(data, (size_t)len, src ? src : (const uint8_t*)"\xFF\xFF\xFF\xFF\xFF\xFF", rssi);
}

/* Отправка: mac недоступен в esp_now_send_info_t — отдаём свой */
static void send_cb(const esp_now_send_info_t* tx_info,
                    esp_now_send_status_t status) {
    (void)tx_info;
    if (status == ESP_NOW_SEND_SUCCESS) g_tx_send_ok++;
    else {
        g_tx_send_fail++;
        Serial.printf("[espnow] send_cb FAIL ok=%u fail=%u rx=%u\n",
                      (unsigned)g_tx_send_ok, (unsigned)g_tx_send_fail,
                      (unsigned)g_rx_ok);
    }
    if (g_on_send) g_on_send(g_self_mac, status == ESP_NOW_SEND_SUCCESS ? 0 : 1);
}

bool espnow_link_init(EspNowRecvCb on_recv, EspNowSendCb on_send) {
    g_on_recv = on_recv;
    g_on_send = on_send;

    WiFi.mode(WIFI_STA);
    WiFi.disconnect();
    /* Канал фиксируем явно: обе платы обязаны быть на одном канале,
     * иначе ESP-NOW глух при живом BLE. MESH_PROTOCOL §5. */
    if (esp_wifi_set_channel(MESH_ESPNOW_CHANNEL, WIFI_SECOND_CHAN_NONE) != ESP_OK) {
        Serial.println("[espnow] set_channel FAILED");
        return false;
    }
    /* SuperMini: ограничиваем TX power (см. config.h MESH_ESPNOW_TX_POWER). */
    if (esp_wifi_set_max_tx_power(MESH_ESPNOW_TX_POWER) != ESP_OK) {
        Serial.println("[espnow] set_tx_power FAILED");
        return false;
    }
    if (esp_now_init() != ESP_OK) {
        Serial.println("[espnow] esp_now_init FAILED");
        return false;
    }
    if (esp_now_register_recv_cb(recv_cb) != ESP_OK) {
        Serial.println("[espnow] register_recv FAILED");
        return false;
    }
    if (esp_now_register_send_cb(send_cb) != ESP_OK) {
        Serial.println("[espnow] register_send FAILED");
        return false;
    }

    /* Broadcast peer — обязателен для широковещания */
    esp_now_peer_info_t peer;
    memset(&peer, 0, sizeof(peer));
    memset(peer.peer_addr, 0xFF, 6);
    peer.channel = MESH_ESPNOW_CHANNEL;
    peer.encrypt = false;
    if (esp_now_add_peer(&peer) != ESP_OK && !esp_now_is_peer_exist(peer.peer_addr)) {
        Serial.println("[espnow] add_broadcast_peer FAILED");
        return false;
    }

    /* Свой MAC */
    if (esp_read_mac(g_self_mac, ESP_MAC_WIFI_STA) != ESP_OK) {
        Serial.println("[espnow] read_mac FAILED");
        return false;
    }
    uint8_t ch = 0;
    wifi_second_chan_t sch = WIFI_SECOND_CHAN_NONE;
    int8_t pwr = 0;
    esp_wifi_get_max_tx_power(&pwr);
    if (esp_wifi_get_channel(&ch, &sch) == ESP_OK) {
        Serial.printf("[espnow] channel=%u txpwr_units=%d mac=%02X:%02X:%02X:%02X:%02X:%02X\n",
                      (unsigned)ch, (int)pwr,
                      g_self_mac[0], g_self_mac[1], g_self_mac[2],
                      g_self_mac[3], g_self_mac[4], g_self_mac[5]);
    }
    return true;
}

void espnow_link_set_self(const uint8_t mac[6]) {
    if (mac) memcpy(g_self_mac, mac, 6);
}

bool espnow_link_send(const uint8_t* mac, const uint8_t* data, size_t len) {
    if (!mac || !data || len == 0 || len > 250) return false;
    g_tx_attempts++;
    esp_err_t rc = esp_now_send(mac, data, len);
    if (rc != ESP_OK) {
        Serial.printf("[espnow] send FAILED rc=%d attempts=%u\n",
                      (int)rc, (unsigned)g_tx_attempts);
        return false;
    }
    g_tx_accepted++;
    return true;
}

bool espnow_link_send_broadcast(const uint8_t* data, size_t len) {
    static const uint8_t bcast[6] = {0xFF,0xFF,0xFF,0xFF,0xFF,0xFF};
    return espnow_link_send(bcast, data, len);
}

void espnow_link_add_peer(const uint8_t mac[6]) {
    if (!mac) return;
    if (esp_now_is_peer_exist(mac)) return;
    esp_now_peer_info_t peer;
    memset(&peer, 0, sizeof(peer));
    memcpy(peer.peer_addr, mac, 6);
    peer.channel = MESH_ESPNOW_CHANNEL;
    peer.encrypt = false;
    esp_now_add_peer(&peer);
}

void espnow_link_stats(uint32_t* tx_attempts, uint32_t* tx_accepted,
                       uint32_t* tx_ok, uint32_t* tx_fail, uint32_t* rx_ok) {
    if (tx_attempts) *tx_attempts = g_tx_attempts;
    if (tx_accepted) *tx_accepted = g_tx_accepted;
    if (tx_ok) *tx_ok = g_tx_send_ok;
    if (tx_fail) *tx_fail = g_tx_send_fail;
    if (rx_ok) *rx_ok = g_rx_ok;
}

void espnow_link_deinit() {
    esp_now_deinit();
    g_on_recv = nullptr;
    g_on_send = nullptr;
}
