#include <string.h>
#include "settings.h"
#define DEFAULT_WIFI_SSID "MyWiFi"
#define DEFAULT_WIFI_PASS ""
#define V8_MARK 0xA8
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
