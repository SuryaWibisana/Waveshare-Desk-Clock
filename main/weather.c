#include "weather.h"
#include "esp_timer.h"
#include "clocksave.h"
#include "settings.h"
#include "net.h"

#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "freertos/idf_additions.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "cJSON.h"

static const char *TAG = "weather";

#define UPDATE_PERIOD_MS   (15 * 60 * 1000)
#define RETRY_PERIOD_MS    (60 * 1000)
#define RESP_MAX           16384

static weather_t s_wx;
static char s_err[64];

static void set_err(const char *fmt, int v)
{
    snprintf(s_err, sizeof(s_err), fmt, v);
    ESP_LOGW(TAG, "%s (internal heap free %u, largest %u)", s_err,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
}
static SemaphoreHandle_t s_lock;
static TaskHandle_t s_task;

const char *weather_code_text(int c)
{
    switch (c) {
    case 0:  return "Clear sky";
    case 1:  return "Mainly clear";
    case 2:  return "Partly cloudy";
    case 3:  return "Overcast";
    case 45: case 48: return "Fog";
    case 51: case 53: case 55: return "Drizzle";
    case 56: case 57: return "Freezing drizzle";
    case 61: return "Light rain";
    case 63: return "Rain";
    case 65: return "Heavy rain";
    case 66: case 67: return "Freezing rain";
    case 71: return "Light snow";
    case 73: return "Snow";
    case 75: return "Heavy snow";
    case 77: return "Snow grains";
    case 80: case 81: return "Rain showers";
    case 82: return "Heavy showers";
    case 85: case 86: return "Snow showers";
    case 95: return "Thunderstorm";
    case 96: case 99: return "Storm with hail";
    default: return "Unknown";
    }
}

static double num(cJSON *o, const char *k)
{
    cJSON *v = cJSON_GetObjectItem(o, k);
    return cJSON_IsNumber(v) ? v->valuedouble : 0;
}

static double arr_num(cJSON *o, const char *k, int i)
{
    cJSON *a = cJSON_GetObjectItem(o, k);
    cJSON *v = cJSON_IsArray(a) ? cJSON_GetArrayItem(a, i) : NULL;
    return cJSON_IsNumber(v) ? v->valuedouble : 0;
}

/* "YYYY-MM-DDTHH:MM" (location-local) -> epoch, using the device timezone */
static time_t parse_iso(const char *t)
{
    struct tm tm = { 0 };
    if (sscanf(t, "%d-%d-%dT%d:%d", &tm.tm_year, &tm.tm_mon, &tm.tm_mday, &tm.tm_hour, &tm.tm_min) != 5) return 0;
    tm.tm_year -= 1900;
    tm.tm_mon -= 1;
    tm.tm_isdst = -1;
    return mktime(&tm);
}

static int minutes_of_day(const char *t)
{
    int h, m;
    const char *p = t ? strchr(t, 'T') : NULL;
    if (!p || sscanf(p + 1, "%d:%d", &h, &m) != 2) return -1;
    return h * 60 + m;
}

static bool fetch(void)
{
    const clock_settings_t *cfg = settings_ro();
    if (cfg->lat == 0 && cfg->lon == 0) { set_err("No location set%.0d", 0); return false; }

    char url[768];
    snprintf(url, sizeof(url),
             "https://api.open-meteo.com/v1/forecast?latitude=%.4f&longitude=%.4f"
             "&current=temperature_2m,apparent_temperature,relative_humidity_2m,is_day,weather_code,wind_speed_10m,precipitation"
             "&daily=weather_code,temperature_2m_max,temperature_2m_min,sunrise,sunset,precipitation_sum,snowfall_sum,wind_gusts_10m_max"
             "&minutely_15=precipitation&forecast_minutely_15=9"
             "&hourly=temperature_2m,weather_code,is_day,precipitation_probability&forecast_hours=13"
             "&timezone=auto&forecast_days=%d%s%s",
             cfg->lat, cfg->lon, WX_DAYS,
             cfg->temp_f ? "&temperature_unit=fahrenheit" : "",
             cfg->wind_mph ? "&wind_speed_unit=mph" : "");

    char *buf = heap_caps_malloc(RESP_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) buf = malloc(RESP_MAX);
    if (!buf) { set_err("Out of memory%.0d", 0); return false; }

    esp_http_client_config_t hc = {
        .url = url,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = 10000,
    };
    esp_http_client_handle_t cl = esp_http_client_init(&hc);
    int len = 0;
    bool ok = false;
    esp_err_t oe = cl ? esp_http_client_open(cl, 0) : ESP_ERR_NO_MEM;
    if (oe == ESP_OK) {
        esp_http_client_fetch_headers(cl);
        int status = esp_http_client_get_status_code(cl);
        int r;
        while (len < RESP_MAX - 1 && (r = esp_http_client_read(cl, buf + len, RESP_MAX - 1 - len)) > 0) len += r;
        buf[len] = 0;
        ok = status == 200 && len > 0;
        if (status != 200) set_err("Server error HTTP %d", status);
        else if (len == 0) set_err("Empty response%.0d", 0);
    } else {
        set_err("Connection failed (%d)", oe);
        snprintf(s_err, sizeof(s_err), "Connection failed: %s", esp_err_to_name(oe));
    }
    if (cl) esp_http_client_cleanup(cl);

    cJSON *j = ok ? cJSON_Parse(buf) : NULL;
    free(buf);
    if (ok && !j) set_err("Bad JSON (%d bytes)", len);
    if (!j) return false;

    cJSON *cur = cJSON_GetObjectItem(j, "current");
    cJSON *daily = cJSON_GetObjectItem(j, "daily");
    if (!cur || !daily) {
        cJSON *reason = cJSON_GetObjectItem(j, "reason");
        if (cJSON_IsString(reason)) snprintf(s_err, sizeof(s_err), "API: %.55s", reason->valuestring);
        else set_err("Unexpected response%.0d", 0);
        cJSON_Delete(j);
        return false;
    }
    s_err[0] = 0;

    weather_t w = { 0 };
    w.valid = true;
    w.updated = time(NULL);
    strlcpy(w.city, cfg->city, sizeof(w.city));
    w.temp_f = cfg->temp_f;
    w.wind_mph = cfg->wind_mph;
    w.temp = num(cur, "temperature_2m");
    w.feels = num(cur, "apparent_temperature");
    w.humidity = (int)num(cur, "relative_humidity_2m");
    w.wind = num(cur, "wind_speed_10m");
    w.code = (int)num(cur, "weather_code");
    w.is_day = num(cur, "is_day") != 0;

    /* rain: now, or the first 15-min slot in the next 2 h with >= 0.1 mm */
    w.rain_now = num(cur, "precipitation") >= 0.1;
    w.rain_in_min = -1;
    cJSON *m15 = cJSON_GetObjectItem(j, "minutely_15");
    cJSON *m15t = m15 ? cJSON_GetObjectItem(m15, "time") : NULL;
    time_t now = time(NULL);
    for (int i = 0; m15t && i < cJSON_GetArraySize(m15t); i++) {
        cJSON *t = cJSON_GetArrayItem(m15t, i);
        if (!cJSON_IsString(t) || arr_num(m15, "precipitation", i) < 0.1) continue;
        int mins = (int)((parse_iso(t->valuestring) - now) / 60);
        if (mins < -15 || mins > 120) continue;
        if (mins <= 0) w.rain_now = true;
        else w.rain_in_min = mins;
        break;
    }

    /* hourly: skip the current (already started) hour */
    cJSON *hr = cJSON_GetObjectItem(j, "hourly");
    cJSON *hrt = hr ? cJSON_GetObjectItem(hr, "time") : NULL;
    for (int i = 0; hrt && i < cJSON_GetArraySize(hrt) && w.nhours < WX_HOURS; i++) {
        cJSON *t = cJSON_GetArrayItem(hrt, i);
        if (!cJSON_IsString(t) || parse_iso(t->valuestring) <= now - 1800) continue;
        int m = minutes_of_day(t->valuestring);
        w.hour[w.nhours].hour = m >= 0 ? m / 60 : 0;
        w.hour[w.nhours].temp = arr_num(hr, "temperature_2m", i);
        w.hour[w.nhours].code = (int)arr_num(hr, "weather_code", i);
        w.hour[w.nhours].is_day = arr_num(hr, "is_day", i) != 0;
        w.hour[w.nhours].rain_pct = (int)arr_num(hr, "precipitation_probability", i);
        w.nhours++;
    }

    cJSON *sr = cJSON_GetObjectItem(daily, "sunrise"), *ss = cJSON_GetObjectItem(daily, "sunset");
    cJSON *sr0 = cJSON_IsArray(sr) ? cJSON_GetArrayItem(sr, 0) : NULL;
    cJSON *ss0 = cJSON_IsArray(ss) ? cJSON_GetArrayItem(ss, 0) : NULL;
    w.sunrise_min = cJSON_IsString(sr0) ? minutes_of_day(sr0->valuestring) : -1;
    w.sunset_min  = cJSON_IsString(ss0) ? minutes_of_day(ss0->valuestring) : -1;

    cJSON *times = cJSON_GetObjectItem(daily, "time");
    for (int i = 0; i < WX_DAYS; i++) {
        w.day[i].code = (int)arr_num(daily, "weather_code", i);
        w.day[i].tmax = arr_num(daily, "temperature_2m_max", i);
        w.day[i].tmin = arr_num(daily, "temperature_2m_min", i);
        w.day[i].rain_mm = arr_num(daily, "precipitation_sum", i);
        w.day[i].snow_cm = arr_num(daily, "snowfall_sum", i);
        w.day[i].gust = arr_num(daily, "wind_gusts_10m_max", i);
        cJSON *t = cJSON_IsArray(times) ? cJSON_GetArrayItem(times, i) : NULL;
        if (cJSON_IsString(t)) {      /* "YYYY-MM-DD" -> weekday */
            struct tm tm = { 0 };
            sscanf(t->valuestring, "%d-%d-%d", &tm.tm_year, &tm.tm_mon, &tm.tm_mday);
            tm.tm_year -= 1900;
            tm.tm_mon -= 1;
            tm.tm_hour = 12;
            mktime(&tm);
            w.day[i].wday = tm.tm_wday;
        }
    }
    cJSON_Delete(j);

    xSemaphoreTake(s_lock, portMAX_DELAY);
    w.seq = s_wx.seq + 1;
    s_wx = w;
    xSemaphoreGive(s_lock);
    ESP_LOGI(TAG, "%s: %.1f, %s", w.city, w.temp, weather_code_text(w.code));
    return true;
}

/* ---------------- air quality & pollen ---------------- */

static struct { bool valid; int aqi; float pm25; int lvl; char name[12]; } s_air = { .aqi = -1 };

static int pollen_level(float v, float low, float mod, float high)
{
    if (v <= 0) return 0;
    return v < low ? 1 : v < mod ? 2 : v < high ? 3 : 4;
}

static void fetch_air(void)
{
    const clock_settings_t *cfg = settings_ro();
    if (cfg->lat == 0 && cfg->lon == 0) return;
    char url[320];
    snprintf(url, sizeof(url),
             "https://air-quality-api.open-meteo.com/v1/air-quality?latitude=%.4f&longitude=%.4f"
             "&current=european_aqi,pm2_5,alder_pollen,birch_pollen,grass_pollen,ragweed_pollen,olive_pollen,mugwort_pollen"
             "&timezone=auto", cfg->lat, cfg->lon);
    const int MAX = 3072;
    char *buf = heap_caps_malloc(MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) return;
    esp_http_client_config_t hc = { .url = url, .crt_bundle_attach = esp_crt_bundle_attach, .timeout_ms = 10000 };
    esp_http_client_handle_t cl = esp_http_client_init(&hc);
    int len = 0;
    if (cl && esp_http_client_open(cl, 0) == ESP_OK) {
        esp_http_client_fetch_headers(cl);
        if (esp_http_client_get_status_code(cl) == 200) {
            int r;
            while (len < MAX - 1 && (r = esp_http_client_read(cl, buf + len, MAX - 1 - len)) > 0) len += r;
        }
    }
    if (cl) { esp_http_client_close(cl); esp_http_client_cleanup(cl); }
    buf[len] = 0;
    cJSON *j = len ? cJSON_Parse(buf) : NULL;
    free(buf);
    cJSON *cur = j ? cJSON_GetObjectItem(j, "current") : NULL;
    if (!cur) { ESP_LOGW(TAG, "Air quality: no data"); cJSON_Delete(j); return; }

    /* grains/m3 limits for low / moderate / high (roughly the European pollen scales) */
    static const struct { const char *key, *name; float l, m, h; } P[] = {
        { "alder_pollen",   "alder",   10, 100, 1000 }, { "birch_pollen",   "birch",   10, 100, 1000 },
        { "grass_pollen",   "grass",   10, 50,  150 },  { "ragweed_pollen", "ragweed", 5,  20,  50 },
        { "olive_pollen",   "olive",   10, 100, 500 },  { "mugwort_pollen", "mugwort", 10, 50,  150 },
    };
    int best = 0;
    char name[12] = "";
    for (size_t i = 0; i < sizeof(P) / sizeof(P[0]); i++) {
        cJSON *v = cJSON_GetObjectItem(cur, P[i].key);
        if (!cJSON_IsNumber(v)) continue;
        int l = pollen_level((float)v->valuedouble, P[i].l, P[i].m, P[i].h);
        if (l > best) { best = l; strlcpy(name, P[i].name, sizeof(name)); }
    }
    cJSON *aqi = cJSON_GetObjectItem(cur, "european_aqi"), *pm = cJSON_GetObjectItem(cur, "pm2_5");
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_air.valid = true;
    s_air.aqi = cJSON_IsNumber(aqi) ? aqi->valueint : -1;
    s_air.pm25 = cJSON_IsNumber(pm) ? (float)pm->valuedouble : -1;
    s_air.lvl = best;
    strlcpy(s_air.name, name, sizeof(s_air.name));
    xSemaphoreGive(s_lock);
    cJSON_Delete(j);
}

const char *weather_aqi_text(int a)
{
    return a < 0 ? "?" : a < 20 ? "Good" : a < 40 ? "Fair" : a < 60 ? "Moderate" : a < 80 ? "Poor" : a < 100 ? "Very poor" : "Extremely poor";
}

const char *weather_pollen_text(int l)
{
    static const char *t[5] = { "none", "low", "moderate", "high", "very high" };
    return t[l < 0 ? 0 : l > 4 ? 4 : l];
}

static void weather_task(void *arg)
{
    while (1) {
        net_status_t ns;
        net_get_status(&ns);
        uint32_t wait = RETRY_PERIOD_MS;
        /* HTTPS certificate checks need the correct time */
        if (ns.sta_connected && (ns.time_synced || clocksave_trusted())) {
            if (fetch()) {
                wait = UPDATE_PERIOD_MS;
                static int64_t air_at;
                if (!air_at || esp_timer_get_time() - air_at > 60LL * 60 * 1000000) {   /* hourly */
                    air_at = esp_timer_get_time();
                    fetch_air();
                }
            }
            else if (!s_wx.valid) wait = 30 * 1000;      /* retry sooner while we have nothing */
        } else {
            snprintf(s_err, sizeof(s_err), "%s", ns.sta_connected ? "Waiting for time sync" : "No Wi-Fi");
            wait = 5000;
        }
        /* sleep until the period ends or weather_refresh() wakes us */
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(wait));
    }
}

void weather_refresh(void)
{
    if (s_task) xTaskNotifyGive(s_task);
}

void weather_get(weather_t *out)
{
    if (!s_lock) {                         /* not started (safe mode / early boot) */
        memset(out, 0, sizeof(*out));
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = s_wx;
    out->air_valid = s_air.valid;
    out->aqi = s_air.aqi;
    out->pm25 = s_air.pm25;
    out->pollen_lvl = s_air.lvl;
    strlcpy(out->pollen, s_air.name, sizeof(out->pollen));
    xSemaphoreGive(s_lock);
    strlcpy(out->err, s_err, sizeof(out->err));
}

void weather_init(void)
{
    s_lock = xSemaphoreCreateMutex();
    /* TLS handshake needs room (TLS buffers themselves are in PSRAM) */
    /* stack in PSRAM: this task never writes flash */
    if (xTaskCreateWithCaps(weather_task, "weather", 8192, NULL, 3, &s_task, MALLOC_CAP_SPIRAM) != pdPASS)
        ESP_LOGE(TAG, "weather task: out of memory");
}

/* ---------------- warnings ---------------- */

int weather_warnings(const weather_t *w, char out[][WARN_LEN], int max)
{
    const clock_settings_t *c = settings_ro();
    if (!c->warn_en || !w->valid || time(NULL) - w->updated > 6 * 3600 || max <= 0) return 0;

    /* thresholds are stored in deg C / km/h / mm; the data follows the display units */
    float frost = c->warn_frost, heat = c->warn_heat, gust = c->warn_wind;
    if (w->temp_f) { frost = frost * 9 / 5 + 32; heat = heat * 9 / 5 + 32; }
    if (w->wind_mph) gust *= 0.621f;
    const char *wu = w->wind_mph ? "mph" : "km/h";

    int n = 0;
    static const char *when[2] = { "today", "tomorrow" };
    #define ADD(...) do { if (n < max) snprintf(out[n++], WARN_LEN, __VA_ARGS__); } while (0)
    for (int d = 0; d < 2 && d < WX_DAYS; d++) {
        if (w->day[d].code >= 95)                       ADD("Storms %s", when[d]);
        if (w->day[d].snow_cm >= 1)                     ADD("Snow %s, %.0f cm", when[d], w->day[d].snow_cm);
        else if (w->day[d].rain_mm >= c->warn_rain)     ADD("Heavy rain %s, %.0f mm", when[d], w->day[d].rain_mm);
        if (w->day[d].gust >= gust && gust > 0)         ADD("Gusts %.0f %s %s", w->day[d].gust, wu, when[d]);
        if (w->day[d].tmin <= frost)                    ADD("Frost %s, %.0f\xC2\xB0", d ? "tomorrow" : "tonight", w->day[d].tmin);
        if (w->day[d].tmax >= heat)                     ADD("Heat %s, %.0f\xC2\xB0", when[d], w->day[d].tmax);
    }
    if (w->air_valid && w->aqi >= 60)  ADD("%s air quality (AQI %d)", weather_aqi_text(w->aqi), w->aqi);
    if (w->air_valid && w->pollen_lvl >= 3) ADD("%s %s pollen", w->pollen_lvl >= 4 ? "Very high" : "High", w->pollen);
    #undef ADD
    return n;
}
