/*
 * Wi-Fi station, SoftAP fallback with captive DNS, SNTP, optional Wi-Fi repeater.
 *
 * Unprovisioned: AP (+STA for scanning) until setup is completed.
 * Provisioned:   STA; if not connected for AP_FALLBACK_S the AP comes up while STA keeps
 *                retrying. The AP goes down 60 s after STA connects.
 * Repeater:      (settings, off by default) while STA is connected and the setup AP is not
 *                needed, the AP interface runs a second network (own SSID/password) that is
 *                NAT-routed to the home Wi-Fi (lwIP NAPT). One radio: same channel as the
 *                home network, roughly half the air time, a few Mbit/s at best.
 * mDNS:          http://evapo-<id>.local (id = last 3 bytes of the station MAC, same as the
 *                Sonoff) plus an _http._tcp service with model/fw/id TXT records.
 */
#include <string.h>

#include "app.h"
#include "esp_app_desc.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "mdns.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "dhcpserver/dhcpserver.h"
#include "nvs.h"

#define AP_FALLBACK_S 300
#define AP_OFF_DELAY_S 60

static const char *TAG = "net";
static esp_netif_t *s_sta, *s_ap;
static int64_t s_disconnected_since;
static int64_t s_connected_at;
static bool s_force_ap;

typedef enum { APM_OFF = 0, APM_SETUP, APM_REPEATER } ap_mode_t;
static ap_mode_t s_ap_mode;
static volatile bool s_rep_reapply;
static uint32_t s_rep_sta_ip;       /* STA address the repeater was set up for */

static int64_t now_s(void) { return esp_timer_get_time() / 1000000; }

/* AP password: factory-provisioned value in NVS namespace "factory" (key "ap_pass"),
 * else derived from the MAC (development units only; see docs/SECURITY.md). */
static void ap_credentials(void)
{
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
    snprintf(g_net.ap_ssid, sizeof(g_net.ap_ssid), "Evapo-%02X%02X", mac[4], mac[5]);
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

/* AP interface address and the DNS server its DHCP hands out. */
static void ap_netif_setup(uint8_t third_octet, const esp_netif_dns_info_t *dns)
{
    esp_netif_ip_info_t ip = { 0 };
    esp_netif_set_ip4_addr(&ip.ip, 192, 168, third_octet, 1);
    esp_netif_set_ip4_addr(&ip.gw, 192, 168, third_octet, 1);
    esp_netif_set_ip4_addr(&ip.netmask, 255, 255, 255, 0);
    esp_netif_dns_info_t d = { 0 };
    if (dns) {
        d = *dns;
    } else {                        /* setup AP: we are the (captive) DNS */
        d.ip.type = ESP_IPADDR_TYPE_V4;
        d.ip.u_addr.ip4 = ip.ip;
    }
    uint8_t offer = OFFER_DNS;
    esp_netif_dhcps_stop(s_ap);
    esp_netif_set_ip_info(s_ap, &ip);
    esp_netif_dhcps_option(s_ap, ESP_NETIF_OP_SET, ESP_NETIF_DOMAIN_NAME_SERVER, &offer, sizeof(offer));
    esp_netif_set_dns_info(s_ap, ESP_NETIF_DNS_MAIN, &d);
    esp_netif_dhcps_start(s_ap);
    snprintf(g_net.rep_ip, sizeof(g_net.rep_ip), "192.168.%u.1", third_octet);
}

static void set_ap_mode(ap_mode_t m)
{
    if (m == s_ap_mode && !(m == APM_REPEATER && s_rep_reapply)) {
        return;
    }
    s_rep_reapply = false;
    if (s_ap_mode == APM_REPEATER) {
        esp_netif_napt_disable(s_ap);
    }
    if (m == APM_OFF) {
        esp_wifi_set_mode(WIFI_MODE_STA);
        ESP_LOGI(TAG, "AP off");
    } else {
        wifi_config_t ap = { 0 };
        const char *ssid = m == APM_SETUP ? g_net.ap_ssid : g_set.rep_ssid;
        const char *pass = m == APM_SETUP ? g_net.ap_pass : g_set.rep_pass;
        strncpy((char *)ap.ap.ssid, ssid, sizeof(ap.ap.ssid));
        ap.ap.ssid_len = strlen(ssid);
        strncpy((char *)ap.ap.password, pass, sizeof(ap.ap.password));
        ap.ap.authmode = WIFI_AUTH_WPA2_PSK;
        ap.ap.pmf_cfg.capable = true;
        ap.ap.max_connection = m == APM_SETUP ? 4 : 6;
        ap.ap.channel = 1;
        wifi_ap_record_t up;
        if (esp_wifi_sta_get_ap_info(&up) == ESP_OK) {
            ap.ap.channel = up.primary;     /* one radio: the AP must share the home network's channel */
        }
        esp_wifi_set_mode(WIFI_MODE_APSTA);
        esp_wifi_set_config(WIFI_IF_AP, &ap);
        if (m == APM_SETUP) {
            ap_netif_setup(4, NULL);
            ESP_LOGI(TAG, "AP on: %s", g_net.ap_ssid);
        } else {
            /* different subnet from the home network, or NAT cannot route */
            esp_netif_ip_info_t sta;
            esp_netif_get_ip_info(s_sta, &sta);
            uint8_t third = (esp_ip4_addr3(&sta.ip) == 4 && esp_ip4_addr1(&sta.ip) == 192 && esp_ip4_addr2(&sta.ip) == 168) ? 44 : 4;
            esp_netif_dns_info_t dns;
            esp_netif_get_dns_info(s_sta, ESP_NETIF_DNS_MAIN, &dns);
            ap_netif_setup(third, &dns);
            esp_netif_set_default_netif(s_sta);
            if (esp_netif_napt_enable(s_ap) != ESP_OK) {
                ESP_LOGE(TAG, "NAPT enable failed");
            }
            s_rep_sta_ip = sta.ip.addr;
            ESP_LOGI(TAG, "repeater on: %s (192.168.%u.0/24, channel %u)", g_set.rep_ssid, third, ap.ap.channel);
        }
    }
    s_ap_mode = m;
    g_net.ap_active = m == APM_SETUP;
    g_net.rep_active = m == APM_REPEATER;
    if (m != APM_REPEATER) g_net.rep_clients = 0;
    app_notify();
}

static void set_ap(bool on)
{
    set_ap_mode(on ? APM_SETUP : (g_set.rep_enabled && g_net.sta_connected ? APM_REPEATER : APM_OFF));
}

void net_apply_repeater(void)
{
    s_rep_reapply = true;   /* picked up by net_task within 5 s */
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
        if (s_ap_mode == APM_REPEATER && g_net.sta_connected) {
            esp_netif_ip_info_t sta;
            if (esp_netif_get_ip_info(s_sta, &sta) == ESP_OK && sta.ip.addr != s_rep_sta_ip) {
                s_rep_reapply = true;   /* new home address / DNS after reconnect */
            }
            wifi_sta_list_t l;
            if (esp_wifi_ap_get_sta_list(&l) == ESP_OK) g_net.rep_clients = (uint8_t)l.num;
        }
        if (s_rep_reapply && s_ap_mode != APM_REPEATER) s_rep_reapply = false;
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

static void mdns_start(void)
{
    if (mdns_init() != ESP_OK) {
        ESP_LOGW(TAG, "mDNS init failed");
        return;
    }
    mdns_hostname_set(g_net.hostname);
    mdns_instance_name_set(g_set.device_name[0] ? g_set.device_name : g_net.hostname);
    const esp_app_desc_t *d = esp_app_get_description();
    mdns_txt_item_t txt[] = {
        { "model", CONFIG_IDF_TARGET },
        { "fw", d->version },
        { "id", g_net.hostname + 6 },
    };
    mdns_service_add(NULL, "_http", "_tcp", 80, txt, sizeof(txt) / sizeof(txt[0]));
    ESP_LOGI(TAG, "mDNS: %s.local", g_net.hostname);
}

void net_start(void)
{
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    s_sta = esp_netif_create_default_wifi_sta();
    s_ap = esp_netif_create_default_wifi_ap();
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(g_net.hostname, sizeof(g_net.hostname), "evapo-%02x%02x%02x", mac[3], mac[4], mac[5]);
    esp_netif_set_hostname(s_sta, g_net.hostname);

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

    mdns_start();

    xTaskCreate(dns_task, "dns", 3072, NULL, 3, NULL);
    xTaskCreate(net_task, "net", 4096, NULL, 3, NULL);
}
