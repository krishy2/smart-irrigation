/*
 * Local UI: 128x64 monochrome OLED (SSD1306) and the setup button.
 *
 * Button: short press = next page, hold 10 s = start setup AP, hold 30 s = factory reset.
 * ZoneFlow's 2.0" colour TFT is not supported yet (roadmap M2).
 */
#include <stdio.h>
#include <string.h>

#include "app.h"
#include "board.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_ssd1306.h"
#include "esp_log.h"
#include "freertos/task.h"
#include "sdkconfig.h"

static const char *TAG = "display";
extern const uint8_t font5x7[95][5];

#define W 128
#define H 64
static uint8_t s_fb[W * H / 8];
static esp_lcd_panel_handle_t s_panel;
static int s_page;

static void fb_clear(void) { memset(s_fb, 0, sizeof(s_fb)); }

/* Text on a 6x8 grid: 21 columns x 8 rows. */
static void fb_text(int col, int row, const char *s, bool inv)
{
    if (row < 0 || row > 7) return;
    for (; *s && col < 21; s++, col++) {
        char c = *s;
        if (c < 32 || c > 126) c = '?';
        uint8_t *p = &s_fb[row * W + col * 6];
        for (int i = 0; i < 5; i++) p[i] = inv ? (uint8_t)~font5x7[c - 32][i] : font5x7[c - 32][i];
        p[5] = inv ? 0xFF : 0;
    }
}

static void fb_bar(int row, int pct)
{
    uint8_t *p = &s_fb[row * W];
    int w = (W - 2) * pct / 100;
    p[0] = p[W - 1] = 0x7E;
    for (int x = 1; x < W - 1; x++) p[x] = x <= w ? 0x7E : 0x42;
}

static void fmt_dur(char *b, size_t n, uint32_t s)
{
    if (s >= 3600) snprintf(b, n, "%luh%02lu", (unsigned long)(s / 3600), (unsigned long)(s % 3600 / 60));
    else snprintf(b, n, "%lu:%02lu", (unsigned long)(s / 60), (unsigned long)(s % 60));
}

static void render(void)
{
    char line[32], d[12];
    irr_now_t now;
    irr_status_t st;
    fb_clear();
    app_lock();
    app_now(&now);
    irr_engine_status(&g_engine, &now, &st);

    if (g_net.ap_active && (!g_set.provisioned || s_page == 0)) {
        fb_text(0, 0, " SETUP: join Wi-Fi  ", true);
        fb_text(0, 2, g_net.ap_ssid, false);
        snprintf(line, sizeof(line), "Pass: %s", g_net.ap_pass);
        fb_text(0, 3, line, false);
        fb_text(0, 5, "Open http://", false);
        fb_text(0, 6, "  192.168.4.1", false);
        app_unlock();
        return;
    }

    if (g_set.role == ROLE_EXTENDER) {
        bool conn, fs;
        uint16_t mask;
        link_ext_summary(&conn, &fs, &mask);
        fb_text(0, 0, " ZONE EXTENDER      ", true);
        snprintf(line, sizeof(line), "Master %.13s", g_set.link_host[0] ? g_set.link_host : "not set");
        fb_text(0, 2, line, false);
        fb_text(0, 3, conn ? (fs ? "Linked, no command" : "Linked") : "Not connected", false);
        uint8_t n = board_info()->n_outputs > LINK_STRIDE ? LINK_STRIDE : board_info()->n_outputs;
        int k = 0;
        for (uint8_t i = 0; i < n && k < 20; i++) line[k++] = ((mask >> i) & 1) ? (char)('1' + (i % 9)) : '.';
        line[k] = 0;
        fb_text(0, 5, line, false);
        snprintf(line, sizeof(line), "IP %s", g_net.ip[0] ? g_net.ip : "-");
        fb_text(0, 7, line, false);
        app_unlock();
        return;
    }

    if (now.valid) {
        snprintf(line, sizeof(line), "%02lu:%02lu", (unsigned long)(now.sec_of_day / 3600), (unsigned long)(now.sec_of_day / 60 % 60));
    } else {
        snprintf(line, sizeof(line), "--:--");
    }
    fb_text(0, 0, line, false);
    fb_text(7, 0, st.mode == IRR_MODE_OFF ? "OFF" : (st.rain_delay_until ? "DELAY" : "AUTO"), false);
    fb_text(14, 0, g_net.sta_connected ? "WiFi" : "----", false);
    if (board_fault()) fb_text(19, 0, "!", true);

    if (s_page % 2 == 0) {
        if (st.phase == IRR_PHASE_RUN || st.phase == IRR_PHASE_LEAD) {
            const irr_zone_t *z = irr_find_zone(&g_cfg, st.zone);
            snprintf(line, sizeof(line), "Z%u %s", st.zone, z ? z->name : "");
            fb_text(0, 2, line, true);
            fmt_dur(d, sizeof(d), st.zone_remaining);
            snprintf(line, sizeof(line), "left %s", d);
            fb_text(0, 3, line, false);
            fmt_dur(d, sizeof(d), st.queue_remaining);
            snprintf(line, sizeof(line), "queue %s", d);
            fb_text(0, 4, line, false);
        } else if (st.phase == IRR_PHASE_PAUSE) {
            fmt_dur(d, sizeof(d), st.queue_remaining);
            snprintf(line, sizeof(line), "Soaking, %s left", d);
            fb_text(0, 2, line, false);
        } else {
            fb_text(0, 2, "Idle", false);
            int32_t nd; uint16_t nm; uint8_t np;
            if (irr_engine_next_run(&g_engine, &now, &nd, &nm, &np)) {
                snprintf(line, sizeof(line), "Next %s %02u:%02u P%u", nd == now.day ? "today" : (nd == now.day + 1 ? "tmrw" : "later"), nm / 60, nm % 60, np);
                fb_text(0, 3, line, false);
            }
            if (g_engine.last_skip) {
                snprintf(line, sizeof(line), "Skip: %s", irr_skip_name(g_engine.last_skip));
                fb_text(0, 4, line, false);
            }
        }
        if (g_engine.flow.alert != IRR_ALERT_NONE) {      /* flow alert replaces the weather lines */
            snprintf(line, sizeof(line), "ALERT %s", irr_alert_name(g_engine.flow.alert));
            fb_text(0, 6, line, true);
            snprintf(line, sizeof(line), "Z%u %.1f l/min", g_engine.flow.alert_zone, g_engine.flow.alert_lpm);
            fb_text(0, 7, line, false);
        } else if (g_weather.valid) {
            int f = (int)(irr_percent_factor(&g_cfg, &g_engine.weather) * 100 * g_cfg.budget_pct / 100 + 0.5f);
            snprintf(line, sizeof(line), "ET0 %.1fmm  adj %d%%", g_weather.et0[1], f);
            fb_text(0, 6, line, false);
            bool live = g_weather.fetched && app_utc() - g_weather.fetched < 12 * 3600;
            snprintf(line, sizeof(line), "Rain %.1fmm %u%%%s", g_weather.rain[1], g_weather.rain_prob[1], live ? "" : " old");
            fb_text(0, 7, line, false);
            fb_bar(5, f > 100 ? 100 : f);
        } else {
            fb_text(0, 7, "No forecast", false);
        }
    } else {
        fb_text(0, 2, g_set.device_name, false);
        snprintf(line, sizeof(line), "IP %s", g_net.ip[0] ? g_net.ip : "-");
        fb_text(0, 3, line, false);
        snprintf(line, sizeof(line), "RSSI %d dBm", g_net.rssi);
        fb_text(0, 4, line, false);
        snprintf(line, sizeof(line), "FW %s", FW_VERSION);
        fb_text(0, 5, line, false);
        if (board_fault()) fb_text(0, 7, board_fault(), false);
    }
    app_unlock();
}

static bool oled_init(void)
{
#ifdef CONFIG_IRR_OLED
    i2c_master_bus_handle_t bus = board_i2c();
    if (!bus) return false;
    esp_lcd_panel_io_handle_t io;
    esp_lcd_panel_io_i2c_config_t ic = {
        .dev_addr = CONFIG_IRR_OLED_ADDR,
        .scl_speed_hz = 400000,
        .control_phase_bytes = 1,
        .dc_bit_offset = 6,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
    };
    if (esp_lcd_new_panel_io_i2c(bus, &ic, &io) != ESP_OK) return false;
    esp_lcd_panel_ssd1306_config_t vc = { .height = H };
    esp_lcd_panel_dev_config_t pc = { .bits_per_pixel = 1, .reset_gpio_num = -1, .vendor_config = &vc };
    if (esp_lcd_new_panel_ssd1306(io, &pc, &s_panel) != ESP_OK) return false;
    esp_lcd_panel_reset(s_panel);
    if (esp_lcd_panel_init(s_panel) != ESP_OK) { s_panel = NULL; return false; }
    esp_lcd_panel_disp_on_off(s_panel, true);
    return true;
#else
    return false;
#endif
}

static void task(void *arg)
{
    (void)arg;
    bool oled = oled_init();
    ESP_LOGI(TAG, "OLED %s", oled ? "found" : "not used");
    uint32_t held_ms = 0, tick = 0;
    bool ap_started = false;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(50));
        if (board_button_pressed()) {
            held_ms += 50;
            if (held_ms >= 10000 && !ap_started) {
                ESP_LOGW(TAG, "button: setup AP");
                net_force_ap();
                ap_started = true;
                s_page = 0;
            }
            if (held_ms >= 30000) {
                factory_reset();
            }
        } else {
            if (held_ms >= 50 && held_ms < 2000) s_page++;
            held_ms = 0;
            ap_started = false;
        }
        if (oled && ++tick % 10 == 0) {
            render();
            esp_lcd_panel_draw_bitmap(s_panel, 0, 0, W, H, s_fb);
        }
    }
}

void display_start(void)
{
    xTaskCreate(task, "display", 4096, NULL, 2, NULL);
}
