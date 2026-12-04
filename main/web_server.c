#include "web_server.h"
#include "update.h"
#include "eventlog.h"
#include "settings.h"
#include "net.h"
#include "ui.h"
#include "power.h"
#include "clocksave.h"
#include "radio.h"
#include <strings.h>
#include <dirent.h>
#include "worldtime.h"
#include "weather.h"
#include "audio.h"
#include "imu.h"
#include "storage.h"
#include <math.h>

#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "esp_log.h"
#include "esp_http_server.h"
#include "esp_timer.h"
#include "esp_system.h"
#include "esp_heap_caps.h"
#include "cJSON.h"
#include "mbedtls/base64.h"
#include "esp_ota_ops.h"
#include "esp_app_format.h"
#include "esp_app_desc.h"
#include "alarm.h"
#include "health.h"

static const char *TAG = "web";

extern const char index_html_start[] asm("_binary_index_html_start");
extern const char index_html_end[]   asm("_binary_index_html_end");

#define MAX_BODY 8192

/* ---------- helpers ---------- */

static esp_err_t send_json(httpd_req_t *req, cJSON *root)
{
    char *txt = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!txt) return httpd_resp_send_500(req);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    esp_err_t r = httpd_resp_sendstr(req, txt);
    free(txt);
    return r;
}

static void reboot_cb(void *arg) { health_user_restart("Restart (dashboard)"); esp_restart(); }

static void schedule_reboot(int ms)
{
    static esp_timer_handle_t t;
    if (!t) {
        const esp_timer_create_args_t a = { .callback = reboot_cb, .name = "reboot" };
        esp_timer_create(&a, &t);
    }
    esp_timer_start_once(t, (int64_t)ms * 1000);
}

static void copy_str(cJSON *root, const char *key, char *dst, size_t len)
{
    cJSON *it = cJSON_GetObjectItem(root, key);
    if (cJSON_IsString(it) && it->valuestring) strlcpy(dst, it->valuestring, len);
}

static void copy_bool(cJSON *root, const char *key, bool *dst)
{
    cJSON *it = cJSON_GetObjectItem(root, key);
    if (cJSON_IsBool(it)) *dst = cJSON_IsTrue(it);
}

static void copy_u8_item(cJSON *it, uint8_t *dst, int hi)
{
    if (cJSON_IsNumber(it) && it->valueint >= 0 && it->valueint <= hi) *dst = (uint8_t)it->valueint;
}

static void copy_u8(cJSON *root, const char *key, uint8_t *dst, int lo, int hi)
{
    cJSON *it = cJSON_GetObjectItem(root, key);
    if (cJSON_IsNumber(it)) {
        int v = it->valueint;
        if (v < lo) v = lo;
        if (v > hi) v = hi;
        *dst = (uint8_t)v;
    }
}

static bool valid_hostname(const char *h)
{
    size_t n = strlen(h);
    if (n == 0 || n > 31) return false;
    for (size_t i = 0; i < n; i++) {
        char c = h[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) return false;
    }
    return h[0] != '-' && h[n - 1] != '-';
}

/* ---------- optional password (HTTP basic auth, user "admin") ---------- */

static bool auth_ok(httpd_req_t *req)
{
    const clock_settings_t *c = settings_ro();
    if (!c->auth_en || !c->auth_pass[0]) return true;

    char hdr[128];
    if (httpd_req_get_hdr_value_str(req, "Authorization", hdr, sizeof(hdr)) != ESP_OK) return false;
    if (strncmp(hdr, "Basic ", 6) != 0) return false;

    char plain[48], expect[96];
    size_t olen = 0;
    snprintf(plain, sizeof(plain), "admin:%s", c->auth_pass);
    if (mbedtls_base64_encode((unsigned char *)expect, sizeof(expect), &olen,
                              (const unsigned char *)plain, strlen(plain)) != 0) return false;
    expect[olen] = 0;
    return strcmp(hdr + 6, expect) == 0;
}

static esp_err_t send_401(httpd_req_t *req)
{
    httpd_resp_set_status(req, "401 Unauthorized");
    httpd_resp_set_hdr(req, "WWW-Authenticate", "Basic realm=\"Desk Clock\"");
    httpd_resp_set_type(req, "text/plain");
    return httpd_resp_sendstr(req, "Password required (user: admin)");
}

#define AUTH_CHECK(req) do { if (!auth_ok(req)) return send_401(req); } while (0)

/* ---------- handlers ---------- */

static esp_err_t h_index(httpd_req_t *req)
{
    AUTH_CHECK(req);
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-cache");   /* after an update the browser must load the new page */
    return httpd_resp_send(req, index_html_start, index_html_end - index_html_start - 1);
}

static esp_err_t h_status(httpd_req_t *req)
{
    AUTH_CHECK(req);
    net_status_t ns;
    net_get_status(&ns);
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    char tbuf[32];
    strftime(tbuf, sizeof(tbuf), "%Y-%m-%d %H:%M:%S", &tm);

    cJSON *r = cJSON_CreateObject();
    cJSON_AddStringToObject(r, "time", tbuf);
    cJSON_AddNumberToObject(r, "epoch", (double)now);
    cJSON_AddBoolToObject(r, "synced", ns.time_synced);
    cJSON_AddNumberToObject(r, "last_sync", (double)ns.last_sync);
    cJSON_AddBoolToObject(r, "connected", ns.sta_connected);
    cJSON_AddStringToObject(r, "ip", ns.sta_ip);
    cJSON_AddStringToObject(r, "ssid", ns.ssid);
    cJSON_AddNumberToObject(r, "rssi", ns.rssi);
    cJSON_AddBoolToObject(r, "ap", ns.ap_active);
    cJSON_AddStringToObject(r, "ap_ssid", ns.ap_ssid);
    cJSON_AddStringToObject(r, "hostname", ns.hostname);
    cJSON_AddNumberToObject(r, "uptime", (double)(esp_timer_get_time() / 1000000));
    cJSON_AddNumberToObject(r, "heap", (double)esp_get_free_heap_size());

    battery_t b;
    power_get(&b);
    cJSON_AddNumberToObject(r, "bat_v", (int)(b.voltage * 100) / 100.0);
    cJSON_AddNumberToObject(r, "bat_pct", b.percent);
    cJSON_AddBoolToObject(r, "charging", b.charging);

    cJSON_AddStringToObject(r, "version", esp_app_get_description()->version);
    cJSON_AddBoolToObject(r, "safe_mode", health_safe_mode());
    cJSON_AddBoolToObject(r, "low_mem", health_low_mem());
    cJSON_AddNumberToObject(r, "ram_min", health_int_min());
    cJSON_AddStringToObject(r, "ota_state", health_ota_state());
    {
        const esp_partition_t *bad = esp_ota_get_last_invalid_partition();
        esp_app_desc_t d;
        if (bad && esp_ota_get_partition_description(bad, &d) == ESP_OK)
            cJSON_AddStringToObject(r, "rolled_back", d.version);
    }
    cJSON_AddStringToObject(r, "built", esp_app_get_description()->date);
    cJSON_AddBoolToObject(r, "on_battery", b.on_battery);
    cJSON_AddNumberToObject(r, "bat_eta", b.eta_min);
    cJSON_AddNumberToObject(r, "bat_wait", b.eta_wait);
    cJSON_AddNumberToObject(r, "bat_full", b.full_min);
    {
        char eta[32];
        power_eta_text(&b, eta, sizeof(eta));
        cJSON_AddStringToObject(r, "bat_eta_txt", eta);
        static const char *ts[] = { "none", "estimate", "exact", "synced" };
        cJSON_AddStringToObject(r, "time_state", ts[clocksave_state()]);
    }
    cJSON_AddBoolToObject(r, "alarm_ringing", alarm_is_ringing());
    cJSON_AddNumberToObject(r, "snooze_until", (double)alarm_snooze_until());
    cJSON_AddBoolToObject(r, "sd", storage_mounted());
    cJSON_AddNumberToObject(r, "sd_mb", storage_size_mb());
    char snd[64];
    cJSON_AddStringToObject(r, "sd_chime_file",
                            storage_find_sound(SD_MOUNT "/chime", snd, sizeof(snd)) ? snd + sizeof(SD_MOUNT) : "");
    cJSON_AddStringToObject(r, "sd_alarm_file",
                            storage_find_sound(SD_MOUNT "/alarm", snd, sizeof(snd)) ? snd + sizeof(SD_MOUNT) : "");

    float ang;
    bool flat;
    cJSON_AddBoolToObject(r, "imu", imu_present());
    if (imu_get_angle(&ang, &flat)) {
        cJSON_AddNumberToObject(r, "imu_angle", (int)ang);
        cJSON_AddBoolToObject(r, "imu_flat", flat);
        cJSON_AddBoolToObject(r, "imu_facedown", imu_face_down());
    }

    weather_t w;
    weather_get(&w);
    cJSON_AddBoolToObject(r, "wx_ok", w.valid);
    cJSON_AddStringToObject(r, "wx_err", w.err);
    cJSON_AddNumberToObject(r, "heap_int", (double)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    if (w.valid) {
        cJSON_AddNumberToObject(r, "wx_updated", (double)w.updated);
        cJSON_AddNumberToObject(r, "wx_temp", w.temp);
        cJSON_AddStringToObject(r, "wx_text", weather_code_text(w.code));
        cJSON_AddBoolToObject(r, "rain_now", w.rain_now);
        cJSON_AddNumberToObject(r, "rain_in", w.rain_in_min);
    }
    char warn[6][WARN_LEN];
    int nw = weather_warnings(&w, warn, 6);
    cJSON *wa = cJSON_AddArrayToObject(r, "warnings");
    for (int i = 0; i < nw; i++) cJSON_AddItemToArray(wa, cJSON_CreateString(warn[i]));

    cJSON *ra = cJSON_AddObjectToObject(r, "radio");
    cJSON_AddBoolToObject(ra, "on", radio_is_on());
    cJSON_AddNumberToObject(ra, "station", radio_station());
    cJSON_AddStringToObject(ra, "status", radio_status());
    cJSON_AddNumberToObject(ra, "sleep", radio_sleep_left());
    cJSON_AddNumberToObject(ra, "volume", radio_volume());
    cJSON_AddStringToObject(ra, "title", radio_title());
    cJSON_AddStringToObject(ra, "name", radio_name(radio_station()));
    if (w.air_valid) {
        cJSON *aq = cJSON_AddObjectToObject(r, "air");
        cJSON_AddNumberToObject(aq, "aqi", w.aqi);
        cJSON_AddStringToObject(aq, "text", weather_aqi_text(w.aqi));
        cJSON_AddStringToObject(aq, "pollen", w.pollen);
        cJSON_AddStringToObject(aq, "pollen_lvl", weather_pollen_text(w.pollen_lvl));
    }
    {
        update_status_t u;
        update_get(&u);
        cJSON *up = cJSON_AddObjectToObject(r, "update");
        cJSON_AddStringToObject(up, "latest", u.latest);
        cJSON_AddBoolToObject(up, "available", u.available);
        cJSON_AddBoolToObject(up, "checking", u.checking);
        cJSON_AddBoolToObject(up, "installing", u.installing);
        cJSON_AddNumberToObject(up, "progress", u.progress);
        cJSON_AddStringToObject(up, "err", u.err);
    }
    cJSON *kts = cJSON_AddArrayToObject(r, "kt");
    for (int i = 0; i < KT_COUNT; i++) cJSON_AddItemToArray(kts, cJSON_CreateNumber(ui_kt_left(i)));

    if (clocksave_state() != TIME_NONE) {
        const clock_settings_t *c = settings_ro();
        int days, ev = event_next(c->events, EVENT_COUNT, &tm, &days);
        if (ev >= 0) {
            cJSON *e = cJSON_AddObjectToObject(r, "next_event");
            cJSON_AddStringToObject(e, "name", c->events[ev].name);
            cJSON_AddNumberToObject(e, "days", days);
        }
        cJSON *wl = cJSON_AddArrayToObject(r, "world");
        for (int i = 0; i < WORLD_COUNT; i++) {
            if (!c->world[i].name[0]) continue;
            struct tm t;
            world_localtime(c->world[i].tz, now, &t);
            char b[24];
            strftime(b, sizeof(b), "%a %H:%M", &t);
            cJSON *o = cJSON_CreateObject();
            cJSON_AddStringToObject(o, "name", c->world[i].name);
            cJSON_AddStringToObject(o, "time", b);
            cJSON_AddItemToArray(wl, o);
        }
    }
    return send_json(req, r);
}

static esp_err_t h_get_settings(httpd_req_t *req)
{
    AUTH_CHECK(req);
    const clock_settings_t *c = settings_ro();
    char color[12];
    snprintf(color, sizeof(color), "#%06lX", (unsigned long)(c->color & 0xFFFFFF));

    cJSON *r = cJSON_CreateObject();
    cJSON_AddStringToObject(r, "ssid", c->ssid);
    cJSON_AddBoolToObject(r, "has_pass", c->pass[0] != 0);
    char q[24] = "", full[4] = "";
    if (httpd_req_get_url_query_str(req, q, sizeof(q)) == ESP_OK) httpd_query_key_value(q, "full", full, sizeof(full));
    if (full[0] == '1') {                         /* settings backup: include secrets */
        cJSON_AddStringToObject(r, "pass", c->pass);
        cJSON_AddStringToObject(r, "auth_pass", c->auth_pass);
    }
    cJSON_AddStringToObject(r, "hostname", c->hostname);
    cJSON_AddStringToObject(r, "tz_name", c->tz_name);
    cJSON_AddStringToObject(r, "tz", c->tz);
    cJSON_AddStringToObject(r, "ntp", c->ntp);
    cJSON_AddBoolToObject(r, "h24", c->h24);
    cJSON_AddBoolToObject(r, "show_sec", c->show_sec);
    cJSON_AddBoolToObject(r, "smooth_sec", c->smooth_sec);
    cJSON_AddBoolToObject(r, "tap_click", c->tap_click);
    cJSON_AddBoolToObject(r, "sec_ring", c->sec_ring);
    cJSON_AddBoolToObject(r, "show_date", c->show_date);
    cJSON_AddNumberToObject(r, "date_fmt", c->date_fmt);
    cJSON_AddNumberToObject(r, "brightness", c->brightness);
    cJSON_AddStringToObject(r, "color", color);
    cJSON_AddBoolToObject(r, "night_en", c->night_en);
    cJSON_AddNumberToObject(r, "night_from", c->night_from);
    cJSON_AddNumberToObject(r, "night_to", c->night_to);
    cJSON_AddNumberToObject(r, "night_bri", c->night_bri);
    cJSON_AddNumberToObject(r, "status_pos", c->status_pos);
    cJSON_AddBoolToObject(r, "swap_btns", c->swap_btns);
    cJSON_AddNumberToObject(r, "ann_interval", c->ann_interval);
    cJSON_AddNumberToObject(r, "ann_style", c->ann_style);
    cJSON_AddNumberToObject(r, "volume", c->volume);
    cJSON_AddNumberToObject(r, "quiet_mode", c->quiet_mode);
    cJSON_AddNumberToObject(r, "quiet_from", c->quiet_from);
    cJSON_AddNumberToObject(r, "quiet_to", c->quiet_to);
    cJSON_AddStringToObject(r, "city", c->city);
    cJSON_AddNumberToObject(r, "lat", c->lat);
    cJSON_AddNumberToObject(r, "lon", c->lon);
    cJSON_AddBoolToObject(r, "temp_f", c->temp_f);
    cJSON_AddBoolToObject(r, "wind_mph", c->wind_mph);
    cJSON_AddNumberToObject(r, "rot_mode", c->rot_mode);
    cJSON_AddBoolToObject(r, "rot_reverse", c->rot_reverse);
    cJSON_AddNumberToObject(r, "rot_ref", c->rot_ref);
    cJSON_AddBoolToObject(r, "sd_chime", c->sd_chime);
    cJSON_AddBoolToObject(r, "ann_mute", c->ann_mute);
    cJSON_AddNumberToObject(r, "clock_face", c->clock_face);
    cJSON_AddBoolToObject(r, "night_sun", c->night_sun);
    cJSON_AddBoolToObject(r, "facedown_off", c->facedown_off);
    cJSON_AddBoolToObject(r, "facedown_inv", c->facedown_inv);
    cJSON_AddBoolToObject(r, "bat_dim", c->bat_dim);
    cJSON_AddBoolToObject(r, "night_face", c->night_face);
    cJSON_AddBoolToObject(r, "tap_wake", c->tap_wake);
    cJSON_AddNumberToObject(r, "tap_sens", c->tap_sens);
    cJSON_AddNumberToObject(r, "sunrise_min", c->sunrise_min);
    cJSON_AddBoolToObject(r, "auth_en", c->auth_en);
    cJSON_AddBoolToObject(r, "has_auth_pass", c->auth_pass[0] != 0);
    cJSON *al = cJSON_AddArrayToObject(r, "alarms");
    for (int i = 0; i < ALARM_COUNT; i++) {
        cJSON *a = cJSON_CreateObject();
        cJSON_AddBoolToObject(a, "en", c->alarms[i].en);
        cJSON_AddNumberToObject(a, "hour", c->alarms[i].hour);
        cJSON_AddNumberToObject(a, "min", c->alarms[i].min);
        cJSON_AddNumberToObject(a, "days", c->alarms[i].days);
        cJSON_AddNumberToObject(a, "sound", c->alarms[i].sound);
        cJSON_AddStringToObject(a, "file", c->alarm_file[i]);
        cJSON_AddBoolToObject(a, "gentle", (c->gentle_mask >> i) & 1);
        cJSON_AddBoolToObject(a, "holiday", (c->holiday_mask >> i) & 1);
        cJSON_AddBoolToObject(a, "skip", (c->skip_mask >> i) & 1);
        cJSON_AddItemToArray(al, a);
    }
    cJSON_AddNumberToObject(r, "speak_weather", c->speak_weather);
    cJSON_AddNumberToObject(r, "scr_timeout", c->scr_timeout);
    cJSON *st = cJSON_AddArrayToObject(r, "stations");
    for (int i = 0; i < RADIO_COUNT; i++) {
        cJSON *o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "name", c->stations[i].name);
        cJSON_AddStringToObject(o, "url", c->stations[i].url);
        cJSON_AddItemToArray(st, o);
    }
    cJSON *wl = cJSON_AddArrayToObject(r, "world");
    for (int i = 0; i < WORLD_COUNT; i++) {
        cJSON *o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "name", c->world[i].name);
        cJSON_AddStringToObject(o, "tz", c->world[i].tz);
        cJSON_AddItemToArray(wl, o);
    }
    cJSON *ev = cJSON_AddArrayToObject(r, "events");
    for (int i = 0; i < EVENT_COUNT; i++) {
        cJSON *o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "name", c->events[i].name);
        cJSON_AddNumberToObject(o, "month", c->events[i].month);
        cJSON_AddNumberToObject(o, "day", c->events[i].day);
        cJSON_AddNumberToObject(o, "year", c->events[i].year);
        cJSON_AddItemToArray(ev, o);
    }
    cJSON_AddBoolToObject(r, "warn_en", c->warn_en);
    cJSON_AddNumberToObject(r, "warn_frost", c->warn_frost);
    cJSON_AddNumberToObject(r, "warn_wind", c->warn_wind);
    cJSON_AddNumberToObject(r, "warn_rain", c->warn_rain);
    cJSON_AddNumberToObject(r, "warn_heat", c->warn_heat);
    cJSON *po = cJSON_AddArrayToObject(r, "page_order");
    for (int i = 0; i < PAGE_MAX; i++) cJSON_AddItemToArray(po, cJSON_CreateNumber(c->page_order[i]));
    cJSON_AddNumberToObject(r, "page_mask", c->page_mask);
    cJSON_AddNumberToObject(r, "start_page", c->start_page);
    cJSON_AddNumberToObject(r, "ticker_mask", c->ticker_mask);
    cJSON_AddNumberToObject(r, "event_days", c->event_days);
    cJSON_AddNumberToObject(r, "touch_dx", c->touch_dx);
    cJSON_AddBoolToObject(r, "shake_stop", c->shake_stop);
    cJSON_AddStringToObject(r, "voice", c->voice);
    cJSON_AddBoolToObject(r, "briefing", c->briefing);
    cJSON *kt = cJSON_AddArrayToObject(r, "kt");
    for (int i = 0; i < KT_COUNT; i++) {
        cJSON *o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "name", c->kt_name[i]);
        cJSON_AddNumberToObject(o, "secs", c->kt_secs[i]);
        cJSON_AddItemToArray(kt, o);
    }
    cJSON_AddNumberToObject(r, "touch_dy", c->touch_dy);
    return send_json(req, r);
}

static esp_err_t h_post_settings(httpd_req_t *req)
{
    AUTH_CHECK(req);
    if (req->content_len <= 0 || req->content_len > MAX_BODY) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad length");
        return ESP_FAIL;
    }
    char *body = malloc(req->content_len + 1);
    if (!body) return httpd_resp_send_500(req);
    int got = 0;
    while (got < req->content_len) {
        int r = httpd_req_recv(req, body + got, req->content_len - got);
        if (r == HTTPD_SOCK_ERR_TIMEOUT) continue;
        if (r <= 0) { free(body); return ESP_FAIL; }
        got += r;
    }
    body[got] = 0;

    cJSON *j = cJSON_Parse(body);
    free(body);
    if (!j) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad json");
        return ESP_FAIL;
    }

    /* two settings copies (~5 KB) live on the heap, not on the server's stack */
    clock_settings_t *pold = malloc(2 * sizeof(clock_settings_t));
    if (!pold) { cJSON_Delete(j); return httpd_resp_send_500(req); }
    clock_settings_t *pc = pold + 1;
    settings_get(pold);
    *pc = *pold;
#define old (*pold)
#define c   (*pc)

    copy_str(j, "ssid", c.ssid, sizeof(c.ssid));
    cJSON *pw = cJSON_GetObjectItem(j, "pass");
    if (cJSON_IsString(pw) && pw->valuestring) {
        /* empty string = keep existing password, unless the SSID changed */
        if (pw->valuestring[0] || strcmp(c.ssid, old.ssid) != 0)
            strlcpy(c.pass, pw->valuestring, sizeof(c.pass));
    }
    copy_str(j, "hostname", c.hostname, sizeof(c.hostname));
    copy_str(j, "tz_name", c.tz_name, sizeof(c.tz_name));
    copy_str(j, "tz", c.tz, sizeof(c.tz));
    copy_str(j, "ntp", c.ntp, sizeof(c.ntp));
    copy_bool(j, "h24", &c.h24);
    copy_bool(j, "show_sec", &c.show_sec);
    copy_bool(j, "smooth_sec", &c.smooth_sec);
    copy_bool(j, "tap_click", &c.tap_click);
    copy_bool(j, "sec_ring", &c.sec_ring);
    copy_bool(j, "show_date", &c.show_date);
    copy_u8(j, "date_fmt", &c.date_fmt, 0, 2);
    copy_u8(j, "brightness", &c.brightness, 1, 100);
    copy_bool(j, "night_en", &c.night_en);
    copy_u8(j, "night_from", &c.night_from, 0, 23);
    copy_u8(j, "night_to", &c.night_to, 0, 23);
    copy_u8(j, "night_bri", &c.night_bri, 0, 100);
    copy_u8(j, "status_pos", &c.status_pos, 0, 2);
    copy_bool(j, "swap_btns", &c.swap_btns);
    copy_u8(j, "ann_interval", &c.ann_interval, 0, 60);
    copy_u8(j, "ann_style", &c.ann_style, 0, 2);
    copy_u8(j, "volume", &c.volume, 0, 100);
    copy_u8(j, "quiet_mode", &c.quiet_mode, 0, 2);
    copy_u8(j, "quiet_from", &c.quiet_from, 0, 23);
    copy_u8(j, "quiet_to", &c.quiet_to, 0, 23);
    copy_str(j, "city", c.city, sizeof(c.city));
    copy_bool(j, "temp_f", &c.temp_f);
    copy_bool(j, "wind_mph", &c.wind_mph);
    copy_u8(j, "rot_mode", &c.rot_mode, 0, ROT_AUTO);
    copy_bool(j, "rot_reverse", &c.rot_reverse);
    copy_bool(j, "sd_chime", &c.sd_chime);
    copy_bool(j, "ann_mute", &c.ann_mute);
    copy_u8(j, "clock_face", &c.clock_face, 0, FACE_BIG);
    copy_bool(j, "night_sun", &c.night_sun);
    copy_bool(j, "facedown_off", &c.facedown_off);
    copy_bool(j, "facedown_inv", &c.facedown_inv);
    copy_bool(j, "bat_dim", &c.bat_dim);
    copy_bool(j, "night_face", &c.night_face);
    copy_bool(j, "tap_wake", &c.tap_wake);
    copy_u8(j, "tap_sens", &c.tap_sens, 0, 2);
    copy_u8(j, "sunrise_min", &c.sunrise_min, 0, 60);
    cJSON *ap = cJSON_GetObjectItem(j, "auth_pass");
    if (cJSON_IsString(ap) && ap->valuestring && ap->valuestring[0]) strlcpy(c.auth_pass, ap->valuestring, sizeof(c.auth_pass));
    copy_bool(j, "auth_en", &c.auth_en);
    if (c.auth_en && strlen(c.auth_pass) < 4) c.auth_en = false;     /* need a real password */
    cJSON *al = cJSON_GetObjectItem(j, "alarms");
    for (int i = 0; cJSON_IsArray(al) && i < ALARM_COUNT && i < cJSON_GetArraySize(al); i++) {
        cJSON *a = cJSON_GetArrayItem(al, i);
        copy_bool(a, "en", &c.alarms[i].en);
        copy_u8(a, "hour", &c.alarms[i].hour, 0, 23);
        copy_u8(a, "min", &c.alarms[i].min, 0, 59);
        copy_u8(a, "days", &c.alarms[i].days, 0, 0x7F);
        copy_u8(a, "sound", &c.alarms[i].sound, 0, 2);
        cJSON *hd = cJSON_GetObjectItem(a, "holiday"), *sk = cJSON_GetObjectItem(a, "skip");
        if (cJSON_IsBool(hd)) { if (cJSON_IsTrue(hd)) c.holiday_mask |= 1 << i; else c.holiday_mask &= ~(1 << i); }
        if (cJSON_IsBool(sk)) { if (cJSON_IsTrue(sk)) c.skip_mask |= 1 << i; else c.skip_mask &= ~(1 << i); }
        cJSON *g = cJSON_GetObjectItem(a, "gentle");
        if (cJSON_IsBool(g)) {
            if (cJSON_IsTrue(g)) c.gentle_mask |= 1 << i;
            else                 c.gentle_mask &= ~(1 << i);
        }
        cJSON *fl = cJSON_GetObjectItem(a, "file");
        if (cJSON_IsString(fl) && fl->valuestring && !strstr(fl->valuestring, ".."))   /* no path tricks */
            strlcpy(c.alarm_file[i], fl->valuestring, sizeof(c.alarm_file[i]));
    }
    copy_u8(j, "speak_weather", &c.speak_weather, 0, 3);
    copy_u8(j, "scr_timeout", &c.scr_timeout, 0, 60);
    cJSON *arr = cJSON_GetObjectItem(j, "stations");
    for (int i = 0; cJSON_IsArray(arr) && i < RADIO_COUNT && i < cJSON_GetArraySize(arr); i++) {
        cJSON *o = cJSON_GetArrayItem(arr, i);
        copy_str(o, "name", c.stations[i].name, sizeof(c.stations[i].name));
        copy_str(o, "url", c.stations[i].url, sizeof(c.stations[i].url));
        if (strncmp(c.stations[i].url, "http://", 7) && strncmp(c.stations[i].url, "https://", 8))
            c.stations[i].url[0] = 0;                 /* only web addresses */
    }
    arr = cJSON_GetObjectItem(j, "world");
    for (int i = 0; cJSON_IsArray(arr) && i < WORLD_COUNT && i < cJSON_GetArraySize(arr); i++) {
        cJSON *o = cJSON_GetArrayItem(arr, i);
        copy_str(o, "name", c.world[i].name, sizeof(c.world[i].name));
        copy_str(o, "tz", c.world[i].tz, sizeof(c.world[i].tz));
    }
    arr = cJSON_GetObjectItem(j, "events");
    for (int i = 0; cJSON_IsArray(arr) && i < EVENT_COUNT && i < cJSON_GetArraySize(arr); i++) {
        cJSON *o = cJSON_GetArrayItem(arr, i);
        copy_str(o, "name", c.events[i].name, sizeof(c.events[i].name));
        copy_u8(o, "month", &c.events[i].month, 1, 12);
        copy_u8(o, "day", &c.events[i].day, 1, 31);
        cJSON *y = cJSON_GetObjectItem(o, "year");
        if (cJSON_IsNumber(y)) c.events[i].year = (y->valueint >= 2000 && y->valueint <= 2200) ? y->valueint : 0;
    }
    copy_bool(j, "warn_en", &c.warn_en);
    cJSON *wf = cJSON_GetObjectItem(j, "warn_frost");
    if (cJSON_IsNumber(wf) && wf->valueint >= -30 && wf->valueint <= 10) c.warn_frost = wf->valueint;
    copy_u8(j, "warn_wind", &c.warn_wind, 20, 200);
    copy_u8(j, "warn_rain", &c.warn_rain, 1, 200);
    copy_u8(j, "warn_heat", &c.warn_heat, 20, 50);
    arr = cJSON_GetObjectItem(j, "page_order");
    if (cJSON_IsArray(arr) && cJSON_GetArraySize(arr) == PAGE_MAX)
        for (int i = 0; i < PAGE_MAX; i++) copy_u8_item(cJSON_GetArrayItem(arr, i), &c.page_order[i], PAGE_IDS - 1);
    copy_u8(j, "page_mask", &c.page_mask, 0, 255);
    copy_u8(j, "start_page", &c.start_page, 0, PAGE_IDS - 1);
    copy_u8(j, "ticker_mask", &c.ticker_mask, 0, 15);
    copy_u8(j, "event_days", &c.event_days, 0, 60);
    copy_bool(j, "shake_stop", &c.shake_stop);
    copy_str(j, "voice", c.voice, sizeof(c.voice));
    copy_bool(j, "briefing", &c.briefing);
    for (char *v = c.voice; *v; v++) if (*v == '/' || *v == '\\' || *v == '.') *v = '_';   /* a name, not a path */
    cJSON *kta = cJSON_GetObjectItem(j, "kt");
    for (int i = 0; cJSON_IsArray(kta) && i < KT_COUNT && i < cJSON_GetArraySize(kta); i++) {
        cJSON *o = cJSON_GetArrayItem(kta, i), *sec = cJSON_GetObjectItem(o, "secs");
        copy_str(o, "name", c.kt_name[i], sizeof(c.kt_name[i]));
        if (cJSON_IsNumber(sec) && sec->valueint >= 10 && sec->valueint <= 6 * 3600) c.kt_secs[i] = sec->valueint;
    }
    cJSON *tx = cJSON_GetObjectItem(j, "touch_dx"), *ty = cJSON_GetObjectItem(j, "touch_dy");
    if (cJSON_IsNumber(tx) && tx->valueint >= -40 && tx->valueint <= 40) c.touch_dx = tx->valueint;
    if (cJSON_IsNumber(ty) && ty->valueint >= -40 && ty->valueint <= 40) c.touch_dy = ty->valueint;

    cJSON *lat = cJSON_GetObjectItem(j, "lat"), *lon = cJSON_GetObjectItem(j, "lon");
    if (cJSON_IsNumber(lat) && cJSON_IsNumber(lon) &&
        lat->valuedouble >= -90 && lat->valuedouble <= 90 && lon->valuedouble >= -180 && lon->valuedouble <= 180) {
        c.lat = (float)lat->valuedouble;
        c.lon = (float)lon->valuedouble;
    }

    cJSON *col = cJSON_GetObjectItem(j, "color");
    if (cJSON_IsString(col) && col->valuestring && col->valuestring[0] == '#')
        c.color = strtoul(col->valuestring + 1, NULL, 16) & 0xFFFFFF;
    cJSON_Delete(j);

    if (!valid_hostname(c.hostname)) strlcpy(c.hostname, old.hostname, sizeof(c.hostname));
    if (!c.tz[0]) strlcpy(c.tz, old.tz, sizeof(c.tz));
    if (!c.ntp[0]) strlcpy(c.ntp, "pool.ntp.org", sizeof(c.ntp));
    if (c.ann_interval != 0 && c.ann_interval != 5 && c.ann_interval != 10 && c.ann_interval != 15 &&
        c.ann_interval != 30 && c.ann_interval != 45 && c.ann_interval != 60) c.ann_interval = old.ann_interval;

    settings_set(&c);

    bool wifi_changed = strcmp(c.ssid, old.ssid) || strcmp(c.pass, old.pass);
    if (strcmp(c.tz, old.tz) || strcmp(c.ntp, old.ntp)) net_apply_time_settings();
    if (strcmp(c.hostname, old.hostname)) net_apply_hostname();
    if (strcmp(c.voice, old.voice)) audio_voice_reload();
    ui_settings_changed();

    ESP_LOGI(TAG, "Settings saved%s", wifi_changed ? " (Wi-Fi changed, rebooting)" : "");

    cJSON *r = cJSON_CreateObject();
    cJSON_AddBoolToObject(r, "ok", true);
    cJSON_AddBoolToObject(r, "reboot", wifi_changed);
    cJSON_AddBoolToObject(r, "auth_en", c.auth_en);
    esp_err_t ret = send_json(req, r);
    if (wifi_changed) schedule_reboot(1500);
#undef old
#undef c
    free(pold);
    return ret;
}

static esp_err_t h_scan(httpd_req_t *req)
{
    AUTH_CHECK(req);
    const int max = 20;
    wifi_ap_record_t *recs = calloc(max, sizeof(wifi_ap_record_t));
    if (!recs) return httpd_resp_send_500(req);
    int n = net_scan(recs, max);

    cJSON *arr = cJSON_CreateArray();
    for (int i = 0; i < n; i++) {
        if (!recs[i].ssid[0]) continue;
        bool dup = false;   /* keep only the strongest entry per SSID */
        for (int k = 0; k < i; k++)
            if (!strcmp((char *)recs[k].ssid, (char *)recs[i].ssid)) { dup = true; break; }
        if (dup) continue;
        cJSON *o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "ssid", (char *)recs[i].ssid);
        cJSON_AddNumberToObject(o, "rssi", recs[i].rssi);
        cJSON_AddBoolToObject(o, "secure", recs[i].authmode != WIFI_AUTH_OPEN);
        cJSON_AddItemToArray(arr, o);
    }
    free(recs);
    return send_json(req, arr);
}

static esp_err_t h_reboot(httpd_req_t *req)
{
    AUTH_CHECK(req);
    cJSON *r = cJSON_CreateObject();
    cJSON_AddBoolToObject(r, "ok", true);
    esp_err_t ret = send_json(req, r);
    schedule_reboot(800);
    return ret;
}

static esp_err_t h_test_sound(httpd_req_t *req)
{
    AUTH_CHECK(req);
    audio_announce_now();
    cJSON *r = cJSON_CreateObject();
    cJSON_AddBoolToObject(r, "ok", true);
    return send_json(req, r);
}

/* Remember the current gravity direction as "upright" and switch to auto-rotate. */
static esp_err_t h_imu_cal(httpd_req_t *req)
{
    AUTH_CHECK(req);
    float ang;
    bool flat;
    cJSON *r = cJSON_CreateObject();
    if (!imu_get_angle(&ang, &flat)) {
        cJSON_AddBoolToObject(r, "ok", false);
        cJSON_AddStringToObject(r, "error", "Motion sensor not found");
    } else if (flat) {
        cJSON_AddBoolToObject(r, "ok", false);
        cJSON_AddStringToObject(r, "error", "Clock is lying flat - stand it upright first");
    } else {
        static clock_settings_t c;          /* static: too big for the stack */
        settings_get(&c);
        c.rot_ref = (int16_t)lroundf(ang);
        c.rot_mode = ROT_AUTO;
        settings_set(&c);
        ui_settings_changed();
        cJSON_AddBoolToObject(r, "ok", true);
        cJSON_AddNumberToObject(r, "rot_ref", c.rot_ref);
    }
    return send_json(req, r);
}

/*
 * Firmware update: POST the raw app image (build/desk_clock.bin) as the body.
 * Rejects merged/bootloader images and firmware for other projects.
 */
static esp_err_t h_ota(httpd_req_t *req)
{
    AUTH_CHECK(req);
    const esp_partition_t *part = esp_ota_get_next_update_partition(NULL);
    if (!part) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "No OTA partition - flash once over USB first");
        return ESP_FAIL;
    }
    if (req->content_len < 64 * 1024 || req->content_len > part->size) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Wrong file size");
        return ESP_FAIL;
    }

    char *buf = malloc(4096);
    if (!buf) return httpd_resp_send_500(req);
    esp_ota_handle_t h = 0;
    bool started = false;
    size_t remaining = req->content_len;
    const char *err = NULL;

    while (remaining > 0) {
        int r = httpd_req_recv(req, buf, remaining < 4096 ? remaining : 4096);
        if (r == HTTPD_SOCK_ERR_TIMEOUT) continue;
        if (r <= 0) { err = "Upload interrupted"; break; }

        if (!started) {
            /* app images carry esp_app_desc_t right after the first segment header */
            const esp_app_desc_t *d = (const esp_app_desc_t *)(buf + sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t));
            if (r < 256 || (uint8_t)buf[0] != 0xE9 || d->magic_word != ESP_APP_DESC_MAGIC_WORD) {
                err = "Not an app image. Use build/desk_clock.bin (not the merged file)";
                break;
            }
            if (strncmp(d->project_name, esp_app_get_description()->project_name, sizeof(d->project_name))) {
                err = "This firmware is for a different project";
                break;
            }
            ESP_LOGI(TAG, "OTA: %s %s -> %s", d->project_name, d->version, part->label);
            elog("Firmware update: installing v%s", d->version);
            if (esp_ota_begin(part, OTA_WITH_SEQUENTIAL_WRITES, &h) != ESP_OK) { err = "OTA begin failed"; break; }
            started = true;
            update_upload_begin(d->version);
        }
        if (esp_ota_write(h, buf, r) != ESP_OK) { err = "Flash write failed"; break; }
        remaining -= r;
        update_upload_progress((int)((int64_t)(req->content_len - remaining) * 100 / req->content_len));
    }
    free(buf);

    if (!err && started) {
        esp_err_t e = esp_ota_end(h);
        started = false;
        if (e == ESP_ERR_OTA_VALIDATE_FAILED) err = "Image is corrupted";
        else if (e != ESP_OK) err = "OTA end failed";
        else if (esp_ota_set_boot_partition(part) != ESP_OK) err = "Could not select new firmware";
    }
    if (started) esp_ota_abort(h);

    if (update_busy()) update_upload_end(err);
    if (err) {
        ESP_LOGW(TAG, "OTA failed: %s", err);   /* (goes into the device log) */
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, err);
        return ESP_FAIL;
    }
    cJSON *r = cJSON_CreateObject();
    cJSON_AddBoolToObject(r, "ok", true);
    esp_err_t ret = send_json(req, r);
    schedule_reboot(1500);
    return ret;
}

/* sound files on the card for the alarm picker */
/* device log as plain text (GET), cleared with POST */
static esp_err_t h_log(httpd_req_t *req)
{
    AUTH_CHECK(req);
    if (req->method == HTTP_POST) {
        elog_clear();
        elog("Log cleared (dashboard)");
        httpd_resp_set_type(req, "application/json");
        return httpd_resp_sendstr(req, "{\"ok\":true}");
    }
    const size_t max = 17 * 1024;
    char *buf = heap_caps_malloc(max, MALLOC_CAP_SPIRAM);
    if (!buf) { httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "no memory"); return ESP_FAIL; }
    size_t n = elog_read(buf, max);
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    esp_err_t r = httpd_resp_send(req, buf, n);
    free(buf);
    return r;
}

static esp_err_t h_sounds(httpd_req_t *req)
{
    AUTH_CHECK(req);
    static char names[24][40];
    int n = storage_list_sounds(names, 24);
    cJSON *r = cJSON_CreateObject();
    cJSON_AddBoolToObject(r, "sd", storage_mounted());
    char snd[64];
    cJSON_AddStringToObject(r, "alarm", storage_find_sound(SD_MOUNT "/alarm", snd, sizeof(snd)) ? snd + sizeof(SD_MOUNT) : "");
    cJSON *arr = cJSON_AddArrayToObject(r, "files");
    for (int i = 0; i < n; i++) cJSON_AddItemToArray(arr, cJSON_CreateString(names[i]));
    return send_json(req, r);
}

static esp_err_t h_alarm(httpd_req_t *req)
{
    AUTH_CHECK(req);
    char q[32] = "", act[12] = "";
    if (httpd_req_get_url_query_str(req, q, sizeof(q)) == ESP_OK) httpd_query_key_value(q, "do", act, sizeof(act));
    if (!strcmp(act, "test")) alarm_test();
    else if (!strcmp(act, "stop")) alarm_stop_force();
    else if (!strcmp(act, "snooze")) alarm_snooze();
    cJSON *r = cJSON_CreateObject();
    cJSON_AddBoolToObject(r, "ok", true);
    return send_json(req, r);
}

/* Anything unknown -> redirect to the dashboard (helps phones in AP mode). */
/* voice packs on the card: voices/<name>.pcm -> ["en_US-kristin", ...] */
static esp_err_t h_voices(httpd_req_t *req)
{
    AUTH_CHECK(req);
    cJSON *r = cJSON_CreateObject();
    cJSON *a = cJSON_AddArrayToObject(r, "voices");
    cJSON_AddBoolToObject(r, "card", storage_mounted());
    DIR *d = storage_mounted() ? opendir(SD_MOUNT "/voices") : NULL;
    struct dirent *e;
    while (d && (e = readdir(d))) {
        size_t n = strlen(e->d_name);
        if (n > 4 && n < 44 && !strcasecmp(e->d_name + n - 4, ".pcm")) {   /* e.g. en_GB-northern_english_male.pcm */
            char name[44];
            memcpy(name, e->d_name, n - 4);
            name[n - 4] = 0;
            cJSON_AddItemToArray(a, cJSON_CreateString(name));
        }
    }
    if (d) closedir(d);
    voice_dl_t vd;
    voice_dl_status(&vd);
    cJSON *g = cJSON_AddObjectToObject(r, "github");
    cJSON_AddBoolToObject(g, "listed", vd.listed);
    cJSON_AddBoolToObject(g, "busy", vd.busy);
    cJSON_AddStringToObject(g, "current", vd.current);
    cJSON_AddNumberToObject(g, "progress", vd.progress);
    cJSON_AddStringToObject(g, "err", vd.err);
    cJSON *gl = cJSON_AddArrayToObject(g, "names");
    for (int i = 0; i < vd.count; i++) cJSON_AddItemToArray(gl, cJSON_CreateString(vd.names[i]));
    return send_json(req, r);
}

/* {"list":true} / {"download":"en_GB-cori"} / {"download":"*"} */
static esp_err_t h_voices_post(httpd_req_t *req)
{
    AUTH_CHECK(req);
    char body[96];
    int n = req->content_len > 0 && req->content_len < (int)sizeof(body) ? httpd_req_recv(req, body, req->content_len) : 0;
    body[n > 0 ? n : 0] = 0;
    cJSON *j = cJSON_Parse(body);
    cJSON *dl = j ? cJSON_GetObjectItem(j, "download") : NULL;
    if (cJSON_IsString(dl) && !strchr(dl->valuestring, '/') && !strchr(dl->valuestring, '.')) voice_dl_get(dl->valuestring);
    else voice_dl_list();
    cJSON_Delete(j);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, "{\"ok\":true}");
}

/* {"action":"check"} / {"action":"install"}: updates from GitHub */
static esp_err_t h_update(httpd_req_t *req)
{
    AUTH_CHECK(req);
    char body[48];
    int n = req->content_len > 0 && req->content_len < (int)sizeof(body) ? httpd_req_recv(req, body, req->content_len) : 0;
    body[n > 0 ? n : 0] = 0;
    if (strstr(body, "install")) update_install();
    else update_check_now();
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, "{\"ok\":true}");
}

/* {"i":0}: start / stop kitchen timer 0 */
static esp_err_t h_ktimer(httpd_req_t *req)
{
    AUTH_CHECK(req);
    char body[48];
    int n = req->content_len > 0 && req->content_len < (int)sizeof(body) ? httpd_req_recv(req, body, req->content_len) : 0;
    if (n <= 0) { httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad body"); return ESP_FAIL; }
    body[n] = 0;
    cJSON *j = cJSON_Parse(body);
    cJSON *i = j ? cJSON_GetObjectItem(j, "i") : NULL;
    if (cJSON_IsNumber(i)) ui_kt_toggle(i->valueint);
    cJSON_Delete(j);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, "{\"ok\":true}");
}

/* {"action":"play","station":1} / {"action":"stop"} / {"volume":40} / {"sleep":30} */
static esp_err_t h_radio(httpd_req_t *req)
{
    AUTH_CHECK(req);
    char body[128];
    int n = req->content_len > 0 && req->content_len < (int)sizeof(body) ? httpd_req_recv(req, body, req->content_len) : 0;
    if (n <= 0) { httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad body"); return ESP_FAIL; }
    body[n] = 0;
    cJSON *j = cJSON_Parse(body);
    if (!j) { httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad json"); return ESP_FAIL; }
    cJSON *a = cJSON_GetObjectItem(j, "action"), *s = cJSON_GetObjectItem(j, "station");
    cJSON *v = cJSON_GetObjectItem(j, "volume"), *sl = cJSON_GetObjectItem(j, "sleep");
    if (cJSON_IsString(a) && !strcmp(a->valuestring, "play"))
        radio_play(cJSON_IsNumber(s) ? s->valueint : radio_station());
    else if (cJSON_IsString(a) && !strcmp(a->valuestring, "stop"))
        radio_stop();
    if (cJSON_IsNumber(v)) radio_set_volume(v->valueint);
    if (cJSON_IsNumber(sl)) radio_set_sleep(sl->valueint);
    cJSON_Delete(j);
    cJSON *r = cJSON_CreateObject();
    cJSON_AddBoolToObject(r, "on", radio_is_on());
    cJSON_AddStringToObject(r, "status", radio_status());
    return send_json(req, r);
}

/* Unknown pages go to the dashboard. A phone on the setup hotspot checking for
   a captive portal (generate_204, hotspot-detect.html, ...) asks for another
   host: send it to the clock, so it opens the setup page by itself. */
/* browsers ask for an icon on every page: a small clock (instead of "not found" in the log) */
static esp_err_t h_favicon(httpd_req_t *req)
{
    static const char svg[] = "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 32 32'>"
        "<circle cx='16' cy='16' r='14' fill='#171b22' stroke='#4da3ff' stroke-width='3'/>"
        "<path d='M16 8v8l5 3' stroke='#e8eaee' stroke-width='3' fill='none' stroke-linecap='round'/></svg>";
    httpd_resp_set_type(req, "image/svg+xml");
    httpd_resp_set_hdr(req, "Cache-Control", "max-age=86400");
    return httpd_resp_send(req, svg, sizeof(svg) - 1);
}

static esp_err_t h_404(httpd_req_t *req, httpd_err_code_t err)
{
    char host[64] = "";
    httpd_req_get_hdr_value_str(req, "Host", host, sizeof(host));
    net_status_t ns;
    net_get_status(&ns);
    bool ours = !host[0] || strstr(host, ".local") || !strncmp(host, "192.168.4.1", 11) ||
                (ns.sta_ip[0] && !strncmp(host, ns.sta_ip, strlen(ns.sta_ip)));
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", ours ? "/" : "http://192.168.4.1/");
    return httpd_resp_send(req, NULL, 0);
}

static void web_retry_cb(void *arg);
static httpd_handle_t s_srv;

bool web_server_running(void) { return s_srv != NULL; }

esp_err_t web_server_start(void)
{
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.stack_size = 8192;
    cfg.max_uri_handlers = 20;
    cfg.recv_wait_timeout = 20;
    cfg.lru_purge_enable = true;

    httpd_handle_t srv = NULL;
    esp_err_t err = httpd_start(&srv, &cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "httpd_start failed: %s (internal RAM free %u) - retrying in 5 s", esp_err_to_name(err),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
        static esp_timer_handle_t t;
        if (!t) {
            const esp_timer_create_args_t a = { .callback = web_retry_cb, .name = "web_retry" };
            esp_timer_create(&a, &t);
        }
        esp_timer_start_once(t, 5 * 1000 * 1000);
        return err;
    }

    const httpd_uri_t uris[] = {
        { .uri = "/",             .method = HTTP_GET,  .handler = h_index },
        { .uri = "/api/status",   .method = HTTP_GET,  .handler = h_status },
        { .uri = "/api/settings", .method = HTTP_GET,  .handler = h_get_settings },
        { .uri = "/api/settings", .method = HTTP_POST, .handler = h_post_settings },
        { .uri = "/api/scan",     .method = HTTP_GET,  .handler = h_scan },
        { .uri = "/api/reboot",   .method = HTTP_POST, .handler = h_reboot },
        { .uri = "/api/test_sound", .method = HTTP_POST, .handler = h_test_sound },
        { .uri = "/api/imu_cal",  .method = HTTP_POST, .handler = h_imu_cal },
        { .uri = "/api/ota",      .method = HTTP_POST, .handler = h_ota },
        { .uri = "/api/alarm",    .method = HTTP_POST, .handler = h_alarm },
        { .uri = "/api/sounds",   .method = HTTP_GET,  .handler = h_sounds },
        { .uri = "/api/radio",    .method = HTTP_POST, .handler = h_radio },
        { .uri = "/api/log",      .method = HTTP_GET,  .handler = h_log },
        { .uri = "/api/log",      .method = HTTP_POST, .handler = h_log },
        { .uri = "/api/ktimer",   .method = HTTP_POST, .handler = h_ktimer },
        { .uri = "/api/voices",   .method = HTTP_GET,  .handler = h_voices },
        { .uri = "/api/voices",   .method = HTTP_POST, .handler = h_voices_post },
        { .uri = "/api/update",   .method = HTTP_POST, .handler = h_update },
        { .uri = "/favicon.ico",  .method = HTTP_GET,  .handler = h_favicon },
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) httpd_register_uri_handler(srv, &uris[i]);
    httpd_register_err_handler(srv, HTTPD_404_NOT_FOUND, h_404);

    s_srv = srv;
    ESP_LOGI(TAG, "Web dashboard on port %d", cfg.server_port);
    return ESP_OK;
}

static void web_retry_cb(void *arg) { web_server_start(); }
