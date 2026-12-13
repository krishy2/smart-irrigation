/*
 * Local UI: 128x64 monochrome OLED (SSD1306) and buttons.
 *
 * Buttons: the setup button (OK) plus optional NEXT and PREV buttons (Kconfig).
 *   One button:    short press = next page / item, hold 1 s and release = OK.
 *   Three buttons: NEXT / PREV move, OK selects.
 *   OK held 10 s = start setup AP, 30 s = factory reset (both layouts).
 *
 * Home pages: status, QR code to open the web UI, network.
 * OK on a home page opens the menu: Stop watering, Quick water (zone -> minutes -> start).
 * While the setup AP is open the pages are: join instructions, Wi-Fi QR, setup page QR.
 *
 * Text is drawn in the display language (Settings -> Display language, en/hu). The font is
 * ASCII only: Hungarian accents are drawn without the accent.
 * ZoneFlow's 2.0" colour TFT is not supported yet (roadmap M2).
 */
#include <stdio.h>
#include <string.h>

#include "app.h"
#include "board.h"
#include "driver/gpio.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_ssd1306.h"
#include "esp_log.h"
#include "freertos/task.h"
#include "qrcodegen.h"
#include "sdkconfig.h"

static const char *TAG = "display";
extern const uint8_t font5x7[95][5];

#define W 128
#define H 64
#define TICK_MS 50
#define LONG_MS 1000        /* one-button layout: hold this long, release = OK */
#define MENU_IDLE_MS 30000  /* menus fall back to home */
#define MSG_MS 2500

static uint8_t s_fb[W * H / 8];
static esp_lcd_panel_handle_t s_panel;

typedef enum { EV_NONE, EV_NEXT, EV_PREV, EV_OK } ui_ev_t;
typedef enum { V_HOME, V_MENU, V_ZONE, V_DUR } view_t;

static view_t s_view;
static int s_page;          /* home page */
static int s_sel;           /* selected item in a menu */
static uint8_t s_qw_zone;   /* quick water: chosen zone id */
static uint32_t s_idle_ms;
static char s_msg[22];      /* short confirmation shown on the home page */
static uint32_t s_msg_ms;
static uint32_t s_hold_ms;  /* OK button held (for the hint line) */

static const uint8_t DURS[] = { 1, 2, 5, 10, 15, 20, 30, 45, 60, 90, 120 };
#define N_DURS (sizeof(DURS) / sizeof(DURS[0]))

/* ------------------------------------------------------------ drawing */

static void fb_clear(void) { memset(s_fb, 0, sizeof(s_fb)); }

static void px(int x, int y, bool on)
{
    if (x < 0 || x >= W || y < 0 || y >= H) return;
    uint8_t *b = &s_fb[(y / 8) * W + x];
    if (on) *b |= (uint8_t)(1u << (y % 8));
    else *b &= (uint8_t)~(1u << (y % 8));
}

/* UTF-8 -> ASCII for the 5x7 font: Hungarian (and other Latin-1) accents dropped. */
static char ascii_of(const char **ps)
{
    const unsigned char *p = (const unsigned char *)*ps;
    unsigned c = p[0];
    if (c < 0x80) { (*ps)++; return (char)c; }
    unsigned cp = 0;
    int n = 1;
    if ((c & 0xE0) == 0xC0 && p[1]) { cp = ((c & 0x1F) << 6) | (p[1] & 0x3F); n = 2; }
    else if ((c & 0xF0) == 0xE0 && p[1] && p[2]) { n = 3; }
    else if ((c & 0xF8) == 0xF0 && p[1] && p[2] && p[3]) { n = 4; }
    *ps += n;
    static const char lat1[] = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty";
    if (cp >= 0xC0 && cp <= 0xFF) return lat1[cp - 0xC0];
    if (cp == 0x150) return 'O';    /* Ő */
    if (cp == 0x151) return 'o';    /* ő */
    if (cp == 0x170) return 'U';    /* Ű */
    if (cp == 0x171) return 'u';    /* ű */
    return '?';
}

/* Text on a 6x8 grid: 21 columns x 8 rows. */
static void fb_text(int col, int row, const char *s, bool inv)
{
    if (row < 0 || row > 7) return;
    while (*s && col < 21) {
        char c = ascii_of(&s);
        if (c < 32 || c > 126) c = '?';
        uint8_t *p = &s_fb[row * W + col * 6];
        for (int i = 0; i < 5; i++) p[i] = inv ? (uint8_t)~font5x7[c - 32][i] : font5x7[c - 32][i];
        p[5] = inv ? 0xFF : 0;
        col++;
    }
    if (inv) {      /* fill the rest of an inverted line */
        for (; col < 21; col++) memset(&s_fb[row * W + col * 6], 0xFF, 6);
        s_fb[row * W + 126] = s_fb[row * W + 127] = 0xFF;
    }
}

static void fb_bar(int row, int pct)
{
    uint8_t *p = &s_fb[row * W];
    int w = (W - 2) * pct / 100;
    p[0] = p[W - 1] = 0x7E;
    for (int x = 1; x < W - 1; x++) p[x] = x <= w ? 0x7E : 0x42;
}

/* QR code on a lit background (dark modules = pixels off), left aligned, vertically centred.
 * Returns the width used in pixels, 0 when the text does not fit. */
static int fb_qr(const char *text)
{
    static uint8_t qr[qrcodegen_BUFFER_LEN_FOR_VERSION(6)];
    static uint8_t tmp[qrcodegen_BUFFER_LEN_FOR_VERSION(6)];
    if (!qrcodegen_encodeText(text, tmp, qr, qrcodegen_Ecc_LOW, 1, 6, qrcodegen_Mask_AUTO, true)) return 0;
    int n = qrcodegen_getSize(qr);
    int sc = (H - 4) / n;               /* 2 px per module up to version 3 (29 modules) */
    if (sc < 1) return 0;
    int sz = n * sc, q = (H - sz) / 2;  /* quiet zone, lit */
    int x0 = q, y0 = q;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < sz + 2 * q; x++) px(x, y, true);
    for (int y = 0; y < n; y++)
        for (int x = 0; x < n; x++)
            if (qrcodegen_getModule(qr, x, y))
                for (int dy = 0; dy < sc; dy++)
                    for (int dx = 0; dx < sc; dx++) px(x0 + x * sc + dx, y0 + y * sc + dy, false);
    return sz + 2 * q;
}

static void fmt_dur(char *b, size_t n, uint32_t s)
{
    if (s >= 3600) snprintf(b, n, "%luh%02lu", (unsigned long)(s / 3600), (unsigned long)(s % 3600 / 60));
    else snprintf(b, n, "%lu:%02lu", (unsigned long)(s / 60), (unsigned long)(s % 60));
}

static void upper(char *d, size_t n, const char *s)
{
    size_t i = 0;
    for (; s[i] && i < n - 1; i++) d[i] = (s[i] >= 'a' && s[i] <= 'z') ? (char)(s[i] - 32) : s[i];
    d[i] = 0;
}

/* QR page with up to 4 lines of text on the right (10 columns). */
static void qr_page(const char *data, const char *l1, const char *l2, const char *l3, const char *l4)
{
    int w = fb_qr(data);
    int col = (w + 5) / 6 + 1;
    fb_text(col, 1, l1, false);
    fb_text(col, 2, l2, false);
    fb_text(col, 4, l3, false);
    fb_text(col, 5, l4, false);
}

/* ------------------------------------------------------------ pages */

static bool busy(const irr_status_t *st) { return st->phase != IRR_PHASE_IDLE; }

/* Home pages: status, QR, network when set up; plus the three setup pages while the
 * setup AP is open (or only those before setup). Lock held. */
static int home_pages(void)
{
    bool prov = g_set.provisioned;
    return (prov ? 3 : 0) + (g_net.ap_active || !prov ? 3 : 0);
}

/* page -> 0..2 normal, 3..5 setup */
static int home_kind(void)
{
    int pg = s_page % home_pages();
    return g_set.provisioned ? pg : pg + 3;
}

static void page_setup(int page)
{
    char line[64];
    if (page == 1) {
        /* Wi-Fi QR: the phone joins the setup AP; the captive portal then opens the wizard */
        snprintf(line, sizeof(line), "WIFI:T:WPA;S:%s;P:%s;;", g_net.ap_ssid, g_net.ap_pass);
        qr_page(line, TR("Scan to", "Olvassa"), TR("join", "be"), TR("Wi-Fi", "Wi-Fi"), "1/2");
        return;
    }
    if (page == 2) {
        qr_page("HTTP://192.168.4.1", TR("Then", "Majd"), TR("open", "nyissa"), TR("setup", "meg"), "2/2");
        return;
    }
    fb_text(0, 0, TR(" SETUP: join Wi-Fi", " BEALLITAS: Wi-Fi"), true);
    fb_text(0, 2, g_net.ap_ssid, false);
    snprintf(line, sizeof(line), TR("Pass: %s", "Jelszo: %s"), g_net.ap_pass);
    fb_text(0, 3, line, false);
    fb_text(0, 5, TR("Open http://", "Nyissa meg: http://"), false);
    fb_text(0, 6, "  192.168.4.1", false);
    fb_text(0, 7, TR("Press: QR code", "Gomb: QR-kod"), false);
}

static void page_status(const irr_now_t *now, const irr_status_t *st)
{
    char line[32], d[12];
    if (st->phase == IRR_PHASE_RUN || st->phase == IRR_PHASE_LEAD) {
        const irr_zone_t *z = irr_find_zone(&g_cfg, st->zone);
        snprintf(line, sizeof(line), "Z%u %s", st->zone, z ? z->name : "");
        fb_text(0, 2, line, true);
        fmt_dur(d, sizeof(d), st->zone_remaining);
        snprintf(line, sizeof(line), TR("left %s", "hatra %s"), d);
        fb_text(0, 3, line, false);
        fmt_dur(d, sizeof(d), st->queue_remaining);
        snprintf(line, sizeof(line), TR("queue %s", "sor %s"), d);
        fb_text(0, 4, line, false);
    } else if (st->phase == IRR_PHASE_PAUSE) {
        fmt_dur(d, sizeof(d), st->queue_remaining);
        snprintf(line, sizeof(line), TR("Soaking, %s left", "Beszivas, %s"), d);
        fb_text(0, 2, line, false);
    } else {
        fb_text(0, 2, TR("Idle", "Varakozik"), false);
        int32_t nd; uint16_t nm; uint8_t np;
        if (irr_engine_next_run(&g_engine, now, &nd, &nm, &np)) {
            const char *day = nd == now->day ? TR("today", "ma") : (nd == now->day + 1 ? TR("tmrw", "holnap") : TR("later", "kesobb"));
            snprintf(line, sizeof(line), TR("Next %s %02u:%02u P%u", "Kov. %s %02u:%02u P%u"), day, nm / 60, nm % 60, np);
            fb_text(0, 3, line, false);
        }
        if (g_engine.last_skip) {
            snprintf(line, sizeof(line), TR("Skip: %s", "Kihagyva: %s"), irr_skip_name(g_engine.last_skip));
            fb_text(0, 4, line, false);
        }
    }
    if (g_engine.flow.alert != IRR_ALERT_NONE) {      /* flow alert replaces the weather lines */
        snprintf(line, sizeof(line), TR("ALERT %s", "RIASZTAS %s"), irr_alert_name(g_engine.flow.alert));
        fb_text(0, 6, line, true);
        snprintf(line, sizeof(line), "Z%u %.1f l/min", g_engine.flow.alert_zone, g_engine.flow.alert_lpm);
        fb_text(0, 7, line, false);
    } else if (g_weather.valid) {
        int f = (int)(irr_percent_factor(&g_cfg, &g_engine.weather) * 100 * g_cfg.budget_pct / 100 + 0.5f);
        snprintf(line, sizeof(line), "ET0 %.1fmm  %d%%", g_weather.et0[1], f);
        fb_text(0, 6, line, false);
        bool live = g_weather.fetched && app_utc() - g_weather.fetched < 12 * 3600;
        snprintf(line, sizeof(line), TR("Rain %.1fmm %u%%%s", "Eso %.1fmm %u%%%s"), g_weather.rain[1], g_weather.rain_prob[1],
                 live ? "" : TR(" old", " regi"));
        fb_text(0, 7, line, false);
        fb_bar(5, f > 100 ? 100 : f);
    } else {
        fb_text(0, 7, TR("No forecast", "Nincs elorejelzes"), false);
    }
}

static void page_qr(void)
{
    char url[48], ip[16];
    if (!g_net.sta_connected) {
        fb_text(0, 2, TR("No Wi-Fi yet", "Nincs Wi-Fi"), false);
        return;
    }
    snprintf(url, sizeof(url), "http://%s.local", g_net.hostname);
    upper(url, sizeof(url), url);       /* alphanumeric QR mode: smaller code */
    snprintf(ip, sizeof(ip), "%s", g_net.ip);
    /* IP on two lines when it is longer than 10 columns */
    char a[11] = "", b[11] = "";
    char *dot = strrchr(ip, '.');
    if (strlen(ip) > 10 && dot) {
        *dot = 0;
        snprintf(a, sizeof(a), "%s", ip);
        snprintf(b, sizeof(b), ".%s", dot + 1);
    } else {
        snprintf(a, sizeof(a), "%s", ip);
    }
    qr_page(url, TR("Scan to", "Olvassa be"), TR("open app", "az apphoz"), a, b);
}

static void page_net(void)
{
    char line[32];
    fb_text(0, 2, g_set.device_name, false);
    snprintf(line, sizeof(line), "IP %s", g_net.ip[0] ? g_net.ip : "-");
    fb_text(0, 3, line, false);
    snprintf(line, sizeof(line), "%s.local", g_net.hostname);
    fb_text(0, 4, line, false);
    snprintf(line, sizeof(line), "RSSI %d dBm", g_net.rssi);
    fb_text(0, 5, line, false);
    snprintf(line, sizeof(line), "FW %s", FW_VERSION);
    fb_text(0, 6, line, false);
    if (board_fault()) fb_text(0, 7, board_fault(), false);
}

/* ------------------------------------------------------------ menus */

/* Menu items (built each time so they follow the engine state). */
enum { M_STOP, M_QUICK, M_BACK };

static int menu_items(int *ids, const irr_status_t *st)
{
    int n = 0;
    if (busy(st)) ids[n++] = M_STOP;
    if (g_cfg.n_zones) ids[n++] = M_QUICK;
    ids[n++] = M_BACK;
    return n;
}

static const char *menu_label(int id)
{
    switch (id) {
    case M_STOP: return TR("Stop watering", "Ontozes leallitasa");
    case M_QUICK: return TR("Quick water", "Gyors ontozes");
    default: return TR("Back", "Vissza");
    }
}

static void draw_list(const char *title, int n, int sel, void (*label)(int i, char *b, size_t bn))
{
    char b[32];
    fb_text(0, 0, title, true);
    int first = sel < 6 ? 0 : sel - 5;     /* rows 2..7 */
    for (int i = first; i < n && i < first + 6; i++) {
        label(i, b, sizeof(b));
        char line[32];
        snprintf(line, sizeof(line), "%c%s", i == sel ? '>' : ' ', b);
        fb_text(0, 2 + i - first, line, i == sel);
    }
}

static const irr_status_t *s_st_for_label;
static void lbl_menu(int i, char *b, size_t n)
{
    int ids[4];
    menu_items(ids, s_st_for_label);
    snprintf(b, n, "%s", menu_label(ids[i]));
}
static void lbl_zone(int i, char *b, size_t n)
{
    if (i >= g_cfg.n_zones) { snprintf(b, n, "%s", TR("Back", "Vissza")); return; }
    const irr_zone_t *z = &g_cfg.zones[i];
    snprintf(b, n, "%u %s", z->id, z->name);
}
static void lbl_dur(int i, char *b, size_t n)
{
    if (i >= (int)N_DURS) { snprintf(b, n, "%s", TR("Back", "Vissza")); return; }
    snprintf(b, n, TR("%u min", "%u perc"), DURS[i]);
}

static int default_dur_index(void)
{
    int best = 0;
    for (int i = 0; i < (int)N_DURS; i++)
        if (DURS[i] <= g_set.manual_default_min) best = i;
    return best;
}

static void render(void)
{
    char line[32];
    irr_now_t now;
    irr_status_t st;
    fb_clear();
    app_lock();
    app_now(&now);
    irr_engine_status(&g_engine, &now, &st);
    s_st_for_label = &st;

    if (!g_set.provisioned || (s_view == V_HOME && home_kind() >= 3)) {
        page_setup(home_kind() - 3);
        app_unlock();
        return;
    }

    if (g_set.role == ROLE_EXTENDER) {
        bool conn, fs;
        uint16_t mask;
        link_ext_summary(&conn, &fs, &mask);
        fb_text(0, 0, TR(" ZONE EXTENDER", " ZONABOVITO"), true);
        snprintf(line, sizeof(line), "Master %.13s", g_set.link_host[0] ? g_set.link_host : "-");
        fb_text(0, 2, line, false);
        fb_text(0, 3, conn ? (fs ? TR("Linked, no command", "Kapcsolva, nincs parancs") : TR("Linked", "Kapcsolva"))
                           : TR("Not connected", "Nincs kapcsolat"), false);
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

    if (s_view == V_MENU) {
        int ids[4];
        int n = menu_items(ids, &st);
        if (s_sel >= n) s_sel = n - 1;
        draw_list(TR(" MENU", " MENU"), n, s_sel, lbl_menu);
        app_unlock();
        return;
    }
    if (s_view == V_ZONE) {
        draw_list(TR(" QUICK WATER: zone", " GYORS: zona"), g_cfg.n_zones + 1, s_sel, lbl_zone);
        app_unlock();
        return;
    }
    if (s_view == V_DUR) {
        const irr_zone_t *z = irr_find_zone(&g_cfg, s_qw_zone);
        snprintf(line, sizeof(line), " Z%u %s", s_qw_zone, z ? z->name : "");
        draw_list(line, (int)N_DURS + 1, s_sel, lbl_dur);
        app_unlock();
        return;
    }

    /* home: header line */
    if (now.valid) snprintf(line, sizeof(line), "%02lu:%02lu", (unsigned long)(now.sec_of_day / 3600), (unsigned long)(now.sec_of_day / 60 % 60));
    else snprintf(line, sizeof(line), "--:--");
    int page = home_kind();
    if (page != 1) {
        fb_text(0, 0, line, false);
        fb_text(7, 0, st.mode == IRR_MODE_OFF ? TR("OFF", "KI") : (st.rain_delay_until ? TR("DELAY", "SZUNET") : "AUTO"), false);
        fb_text(14, 0, g_net.sta_connected ? "WiFi" : "----", false);
        if (board_fault()) fb_text(19, 0, "!", true);
    }
    if (page == 0) page_status(&now, &st);
    else if (page == 1) page_qr();
    else page_net();

    if (s_msg_ms) {
        fb_text(0, 7, "                     ", false);
        fb_text(0, 7, s_msg, true);
    } else if (s_hold_ms >= 10000) {
        fb_text(0, 7, TR("Setup AP started", "Beallito AP elindult"), true);
    } else if (s_hold_ms >= 3000) {
        fb_text(0, 7, TR("Hold 10s: setup AP", "10 mp: beallito AP"), true);
    } else if (s_hold_ms >= LONG_MS) {
        fb_text(0, 7, TR("Release: menu", "Engedje el: menu"), true);
    }
    app_unlock();
}

/* ------------------------------------------------------------ actions */

static void flash(const char *m)
{
    snprintf(s_msg, sizeof(s_msg), "%s", m);
    s_msg_ms = MSG_MS;
}

static void go_home(void)
{
    s_view = V_HOME;
    s_sel = 0;
}

static void on_event(ui_ev_t ev)
{
    if (ev == EV_NONE) return;
    s_idle_ms = 0;
    irr_now_t now;
    irr_status_t st;
    app_lock();
    app_now(&now);
    irr_engine_status(&g_engine, &now, &st);
    bool setup = !g_set.provisioned;
    bool ext = g_set.role == ROLE_EXTENDER;

    int n = 0;
    int ids[4];
    if (s_view == V_MENU) n = menu_items(ids, &st);
    else if (s_view == V_ZONE) n = g_cfg.n_zones + 1;
    else if (s_view == V_DUR) n = (int)N_DURS + 1;

    if (s_view == V_HOME || setup || ext) {
        if (ev == EV_NEXT) s_page++;
        else if (ev == EV_PREV) s_page = (s_page % home_pages() + home_pages() - 1) % home_pages();
        else if (ev == EV_OK && !setup && !ext && g_set.provisioned) { s_view = V_MENU; s_sel = 0; }
        app_unlock();
        return;
    }
    if (ev == EV_NEXT) { s_sel = (s_sel + 1) % n; app_unlock(); return; }
    if (ev == EV_PREV) { s_sel = (s_sel + n - 1) % n; app_unlock(); return; }

    /* OK */
    if (s_view == V_MENU) {
        int id = ids[s_sel < n ? s_sel : n - 1];
        if (id == M_STOP) {
            irr_engine_stop_all(&g_engine, &now);
            flash(TR("Stopped", "Leallitva"));
            go_home();
        } else if (id == M_QUICK) {
            s_view = V_ZONE;
            s_sel = 0;
        } else {
            go_home();
        }
    } else if (s_view == V_ZONE) {
        if (s_sel >= g_cfg.n_zones) { s_view = V_MENU; s_sel = 0; }
        else { s_qw_zone = g_cfg.zones[s_sel].id; s_view = V_DUR; s_sel = default_dur_index(); }
    } else if (s_view == V_DUR) {
        if (s_sel >= (int)N_DURS) {
            s_view = V_ZONE;
            s_sel = 0;
        } else {
            uint8_t min = DURS[s_sel];
            int rc = irr_engine_run_zone(&g_engine, s_qw_zone, (uint32_t)min * 60, IRR_SRC_MANUAL, &now);
            char m[22];
            if (rc) snprintf(m, sizeof(m), "%s", TR("Not started", "Nem indult el"));
            else snprintf(m, sizeof(m), TR("Z%u %u min started", "Z%u %u perc indul"), s_qw_zone, min);
            flash(m);
            s_page = 0;
            go_home();
        }
    }
    app_unlock();
    app_notify();
}

/* ------------------------------------------------------------ buttons */

static bool gpio_btn(int pin)
{
    return pin >= 0 && gpio_get_level(pin) == 0;
}

static void buttons_init(void)
{
#if CONFIG_IRR_BUTTON_NEXT_GPIO >= 0 || CONFIG_IRR_BUTTON_PREV_GPIO >= 0
    uint64_t mask = 0;
#if CONFIG_IRR_BUTTON_NEXT_GPIO >= 0
    mask |= 1ULL << CONFIG_IRR_BUTTON_NEXT_GPIO;
#endif
#if CONFIG_IRR_BUTTON_PREV_GPIO >= 0
    mask |= 1ULL << CONFIG_IRR_BUTTON_PREV_GPIO;
#endif
    gpio_config_t c = { .pin_bit_mask = mask, .mode = GPIO_MODE_INPUT, .pull_up_en = GPIO_PULLUP_ENABLE };
    gpio_config(&c);
#endif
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
    buttons_init();
    const bool three = CONFIG_IRR_BUTTON_NEXT_GPIO >= 0;
    ESP_LOGI(TAG, "OLED %s, %s button layout", oled ? "found" : "not used", three ? "3" : "1");
    uint32_t held_ms = 0, tick = 0;
    bool ap_started = false, next_was = false, prev_was = false;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(TICK_MS));
        ui_ev_t ev = EV_NONE;

        if (board_button_pressed()) {
            held_ms += TICK_MS;
            if (held_ms >= 10000 && !ap_started) {
                ESP_LOGW(TAG, "button: setup AP");
                net_force_ap();
                ap_started = true;
                s_page = g_set.provisioned ? 3 : 0;     /* setup instructions */
                go_home();
            }
            if (held_ms >= 30000) {
                factory_reset();
            }
        } else {
            if (held_ms >= TICK_MS && held_ms < 10000) {
                if (three) ev = EV_OK;
                else ev = held_ms >= LONG_MS ? EV_OK : EV_NEXT;
            }
            held_ms = 0;
            ap_started = false;
        }
        s_hold_ms = held_ms;

        bool nx = gpio_btn(CONFIG_IRR_BUTTON_NEXT_GPIO), pv = gpio_btn(CONFIG_IRR_BUTTON_PREV_GPIO);
        if (nx && !next_was) ev = EV_NEXT;      /* on press */
        if (pv && !prev_was) ev = EV_PREV;
        next_was = nx;
        prev_was = pv;

        if (oled) on_event(ev);     /* without a display the button only does AP / reset */

        if (s_msg_ms) s_msg_ms = s_msg_ms > TICK_MS ? s_msg_ms - TICK_MS : 0;
        if (s_view != V_HOME && (s_idle_ms += TICK_MS) >= MENU_IDLE_MS) go_home();

        /* redraw every 500 ms, and right after a button event */
        if (oled && (++tick % 10 == 0 || ev != EV_NONE || (held_ms && held_ms % 500 == 0))) {
            render();
            esp_lcd_panel_draw_bitmap(s_panel, 0, 0, W, H, s_fb);
        }
    }
}

void display_start(void)
{
    xTaskCreate(task, "display", 6144, NULL, 2, NULL);
}
