#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <time.h>

#define WX_DAYS  4   /* today + 3 */
#define WX_HOURS 12  /* hourly forecast */

typedef struct {
    bool     valid;
    char     err[64];        /* last error, "" if the last update worked */
    uint32_t seq;            /* increments on every successful update */
    time_t   updated;        /* epoch of last successful fetch */
    char     city[48];
    bool     temp_f, wind_mph;

    float    temp, feels;
    int      humidity;       /* % */
    float    wind;
    int      code;           /* WMO weather code */
    bool     is_day;

    /* rain warning (next 2 h, 15-minute resolution) */
    bool     rain_now;
    int      rain_in_min;    /* minutes until rain starts, -1 = none expected */

    /* sun times as minutes after local midnight, -1 = unknown */
    int      sunrise_min, sunset_min;

    int      nhours;
    struct {
        int   hour;          /* local hour of day */
        float temp;
        int   code;
        bool  is_day;
        int   rain_pct;      /* precipitation probability */
    } hour[WX_HOURS];

    struct {
        int   code;
        float tmax, tmin;
        int   wday;          /* 0 = Sunday */
        float rain_mm, snow_cm, gust;   /* daily sums / max gust */
    } day[WX_DAYS];
} weather_t;

/* Start background updates (every 15 min, once time is synced). */
void weather_init(void);

/* Force an update soon (settings changed). */
void weather_refresh(void);

void weather_get(weather_t *out);

/* WMO code -> short English description */
const char *weather_code_text(int code);

/* Weather warnings for today and tomorrow from the forecast and the thresholds
   in the settings ("Frost tonight, -3°"). Returns the number written. */
#define WARN_LEN 40
int weather_warnings(const weather_t *w, char out[][WARN_LEN], int max);
