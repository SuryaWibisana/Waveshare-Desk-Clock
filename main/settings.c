#include "settings.h"

#include <string.h>
#include <stddef.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "esp_log.h"

/* Optional built-in Wi-Fi credentials (main/wifi_secrets.h, not committed). */
#if __has_include("wifi_secrets.h")
#include "wifi_secrets.h"
#endif
#ifndef DEFAULT_WIFI_SSID
#define DEFAULT_WIFI_SSID ""
#define DEFAULT_WIFI_PASS ""
#endif

#define NVS_NS        "clock"
#define NVS_KEY       "cfg"
#define CFG_VERSION   1

static const char *TAG = "settings";
#define V8_MARK 0xA8

typedef struct {
    uint32_t version;
    clock_settings_t s;
} stored_t;

static clock_settings_t s_cfg;
static SemaphoreHandle_t s_lock;
static void fix_pages(clock_settings_t *c);
static void kt_defaults(clock_settings_t *o)
{
    static const char *n[KT_COUNT] = { "Pasta", "Eggs", "Tea", "Pizza" };
    static const uint16_t t[KT_COUNT] = { 480, 360, 180, 720 };
    for (int i = 0; i < KT_COUNT; i++) { strlcpy(o->kt_name[i], n[i], sizeof(o->kt_name[i])); o->kt_secs[i] = t[i]; }
}

void settings_defaults(clock_settings_t *o)
{
    memset(o, 0, sizeof(*o));
    strlcpy(o->ssid, DEFAULT_WIFI_SSID, sizeof(o->ssid));
    strlcpy(o->pass, DEFAULT_WIFI_PASS, sizeof(o->pass));
    strcpy(o->hostname, "deskclock");
    strcpy(o->tz_name, "Europe/Budapest");
    strcpy(o->tz, "CET-1CEST,M3.5.0,M10.5.0/3");
    strcpy(o->ntp, "pool.ntp.org");
    o->h24 = true;
    o->show_sec = true;
    o->show_date = true;
    o->date_fmt = DATE_FMT_DMY;
    o->brightness = 70;
    o->color = 0xFFFFFF;
    o->night_en = false;
    o->night_from = 22;
    o->night_to = 7;
    o->night_bri = 10;

    o->status_pos = STATUS_TOP;
    o->swap_btns = false;
    o->ann_interval = 0;
    o->ann_style = ANN_CHIME_VOICE;
    o->volume = 60;
    o->quiet_mode = QUIET_NIGHT;
    o->quiet_from = 22;
    o->quiet_to = 7;
    strcpy(o->city, "Budapest");
    o->lat = 47.4984f;
    o->lon = 19.0405f;
    o->temp_f = false;
    o->wind_mph = false;

    o->rot_mode = ROT_FIXED_0;
    o->rot_reverse = false;
    o->rot_ref = 270;           /* overwritten by "Calibrate" in the dashboard */
    o->sd_chime = true;

    o->ann_mute = false;
    o->clock_face = FACE_DIGITAL;
    o->night_sun = false;
    o->facedown_off = true;
    o->facedown_inv = false;
    o->bat_dim = true;
    o->timer_secs = 5 * 60;
    o->night_face = true;
    o->sunrise_min = 15;
    o->auth_en = false;
    o->auth_pass[0] = 0;
    o->tap_wake = false;        /* opt-in */
    o->tap_sens = 1;
    o->gentle_mask = 0x0F;
    o->speak_weather = 0;
    o->scr_timeout = 0;
    strcpy(o->stations[0].name, "Rock Radio");
    strcpy(o->stations[0].url, "https://playerservices.streamtheworld.com/api/livestream-redirect/ROCK_RADIO_128.mp3");
    strcpy(o->stations[1].name, "Radio Blanik");
    strcpy(o->stations[1].url, "https://ice.abradio.cz/blanikfm128.mp3");
    o->radio_last = 0;
    o->radio_vol = 40;
    o->v8_mark = V8_MARK;
    o->ticker_mask = 0x0F;
    o->event_days = 7;
    kt_defaults(o);
    o->briefing = true;
    o->brief_mark = 0xB1;
    o->smooth_sec = true;
    o->sec_mark = 0xC1;
    o->tap_click = true;
    o->click_mark = 0xC2;
    o->tut_seen = false;
    o->tut_mark = 0xC3;
    static const world_clock_t wc[WORLD_COUNT] = {
        { "Jakarta", "<+07>-7" }, { "Tokyo", "JST-9" }, { "London", "GMT0BST,M3.5.0/1,M10.5.0" },
    };
    memcpy(o->world, wc, sizeof(wc));
    strcpy(o->events[0].name, "Christmas");
    o->events[0].month = 12; o->events[0].day = 24;
    strcpy(o->events[1].name, "New Year");
    o->events[1].month = 1; o->events[1].day = 1;
    o->warn_en = true;
    o->warn_frost = 0;
    o->warn_wind = 60;
    o->warn_rain = 15;
    o->warn_heat = 33;
    static const uint8_t order[PAGE_MAX] = { PG_SETTINGS, PG_CLOCK, PG_WEATHER, PG_WORLD, PG_RADIO,
                                             PG_TIMER, PG_NET, PG_SENSORS };
    memcpy(o->page_order, order, sizeof(order));
    o->page_mask = 0xFF;
    o->start_page = PG_CLOCK;
    for (int i = 0; i < ALARM_COUNT; i++) {
        o->alarms[i] = (alarm_cfg_t){ .en = false, .hour = 7, .min = 0, .days = 0x3E /* Mon-Fri */, .sound = 0 };
    }
}

/* size of the settings as saved by the first firmware version */
#define V1_SIZE  offsetof(clock_settings_t, status_pos)

void settings_init(void)
{
    s_lock = xSemaphoreCreateMutex();
    settings_defaults(&s_cfg);

    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) {
        ESP_LOGI(TAG, "No stored settings, using defaults");
        return;
    }
    /* Pre-fill with defaults: an older (shorter) blob only overwrites the
       fields it knows about, newly added fields keep their defaults. */
    static stored_t st;                 /* static: ~2.5 KB */
    st.version = 0;
    st.s = s_cfg;
    size_t len = sizeof(st);
    esp_err_t err = nvs_get_blob(h, NVS_KEY, &st, &len);
    nvs_close(h);

    if (err == ESP_OK && len >= sizeof(uint32_t) + V1_SIZE && len <= sizeof(st) && st.version == CFG_VERSION) {
        s_cfg = st.s;
        /* make sure strings are terminated even if flash was garbage */
        s_cfg.ssid[sizeof(s_cfg.ssid) - 1] = 0;
        s_cfg.pass[sizeof(s_cfg.pass) - 1] = 0;
        s_cfg.hostname[sizeof(s_cfg.hostname) - 1] = 0;
        s_cfg.tz_name[sizeof(s_cfg.tz_name) - 1] = 0;
        s_cfg.tz[sizeof(s_cfg.tz) - 1] = 0;
        s_cfg.ntp[sizeof(s_cfg.ntp) - 1] = 0;
        s_cfg.city[sizeof(s_cfg.city) - 1] = 0;
        s_cfg.auth_pass[sizeof(s_cfg.auth_pass) - 1] = 0;
        for (int i = 0; i < ALARM_COUNT; i++) s_cfg.alarm_file[i][sizeof(s_cfg.alarm_file[i]) - 1] = 0;
        if (s_cfg.auth_en && !s_cfg.auth_pass[0]) s_cfg.auth_en = false;   /* never lock out */
        if (!s_cfg.ssid[0] && DEFAULT_WIFI_SSID[0]) {   /* never configured: use built-in Wi-Fi */
            strlcpy(s_cfg.ssid, DEFAULT_WIFI_SSID, sizeof(s_cfg.ssid));
            strlcpy(s_cfg.pass, DEFAULT_WIFI_PASS, sizeof(s_cfg.pass));
        }
        if (s_cfg.timer_secs == 0) s_cfg.timer_secs = 5 * 60;
        /* string fields from flash must be terminated */
        for (int i = 0; i < RADIO_COUNT; i++) { s_cfg.stations[i].name[23] = 0; s_cfg.stations[i].url[127] = 0; }
        for (int i = 0; i < WORLD_COUNT; i++) { s_cfg.world[i].name[19] = 0; s_cfg.world[i].tz[47] = 0; }
        for (int i = 0; i < EVENT_COUNT; i++) s_cfg.events[i].name[23] = 0;
        ESP_LOGI(TAG, "Loaded settings (ssid='%s', tz='%s')", s_cfg.ssid, s_cfg.tz);
        if (s_cfg.v8_mark != V8_MARK) {          /* saved by v1.5.0 or older */
            s_cfg.v8_mark = V8_MARK;
            s_cfg.ticker_mask = 0x0F;
            s_cfg.event_days = 7;
        }
        if (s_cfg.touch_dx < -40 || s_cfg.touch_dx > 40) s_cfg.touch_dx = 0;
        bool kt_any = false;                     /* saved before kitchen timers existed */
        for (int i = 0; i < KT_COUNT; i++) { s_cfg.kt_name[i][15] = 0; if (s_cfg.kt_secs[i]) kt_any = true; }
        if (!kt_any) kt_defaults(&s_cfg);
        s_cfg.voice[sizeof(s_cfg.voice) - 1] = 0;
        if (s_cfg.brief_mark != 0xB1) { s_cfg.brief_mark = 0xB1; s_cfg.briefing = true; }   /* new setting: on */
        if (s_cfg.sec_mark != 0xC1) { s_cfg.sec_mark = 0xC1; s_cfg.smooth_sec = true; s_cfg.sec_ring = false; }
        if (s_cfg.click_mark != 0xC2) { s_cfg.click_mark = 0xC2; s_cfg.tap_click = true; }
        if (s_cfg.tut_mark != 0xC3) { s_cfg.tut_mark = 0xC3; s_cfg.tut_seen = false; }
        /* Rock Radio's old fixed server (27823...) went away: use the redirect address */
        for (int i = 0; i < RADIO_COUNT; i++)
            if (strstr(s_cfg.stations[i].url, "27823.live.streamtheworld.com"))
                strcpy(s_cfg.stations[i].url, "https://playerservices.streamtheworld.com/api/livestream-redirect/ROCK_RADIO_128.mp3");
        if (s_cfg.touch_dy < -40 || s_cfg.touch_dy > 40) s_cfg.touch_dy = 0;
        fix_pages(&s_cfg);
    } else {
        ESP_LOGW(TAG, "Stored settings invalid/outdated, using defaults");
    }
}

const clock_settings_t *settings_ro(void) { return &s_cfg; }

/* make sure the page order is a permutation and the clock is always shown */
static void fix_pages(clock_settings_t *c)
{
    uint8_t seen = 0, n = 0, order[PAGE_MAX];
    for (int i = 0; i < PAGE_MAX; i++) {
        uint8_t p = c->page_order[i];
        if (p < PAGE_IDS && !(seen & (1 << p))) { seen |= 1 << p; order[n++] = p; }
    }
    for (int p = 0; p < PAGE_IDS; p++) if (!(seen & (1 << p))) order[n++] = p;
    memcpy(c->page_order, order, PAGE_MAX);
    c->page_mask |= 1 << PG_CLOCK;
    if (c->start_page >= PAGE_IDS || !(c->page_mask & (1 << c->start_page))) c->start_page = PG_CLOCK;
}

void settings_get(clock_settings_t *out)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = s_cfg;
    xSemaphoreGive(s_lock);
}

void settings_set(const clock_settings_t *in)
{
    /* static: the settings are ~2.5 KB, too big for the callers' small stacks */
    static stored_t st;
    static SemaphoreHandle_t save_lock;
    if (!save_lock) save_lock = xSemaphoreCreateMutex();

    xSemaphoreTake(save_lock, portMAX_DELAY);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_cfg = *in;
    fix_pages(&s_cfg);
    st.version = CFG_VERSION;
    st.s = s_cfg;
    xSemaphoreGive(s_lock);

    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        esp_err_t err = nvs_set_blob(h, NVS_KEY, &st, sizeof(st));
        if (err == ESP_OK) err = nvs_commit(h);
        nvs_close(h);
        if (err != ESP_OK) ESP_LOGE(TAG, "Saving failed: %s", esp_err_to_name(err));
    }
    xSemaphoreGive(save_lock);
}

void settings_reset(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_erase_all(h);
        nvs_commit(h);
        nvs_close(h);
    }
}
