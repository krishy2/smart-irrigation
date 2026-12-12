/*
 * ZoneFlow rev A board driver.
 *
 * Hardware: github.com/syntroniks/zoneflow (CERN-OHL-P-2.0). Pin map, expander bits and
 * keep-alive timing follow hardware/pinmap.yaml and the ZoneFlow firmware
 * (Apache-2.0, Copyright the ZoneFlow authors), ported to C in simplified form.
 *
 * Safety model (from the ZoneFlow design):
 *  - Valves are driven by opto-triacs on a TCA9539 expander. The expander is held in
 *    reset (all outputs off) unless the KEEPALIVE pin toggles.
 *  - KEEPALIVE is toggled 5 ms high / 5 ms low by a timer ISR, and only while the control
 *    loop keeps calling board_heartbeat(). If the firmware hangs, the toggling stops and
 *    the hardware turns the valves and the common relay off within about a second.
 *  - Read-backs (DRV_EN_RB, RLY_B_RB) are checked before and after starting the drive.
 *
 * Not ported yet (see docs/ROADMAP.md M2): valve current sensing (ISENSE), zero-cross
 * supervision, relay weld check, sensor-supply fault polling, 2.0" TFT display and encoder.
 *
 * STATUS: the board has not been built. Nothing here has run on hardware.
 */
#include "sdkconfig.h"

#ifdef CONFIG_IRR_BOARD_ZONEFLOW_A

#include <string.h>

#include "board.h"
#include "driver/gpio.h"
#include "driver/gptimer.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hal/gpio_ll.h"
#include "soc/gpio_struct.h"
#include "irr/engine.h"

static const char *TAG = "zoneflow";

/* GPIOs (hardware/pinmap.yaml, rev A) */
#define GPIO_RAIN        4
#define GPIO_FLOW        5
#define GPIO_RLY_B_RB    7      /* high = relay transistor Q2 off */
#define GPIO_SDA         8
#define GPIO_SCL         9
#define GPIO_KEEPALIVE   17
#define GPIO_BTN_BACK    18
#define GPIO_ENC_SW      38
#define GPIO_BTN_HOME    39
#define GPIO_OC_FAULT_N  40
#define GPIO_DRV_EN_RB   42     /* high = gate drive enabled */
#define GPIO_SENS_PWR_EN 45
#define GPIO_STATUS_LED  46

/* TCA9539 at 0x74 */
#define EXP_ADDR      0x74
#define REG_IN0       0x00
#define REG_IN1       0x01
#define REG_OUT0      0x02
#define REG_OUT1      0x03
#define REG_CFG0      0x06
#define REG_CFG1      0x07
#define BIT_COM_RELAY (1u << 5)     /* port 0, active high */
#define BIT_VARIANT_N (1u << 4)     /* port 1 input, low = 8-zone build */

#define OUT_MASTER 8                /* output index of MV */
#define KA_HALF_PERIOD_MS 5
#define HEARTBEAT_TIMEOUT_MS 3000

static board_info_t s_info = { "ZoneFlow rev A", 9, 8, OUT_MASTER };
static i2c_master_bus_handle_t s_bus;
static i2c_master_dev_handle_t s_exp, s_rtc;
static gptimer_handle_t s_timer;

static volatile bool s_ka_enabled;
static volatile uint32_t s_ms_since_beat;
static DRAM_ATTR uint32_t s_div;
static DRAM_ATTR bool s_level;

static uint16_t s_on_mask;          /* bit n = output n requested on */
static bool s_drive_on;
static const char *s_fault;

/* ------------------------------------------------------------- keep-alive */

static bool IRAM_ATTR ka_isr(gptimer_handle_t t, const gptimer_alarm_event_data_t *e, void *arg)
{
    (void)t; (void)e; (void)arg;
    if (s_ms_since_beat < 0xFFFFFFFF) {
        s_ms_since_beat++;
    }
    if (!s_ka_enabled || s_ms_since_beat > HEARTBEAT_TIMEOUT_MS) {
        s_level = false;
        gpio_ll_set_level(&GPIO, GPIO_KEEPALIVE, 0);    /* steady low = drive off */
        s_div = 0;
        return false;
    }
    if (++s_div >= KA_HALF_PERIOD_MS) {
        s_div = 0;
        s_level = !s_level;
        gpio_ll_set_level(&GPIO, GPIO_KEEPALIVE, s_level ? 1 : 0);
    }
    return false;
}

void board_heartbeat(void)
{
    s_ms_since_beat = 0;
}

const char *board_fault(void)
{
    return s_fault;
}

/* ------------------------------------------------------------- expander */

static esp_err_t exp_write(uint8_t reg, uint8_t v)
{
    uint8_t b[2] = { reg, v };
    return i2c_master_transmit(s_exp, b, 2, 50);
}

static esp_err_t exp_read(uint8_t reg, uint8_t *v)
{
    return i2c_master_transmit_receive(s_exp, &reg, 1, v, 1, 50);
}

static void fault(const char *why)
{
    s_fault = why;
    ESP_LOGE(TAG, "fault: %s", why);
}

static void drive_stop(void)
{
    if (s_exp) {
        exp_write(REG_CFG0, 0xFF & ~BIT_COM_RELAY);     /* valves off (inputs) */
        exp_write(REG_CFG1, 0xFF);
        vTaskDelay(pdMS_TO_TICKS(40));                  /* open relay 40 ms after last output */
        exp_write(REG_OUT0, 0x00);
    }
    s_ka_enabled = false;
    s_drive_on = false;
    gpio_set_level(GPIO_STATUS_LED, 0);
}

static bool drive_start(void)
{
    if (gpio_get_level(GPIO_DRV_EN_RB) != 0 || gpio_get_level(GPIO_RLY_B_RB) == 0) {
        fault("drive read-back wrong before start (shorted driver?)");
        return false;
    }
    board_heartbeat();
    s_ka_enabled = true;
    vTaskDelay(pdMS_TO_TICKS(150));
    if (gpio_get_level(GPIO_DRV_EN_RB) == 0) {
        s_ka_enabled = false;
        fault("gate drive did not enable (over-current latch or no 24 VAC)");
        return false;
    }
    if (gpio_get_level(GPIO_RLY_B_RB) != 0) {
        s_ka_enabled = false;
        fault("relay keep-alive detector did not respond");
        return false;
    }
    /* Expander just left reset: all inputs. Close the common relay first. */
    esp_err_t e = exp_write(REG_OUT0, BIT_COM_RELAY);
    if (e == ESP_OK) e = exp_write(REG_OUT1, 0x00);
    if (e == ESP_OK) e = exp_write(REG_CFG1, 0xFF);
    if (e == ESP_OK) e = exp_write(REG_CFG0, 0xFF & ~BIT_COM_RELAY);
    if (e != ESP_OK) {
        s_ka_enabled = false;
        fault("I/O expander not answering");
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(20));      /* relay closes 20 ms before the first output */
    s_drive_on = true;
    s_fault = NULL;
    gpio_set_level(GPIO_STATUS_LED, 1);
    return true;
}

static void apply_mask(void)
{
    /* A valve is on when its bit is an output driven low (OUT regs hold 0 for valves). */
    uint8_t cfg0 = 0xFF & ~BIT_COM_RELAY;
    uint8_t cfg1 = 0xFF;
    for (int i = 0; i < 4; i++) if (s_on_mask & (1u << i)) cfg0 &= ~(1u << i);
    if (s_on_mask & (1u << OUT_MASTER)) cfg0 &= ~(1u << 4);
    for (int i = 4; i < 8; i++) if (s_on_mask & (1u << i)) cfg1 &= ~(1u << (i - 4));
    if (exp_write(REG_CFG0, cfg0) != ESP_OK || exp_write(REG_CFG1, cfg1) != ESP_OK) {
        fault("I/O expander write failed");
    }
}

void board_set_output(uint8_t idx, bool on)
{
    if (idx >= s_info.n_outputs || (idx >= s_info.n_zones && idx != OUT_MASTER)) {
        return;
    }
    uint16_t m = on ? (s_on_mask | (1u << idx)) : (s_on_mask & ~(1u << idx));
    if (m == s_on_mask) {
        return;
    }
    s_on_mask = m;
    if (m && !s_drive_on && !drive_start()) {
        s_on_mask = 0;
        return;
    }
    if (!m) {
        drive_stop();
        return;
    }
    apply_mask();
}

void board_all_off(void)
{
    s_on_mask = 0;
    drive_stop();
}

/* ------------------------------------------------------------- RTC (PCF8563) */

static uint8_t bcd2(uint8_t v) { return (uint8_t)((v >> 4) * 10 + (v & 0x0F)); }
static uint8_t tobcd(int v) { return (uint8_t)(((v / 10) << 4) | (v % 10)); }

bool board_rtc_read(time_t *utc)
{
    if (!s_rtc) return false;
    uint8_t reg = 0x02, r[7];
    if (i2c_master_transmit_receive(s_rtc, &reg, 1, r, 7, 50) != ESP_OK) return false;
    if (r[0] & 0x80) return false;              /* VL: clock integrity lost */
    int sec = bcd2(r[0] & 0x7F), min = bcd2(r[1] & 0x7F), hour = bcd2(r[2] & 0x3F);
    int day = bcd2(r[3] & 0x3F), mon = bcd2(r[5] & 0x1F), year = 2000 + bcd2(r[6]);
    if (year < 2025 || mon < 1 || mon > 12 || day < 1) return false;
    int64_t days = irr_days_from_civil(year, (unsigned)mon, (unsigned)day);
    *utc = (time_t)(days * 86400 + hour * 3600 + min * 60 + sec);
    return true;
}

void board_rtc_write(time_t utc)
{
    if (!s_rtc || utc < 1735689600) return;
    int32_t days = (int32_t)(utc / 86400);
    uint32_t sod = (uint32_t)(utc % 86400);
    uint16_t y; uint8_t m, d, wd;
    irr_civil_from_days(days, &y, &m, &d, &wd);
    uint8_t b[8] = { 0x02, tobcd(sod % 60), tobcd((sod / 60) % 60), tobcd(sod / 3600), tobcd(d), wd, tobcd(m), tobcd(y - 2000) };
    i2c_master_transmit(s_rtc, b, sizeof(b), 50);
}

/* ------------------------------------------------------------- inputs */

bool board_has_rain_input(void) { return true; }
bool board_rain_wet(void) { return gpio_get_level(GPIO_RAIN) == 0; }
bool board_button_pressed(void) { return gpio_get_level(GPIO_BTN_HOME) == 0; }
const board_info_t *board_info(void) { return &s_info; }
i2c_master_bus_handle_t board_i2c(void) { return s_bus; }

/* ------------------------------------------------------------- init */

esp_err_t board_init(void)
{
    gpio_set_level(GPIO_KEEPALIVE, 0);
    gpio_config_t ka = { .pin_bit_mask = 1ULL << GPIO_KEEPALIVE, .mode = GPIO_MODE_OUTPUT };
    gpio_config(&ka);
    gpio_config_t drv = { .pin_bit_mask = 1ULL << GPIO_DRV_EN_RB, .mode = GPIO_MODE_INPUT, .pull_down_en = GPIO_PULLDOWN_ENABLE };
    gpio_config(&drv);
    gpio_config_t in = {
        .pin_bit_mask = (1ULL << GPIO_RLY_B_RB) | (1ULL << GPIO_OC_FAULT_N) | (1ULL << GPIO_RAIN) |
                        (1ULL << GPIO_FLOW) | (1ULL << GPIO_BTN_HOME) | (1ULL << GPIO_ENC_SW) | (1ULL << GPIO_BTN_BACK),
        .mode = GPIO_MODE_INPUT,
    };
    gpio_config(&in);
    gpio_config_t outs = { .pin_bit_mask = (1ULL << GPIO_STATUS_LED) | (1ULL << GPIO_SENS_PWR_EN), .mode = GPIO_MODE_OUTPUT };
    gpio_config(&outs);
    gpio_set_level(GPIO_STATUS_LED, 0);
    gpio_set_level(GPIO_SENS_PWR_EN, 1);        /* 5 V for rain/flow sensors */

    gptimer_config_t tc = { .clk_src = GPTIMER_CLK_SRC_DEFAULT, .direction = GPTIMER_COUNT_UP, .resolution_hz = 1000000 };
    ESP_ERROR_CHECK(gptimer_new_timer(&tc, &s_timer));
    gptimer_event_callbacks_t cb = { .on_alarm = ka_isr };
    gptimer_alarm_config_t al = { .alarm_count = 1000, .reload_count = 0, .flags.auto_reload_on_alarm = true };
    ESP_ERROR_CHECK(gptimer_register_event_callbacks(s_timer, &cb, NULL));
    ESP_ERROR_CHECK(gptimer_set_alarm_action(s_timer, &al));
    ESP_ERROR_CHECK(gptimer_enable(s_timer));
    ESP_ERROR_CHECK(gptimer_start(s_timer));

    i2c_master_bus_config_t bc = {
        .i2c_port = I2C_NUM_0, .sda_io_num = GPIO_SDA, .scl_io_num = GPIO_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT, .glitch_ignore_cnt = 7,
    };
    if (i2c_new_master_bus(&bc, &s_bus) != ESP_OK) {
        fault("I2C bus init failed");
        return ESP_FAIL;
    }
    i2c_device_config_t ec = { .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = EXP_ADDR, .scl_speed_hz = 400000 };
    i2c_master_bus_add_device(s_bus, &ec, &s_exp);
    i2c_device_config_t rc = { .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = 0x51, .scl_speed_hz = 400000 };
    i2c_master_bus_add_device(s_bus, &rc, &s_rtc);

    /* Variant strap is only readable while the expander is out of reset. */
    if (drive_start()) {
        uint8_t in1 = 0xFF;
        if (exp_read(REG_IN1, &in1) == ESP_OK && (in1 & BIT_VARIANT_N)) {
            s_info.n_zones = 4;
            s_info.name = "ZoneFlow rev A (4 zones)";
        }
        drive_stop();
    }
    ESP_LOGI(TAG, "%s, %u zones + master", s_info.name, s_info.n_zones);
    return s_fault ? ESP_FAIL : ESP_OK;
}

#endif /* CONFIG_IRR_BOARD_ZONEFLOW_A */
