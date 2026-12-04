/* Fake hardware for running the real UI in a browser (emulator) or on a PC.
   Everything the screen code asks the hardware for comes from these globals,
   which the emulator's control panel changes. */
#ifndef EMU_VERSION
#define EMU_VERSION "dev"
#endif
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include "settings.h"
#include "net.h"
#include "power.h"
#include "weather.h"
#include "imu.h"
#include "storage.h"
#include "alarm.h"
#include "health.h"
#include "mic.h"
#include "clocksave.h"
#include "esp_app_desc.h"
#include "radio.h"
#include "audio.h"
#include "emu_sound.h"

time_t g_fake_now;
int64_t g_us;
clock_settings_t g_cfg;
net_status_t g_net;
battery_t g_bat;
weather_t g_wx;
bool g_ringing, g_facedown;
uint8_t g_bri = 70;

int64_t esp_timer_get_time(void) { return g_us; }
size_t heap_caps_get_free_size(int c) { return 63 * 1024; }
static esp_app_desc_t desc = { EMU_VERSION };
const esp_app_desc_t *esp_app_get_description(void) { return &desc; }
void esp_restart(void) {}

void settings_get(clock_settings_t *o) { *o = g_cfg; }
void settings_set(const clock_settings_t *i) { g_cfg = *i; }
void net_get_status(net_status_t *o) { *o = g_net; }
void power_get(battery_t *o) { *o = g_bat; }
int power_history(float *out, int max) {
    int n = max < 120 ? max : 120;
    for (int i = 0; i < n; i++) out[i] = 4.08f - i * 0.0012f + ((i * 37) % 7) * 0.002f;
    return n;
}
void weather_get(weather_t *o) { *o = g_wx; }
void weather_refresh(void) {}
const char *weather_code_text(int c) {
    switch (c) { case 0: return "Clear sky"; case 2: return "Partly cloudy"; case 3: return "Overcast";
    case 61: return "Light rain"; case 71: return "Light snow"; default: return "Cloudy"; }
}
bool imu_present(void) { return true; }
bool imu_get_angle(float *d, bool *f) { *d = 268; *f = false; return true; }
int  imu_auto_rotation(void) { return -1; }
bool imu_face_down(void) { return g_facedown; }
float imu_get_z(void) { return 0.02f; }
void imu_get_accel(float *x, float *y, float *z) { *x = 0.03f; *y = -0.99f; *z = 0.05f; }
float imu_get_temp(void) { return 31.4f; }
bool imu_take_double_tap(void) { return false; }
bool storage_mounted(void) { return true; }
uint32_t storage_size_mb(void) { return 15193; }
bool storage_file_exists(const char *p) { return true; }
bool storage_find_sound(const char *b, char *o, size_t n) { snprintf(o, n, "%s.mp3", b); return true; }
bool alarm_is_ringing(void) { return g_ringing; }
int  alarm_ringing_index(void) { return 0; }
void alarm_stop(void) { g_ringing = false; }
void alarm_snooze(void) { g_ringing = false; }
time_t alarm_snooze_until(void) { return 0; }
void alarm_test(void) { g_ringing = true; }
bool alarm_any_enabled(void) { return true; }
time_t g_next_alarm;
time_t alarm_next(time_t now) { return g_next_alarm; }
bool health_safe_mode(void) { return false; }
bool health_low_mem(void) { return false; }
uint32_t health_int_free(void) { return 63 * 1024; }
uint32_t health_int_min(void) { return 51 * 1024; }
bool mic_ok(void) { return true; }
float mic_level_dbfs(void) { return -47; }
bool mic_take_double_knock(void) { return false; }
void audio_announce_now(void) { emu_sound_announce(); }
void audio_beep(void) { emu_sound_beep(); }
void audio_click(void) {}
void audio_beep_max(void) { emu_sound_beep(); }
void audio_set_beep_volume(int v) { (void)v; }
void audio_abort(void) { emu_sound_abort(); }
bool audio_is_playing(void) { return emu_sound_busy(); }
void display_set_brightness(uint8_t p) { g_bri = p; }
uint8_t display_get_brightness(void) { return g_bri; }
void audio_timer_done(void) { emu_sound_timer(); }
int g_tstate = 3; time_state_t clocksave_state(void) { return g_tstate; }

bool g_radio_on = false;
int g_rstation;
void radio_play(int s) { g_radio_on = true; g_rstation = s; emu_sound_radio(s); }
void radio_stop(void) { g_radio_on = false; emu_sound_radio(-1); }
bool radio_is_on(void) { return g_radio_on; }
int  radio_station(void) { return g_rstation; }
const char *radio_status(void) { return g_radio_on ? "Playing" : "Stopped"; }
void radio_set_sleep(int m) {}
int  radio_sleep_left(void) { return g_radio_on ? 25 : 0; }
int g_rvol = 40;
int  radio_volume(void) { return g_rvol; }
void radio_set_volume(int v) { g_rvol = v < 0 ? 0 : v > 100 ? 100 : v; emu_sound_radio_vol(g_rvol); }
void power_eta_text(const battery_t *b, char *buf, int len) {
    if (b->on_battery) snprintf(buf, len, "~7 h 20 min left"); else if (b->charging) snprintf(buf, len, "full in ~50 min"); else buf[0] = 0; }
int weather_warnings(const weather_t *w, char out[][WARN_LEN], int max) {
    int n = 0;
    if (n < max) snprintf(out[n++], WARN_LEN, "Frost tonight, %.0f\xC2\xB0", w->day[1].tmin);
    if (n < max) snprintf(out[n++], WARN_LEN, "Gusts 65 km/h tomorrow");
    return n;
}
bool audio_is_announcing(void) { return emu_sound_busy(); }

void net_wifi_setup(bool open) {}
void power_shutdown(void) {}
void settings_reset(void) {}
void display_touch_offset(int dx, int dy) {}
void elog(const char *fmt, ...) {}
void health_user_restart(const char *w) {}
const char *radio_name(int s) { static const char *n[]={"Rock Radio","Radio Blanik","","","Rain","Sea","White noise"}; return s>=0&&s<7?n[s]:""; }
bool radio_usable(int s) { return s==0||s==1||s>=4; }
const char *radio_title(void) { return g_radio_on ? "AC/DC - Thunderstruck" : ""; }
bool radio_sleep_due(void) { return false; }
int radio_noise_kind(void) { return -1; }
bool alarm_shake_hint(void) { return false; }
int alarm_next_index(time_t now, time_t *w) { if (w) *w = now + 86400; return 0; }
void alarm_skip_toggle(void) {}
const char *weather_aqi_text(int a){ return a<20?"Good":a<40?"Fair":"Moderate"; }
const char *weather_pollen_text(int l){ static const char*t[5]={"none","low","moderate","high","very high"}; return t[l]; }
#include "update.h"
void update_get(update_status_t *o) { memset(o, 0, sizeof(*o)); }
void update_install(void) {}
void update_check_now(void) {}
void voice_dl_list(void) {} void voice_dl_get(const char *n) {}
