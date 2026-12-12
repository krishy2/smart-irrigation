/*
 * Wi-Fi station, SoftAP fallback with captive DNS, SNTP.
 *
 * Unprovisioned: AP (+STA for scanning) until setup is completed.
 * Provisioned:   STA; if not connected for AP_FALLBACK_S the AP comes up while STA keeps
 *                retrying. The AP goes down 60 s after STA connects.
 */
#include <string.h>

#include "app.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "nvs.h"

#define AP_FALLBACK_S 300
#define AP_OFF_DELAY_S 60

static const char *TAG = "net";
static esp_netif_t *s_sta, *s_ap;
static int64_t s_disconnected_since;
static int64_t s_connected_at;
static bool s_force_ap;

static int64_t now_s(void) { return esp_timer_get_time() / 1000000; }

/* AP password: factory-provisioned value in NVS namespace "factory" (key "ap_pass"),
 * else derived from the MAC (development units only; see docs/SECURITY.md). */
static void ap_credentials(void)
{
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
    snprintf(g_net.ap_ssid, sizeof(g_net.ap_ssid), "Irrigation-%02X%02X", mac[4], mac[5]);
    nvs_handle_t h;
    size_t len = sizeof(g_net.ap_pass);
    if (nvs_open("factory", NVS_READONLY, &h) == ESP_OK) {
        esp_err_t e = nvs_get_str(h, "ap_pass", g_net.ap_pass, &len);
        nvs_close(h);
        if (e == ESP_OK && strlen(g_net.ap_pass) >= 8) {
            return;
        }
    }
    char seed[40], hex[65];
    snprintf(seed, sizeof(seed), "irr-ap-%02x%02x%02x%02x%02x%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    sha256_hex(seed, hex);
    memcpy(g_net.ap_pass, hex, 8);
    g_net.ap_pass[8] = 0;
}

static void set_ap(bool on)
{
    if (on == g_net.ap_active) {
        return;
    }
    if (on) {
        wifi_config_t ap = { 0 };
        strncpy((char *)ap.ap.ssid, g_net.ap_ssid, sizeof(ap.ap.ssid));
        ap.ap.ssid_len = strlen(g_net.ap_ssid);
        strncpy((char *)ap.ap.password, g_net.ap_pass, sizeof(ap.ap.password));
        ap.ap.authmode = WIFI_AUTH_WPA2_PSK;
        ap.ap.max_connection = 4;
        ap.ap.channel = 1;
        esp_wifi_set_mode(WIFI_MODE_APSTA);
        esp_wifi_set_config(WIFI_IF_AP, &ap);
        ESP_LOGI(TAG, "AP on: %s", g_net.ap_ssid);
    } else {
        esp_wifi_set_mode(WIFI_MODE_STA);
        ESP_LOGI(TAG, "AP off");
    }
    g_net.ap_active = on;
    app_notify();
}

static void connect_sta(void)
{
    if (!g_set.wifi_ssid[0]) {
        return;
    }
    wifi_config_t sta = { 0 };
    strncpy((char *)sta.sta.ssid, g_set.wifi_ssid, sizeof(sta.sta.ssid));
    strncpy((char *)sta.sta.password, g_set.wifi_pass, sizeof(sta.sta.password));
    sta.sta.threshold.authmode = g_set.wifi_pass[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    sta.sta.pmf_cfg.capable = true;
    esp_wifi_set_config(WIFI_IF_STA, &sta);
    esp_wifi_connect();
}

static void on_wifi(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        connect_sta();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        if (g_net.sta_connected || !s_disconnected_since) {
            s_disconnected_since = now_s();
        }
        g_net.sta_connected = false;
        g_net.ip[0] = 0;
        app_notify();
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *e = data;
        snprintf(g_net.ip, sizeof(g_net.ip), IPSTR, IP2STR(&e->ip_info.ip));
        g_net.sta_connected = true;
        s_connected_at = now_s();
        s_disconnected_since = 0;
        ESP_LOGI(TAG, "connected, IP %s", g_net.ip);
        app_notify();
    }
}

/* ---------------------------------------------------------- captive DNS */

static void dns_task(void *arg)
{
    (void)arg;
    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    struct sockaddr_in addr = { .sin_family = AF_INET, .sin_port = htons(53), .sin_addr.s_addr = htonl(INADDR_ANY) };
    if (sock < 0 || bind(sock, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        ESP_LOGE(TAG, "dns bind failed");
        vTaskDelete(NULL);
        return;
    }
    uint8_t buf[512];
    for (;;) {
        struct sockaddr_in from;
        socklen_t fl = sizeof(from);
        int n = recvfrom(sock, buf, sizeof(buf) - 16, 0, (struct sockaddr *)&from, &fl);
        if (n < 12 || !g_net.ap_active) {
            continue;
        }
        /* Answer every A query with the AP address (192.168.4.1). */
        buf[2] = 0x81; buf[3] = 0x80;               /* response, recursion available */
        buf[6] = 0; buf[7] = buf[5] ? 1 : 0;        /* ancount = 1 if a question */
        buf[8] = buf[9] = buf[10] = buf[11] = 0;
        uint8_t ans[] = { 0xC0, 0x0C, 0, 1, 0, 1, 0, 0, 0, 60, 0, 4, 192, 168, 4, 1 };
        memcpy(buf + n, ans, sizeof(ans));
        sendto(sock, buf, n + sizeof(ans), 0, (struct sockaddr *)&from, fl);
    }
}

/* ---------------------------------------------------------- supervisor */

static void net_task(void *arg)
{
    (void)arg;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(5000));
        int64_t t = now_s();
        if (g_net.sta_connected) {
            wifi_ap_record_t ap;
            if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
                g_net.rssi = ap.rssi;
            }
        } else if (g_set.wifi_ssid[0]) {
            connect_sta();      /* retry */
        }
        bool want_ap = !g_set.provisioned || s_force_ap ||
                       (!g_net.sta_connected && s_disconnected_since && t - s_disconnected_since > AP_FALLBACK_S) ||
                       !g_set.wifi_ssid[0];
        if (!want_ap && g_net.ap_active && g_net.sta_connected && t - s_connected_at < AP_OFF_DELAY_S) {
            want_ap = true;     /* let setup clients see the new IP first */
        }
        if (s_force_ap && g_net.sta_connected && t - s_connected_at > 600) {
            s_force_ap = false;
        }
        set_ap(want_ap);
    }
}

void net_force_ap(void)
{
    s_force_ap = true;
    set_ap(true);
}

cJSON *net_scan_json(void)
{
    cJSON *arr = cJSON_CreateArray();
    wifi_scan_config_t sc = { 0 };
    if (esp_wifi_scan_start(&sc, true) != ESP_OK) {
        return arr;
    }
    uint16_t n = 20;
    wifi_ap_record_t recs[20];
    if (esp_wifi_scan_get_ap_records(&n, recs) == ESP_OK) {
        for (uint16_t i = 0; i < n; i++) {
            if (!recs[i].ssid[0]) continue;
            cJSON *r = cJSON_CreateObject();
            cJSON_AddStringToObject(r, "ssid", (const char *)recs[i].ssid);
            cJSON_AddNumberToObject(r, "rssi", recs[i].rssi);
            cJSON_AddBoolToObject(r, "secure", recs[i].authmode != WIFI_AUTH_OPEN);
            cJSON_AddItemToArray(arr, r);
        }
    }
    return arr;
}

void net_start(void)
{
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    s_sta = esp_netif_create_default_wifi_sta();
    s_ap = esp_netif_create_default_wifi_ap();
    esp_netif_set_hostname(s_sta, "irrigation");

    wifi_init_config_t wc = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&wc));
    esp_wifi_set_storage(WIFI_STORAGE_RAM);
    esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi, NULL);
    esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_wifi, NULL);

    ap_credentials();
    esp_wifi_set_mode(WIFI_MODE_STA);
    ESP_ERROR_CHECK(esp_wifi_start());
    s_disconnected_since = now_s();
    if (!g_set.provisioned || !g_set.wifi_ssid[0]) {
        set_ap(true);
    }

    esp_sntp_config_t sc = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
    esp_netif_sntp_init(&sc);

    xTaskCreate(dns_task, "dns", 3072, NULL, 3, NULL);
    xTaskCreate(net_task, "net", 4096, NULL, 3, NULL);
}
