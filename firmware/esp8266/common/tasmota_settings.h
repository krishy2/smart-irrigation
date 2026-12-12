#pragma once
/*
 * Read-only import of Wi-Fi and MQTT settings that Tasmota left in flash, used by the
 * full firmware (first boot) and the minimal image (when the SDK has no stored Wi-Fi;
 * Tasmota does not use the SDK credential store).
 *
 * Tasmota (ESP8266, 1 MB, v8.4+) keeps its 4 KB settings page in rotating sectors
 * 0xF4..0xFA plus the Core EEPROM sector 0xFB, each with a CRC32 in the last 4 bytes and
 * an incrementing save_flag; text values are NUL-separated in text_pool. Before a web
 * firmware upload Tasmota calls SettingsSave(1), which writes the page to 0xFB; the OTA
 * staging area may overwrite 0xF4..0xFA but never 0xFB. Offsets are from Tasmota's
 * tasmota_types.h / tasmota.h (SettingsTextIndex).
 */
#include <Arduino.h>
#include <string.h>

struct tasmota_import_t {
    bool ok;
    char ssid[33], pass[65];
    char mqtt_host[64], mqtt_user[33], mqtt_pass[65];
    uint16_t mqtt_port;
};

namespace tasmota_detail {
constexpr uint32_t SECTOR = 4096;
constexpr uint32_t OFF_SAVE_FLAG = 0x004;
constexpr uint32_t OFF_TEXT_POOL = 0x017;
constexpr uint32_t TEXT_POOL_LEN = 699;
constexpr uint32_t OFF_MQTT_PORT = 0xEFC;
constexpr uint32_t OFF_CRC32 = 0xFFC;
enum { SET_STASSID1 = 4, SET_STAPWD1 = 6, SET_MQTT_HOST = 12, SET_MQTT_USER = 14, SET_MQTT_PWD = 15 };

inline uint32_t crc32(const uint8_t *p, size_t n)       /* same as Tasmota GetCfgCrc32 */
{
    uint32_t crc = 0;
    while (n--) {
        crc ^= *p++;
        for (int j = 0; j < 8; j++) crc = (crc >> 1) ^ (-(int32_t)(crc & 1) & 0xEDB88320);
    }
    return ~crc;
}

inline uint32_t rd32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

inline bool text(const uint8_t *page, int index, char *out, size_t n)
{
    const char *p = (const char *)page + OFF_TEXT_POOL, *end = p + TEXT_POOL_LEN;
    for (; index > 0 && p < end; index--) {
        while (p < end && *p) p++;
        p++;
    }
    if (p >= end) return false;
    size_t l = strnlen(p, end - p);
    if (l >= n || l == (size_t)(end - p)) return false;
    memcpy(out, p, l);
    out[l] = 0;
    return true;
}
}  // namespace tasmota_detail

inline bool tasmota_import(tasmota_import_t *out)
{
    using namespace tasmota_detail;
    memset(out, 0, sizeof(*out));
    uint8_t *page = (uint8_t *)malloc(SECTOR);
    if (!page) return false;
    uint32_t best_flag = 0, best_sector = 0;
    for (uint32_t s = 0xF4; s <= 0xFB; s++) {
        if (!ESP.flashRead(s * SECTOR, page, SECTOR)) continue;
        uint32_t crc = rd32(page + OFF_CRC32);
        if (crc == 0 || crc == 0xFFFFFFFF || crc != crc32(page, SECTOR - 4)) continue;
        uint32_t flag = rd32(page + OFF_SAVE_FLAG);
        if (flag > best_flag) {
            best_flag = flag;
            best_sector = s;
        }
    }
    if (best_sector && ESP.flashRead(best_sector * SECTOR, page, SECTOR)) {
        for (int i = 0; i < 2 && !out->ok; i++) {     /* SSID1, else SSID2 */
            out->ok = text(page, SET_STASSID1 + i, out->ssid, sizeof(out->ssid)) && out->ssid[0] &&
                      text(page, SET_STAPWD1 + i, out->pass, sizeof(out->pass));
        }
        text(page, SET_MQTT_HOST, out->mqtt_host, sizeof(out->mqtt_host));
        text(page, SET_MQTT_USER, out->mqtt_user, sizeof(out->mqtt_user));
        text(page, SET_MQTT_PWD, out->mqtt_pass, sizeof(out->mqtt_pass));
        out->mqtt_port = (uint16_t)(page[OFF_MQTT_PORT] | page[OFF_MQTT_PORT + 1] << 8);
        if (!out->mqtt_port) out->mqtt_port = 1883;
        Serial.printf("Tasmota settings found at 0x%X: Wi-Fi '%s', MQTT '%s:%u'\n", best_sector * SECTOR, out->ssid,
                      out->mqtt_host, out->mqtt_port);
    }
    free(page);
    return out->ok;
}
