/*
 * Open-Meteo daily forecast cache ("run on last known plan").
 *
 * The firmware fetches 7 past + 7 forecast days, keeps them (RAM + flash) and every day builds
 * the engine's weather input for *today* from the cache. When the internet or Open-Meteo is
 * down the controller keeps adjusting from the last forecast for up to a week; after that the
 * weather input is invalid and programs run their programmed times (factor 100 %).
 */
#pragma once

#include <stddef.h>

#include "cJSON.h"
#include "irr/weather.h"

#ifdef __cplusplus
extern "C" {
#endif

#define IRR_FC_PAST     7
#define IRR_FC_AHEAD    7
#define IRR_FC_DAYS     (IRR_FC_PAST + IRR_FC_AHEAD)

typedef struct {
    bool valid;
    int32_t day0;               /* local day number of index 0 */
    uint8_t n;
    float et0[IRR_FC_DAYS];
    float rain[IRR_FC_DAYS];
    float tmin[IRR_FC_DAYS];
    float tmax[IRR_FC_DAYS];
    float wind[IRR_FC_DAYS];
    uint8_t prob[IRR_FC_DAYS];
    int16_t sunrise[IRR_FC_DAYS];   /* minute of day, local */
    int16_t sunset[IRR_FC_DAYS];
} irr_forecast_t;

/* Request URL (scheme "http" or "https"). */
void irr_forecast_url(char *buf, size_t n, const char *scheme, double lat, double lon);

/* Parse an Open-Meteo response. Returns NULL or a static error. */
const char *irr_forecast_parse(const cJSON *j, irr_forecast_t *fc);

/* Engine input for local day `today`. Returns false (and w->valid = false) when the cache
 * does not cover today. */
bool irr_forecast_weather(const irr_forecast_t *fc, int32_t today, irr_weather_t *w);

/* Forecast days left after today (-1 = today not covered). */
int irr_forecast_days_left(const irr_forecast_t *fc, int32_t today);

/* Compact persistence. */
cJSON *irr_forecast_to_json(const irr_forecast_t *fc);
bool irr_forecast_from_json(const cJSON *j, irr_forecast_t *fc);

#ifdef __cplusplus
}
#endif
