/* Desk clock emulator: the real ui.c with fake hardware (stubs.c).
   Built with Emscripten for the browser (index.html), or natively for a quick check. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "lvgl.h"
#include "ui.h"
#include "settings.h"
#include "net.h"
#include "power.h"
#include "weather.h"
#include "emu_sound.h"
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#define EXPORT EMSCRIPTEN_KEEPALIVE
EM_JS(double, js_date_now, (), { return Date.now(); });
#else
#define EXPORT
#endif

extern time_t g_fake_now; extern int64_t g_us; extern clock_settings_t g_cfg; extern net_status_t g_net;
extern battery_t g_bat; extern bool g_radio_on; extern weather_t g_wx; extern bool g_ringing, g_facedown;
extern int g_tstate;
void settings_defaults(clock_settings_t *o);

static uint16_t fb[240 * 240];
static uint32_t ms;
static int tx, ty, tdown;
static double t0_ms;

static uint32_t tick_cb(void) { return ms; }
static void flush(lv_display_t *d, const lv_area_t *a, uint8_t *px)
{
    int w = a->x2 - a->x1 + 1;
    for (int y = a->y1; y <= a->y2; y++) memcpy(&fb[y * 240 + a->x1], px + (y - a->y1) * w * 2, w * 2);
    lv_display_flush_ready(d);
}
static void touch_read(lv_indev_t *in, lv_indev_data_t *d)
{
    d->point.x = tx; d->point.y = ty;
    d->state = tdown ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

/* ---- called from the page ---- */
EXPORT uint16_t *emu_fb(void) { return fb; }
EXPORT void emu_touch(int x, int y, int down) { tx = x; ty = y; tdown = down; }
/* 0 MINUS, 1 PWR short, 2 PLUS, 3 PWR hold 3 s (screen off), 4 PWR hold 6 s (shut down) */
EXPORT void emu_button(int b)
{
    switch (b) {
    case 0: ui_page_step(-1); break;
    case 2: ui_page_step(1); break;
    case 1: if (g_ringing) g_ringing = false; else ui_pwr_short(false); break;
    case 3: ui_screen_off(); break;
    case 4: ui_screen_off(); break;
    }
}
/* PWR held for ms (0 = released, -1 = "switching off"): the same hint box as on the clock */
EXPORT void emu_pwr_hold(int held_ms) { ui_pwr_hold(held_ms); }
extern uint8_t g_bri;
EXPORT int emu_bri(void) { return g_bri; }      /* backlight 0..100 (0 = screen off) */

EXPORT void emu_set(int what, int v)
{
    switch (what) {
    case 0: g_bat.percent = v; g_bat.voltage = 3.3f + v * 0.009f; break;
    case 1: g_bat.charging = v; g_bat.on_battery = !v && g_bat.on_battery; break;
    case 2: g_bat.on_battery = v; if (v) g_bat.charging = false; break;
    case 3: g_net.sta_connected = v; g_net.time_synced = v; g_tstate = v ? 3 : 1; break;
    case 4: g_wx.rain_now = v == -1; g_wx.rain_in_min = v > 0 ? v : -1; g_wx.seq++; break;
    case 5: g_ringing = v; break;
    case 6: g_facedown = v; break;
    case 7: g_radio_on = v; break;
    }
    ui_settings_changed();
}

static void step(void)
{
#ifdef __EMSCRIPTEN__
    double now = emscripten_get_now();
    if (!t0_ms) t0_ms = now;
    uint32_t target = (uint32_t)(now - t0_ms);
    uint32_t dt = target > ms ? target - ms : 0;
    if (dt > 200) dt = 200;
    ms += dt; g_us += dt * 1000;
    g_fake_now = (time_t)(js_date_now() / 1000.0);
#else
    ms += 10; g_us += 10000;
    if (ms % 1000 == 0) g_fake_now++;
#endif
    lv_timer_handler();
    emu_sound_tick();
}

int main(void)
{
    setenv("TZ", "CET-1CEST,M3.5.0,M10.5.0/3", 1); tzset();
#ifdef __EMSCRIPTEN__
    g_fake_now = (time_t)(js_date_now() / 1000.0);
#else
    g_fake_now = 1796000000;
#endif
    settings_defaults(&g_cfg);
    g_cfg.alarms[0].en = true; g_cfg.alarms[0].hour = 7; g_cfg.alarms[0].min = 0; g_cfg.alarms[0].days = 0x3E;
    g_net = (net_status_t){ .sta_connected = true, .time_synced = true, .last_sync = g_fake_now - 600, .rssi = -58 };
    strcpy(g_net.sta_ip, "192.168.1.42"); strcpy(g_net.ssid, "MyWiFi"); strcpy(g_net.hostname, "deskclock");
    strcpy(g_net.ap_ssid, "DeskClock-3F2A");
    g_bat = (battery_t){ .voltage = 3.98f, .percent = 82, .eta_min = -1, .full_min = -1 };
    g_wx = (weather_t){ .valid = true, .seq = 1, .updated = g_fake_now - 300, .temp = 4.2f, .humidity = 81,
                        .wind = 12, .code = 3, .is_day = true, .rain_in_min = 20,
                        .sunrise_min = 7 * 60 + 12, .sunset_min = 16 * 60 + 2,
                        .air_valid = true, .aqi = 23, .pollen_lvl = 1 };
    strcpy(g_wx.city, "Budapest"); strcpy(g_wx.pollen, "grass");
    int dc[4] = { 3, 61, 2, 71 }; float mx[4] = { 6, 7, 5, 2 }, mn[4] = { 1, 3, 0, -3 };
    for (int i = 0; i < 4 && i < WX_DAYS; i++) {
        g_wx.day[i].code = dc[i]; g_wx.day[i].tmax = mx[i]; g_wx.day[i].tmin = mn[i];
        struct tm t; time_t d = g_fake_now + i * 86400; localtime_r(&d, &t); g_wx.day[i].wday = t.tm_wday;
    }
    g_wx.nhours = WX_HOURS;
    for (int i = 0; i < WX_HOURS; i++) {
        struct tm t; time_t h = g_fake_now + (i + 1) * 3600; localtime_r(&h, &t);
        g_wx.hour[i].hour = t.tm_hour; g_wx.hour[i].temp = 4 - i * 0.4f; g_wx.hour[i].code = i < 3 ? 3 : 61;
        g_wx.hour[i].rain_pct = i < 3 ? 10 : 70; g_wx.hour[i].is_day = t.tm_hour >= 7 && t.tm_hour < 16;
    }

    lv_init();
    lv_tick_set_cb(tick_cb);
    lv_display_t *d = lv_display_create(240, 240);
    static uint8_t buf[240 * 40 * 2];
    lv_display_set_buffers(d, buf, NULL, sizeof(buf), LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(d, flush);
    lv_indev_t *in = lv_indev_create();
    lv_indev_set_type(in, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(in, touch_read);
    ui_init();
#ifdef __EMSCRIPTEN__
    emscripten_set_main_loop(step, 0, 0);
#else
    for (int i = 0; i < 300; i++) step();
    printf("native emulator run ok\n");
#endif
    return 0;
}
