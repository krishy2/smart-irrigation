/*
 * Flow meter on a pulse / contact input (GPIO chosen in Settings, same pins as the DS18B20).
 * Hall-effect sensors (open collector, a few hundred pulses per litre) and reed-contact water
 * meters (1 pulse per 1..100 l) both pull the input low; wire with a pull-up to 3.3 V
 * (the internal pull-up is enabled, ~30-100 kOhm; add 4.7-10 kOhm for long cables).
 * Edges closer than 1.5 ms are ignored (contact bounce); that allows up to ~600 Hz.
 * GPIO2 is a boot strap pin: a sensor that holds it low at power-up stops the boot.
 */
#include "app.h"

static int8_t s_pin = -1;
static volatile uint32_t s_count;
static volatile uint32_t s_last_us;
static uint32_t s_taken;

static void IRAM_ATTR isr()
{
    uint32_t now = micros();
    if (now - s_last_us < 1500) return;
    s_last_us = now;
    s_count++;
}

void flow_start()
{
    if (s_pin >= 0) detachInterrupt(digitalPinToInterrupt(s_pin));
    s_pin = board_temp_pin_ok(g_set.flow_pin) && g_set.flow_pin != g_set.temp_pin ? g_set.flow_pin : -1;
    board_serial_apply();
    if (s_pin < 0) return;
    pinMode(s_pin, INPUT_PULLUP);
    s_taken = s_count;
    attachInterrupt(digitalPinToInterrupt(s_pin), isr, FALLING);
}

uint32_t flow_take()
{
    uint32_t c = s_count;
    uint32_t n = c - s_taken;
    s_taken = c;
    return s_pin >= 0 ? n : 0;
}
