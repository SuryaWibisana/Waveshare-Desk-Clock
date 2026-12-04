/*
 * Screens: a horizontal tileview. The order, which pages are shown and the
 * start page come from the settings (page_order / page_mask / start_page):
 *
 *   quick settings, clock (digital / analog / big face), weather,
 *   world & events, radio, timer / stopwatch, network / device info,
 *   sensors (motion, temperature, sound level, battery graph)
 *
 * The status bar, page dots and the alarm overlay live on the top layer so
 * they stay in place while pages slide.
 */
#include "ui.h"
#include "update.h"
#include "esp_attr.h"
#include "settings.h"
#include "net.h"
#include "display.h"
#include "power.h"
#include "weather.h"
#include "imu.h"
#include "storage.h"
#include "audio.h"
#include "alarm.h"
#include "health.h"
#include "mic.h"
#include "clocksave.h"
#include "radio.h"
#include "worldtime.h"
#include "eventlog.h"
#include "src/widgets/tileview/lv_tileview_private.h"
#include "esp_app_desc.h"
#include "esp_system.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <sys/time.h>
#include <time.h>
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "lvgl.h"

#define PAGE_COUNT PAGE_IDS          /* page ids: page_id_t in settings.h */

#define BAR_H          22
#define INFO_SHOW_US   (8LL * 1000 * 1000)
#define BAT_DIM_PCT    50          /* on battery: this % of the chosen brightness */
#define LOW_BAT_PCT    15
#define COLOR_DIM      0x8A8A8A
#define COLOR_WARN     0xFFB020
#define COLOR_OK       0x3ECF8E
#define COLOR_RAIN     0x5AA9FF
#define COLOR_RED      0xFF5050
#define COLOR_ACCENT   0x4DA3FF

/* weather icons (weather_icons.c) and big digits (font_big_104.c) */
#define WX_ICONS(X) X(sun) X(moon) X(partly) X(partly_night) X(cloud) X(fog) X(rain) X(snow) X(storm)
#define DECL(n) LV_IMAGE_DECLARE(wx_##n##_80); LV_IMAGE_DECLARE(wx_##n##_32);
WX_ICONS(DECL)
LV_FONT_DECLARE(font_big_104);

/* ---------- state shared with other tasks ---------- */
static volatile bool    s_dirty = true;
static volatile int64_t s_info_until;
static volatile bool    s_screen_off;
static volatile int     s_page_req;          /* pending button page steps */

EXT_RAM_BSS_ATTR static clock_settings_t s_cfg;
static int  s_last_sec = -1;
static uint32_t s_wx_seq = UINT32_MAX;
static bool s_user_editing;                  /* quick-settings widget being dragged */
static bool   s_night_active;               /* night mode currently in effect */
static time_t s_next_alarm;                 /* cached, refreshed every second */
static int64_t s_wake_until;                /* double knock/tap: screen on until */
static int64_t s_last_tap_us;               /* for the sensors page */
static volatile int64_t s_activity_us;      /* last button / touch activity */
static bool s_timed_out;                    /* screen off by the battery screen timeout */
static lv_obj_t *s_wake_catch;              /* swallows the first touch on a dark screen */

/* ---------- objects ---------- */
static lv_obj_t *s_tv, *s_tiles[PAGE_COUNT];
static lv_obj_t *s_bar, *s_bar_wifi, *s_bar_time, *s_bar_batt, *s_bar_bell;
static lv_obj_t *s_fan, *s_fan_arc[3], *s_fan_dot;
static lv_obj_t *s_dots_box, *s_dots[PAGE_COUNT];
static uint8_t s_vis[PAGE_COUNT];            /* visible page ids in order */
static int     s_nvis;
static lv_obj_t *s_alarm_ov, *s_alarm_time, *s_alarm_title;
static lv_obj_t *s_sun_ov, *s_sun_time;

/* clock page */
static lv_obj_t *f_digital, *f_analog, *f_big;
static lv_obj_t *c_weekday, *c_time, *c_sec, *c_ampm, *c_date, *c_side;
static lv_obj_t *a_hand[3], *a_date;
static lv_point_precise_t a_pts[3][2];
static lv_obj_t *b_hh, *b_mm, *b_date;
static lv_obj_t *c_bottom, *c_rain, *c_info;

/* weather page */
static lv_obj_t *w_city, *w_icon, *w_temp, *w_text, *w_details, *w_msg, *w_main, *w_days;
static lv_obj_t *w_day_name[3], *w_day_icon[3], *w_day_temp[3];
static lv_obj_t *w_air;
static lv_obj_t *w_hint, *w_hours, *w_h_time[WX_HOURS], *w_h_icon[WX_HOURS], *w_h_rain[WX_HOURS], *w_h_temp[WX_HOURS];
static lv_obj_t *w_h_row[WX_HOURS];

/* quick settings page */
static lv_obj_t *q_ann, *q_night, *q_nface, *q_knock, *q_face;
static lv_timer_t *q_save_timer;

/* timer page */
static lv_obj_t *t_mode, *t_time, *t_adj, *t_start_lbl, *t_status;
static bool    t_stopwatch;
static bool    t_running;
static int64_t t_end_us;          /* timer: end time while running */
static int32_t t_left_ms;         /* timer: remaining while paused */
static int64_t t_sw_start_us;     /* stopwatch: start of current run */
static int64_t t_sw_acc_ms;       /* stopwatch: accumulated */
static bool    t_done;

/* network page */
enum { NI_SSID, NI_SIGNAL, NI_IP, NI_ADDR, NI_SYNC, NI_BATT, NI_SD, NI_FW, NI_COUNT };
static lv_obj_t *n_val[NI_COUNT];

void ui_settings_changed(void) { s_dirty = true; }
void ui_show_info(void)        { s_info_until = esp_timer_get_time() + INFO_SHOW_US; s_last_sec = -1; }
void ui_toggle_screen(void)    { s_screen_off = !s_screen_off; }
void ui_screen_off(void)       { s_screen_off = true; }
static volatile int s_pwr_short;            /* 1 = wake only, 2 = go to the start page */
static volatile int s_hold_ms;              /* PWR hold hint, -1 = switching off */
void ui_pwr_short(bool was_dark) { s_pwr_short = was_dark ? 1 : 2; }
void ui_pwr_hold(int held_ms)    { s_hold_ms = held_ms; }
void ui_page_step(int dir)     { s_page_req += dir; }
static int s_tut_ev[3];                      /* tutorial "try it": page changes, home presses, volume steps */
void ui_note_activity(void)    { s_activity_us = esp_timer_get_time(); }

/* ======================================================================== */
/* helpers                                                                  */
/* ======================================================================== */

static lv_obj_t *box(lv_obj_t *parent, lv_flex_flow_t flow)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(o, flow);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(o, LV_OBJ_FLAG_EVENT_BUBBLE);
    return o;
}

static lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font, uint32_t color)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    lv_label_set_text(l, "");
    return l;
}

static void set_text_if(lv_obj_t *l, const char *txt)
{
    const char *cur = lv_label_get_text(l);
    if (!cur || strcmp(cur, txt) != 0) lv_label_set_text(l, txt);
}

static void show(lv_obj_t *o, bool on)
{
    if (on) lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
    else    lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
}

static void tap_click_cb(lv_event_t *e)
{
    if (lv_obj_has_flag(lv_event_get_current_target(e), LV_OBJ_FLAG_USER_1)) return;
    if (s_cfg.tap_click && !s_night_active && !audio_is_playing() && !radio_is_on()) audio_click();
}

static lv_obj_t *button(lv_obj_t *parent, const char *txt, lv_event_cb_t cb, void *ud)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x262A33), 0);
    lv_obj_set_style_radius(b, 8, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_pad_ver(b, 6, 0);
    lv_obj_set_style_pad_hor(b, 10, 0);
    lv_obj_t *l = label(b, &lv_font_montserrat_14, 0xFFFFFF);
    lv_label_set_text(l, txt);
    lv_obj_center(l);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
    lv_obj_add_event_cb(b, tap_click_cb, LV_EVENT_PRESSED, NULL);
    return b;
}

/* page id of the page on screen */
static int current_page(void)
{
    lv_obj_t *t = lv_tileview_get_tile_active(s_tv);
    for (int i = 0; i < PAGE_COUNT; i++) if (s_tiles[i] && s_tiles[i] == t) return i;
    return PG_CLOCK;
}

static int vis_index(int id)
{
    for (int i = 0; i < s_nvis; i++) if (s_vis[i] == id) return i;
    return -1;
}

static void goto_page(int id, bool anim)
{
    int i = vis_index(id);
    if (i < 0) return;                           /* hidden page */
    lv_tileview_set_tile_by_index(s_tv, i, 0, anim ? LV_ANIM_ON : LV_ANIM_OFF);
}

static void update_dots(void)
{
    int p = current_page();
    for (int i = 0; i < PAGE_COUNT; i++) {
        show(s_dots[i], i < s_nvis);
        if (i < s_nvis) lv_obj_set_style_bg_opa(s_dots[i], s_vis[i] == p ? LV_OPA_COVER : LV_OPA_30, 0);
    }
}

/* place the tiles in the configured order; hidden pages go to row 1 out of reach */
static void layout_pages(void)
{
    int keep = s_tv ? current_page() : PG_CLOCK;
    s_nvis = 0;
    for (int i = 0; i < PAGE_MAX; i++) {
        int id = s_cfg.page_order[i];
        if (id < PAGE_COUNT && (s_cfg.page_mask & (1 << id)) && vis_index(id) < 0) s_vis[s_nvis++] = id;
    }
    if (vis_index(PG_CLOCK) < 0) s_vis[s_nvis++] = PG_CLOCK;
    int hidden = 0;
    for (int id = 0; id < PAGE_COUNT; id++) {
        lv_obj_t *t = s_tiles[id];
        lv_tileview_tile_t *tile = (lv_tileview_tile_t *)t;
        int i = vis_index(id);
        if (i >= 0) {
            lv_obj_set_pos(t, lv_pct(i * 100), 0);
            tile->dir = (lv_dir_t)((i > 0 ? LV_DIR_LEFT : 0) | (i < s_nvis - 1 ? LV_DIR_RIGHT : 0));
            show(t, true);
        } else {
            lv_obj_set_pos(t, lv_pct(hidden++ * 100), lv_pct(100));
            show(t, false);
        }
    }
    lv_obj_update_layout(s_tv);
    goto_page(vis_index(keep) >= 0 ? keep : PG_CLOCK, false);
    update_dots();
}

static void step_page(int req)
{
    int i = vis_index(current_page());
    if (i < 0) i = 0;
    i = ((i + req) % s_nvis + s_nvis) % s_nvis;
    goto_page(s_vis[i], true);
}

static int rround(float v) { return (int)lroundf(v); }

static const lv_image_dsc_t *wx_icon(int code, bool day, bool big)
{
#define PICK(n) (big ? &wx_##n##_80 : &wx_##n##_32)
    switch (code) {
    case 0: case 1:          return day ? PICK(sun) : PICK(moon);
    case 2:                  return day ? PICK(partly) : PICK(partly_night);
    case 3:                  return PICK(cloud);
    case 45: case 48:        return PICK(fog);
    case 71: case 73: case 75: case 77: case 85: case 86: return PICK(snow);
    case 95: case 96: case 99: return PICK(storm);
    default:
        if (code >= 51 && code <= 82) return PICK(rain);
        return PICK(cloud);
    }
#undef PICK
}

static int rssi_level(int rssi)
{
    if (rssi >= -55) return 4;
    if (rssi >= -65) return 3;
    if (rssi >= -75) return 2;
    return 1;
}

static const char *rssi_text(int rssi)
{
    static const char *t[] = { "", "weak", "fair", "good", "excellent" };
    return t[rssi_level(rssi)];
}

/* ======================================================================== */
/* status bar                                                               */
/* ======================================================================== */

/* Classic Wi-Fi fan: a dot plus three arcs, lit according to signal level */
static void create_wifi_fan(lv_obj_t *parent)
{
    const int cx = 13, cy = 15;
    const int radius[3] = { 6, 10, 14 };
    s_fan = lv_obj_create(parent);
    lv_obj_remove_style_all(s_fan);
    lv_obj_set_size(s_fan, 27, 16);
    lv_obj_remove_flag(s_fan, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s_fan, LV_OBJ_FLAG_SCROLLABLE);

    for (int i = 0; i < 3; i++) {
        lv_obj_t *a = lv_arc_create(s_fan);
        int r = radius[i];
        lv_obj_set_size(a, r * 2, r * 2);
        lv_obj_set_pos(a, cx - r, cy - r);
        lv_obj_remove_style(a, NULL, LV_PART_KNOB);
        lv_obj_remove_flag(a, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_pad_all(a, 0, 0);
        lv_arc_set_bg_angles(a, 225, 315);
        lv_obj_set_style_arc_width(a, 2, LV_PART_MAIN);
        lv_obj_set_style_arc_rounded(a, true, LV_PART_MAIN);
        lv_obj_set_style_arc_opa(a, LV_OPA_TRANSP, LV_PART_INDICATOR);
        lv_obj_set_style_arc_color(a, lv_color_hex(0x3A3A3A), LV_PART_MAIN);
        s_fan_arc[i] = a;
    }
    s_fan_dot = lv_obj_create(s_fan);
    lv_obj_remove_style_all(s_fan_dot);
    lv_obj_set_size(s_fan_dot, 4, 4);
    lv_obj_set_pos(s_fan_dot, cx - 2, cy - 3);
    lv_obj_set_style_radius(s_fan_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(s_fan_dot, LV_OPA_COVER, 0);
}

static void set_wifi_fan(int level, uint32_t on)
{
    lv_obj_set_style_bg_color(s_fan_dot, lv_color_hex(on), 0);
    for (int i = 0; i < 3; i++)
        lv_obj_set_style_arc_color(s_fan_arc[i], lv_color_hex(i + 1 < level ? on : 0x3A3A3A), LV_PART_MAIN);
}

static void update_status_bar(const struct tm *tm, bool valid)
{
    if (s_cfg.status_pos == STATUS_HIDDEN) return;
    net_status_t ns;
    net_get_status(&ns);

    if (ns.sta_connected) {
        set_wifi_fan(rssi_level(ns.rssi), ns.time_synced ? 0xE0E0E0 : COLOR_WARN);
        show(s_fan, true);
        show(s_bar_wifi, false);
    } else {
        show(s_fan, false);
        show(s_bar_wifi, true);
        lv_obj_set_style_text_color(s_bar_wifi, lv_color_hex(COLOR_WARN), 0);
        set_text_if(s_bar_wifi, ns.ap_active ? LV_SYMBOL_WIFI " setup" : LV_SYMBOL_WARNING);
    }

    show(s_bar_bell, alarm_any_enabled() && ns.sta_connected);   /* no room next to "setup" */

    char buf[24];
    if (valid && current_page() != PG_CLOCK) {
        if (s_cfg.h24) snprintf(buf, sizeof(buf), "%02d:%02d", tm->tm_hour, tm->tm_min);
        else snprintf(buf, sizeof(buf), "%d:%02d %s", tm->tm_hour % 12 ? tm->tm_hour % 12 : 12, tm->tm_min,
                      tm->tm_hour < 12 ? "AM" : "PM");
        set_text_if(s_bar_time, buf);
    } else {
        set_text_if(s_bar_time, "");
    }

    battery_t b;
    power_get(&b);
    const char *sym = b.percent > 85 ? LV_SYMBOL_BATTERY_FULL :
                      b.percent > 60 ? LV_SYMBOL_BATTERY_3 :
                      b.percent > 35 ? LV_SYMBOL_BATTERY_2 :
                      b.percent > 12 ? LV_SYMBOL_BATTERY_1 : LV_SYMBOL_BATTERY_EMPTY;
    uint32_t col = (b.charging || b.full) ? COLOR_OK : (b.percent <= LOW_BAT_PCT ? COLOR_RED : 0xC8C8C8);
    if (b.charging) snprintf(buf, sizeof(buf), LV_SYMBOL_CHARGE " %d%% %s", b.percent, sym);
    else            snprintf(buf, sizeof(buf), "%d%% %s", b.percent, sym);
    lv_obj_set_style_text_color(s_bar_batt, lv_color_hex(col), 0);
    set_text_if(s_bar_batt, buf);
}

static void create_status_bar(void)
{
    lv_obj_t *top = lv_layer_top();

    s_bar = lv_obj_create(top);
    lv_obj_remove_style_all(s_bar);
    lv_obj_set_size(s_bar, LV_PCT(100), BAR_H);
    lv_obj_set_style_bg_color(s_bar, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_bar, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_hor(s_bar, 10, 0);
    lv_obj_remove_flag(s_bar, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s_bar, LV_OBJ_FLAG_SCROLLABLE);

    s_bar_wifi = label(s_bar, &lv_font_montserrat_14, 0xC8C8C8);
    lv_obj_align(s_bar_wifi, LV_ALIGN_LEFT_MID, 0, 0);
    create_wifi_fan(s_bar);
    lv_obj_align(s_fan, LV_ALIGN_LEFT_MID, -2, -1);
    show(s_fan, false);

    s_bar_bell = label(s_bar, &lv_font_montserrat_14, 0xC8C8C8);
    lv_label_set_text(s_bar_bell, LV_SYMBOL_BELL);
    lv_obj_align(s_bar_bell, LV_ALIGN_LEFT_MID, 32, 0);

    s_bar_time = label(s_bar, &lv_font_montserrat_14, 0xC8C8C8);
    lv_obj_align(s_bar_time, LV_ALIGN_CENTER, 0, 0);
    s_bar_batt = label(s_bar, &lv_font_montserrat_14, 0xC8C8C8);
    lv_obj_align(s_bar_batt, LV_ALIGN_RIGHT_MID, 0, 0);

    s_dots_box = box(top, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(s_dots_box, 6, 0);
    for (int i = 0; i < PAGE_COUNT; i++) {
        s_dots[i] = lv_obj_create(s_dots_box);
        lv_obj_remove_style_all(s_dots[i]);
        lv_obj_set_size(s_dots[i], 6, 6);
        lv_obj_set_style_radius(s_dots[i], LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(s_dots[i], lv_color_white(), 0);
        lv_obj_set_style_bg_opa(s_dots[i], i == PG_CLOCK ? LV_OPA_COVER : LV_OPA_30, 0);
    }
}

/* ======================================================================== */
/* alarm overlay                                                            */
/* ======================================================================== */

static void ov_snooze(lv_event_t *e) { alarm_snooze(); }
static void ov_stop(lv_event_t *e)   { alarm_stop(); }

/* wake-up light: warm full-screen glow that ramps up before an alarm */
static void create_sunrise_overlay(void)
{
    s_sun_ov = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_sun_ov);
    lv_obj_set_size(s_sun_ov, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_opa(s_sun_ov, LV_OPA_COVER, 0);
    lv_obj_remove_flag(s_sun_ov, LV_OBJ_FLAG_CLICKABLE);
    s_sun_time = label(s_sun_ov, &lv_font_montserrat_48, 0xFFFFFF);
    lv_obj_center(s_sun_time);
    show(s_sun_ov, false);
}

/* 0..1 progress of the sunrise before the next alarm, or -1 if not active */
static float sunrise_progress(time_t now)
{
    if (!s_cfg.sunrise_min || !s_next_alarm || alarm_is_ringing()) return -1;
    time_t start = s_next_alarm - s_cfg.sunrise_min * 60;
    if (now < start || now >= s_next_alarm) return -1;
    return (float)(now - start) / (s_cfg.sunrise_min * 60);
}

static void update_sunrise(float p, const struct tm *tm)
{
    show(s_sun_ov, p >= 0);
    if (p < 0) return;
    /* deep red -> orange -> warm white */
    lv_color_t c;
    if (p < 0.5f) c = lv_color_mix(lv_color_hex(0xFF7A1A), lv_color_hex(0x3A0800), (uint8_t)(p * 2 * 255));
    else          c = lv_color_mix(lv_color_hex(0xFFE6BF), lv_color_hex(0xFF7A1A), (uint8_t)((p - 0.5f) * 2 * 255));
    lv_obj_set_style_bg_color(s_sun_ov, c, 0);
    lv_obj_set_style_text_color(s_sun_time, lv_color_hex(p > 0.6f ? 0x4A2400 : 0xFFD8B0), 0);
    char buf[12];
    if (s_cfg.h24) snprintf(buf, sizeof(buf), "%02d:%02d", tm->tm_hour, tm->tm_min);
    else snprintf(buf, sizeof(buf), "%d:%02d", tm->tm_hour % 12 ? tm->tm_hour % 12 : 12, tm->tm_min);
    set_text_if(s_sun_time, buf);
}

static void create_alarm_overlay(void)
{
    s_alarm_ov = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_alarm_ov);
    lv_obj_set_size(s_alarm_ov, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_alarm_ov, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_alarm_ov, LV_OPA_COVER, 0);
    lv_obj_add_flag(s_alarm_ov, LV_OBJ_FLAG_CLICKABLE);    /* swallow touches */

    s_alarm_title = label(s_alarm_ov, &lv_font_montserrat_20, COLOR_WARN);
    lv_obj_align(s_alarm_title, LV_ALIGN_BOTTOM_MID, 0, -30);
    s_alarm_time = label(s_alarm_ov, &lv_font_montserrat_48, 0xFFFFFF);
    lv_obj_align(s_alarm_time, LV_ALIGN_CENTER, 0, 22);

    /* SNOOZE | STOP | SNOOZE - top edge, right under MINUS / PWR / PLUS */
    lv_obj_t *row = box(s_alarm_ov, LV_FLEX_FLOW_ROW);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_style_pad_hor(row, 6, 0);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_align(row, LV_ALIGN_TOP_MID, 0, 6);
    const char *txt[3] = { "Snooze", "STOP", "Snooze" };
    lv_event_cb_t cb[3] = { ov_snooze, ov_stop, ov_snooze };
    for (int i = 0; i < 3; i++) {
        lv_obj_t *b = button(row, txt[i], cb[i], NULL);
        lv_obj_set_size(b, 72, i == 1 ? 72 : 60);
        lv_obj_set_style_radius(b, 12, 0);
        if (i == 1) {
            lv_obj_set_style_bg_color(b, lv_color_hex(0xC0392B), 0);
            lv_obj_set_style_text_font(lv_obj_get_child(b, 0), &lv_font_montserrat_20, 0);
        }
    }
    show(s_alarm_ov, false);
}

static void update_alarm_overlay(const struct tm *tm)
{
    bool ring = alarm_is_ringing();
    show(s_alarm_ov, ring);
    if (!ring) return;
    char buf[32];
    int idx = alarm_ringing_index();
    if (alarm_shake_hint()) snprintf(buf, sizeof(buf), LV_SYMBOL_REFRESH "  Shake to stop!");
    else if (idx >= 0) snprintf(buf, sizeof(buf), LV_SYMBOL_BELL "  Alarm %d", idx + 1);
    else          snprintf(buf, sizeof(buf), LV_SYMBOL_BELL "  Alarm test");
    set_text_if(s_alarm_title, buf);
    if (s_cfg.h24) snprintf(buf, sizeof(buf), "%02d:%02d", tm->tm_hour, tm->tm_min);
    else snprintf(buf, sizeof(buf), "%d:%02d", tm->tm_hour % 12 ? tm->tm_hour % 12 : 12, tm->tm_min);
    set_text_if(s_alarm_time, buf);
}

static int effective_face(void);
static void apply_face(void);

/* ======================================================================== */
/* clock page                                                               */
/* ======================================================================== */

static void create_digital(lv_obj_t *t)
{
    f_digital = box(t, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(f_digital, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(f_digital, 6, 0);
    lv_obj_align(f_digital, LV_ALIGN_CENTER, 0, -12);

    c_weekday = label(f_digital, &lv_font_montserrat_20, COLOR_DIM);

    lv_obj_t *row = box(f_digital, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
    lv_obj_set_style_pad_column(row, 6, 0);
    c_time = label(row, &lv_font_montserrat_48, 0xFFFFFF);

    c_side = box(row, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(c_side, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_bottom(c_side, 4, 0);
    c_ampm = label(c_side, &lv_font_montserrat_14, COLOR_DIM);
    c_sec  = label(c_side, &lv_font_montserrat_28, 0xFFFFFF);

    c_date = label(f_digital, &lv_font_montserrat_20, 0xC8C8C8);
}

#define DIAL   164
static void create_analog(lv_obj_t *t)
{
    f_analog = lv_obj_create(t);
    lv_obj_remove_style_all(f_analog);
    lv_obj_set_size(f_analog, DIAL, DIAL);
    lv_obj_set_style_radius(f_analog, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(f_analog, 2, 0);
    lv_obj_set_style_border_color(f_analog, lv_color_hex(0x3A3F4A), 0);
    lv_obj_remove_flag(f_analog, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(f_analog, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(f_analog, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_align(f_analog, LV_ALIGN_TOP_MID, 0, 4);

    static lv_point_precise_t ticks[12][2];
    const float c = DIAL / 2.0f;
    for (int i = 0; i < 12; i++) {
        float a = i * (float)M_PI / 6;
        float r1 = c - 6, r0 = (i % 3 == 0) ? c - 20 : c - 13;
        ticks[i][0] = (lv_point_precise_t){ c + sinf(a) * r0, c - cosf(a) * r0 };
        ticks[i][1] = (lv_point_precise_t){ c + sinf(a) * r1, c - cosf(a) * r1 };
        lv_obj_t *l = lv_line_create(f_analog);
        lv_line_set_points(l, ticks[i], 2);
        lv_obj_set_style_line_width(l, i % 3 == 0 ? 4 : 2, 0);
        lv_obj_set_style_line_color(l, lv_color_hex(i % 3 == 0 ? 0xFFFFFF : 0x8A8A8A), 0);
        lv_obj_set_style_line_rounded(l, true, 0);
    }

    a_date = label(f_analog, &lv_font_montserrat_14, COLOR_DIM);
    lv_obj_align(a_date, LV_ALIGN_CENTER, 0, 34);

    const int widths[3] = { 6, 4, 2 };
    for (int i = 0; i < 3; i++) {
        a_hand[i] = lv_line_create(f_analog);
        a_pts[i][0] = a_pts[i][1] = (lv_point_precise_t){ c, c };
        lv_line_set_points(a_hand[i], a_pts[i], 2);
        lv_obj_set_style_line_width(a_hand[i], widths[i], 0);
        lv_obj_set_style_line_rounded(a_hand[i], true, 0);
    }
    lv_obj_set_style_line_color(a_hand[2], lv_color_hex(COLOR_RED), 0);

    lv_obj_t *hub = lv_obj_create(f_analog);
    lv_obj_remove_style_all(hub);
    lv_obj_set_size(hub, 10, 10);
    lv_obj_set_style_radius(hub, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(hub, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(hub, lv_color_white(), 0);
    lv_obj_center(hub);
}

static void set_hand(int i, float frac, float len)
{
    const float c = DIAL / 2.0f;
    float a = frac * 2 * (float)M_PI;
    a_pts[i][0] = (lv_point_precise_t){ c - sinf(a) * 10, c + cosf(a) * 10 };     /* short tail */
    a_pts[i][1] = (lv_point_precise_t){ c + sinf(a) * len, c - cosf(a) * len };
    lv_line_set_points(a_hand[i], a_pts[i], 2);
}

static void create_big(lv_obj_t *t)
{
    f_big = box(t, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(f_big, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(f_big, 2, 0);
    lv_obj_align(f_big, LV_ALIGN_CENTER, 0, -16);
    b_hh = label(f_big, &font_big_104, 0xFFFFFF);
    b_mm = label(f_big, &font_big_104, 0xFFFFFF);
    b_date = label(f_big, &lv_font_montserrat_14, COLOR_DIM);
}

/* ---- smooth seconds: sweeping second hand (analog) and a seconds ring (digital faces) ---- */
static lv_obj_t *c_ring;

static bool s_upd_shown;
static void smooth_cb(lv_timer_t *tm_)
{
    if (s_upd_shown || current_page() != PG_CLOCK || display_get_brightness() == 0) return;
    int face = effective_face();
    bool hand = face == FACE_ANALOG && s_cfg.show_sec && s_cfg.smooth_sec;
    bool ring = face != FACE_ANALOG && s_cfg.sec_ring;
    show(c_ring, ring);
    if (!hand && !ring) return;
    struct timeval tv;
    gettimeofday(&tv, NULL);
    struct tm t;
    localtime_r(&tv.tv_sec, &t);
    float sec = t.tm_sec + tv.tv_usec / 1e6f;
    if (hand) set_hand(2, sec / 60.0f, DIAL / 2.0f - 14);
    if (ring) {
        lv_arc_set_value(c_ring, (int)(sec * 100));
        lv_obj_set_style_arc_color(c_ring, lv_color_hex(s_night_active && s_cfg.night_face ? COLOR_RED : s_cfg.color), LV_PART_INDICATOR);
    }
}

static void create_clock_page(lv_obj_t *t)
{
    c_ring = lv_arc_create(t);                      /* behind the faces: created first */
    lv_obj_set_size(c_ring, 196, 196);              /* clear of the status bar and the page dots */
    lv_obj_align(c_ring, LV_ALIGN_CENTER, 0, 12);
    lv_obj_remove_style(c_ring, NULL, LV_PART_KNOB);
    lv_obj_remove_flag(c_ring, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(c_ring, LV_OBJ_FLAG_FLOATING | LV_OBJ_FLAG_IGNORE_LAYOUT);
    lv_arc_set_rotation(c_ring, 270);
    lv_arc_set_bg_angles(c_ring, 0, 360);
    lv_arc_set_range(c_ring, 0, 6000);
    lv_obj_set_style_arc_width(c_ring, 3, LV_PART_MAIN);
    lv_obj_set_style_arc_width(c_ring, 3, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(c_ring, lv_color_hex(0x1C2027), LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(c_ring, false, LV_PART_INDICATOR);
    lv_obj_add_flag(c_ring, LV_OBJ_FLAG_HIDDEN);
    lv_timer_create(smooth_cb, 50, NULL);            /* 20 frames a second, only on the clock page */

    create_digital(t);
    create_analog(t);
    create_big(t);

    c_bottom = box(t, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_size(c_bottom, 220, 70);          /* fixed: up to 4 lines, bottom-aligned */
    lv_obj_set_flex_align(c_bottom, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_align(c_bottom, LV_ALIGN_BOTTOM_MID, 0, -2);

    c_rain = label(c_bottom, &lv_font_montserrat_14, COLOR_RAIN);
    lv_obj_set_width(c_rain, 220);
    lv_obj_set_style_text_align(c_rain, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(c_rain, LV_LABEL_LONG_DOT);
    c_info = label(c_bottom, &lv_font_montserrat_14, COLOR_DIM);
    lv_obj_set_width(c_info, 220);
    lv_obj_set_style_text_align(c_info, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(c_info, LV_LABEL_LONG_WRAP);
}

static bool timer_summary(char *out, size_t sz);

static void update_bottom_lines(void)
{
    net_status_t ns;
    net_get_status(&ns);
    battery_t b;
    power_get(&b);
    char buf[128];
    uint32_t col = COLOR_DIM;
    time_t now = time(NULL);


    if (health_safe_mode()) {
        snprintf(buf, sizeof(buf), LV_SYMBOL_WARNING " SAFE MODE\nupdate firmware: %s", ns.sta_connected ? ns.sta_ip : "192.168.4.1");
        col = COLOR_RED;
    } else if (esp_timer_get_time() < s_info_until) {
        if (ns.sta_connected)  snprintf(buf, sizeof(buf), "%s\nhttp://%s.local", ns.sta_ip, ns.hostname);
        else if (ns.ap_active) snprintf(buf, sizeof(buf), "Wi-Fi: %s\nhttp://192.168.4.1", ns.ap_ssid);
        else                   snprintf(buf, sizeof(buf), "Not connected");
        col = 0xFFFFFF;
    } else if (ns.ap_active && !ns.sta_connected) {
        snprintf(buf, sizeof(buf), "Setup: join %s\npass: " SETUP_AP_PASS "\nopen 192.168.4.1", ns.ap_ssid);
        col = COLOR_WARN;
    } else if (clocksave_state() == TIME_ESTIMATE) {
        snprintf(buf, sizeof(buf), "%s", ns.sta_connected ? LV_SYMBOL_REFRESH " Time not synced yet" : "No Wi-Fi - time not synced");   /* one line */
        col = COLOR_WARN;
    } else if (!ns.sta_connected) {
        snprintf(buf, sizeof(buf), "No Wi-Fi");
        col = COLOR_WARN;
    } else if (!ns.time_synced && clocksave_state() != TIME_EXACT) {   /* exact: nothing to worry about */
        snprintf(buf, sizeof(buf), LV_SYMBOL_REFRESH " Syncing time...");
    } else if (health_low_mem()) {
        snprintf(buf, sizeof(buf), LV_SYMBOL_WARNING " Low memory");
        col = COLOR_WARN;
    } else if (!b.charging && b.on_battery && b.percent <= LOW_BAT_PCT) {
        snprintf(buf, sizeof(buf), LV_SYMBOL_BATTERY_EMPTY " Battery low - please charge");
        col = COLOR_RED;
    } else if (alarm_snooze_until()) {
        struct tm st;
        time_t su = alarm_snooze_until();
        localtime_r(&su, &st);
        snprintf(buf, sizeof(buf), LV_SYMBOL_BELL " Snoozed until %02d:%02d", st.tm_hour, st.tm_min);
        col = COLOR_WARN;
    } else {
        buf[0] = 0;
    }
    lv_obj_set_style_text_color(c_info, lv_color_hex(col), 0);
    set_text_if(c_info, buf);
    show(c_info, buf[0] != 0);
    bool info_busy = buf[0] != 0;                   /* one line at a time: status notes win over the ticker */

    /* ticker line: rain, weather warnings, radio, next event - cycles every 5 s */
    EXT_RAM_BSS_ATTR static weather_t w;         /* static: big (PSRAM) */
    weather_get(&w);
    char items[6][WARN_LEN + 8];
    uint32_t cols[6];
    int n = 0;
    if (!info_busy) {
        uint8_t tm_ = s_cfg.ticker_mask;
        if ((tm_ & 1) && w.valid && now - w.updated < 3 * 3600) {
            if (w.rain_now) { snprintf(items[n], sizeof(items[n]), "Raining now"); cols[n++] = COLOR_RAIN; }
            else if (w.rain_in_min > 0) {
                snprintf(items[n], sizeof(items[n]), "Rain in ~%d min", (w.rain_in_min + 4) / 5 * 5);
                cols[n++] = COLOR_RAIN;
            }
        }
        char warn[3][WARN_LEN];
        int nw = (tm_ & 2) ? weather_warnings(&w, warn, 3) : 0;
        for (int i = 0; i < nw; i++) {
            snprintf(items[n], sizeof(items[n]), LV_SYMBOL_WARNING " %s", warn[i]);
            cols[n++] = COLOR_WARN;
        }
        if ((tm_ & 4) && radio_is_on()) {
            int st = radio_station();
            snprintf(items[n], sizeof(items[n]), LV_SYMBOL_AUDIO " %s", radio_title()[0] ? radio_title() : radio_name(st));
            cols[n++] = COLOR_OK;
        }
        struct tm lt;
        localtime_r(&now, &lt);
        int days;
        int ev = ((tm_ & 8) && clocksave_state() != TIME_NONE) ? event_next(s_cfg.events, EVENT_COUNT, &lt, &days) : -1;
        if (ev >= 0 && s_cfg.event_days && days > s_cfg.event_days) ev = -1;   /* only when it's close */
        if (ev >= 0) {
            if (days == 0)      snprintf(items[n], sizeof(items[n]), "%.24s today!", s_cfg.events[ev].name);
            else if (days == 1) snprintf(items[n], sizeof(items[n]), "%.24s tomorrow", s_cfg.events[ev].name);
            else                snprintf(items[n], sizeof(items[n]), "%.24s in %d days", s_cfg.events[ev].name, days);
            cols[n++] = days <= 1 ? COLOR_OK : 0xB8B8B8;
        }
    }
    char tbuf[48];
    if (timer_summary(tbuf, sizeof(tbuf))) {
        lv_obj_set_style_text_font(c_rain, &lv_font_montserrat_20, 0);
        lv_obj_set_style_text_color(c_rain, lv_color_hex(s_night_active && s_cfg.night_face ? COLOR_RED : COLOR_WARN), 0);
        set_text_if(c_rain, tbuf);
        show(c_rain, true);
        return;
    }
    lv_obj_set_style_text_font(c_rain, &lv_font_montserrat_14, 0);
    if (n) {
        int k = (int)(now / 5 % n);
        lv_obj_set_style_text_color(c_rain, lv_color_hex(cols[k]), 0);
        set_text_if(c_rain, items[k]);
    } else {
        set_text_if(c_rain, "");
    }
    show(c_rain, n != 0);
}

static void update_clock(const struct tm *tm, bool valid)
{
    update_bottom_lines();
    char buf[32];
    char date[24];

    if (valid) {
        switch (s_cfg.date_fmt) {
        case DATE_FMT_YMD: strftime(date, sizeof(date), "%Y.%m.%d", tm); break;
        case DATE_FMT_MDY: strftime(date, sizeof(date), "%m/%d/%Y", tm); break;
        default:           strftime(date, sizeof(date), "%d.%m.%Y", tm); break;
        }
    }
    int h12 = tm->tm_hour % 12 ? tm->tm_hour % 12 : 12;

    switch (effective_face()) {
    case FACE_ANALOG:
        if (!valid) { set_text_if(a_date, "--"); break; }
        set_hand(0, ((tm->tm_hour % 12) + tm->tm_min / 60.0f) / 12.0f, DIAL / 2.0f - 42);
        set_hand(1, (tm->tm_min + tm->tm_sec / 60.0f) / 60.0f, DIAL / 2.0f - 22);
        if (!s_cfg.smooth_sec) set_hand(2, tm->tm_sec / 60.0f, DIAL / 2.0f - 14);   /* smooth: smooth_cb */
        show(a_hand[2], s_cfg.show_sec);
        strftime(buf, sizeof(buf), "%a %d", tm);
        set_text_if(a_date, buf);
        break;

    case FACE_BIG:
        if (!valid) { set_text_if(b_hh, "--"); set_text_if(b_mm, "--"); set_text_if(b_date, ""); break; }
        snprintf(buf, sizeof(buf), "%02d", s_cfg.h24 ? tm->tm_hour : h12);
        set_text_if(b_hh, buf);
        snprintf(buf, sizeof(buf), "%02d", tm->tm_min);
        set_text_if(b_mm, buf);
        if (s_cfg.show_date) {
            char line[48], wd[12];
            strftime(wd, sizeof(wd), "%A", tm);
            snprintf(line, sizeof(line), "%s  %s", wd, date);
            set_text_if(b_date, line);
        } else {
            set_text_if(b_date, s_cfg.h24 ? "" : (tm->tm_hour < 12 ? "AM" : "PM"));
        }
        break;

    default:
        if (!valid) {
            set_text_if(c_time, "--:--");
            set_text_if(c_sec, "--");
            set_text_if(c_ampm, "");
            set_text_if(c_weekday, "");
            set_text_if(c_date, "");
            break;
        }
        if (!s_cfg.h24) {
            set_text_if(c_ampm, tm->tm_hour < 12 ? "AM" : "PM");
            snprintf(buf, sizeof(buf), "%d:%02d", h12, tm->tm_min);
        } else {
            snprintf(buf, sizeof(buf), "%02d:%02d", tm->tm_hour, tm->tm_min);
        }
        set_text_if(c_time, buf);
        snprintf(buf, sizeof(buf), "%02d", tm->tm_sec);
        set_text_if(c_sec, buf);
        strftime(buf, sizeof(buf), "%A", tm);
        set_text_if(c_weekday, buf);
        set_text_if(c_date, date);
        break;
    }
}

/* ======================================================================== */
/* weather page                                                             */
/* ======================================================================== */

static void create_weather_page(lv_obj_t *t)
{
    /* the tile scrolls vertically: current weather on top, hourly list below */
    lv_obj_set_flex_flow(t, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(t, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scroll_dir(t, LV_DIR_VER);

    lv_obj_t *col = box(t, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_width(col, LV_PCT(100));
    lv_obj_set_flex_align(col, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(col, 4, 0);
    lv_obj_set_style_pad_top(col, 2, 0);

    w_city = label(col, &lv_font_montserrat_14, COLOR_DIM);

    w_main = box(col, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(w_main, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(w_main, 4, 0);
    w_icon = lv_image_create(w_main);
    lv_obj_t *tc = box(w_main, LV_FLEX_FLOW_COLUMN);
    w_temp = label(tc, &lv_font_montserrat_48, 0xFFFFFF);
    w_text = label(tc, &lv_font_montserrat_14, 0xC8C8C8);

    w_details = label(col, &lv_font_montserrat_14, 0xC8C8C8);

    w_days = box(col, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(w_days, 18, 0);
    lv_obj_set_style_pad_top(w_days, 4, 0);
    for (int i = 0; i < 3; i++) {
        lv_obj_t *d = box(w_days, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(d, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        w_day_name[i] = label(d, &lv_font_montserrat_14, COLOR_DIM);
        w_day_icon[i] = lv_image_create(d);
        w_day_temp[i] = label(d, &lv_font_montserrat_14, 0xFFFFFF);
    }

    w_air = label(t, &lv_font_montserrat_14, COLOR_DIM);
    lv_obj_set_width(w_air, 216);
    lv_obj_set_style_text_align(w_air, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_pad_top(w_air, 8, 0);
    lv_label_set_long_mode(w_air, LV_LABEL_LONG_WRAP);

    /* "Next hours" heading above the hourly list (the scroll bar shows it's there) */
    w_hint = label(t, &lv_font_montserrat_14, COLOR_ACCENT);
    lv_label_set_text(w_hint, "Next hours");
    lv_obj_set_style_pad_top(w_hint, 14, 0);

    w_hours = box(t, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_width(w_hours, LV_PCT(100));
    lv_obj_set_style_pad_hor(w_hours, 18, 0);
    lv_obj_set_style_pad_top(w_hours, 10, 0);
    lv_obj_set_style_pad_bottom(w_hours, 20, 0);
    for (int i = 0; i < WX_HOURS; i++) {
        lv_obj_t *r = box(w_hours, LV_FLEX_FLOW_ROW);
        w_h_row[i] = r;
        lv_obj_set_size(r, LV_PCT(100), 38);
        lv_obj_set_flex_align(r, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_border_side(r, LV_BORDER_SIDE_BOTTOM, 0);
        lv_obj_set_style_border_width(r, 1, 0);
        lv_obj_set_style_border_color(r, lv_color_hex(0x22262E), 0);
        w_h_time[i] = label(r, &lv_font_montserrat_14, 0xC8C8C8);
        lv_obj_set_width(w_h_time[i], 48);
        w_h_icon[i] = lv_image_create(r);
        w_h_rain[i] = label(r, &lv_font_montserrat_14, COLOR_RAIN);
        lv_obj_set_width(w_h_rain[i], 44);
        lv_obj_set_style_text_align(w_h_rain[i], LV_TEXT_ALIGN_RIGHT, 0);
        w_h_temp[i] = label(r, &lv_font_montserrat_20, 0xFFFFFF);
        lv_obj_set_width(w_h_temp[i], 50);
        lv_obj_set_style_text_align(w_h_temp[i], LV_TEXT_ALIGN_RIGHT, 0);
    }

    w_msg = label(t, &lv_font_montserrat_14, COLOR_DIM);
    lv_obj_add_flag(w_msg, LV_OBJ_FLAG_IGNORE_LAYOUT);
    lv_obj_set_width(w_msg, 200);
    lv_obj_set_style_text_align(w_msg, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(w_msg, LV_LABEL_LONG_WRAP);
    lv_obj_center(w_msg);
}

/* "Air: Good (18)  Pollen: grass, moderate" (own request, so updated separately) */
static void update_air(void)
{
    EXT_RAM_BSS_ATTR static weather_t w;
    weather_get(&w);
    show(w_air, w.valid && w.air_valid);
    if (!w.air_valid) return;
    char b[80];
    int o = snprintf(b, sizeof(b), "Air: %s", weather_aqi_text(w.aqi));
    if (w.aqi >= 0) o += snprintf(b + o, sizeof(b) - o, " (%d)", w.aqi);
    if (w.pollen_lvl > 0) snprintf(b + o, sizeof(b) - o, "\nPollen: %s, %s", w.pollen, weather_pollen_text(w.pollen_lvl));
    else snprintf(b + o, sizeof(b) - o, "\nPollen: none");
    set_text_if(w_air, b);
    bool bad = w.aqi >= 60 || w.pollen_lvl >= 3;
    lv_obj_set_style_text_color(w_air, lv_color_hex(bad ? COLOR_WARN : COLOR_DIM), 0);
}

static void update_weather(void)
{
    weather_t w;
    weather_get(&w);
    if (w.seq == s_wx_seq && w.valid) return;    /* while not valid keep showing the latest status */
    s_wx_seq = w.seq;

    bool ok = w.valid;
    show(w_main, ok);
    show(w_details, ok);
    show(w_days, ok);
    show(w_hint, ok && w.nhours > 0);
    show(w_hours, ok && w.nhours > 0);
    show(w_msg, !ok);
    set_text_if(w_city, s_cfg.city[0] ? s_cfg.city : "");
    if (!ok) {
        char m[128];
        if (s_cfg.lat == 0 && s_cfg.lon == 0) snprintf(m, sizeof(m), "Set your location\nin the web dashboard");
        else if (w.err[0]) snprintf(m, sizeof(m), LV_SYMBOL_REFRESH "\nLoading weather...\n\n%s", w.err);
        else snprintf(m, sizeof(m), LV_SYMBOL_REFRESH "\nLoading weather...");
        set_text_if(w_msg, m);
        return;
    }

    static const char *wd[] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
    char buf[64];

    lv_image_set_src(w_icon, wx_icon(w.code, w.is_day, true));
    snprintf(buf, sizeof(buf), "%d\xC2\xB0", rround(w.temp));
    set_text_if(w_temp, buf);
    if (!w.rain_now && w.rain_in_min > 0)
        snprintf(buf, sizeof(buf), "%s\nRain in ~%d min", weather_code_text(w.code), (w.rain_in_min + 4) / 5 * 5);
    else
        snprintf(buf, sizeof(buf), "%s", weather_code_text(w.code));
    set_text_if(w_text, buf);

    snprintf(buf, sizeof(buf), "H %d\xC2\xB0  L %d\xC2\xB0   %d%%   %d %s",
             rround(w.day[0].tmax), rround(w.day[0].tmin), w.humidity, rround(w.wind), w.wind_mph ? "mph" : "km/h");
    set_text_if(w_details, buf);

    for (int i = 0; i < WX_HOURS; i++) {
        show(w_h_row[i], i < w.nhours);
        if (i >= w.nhours) continue;
        int h = w.hour[i].hour;
        if (s_cfg.h24) snprintf(buf, sizeof(buf), "%02d:00", h);
        else           snprintf(buf, sizeof(buf), "%d %s", h % 12 ? h % 12 : 12, h < 12 ? "AM" : "PM");
        set_text_if(w_h_time[i], buf);
        lv_image_set_src(w_h_icon[i], wx_icon(w.hour[i].code, w.hour[i].is_day, false));
        if (w.hour[i].rain_pct >= 10) snprintf(buf, sizeof(buf), "%d%%", w.hour[i].rain_pct);
        else buf[0] = 0;
        set_text_if(w_h_rain[i], buf);
        snprintf(buf, sizeof(buf), "%d\xC2\xB0", rround(w.hour[i].temp));
        set_text_if(w_h_temp[i], buf);
    }

    for (int i = 0; i < 3; i++) {
        set_text_if(w_day_name[i], wd[w.day[i + 1].wday % 7]);
        lv_image_set_src(w_day_icon[i], wx_icon(w.day[i + 1].code, true, false));
        snprintf(buf, sizeof(buf), "%d\xC2\xB0/%d\xC2\xB0", rround(w.day[i + 1].tmax), rround(w.day[i + 1].tmin));
        set_text_if(w_day_temp[i], buf);
    }
}

/* ======================================================================== */
/* quick settings page                                                      */
/* ======================================================================== */

static void q_save_cb(lv_timer_t *t)
{
    lv_timer_pause(t);
    EXT_RAM_BSS_ATTR static clock_settings_t c;     /* static, in PSRAM: ~2.5 KB */
    settings_get(&c);              /* take the latest, change only our fields */
    c.brightness = s_cfg.brightness;
    c.volume     = s_cfg.volume;
    c.ann_mute   = s_cfg.ann_mute;
    c.night_en   = s_cfg.night_en;
    c.clock_face = s_cfg.clock_face;
    c.night_face = s_cfg.night_face;
    c.tap_wake   = s_cfg.tap_wake;
    c.timer_secs = s_cfg.timer_secs;
    settings_set(&c);
}

static void q_changed(void)
{
    lv_timer_reset(q_save_timer);
    lv_timer_resume(q_save_timer);
}

/* Brightness / volume: 5 bars (tap one to pick it) + big - / + buttons */
#define LVL_STEPS 5
typedef struct {
    lv_obj_t *bars[LVL_STEPS];
    lv_obj_t *val;
    lv_obj_t *title;
    lv_obj_t *note;                  /* brightness: "battery saving" hint */
    bool      is_vol;
    bool      is_radio;              /* radio volume (10 % steps with - / +) */
} lvl_ctl_t;
static lvl_ctl_t q_bri_ctl, q_vol_ctl, r_vol_ctl;

/* the quick-settings Volume controls the radio while it plays */
static bool lvl_radio(const lvl_ctl_t *c) { return c->is_radio || (c->is_vol && radio_is_on()); }

static int lvl_value(const lvl_ctl_t *c)
{
    return lvl_radio(c) ? radio_volume() : c->is_vol ? s_cfg.volume : s_cfg.brightness;
}

static void lvl_refresh(lvl_ctl_t *c)
{
    if (c->is_vol && !c->is_radio && c->title)       /* says which volume it changes */
        set_text_if(c->title, radio_is_on() ? "Radio volume" : "Volume");
    int v = lvl_value(c);
    int lvl = (v + 10) / 20;                       /* 0..5 */
    for (int i = 0; i < LVL_STEPS; i++)
        lv_obj_set_style_bg_color(c->bars[i], lv_color_hex(i < lvl ? COLOR_ACCENT : 0x30343C), 0);
    char b[48];
    if (c->is_vol && v == 0) snprintf(b, sizeof(b), "Off");
    else                     snprintf(b, sizeof(b), "%d%%", v);
    set_text_if(c->val, b);
    if (c->note) {
        battery_t bt;
        power_get(&bt);
        bool saving = s_cfg.bat_dim && bt.on_battery;
        int shown = v * BAT_DIM_PCT / 100 < 3 ? 3 : v * BAT_DIM_PCT / 100;
        if (saving) snprintf(b, sizeof(b), LV_SYMBOL_BATTERY_2 "  On battery: shown at %d%%", shown);
        else b[0] = 0;
        set_text_if(c->note, b);
        show(c->note, saving);
    }
}

static void lvl_set(lvl_ctl_t *c, int lvl)
{
    if (lvl_radio(c)) {
        if (lvl < 0) lvl = 0;
        if (lvl > LVL_STEPS) lvl = LVL_STEPS;
        radio_set_volume(lvl * 20);
        if (lvl == LVL_STEPS) audio_beep_max();   /* mixed into the radio: "that's the maximum" */
        lvl_refresh(c);
        return;
    }
    int min = c->is_vol ? 0 : 1;                   /* never a black screen */
    if (lvl < min) lvl = min;
    if (lvl > LVL_STEPS) lvl = LVL_STEPS;
    uint8_t v = (uint8_t)(lvl * 20);
    if (c->is_vol) {
        s_cfg.volume = v;
        q_changed();            /* saved 1 s after the last tap: a flash write stalls the beep */
        audio_set_beep_volume(v);
        if (v >= 100) audio_beep_max();
        else if (v) audio_beep();
    } else {
        s_cfg.brightness = v;                      /* applied by the next tick (~0.1 s) */
        q_changed();
    }
    lvl_refresh(c);
}

static void lvl_step_cb(lv_event_t *e)
{
    lvl_ctl_t *c = lv_event_get_user_data(e);
    int dir = lv_obj_get_index(lv_event_get_current_target(e)) == 0 ? -1 : 1;
    if (lvl_radio(c)) {                            /* finer steps for listening */
        radio_set_volume(radio_volume() / 10 * 10 + dir * 10);
        if (dir > 0 && radio_volume() >= 100) audio_beep_max();   /* mixed into the radio */
        lvl_refresh(c);
        return;
    }
    lvl_set(c, (lvl_value(c) + 10) / 20 + dir);
}

/* ---- volume from the side buttons (held), with a short on-screen level ---- */
static volatile int s_vol_req;
static lv_obj_t *s_vol_toast;
static int64_t s_vol_toast_until;
void ui_volume_step(int dir) { s_vol_req += dir; }

static void vol_buttons_poll(void)
{
    int r = s_vol_req;
    if (r) {
        s_vol_req -= r;
        s_tut_ev[2]++;
        int dir = r > 0 ? 1 : -1;
        bool radio = radio_is_on();
        if (radio) {
            radio_set_volume(radio_volume() / 10 * 10 + dir * 10);
            if (dir > 0 && radio_volume() >= 100) audio_beep_max();
        } else {
            int lvl = (s_cfg.volume + 10) / 20 + dir;
            if (lvl < 0) lvl = 0;
            if (lvl > LVL_STEPS) lvl = LVL_STEPS;
            uint8_t v = (uint8_t)(lvl * 20);
            s_cfg.volume = v;
            q_changed();
            audio_set_beep_volume(v);
            if (v >= 100) audio_beep_max();
            else if (v) audio_beep();
        }
        if (!s_vol_toast) {
            s_vol_toast = lv_label_create(lv_layer_top());
            lv_obj_set_style_bg_color(s_vol_toast, lv_color_hex(0x262A33), 0);
            lv_obj_set_style_bg_opa(s_vol_toast, LV_OPA_COVER, 0);
            lv_obj_set_style_radius(s_vol_toast, 12, 0);
            lv_obj_set_style_pad_hor(s_vol_toast, 16, 0);
            lv_obj_set_style_pad_ver(s_vol_toast, 10, 0);
            lv_obj_set_style_text_color(s_vol_toast, lv_color_white(), 0);
            lv_obj_set_style_text_font(s_vol_toast, &lv_font_montserrat_28, 0);
            lv_obj_align(s_vol_toast, LV_ALIGN_CENTER, 0, 0);
        }
        int v = radio ? radio_volume() : s_cfg.volume;
        lv_label_set_text_fmt(s_vol_toast, "%s %s%d%%", v ? LV_SYMBOL_VOLUME_MAX : LV_SYMBOL_MUTE, radio ? LV_SYMBOL_AUDIO " " : "", v);
        lv_obj_remove_flag(s_vol_toast, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(s_vol_toast);
        s_vol_toast_until = esp_timer_get_time() + 1500000;
        if (q_vol_ctl.bars[0]) lvl_refresh(&q_vol_ctl);
        if (r_vol_ctl.bars[0]) lvl_refresh(&r_vol_ctl);
    } else if (s_vol_toast && s_vol_toast_until && esp_timer_get_time() > s_vol_toast_until) {
        s_vol_toast_until = 0;
        lv_obj_add_flag(s_vol_toast, LV_OBJ_FLAG_HIDDEN);
    }
}

static void lvl_bar_cb(lv_event_t *e)
{
    lvl_ctl_t *c = lv_event_get_user_data(e);
    lv_obj_t *bar = lv_event_get_current_target(e);
    lvl_set(c, lv_obj_get_index(bar) + 1);
}

static void lvl_block(lv_obj_t *parent, const char *name, lvl_ctl_t *c, bool is_vol)
{
    c->is_vol = is_vol;

    lv_obj_t *head = box(parent, LV_FLEX_FLOW_ROW);
    lv_obj_set_width(head, LV_PCT(100));
    lv_obj_set_flex_align(head, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *l = label(head, &lv_font_montserrat_20, 0xFFFFFF);
    lv_label_set_text(l, name);
    c->title = l;
    c->val = label(head, &lv_font_montserrat_20, COLOR_ACCENT);

    /* rising bars, bottom aligned (like a volume indicator) */
    lv_obj_t *bars = box(parent, LV_FLEX_FLOW_ROW);
    lv_obj_set_size(bars, LV_PCT(100), 40);
    lv_obj_set_flex_align(bars, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
    for (int i = 0; i < LVL_STEPS; i++) {
        lv_obj_t *b = lv_obj_create(bars);
        lv_obj_remove_style_all(b);
        lv_obj_set_size(b, 30, 16 + i * 6);
        lv_obj_set_style_radius(b, 5, 0);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
        lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_ext_click_area(b, 6);
        lv_obj_add_event_cb(b, lvl_bar_cb, LV_EVENT_CLICKED, c);
        lv_obj_add_flag(b, LV_OBJ_FLAG_USER_1);
        c->bars[i] = b;
    }

    if (!is_vol) {
        c->note = label(parent, &lv_font_montserrat_14, COLOR_WARN);
        show(c->note, false);
    }

    /* big - / + buttons underneath */
    lv_obj_t *btns = box(parent, LV_FLEX_FLOW_ROW);
    lv_obj_set_width(btns, LV_PCT(100));
    lv_obj_set_flex_align(btns, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_margin_bottom(btns, 10, 0);
    const char *sym[2] = { LV_SYMBOL_MINUS, LV_SYMBOL_PLUS };
    for (int i = 0; i < 2; i++) {
        lv_obj_t *bt = button(btns, sym[i], lvl_step_cb, c);
        lv_obj_add_flag(bt, LV_OBJ_FLAG_USER_1);    /* no tap click: the volume beep is the feedback */
        lv_obj_set_size(bt, LV_PCT(47), 50);
        lv_obj_set_style_text_font(lv_obj_get_child(bt, 0), &lv_font_montserrat_28, 0);
    }
}

static void q_switch_cb(lv_event_t *e)
{
    lv_obj_t *sw = lv_event_get_target(e);
    bool on = lv_obj_has_state(sw, LV_STATE_CHECKED);
    if (sw == q_ann)        s_cfg.ann_mute = !on;
    else if (sw == q_night) s_cfg.night_en = on;
    else if (sw == q_knock) s_cfg.tap_wake = on;
    else                    s_cfg.night_face = on;
    q_save_cb(q_save_timer);
    s_dirty = true;
}

static void q_face_cb(lv_event_t *e)
{
    uint32_t id = lv_buttonmatrix_get_selected_button(q_face);
    if (id > FACE_BIG) return;
    s_cfg.clock_face = (uint8_t)id;
    q_save_cb(q_save_timer);                     /* save first, then re-layout */
    s_dirty = true;
}

static void q_test_cb(lv_event_t *e) { audio_announce_now(); }
static void q_alarm_cb(lv_event_t *e) { alarm_test(); }

static lv_obj_t *q_skip_lbl;
static void q_skip_refresh(void)
{
    char b[48];
    time_t when;
    if (s_cfg.skip_mask) snprintf(b, sizeof(b), LV_SYMBOL_OK "  Alarm skipped - undo");
    else if (alarm_next_index(time(NULL), &when) >= 0) {
        struct tm t;
        localtime_r(&when, &t);
        static const char *wd[7] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
        snprintf(b, sizeof(b), LV_SYMBOL_BELL "  Skip %s %02d:%02d", wd[t.tm_wday], t.tm_hour, t.tm_min);
    } else snprintf(b, sizeof(b), LV_SYMBOL_BELL "  No alarm set");
    set_text_if(q_skip_lbl, b);
}
static void q_skip_cb(lv_event_t *e) { alarm_skip_toggle(); }

/* "Install update v1.9.1" (appears when GitHub has a newer version) */
static lv_obj_t *q_upd_btn, *q_upd_lbl;
static void q_upd_cb(lv_event_t *e)
{
    update_status_t u;
    update_get(&u);
    if (u.installing || u.checking) return;
    if (u.available) update_install(); else update_check_now();
    lv_label_set_text(q_upd_lbl, LV_SYMBOL_REFRESH "  Checking GitHub...");
}
static void q_upd_refresh(void)
{
    update_status_t u;
    update_get(&u);
    char b[72];
    uint32_t col = 0x262A33;
    if (u.installing)     { snprintf(b, sizeof(b), LV_SYMBOL_DOWNLOAD "  Installing... %d %%", u.progress); col = 0x1E6B3A; }
    else if (u.checking)  snprintf(b, sizeof(b), LV_SYMBOL_REFRESH "  Checking GitHub...");
    else if (u.available) { snprintf(b, sizeof(b), LV_SYMBOL_DOWNLOAD "  Install update v%s", u.latest); col = 0x1E6B3A; }
    else if (u.err[0])    snprintf(b, sizeof(b), LV_SYMBOL_WARNING "  %s", u.err);
    else if (u.latest[0]) snprintf(b, sizeof(b), LV_SYMBOL_OK "  Up to date - check again");
    else                  snprintf(b, sizeof(b), LV_SYMBOL_REFRESH "  Check for updates");
    set_text_if(q_upd_lbl, b);
    lv_obj_set_style_bg_color(q_upd_btn, lv_color_hex(col), 0);
}

/* shut down (2 taps) / factory reset (3 taps): each tap within 5 s of the last */
typedef struct {
    lv_obj_t   *lbl;
    const char *base;
    int         taps_needed, taps;
    int64_t     until;
} confirm_t;
static confirm_t q_off, q_reset;

static void q_confirm_cb(lv_event_t *e)
{
    confirm_t *c = lv_event_get_user_data(e);
    int64_t now = esp_timer_get_time();
    if (now > c->until) c->taps = 0;
    c->taps++;
    c->until = now + 5000000;
    int left = c->taps_needed - c->taps;
    if (left > 0) {
        if (c == &q_off) lv_label_set_text(c->lbl, LV_SYMBOL_WARNING "  Sure? Tap again");
        else lv_label_set_text_fmt(c->lbl, LV_SYMBOL_WARNING "  Erase all? Tap %d more", left);
        return;
    }
    if (c == &q_off) {
        lv_label_set_text(c->lbl, "Switching off...");
        lv_refr_now(NULL);
        power_shutdown();
    } else {
        lv_label_set_text(c->lbl, "Erasing...");
        lv_refr_now(NULL);
        health_user_restart("Factory reset (quick settings)");
        settings_reset();
        esp_restart();
    }
}

static void confirm_tick(confirm_t *c)
{
    if (c->taps && esp_timer_get_time() > c->until) {
        c->taps = 0;
        lv_label_set_text(c->lbl, c->base);
    }
}

/* ---- Wi-Fi setup screen: QR code that joins the setup hotspot ---- */
static lv_obj_t *s_wifi_ov, *s_wifi_qr, *s_wifi_txt;

static void wifi_setup_close_cb(lv_event_t *e)
{
    lv_obj_add_flag(s_wifi_ov, LV_OBJ_FLAG_HIDDEN);
    net_wifi_setup(false);
}

static void wifi_setup_open(void)
{
    net_status_t ns;
    net_get_status(&ns);
    net_wifi_setup(true);
    char b[160];
#if LV_USE_QRCODE
    snprintf(b, sizeof(b), "WIFI:T:WPA;S:%s;P:%s;;", ns.ap_ssid, SETUP_AP_PASS);
    lv_qrcode_update(s_wifi_qr, b, strlen(b));
#endif
    snprintf(b, sizeof(b), "%s  /  %s\nthen open 192.168.4.1", ns.ap_ssid, SETUP_AP_PASS);
    lv_label_set_text(s_wifi_txt, b);
    lv_obj_remove_flag(s_wifi_ov, LV_OBJ_FLAG_HIDDEN);
    ui_note_activity();
}

static void q_wifi_cb(lv_event_t *e) { wifi_setup_open(); }

static void create_wifi_overlay(void)
{
    s_wifi_ov = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_wifi_ov);
    lv_obj_set_size(s_wifi_ov, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_wifi_ov, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_wifi_ov, LV_OPA_COVER, 0);
    lv_obj_add_flag(s_wifi_ov, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *t = label(s_wifi_ov, &lv_font_montserrat_14, 0xFFFFFF);
    lv_label_set_text(t, LV_SYMBOL_WIFI "  Scan to join the clock");
    lv_obj_align(t, LV_ALIGN_TOP_MID, 0, 4);
#if LV_USE_QRCODE
    s_wifi_qr = lv_qrcode_create(s_wifi_ov);
    lv_qrcode_set_size(s_wifi_qr, 128);
    lv_qrcode_set_dark_color(s_wifi_qr, lv_color_black());
    lv_qrcode_set_light_color(s_wifi_qr, lv_color_white());
    lv_obj_set_style_border_color(s_wifi_qr, lv_color_white(), 0);
    lv_obj_set_style_border_width(s_wifi_qr, 6, 0);           /* quiet zone */
    lv_obj_align(s_wifi_qr, LV_ALIGN_TOP_MID, 0, 26);
#endif
    s_wifi_txt = label(s_wifi_ov, &lv_font_montserrat_14, COLOR_DIM);
    lv_obj_set_style_text_align(s_wifi_txt, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_wifi_txt, LV_ALIGN_BOTTOM_MID, 0, -40);

    lv_obj_t *cb = button(s_wifi_ov, "Close", wifi_setup_close_cb, NULL);
    lv_obj_set_size(cb, 110, 34);
    lv_obj_align(cb, LV_ALIGN_BOTTOM_MID, 0, -2);
}

/* ---- touch calibration: tap 5 targets, the average miss becomes the offset ---- */
#define CAL_N 5
static lv_obj_t *s_cal_ov, *s_cal_tgt, *s_cal_lbl, *s_cal_dot, *s_cal_btns;
static int s_cal_i, s_cal_sx, s_cal_sy;              /* step, summed miss (screen px) */
static const int16_t s_cal_pt[CAL_N][2] = { { 120, 120 }, { 40, 40 }, { 200, 40 }, { 200, 200 }, { 40, 200 } };

static void cal_place(void)
{
    lv_obj_set_pos(s_cal_tgt, s_cal_pt[s_cal_i][0] - 20, s_cal_pt[s_cal_i][1] - 20);
    lv_label_set_text_fmt(s_cal_lbl, "Tap the centre of the +\n(%d of %d)", s_cal_i + 1, CAL_N);
    lv_obj_align(s_cal_lbl, s_cal_i == 0 ? LV_ALIGN_BOTTOM_MID : LV_ALIGN_CENTER, 0, s_cal_i == 0 ? -40 : 0);
}

static void cal_start(void)
{
    display_touch_offset(0, 0);                      /* measure without the old correction */
    s_cal_i = s_cal_sx = s_cal_sy = 0;
    lv_obj_remove_flag(s_cal_tgt, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_cal_btns, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_cal_dot, LV_OBJ_FLAG_HIDDEN);
    cal_place();
    lv_obj_remove_flag(s_cal_ov, LV_OBJ_FLAG_HIDDEN);
    ui_note_activity();
}

static void cal_save(int dx, int dy)
{
    EXT_RAM_BSS_ATTR static clock_settings_t c;
    settings_get(&c);
    c.touch_dx = dx;
    c.touch_dy = dy;
    settings_set(&c);
    s_cfg.touch_dx = dx;
    s_cfg.touch_dy = dy;
    display_touch_offset(dx, dy);
}

static void cal_press_cb(lv_event_t *e)
{
    lv_point_t p;
    lv_indev_get_point(lv_indev_active(), &p);
    ui_note_activity();
    if (s_cal_i >= CAL_N) {                          /* test mode: show where the tap lands */
        lv_obj_set_pos(s_cal_dot, p.x - 6, p.y - 6);
        lv_obj_remove_flag(s_cal_dot, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    s_cal_sx += s_cal_pt[s_cal_i][0] - p.x;
    s_cal_sy += s_cal_pt[s_cal_i][1] - p.y;
    if (++s_cal_i < CAL_N) { cal_place(); return; }

    /* average miss on screen -> offset in panel pixels (undo the display rotation) */
    int sx = s_cal_sx / CAL_N, sy = s_cal_sy / CAL_N, rx = sx, ry = sy;
    switch (lv_display_get_rotation(lv_display_get_default())) {
    case LV_DISPLAY_ROTATION_90:  rx = sy;  ry = -sx; break;
    case LV_DISPLAY_ROTATION_180: rx = -sx; ry = -sy; break;
    case LV_DISPLAY_ROTATION_270: rx = -sy; ry = sx;  break;
    default: break;
    }
    if (rx > 40) rx = 40;
    if (rx < -40) rx = -40;
    if (ry > 40) ry = 40;
    if (ry < -40) ry = -40;
    cal_save(rx, ry);
    elog("Touch calibrated: offset %d, %d", rx, ry);
    lv_obj_add_flag(s_cal_tgt, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text_fmt(s_cal_lbl, "Saved (%+d, %+d px)\nTap anywhere to test:\nthe dot shows where it lands", sx, sy);
    lv_obj_align(s_cal_lbl, LV_ALIGN_TOP_MID, 0, 20);
    lv_obj_remove_flag(s_cal_btns, LV_OBJ_FLAG_HIDDEN);
}

static void cal_done_cb(lv_event_t *e)  { lv_obj_add_flag(s_cal_ov, LV_OBJ_FLAG_HIDDEN); }
static void cal_again_cb(lv_event_t *e) { cal_start(); }
static void cal_reset_cb(lv_event_t *e)
{
    cal_save(0, 0);
    elog("Touch calibration reset");
    lv_label_set_text(s_cal_lbl, "Correction removed\nTap anywhere to test");
}
static void q_cal_cb(lv_event_t *e) { cal_start(); }

/* ---- on-screen tutorial: a card at the bottom; swipes and buttons still reach the clock ---- */
enum { TRY_NONE, TRY_PAGE, TRY_HOME, TRY_VOL, TRY_QUICK };
static const struct { const char *title, *text; uint8_t trial; } s_tut[] = {
    { "Welcome!",          "This clock has 3 buttons on top and a touch screen. Let's try them. Tap Next.", TRY_NONE },
    { "Change pages",      "Swipe left or right, or press LEFT / RIGHT.\nTry it now!", TRY_PAGE },
    { "Back to the clock", "Press the MIDDLE button: it always brings you home.\nTry it now!", TRY_HOME },
    { "Volume",            "Hold LEFT for quieter, RIGHT for louder. 3 beeps = maximum.\nTry it now!", TRY_VOL },
    { "Quick settings",    "Brightness, volume, night mode. Tests, updates and factory reset are under Advanced settings. Find it now!", TRY_QUICK },
    { "Screen & power",    "Hold MIDDLE 3 s: screen off.\nHold 6 s: shut down.\nHold LEFT + RIGHT 10 s: factory reset.", TRY_NONE },
    { "Alarms & more",     "Open the dashboard on your phone (same Wi-Fi) for alarms, weather, radio and voices:", TRY_NONE },
    { "All done!",         "Watch this again any time: Quick settings \xE2\x86\x92 Tutorial.", TRY_NONE },
};
#define TUT_N ((int)(sizeof(s_tut) / sizeof(s_tut[0])))
static lv_obj_t *s_tut_ov, *s_tut_title, *s_tut_txt, *s_tut_num, *s_tut_qr, *s_tut_next;
static int s_tut_i = -1, s_tut_base[3];
static int64_t s_tut_adv_at;
static bool s_tut_done_try;

static void tut_save_seen(void)
{
    s_cfg.tut_seen = true;
    EXT_RAM_BSS_ATTR static clock_settings_t c;
    settings_get(&c);
    c.tut_seen = true;
    settings_set(&c);
}

static void tut_show(int i)
{
    s_tut_i = i;
    s_tut_done_try = false;
    s_tut_adv_at = 0;
    memcpy(s_tut_base, s_tut_ev, sizeof(s_tut_base));
    lv_label_set_text(s_tut_title, s_tut[i].title);
    lv_label_set_text(s_tut_txt, s_tut[i].text);
    lv_obj_set_style_text_color(s_tut_txt, lv_color_hex(0xC8CCD4), 0);
    lv_label_set_text_fmt(s_tut_num, "%d / %d", i + 1, TUT_N);
    lv_label_set_text(lv_obj_get_child(s_tut_next, 0), i == TUT_N - 1 ? "Done" : "Next " LV_SYMBOL_RIGHT);
    bool qr = i == 6;
    if (qr) {
        net_status_t ns;
        net_get_status(&ns);
        char url[48];
        snprintf(url, sizeof(url), "http://%s", ns.sta_ip[0] && strcmp(ns.sta_ip, "0.0.0.0") ? ns.sta_ip : "deskclock.local");
        lv_qrcode_update(s_tut_qr, url, strlen(url));
        char t[200];
        snprintf(t, sizeof(t), "%s\n%s", s_tut[i].text, url);
        lv_label_set_text(s_tut_txt, t);
    }
    if (qr) lv_obj_remove_flag(s_tut_qr, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(s_tut_qr, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(s_tut_ov, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_tut_ov);
}

static void tut_close(void)
{
    s_tut_i = -1;
    lv_obj_add_flag(s_tut_ov, LV_OBJ_FLAG_HIDDEN);
    if (!s_cfg.tut_seen) tut_save_seen();
}

static void tut_next_cb(lv_event_t *e) { if (s_tut_i + 1 < TUT_N) tut_show(s_tut_i + 1); else tut_close(); }
static void tut_skip_cb(lv_event_t *e) { tut_close(); }
static void tut_start(void) { goto_page(PG_CLOCK, false); tut_show(0); }
static void q_tut_cb(lv_event_t *e) { tut_start(); }

static void create_tut_overlay(void)
{
    s_tut_ov = lv_obj_create(lv_layer_top());
    lv_obj_set_size(s_tut_ov, 228, LV_SIZE_CONTENT);
    lv_obj_align(s_tut_ov, LV_ALIGN_BOTTOM_MID, 0, -4);
    lv_obj_set_style_bg_color(s_tut_ov, lv_color_hex(0x1A1D24), 0);
    lv_obj_set_style_bg_opa(s_tut_ov, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(s_tut_ov, lv_color_hex(COLOR_ACCENT), 0);
    lv_obj_set_style_border_width(s_tut_ov, 2, 0);
    lv_obj_set_style_radius(s_tut_ov, 14, 0);
    lv_obj_set_style_pad_all(s_tut_ov, 8, 0);
    lv_obj_set_style_pad_row(s_tut_ov, 4, 0);
    lv_obj_set_flex_flow(s_tut_ov, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s_tut_ov, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(s_tut_ov, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);   /* swipes go through */

    lv_obj_t *hd = box(s_tut_ov, LV_FLEX_FLOW_ROW);
    lv_obj_set_width(hd, LV_PCT(100));
    lv_obj_set_flex_align(hd, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(hd, LV_OBJ_FLAG_CLICKABLE);
    s_tut_title = label(hd, &lv_font_montserrat_20, 0xFFFFFF);
    s_tut_num = label(hd, &lv_font_montserrat_14, 0x8B92A0);

    s_tut_txt = label(s_tut_ov, &lv_font_montserrat_14, 0xC8CCD4);
    lv_obj_set_width(s_tut_txt, LV_PCT(100));
    lv_label_set_long_mode(s_tut_txt, LV_LABEL_LONG_WRAP);

    s_tut_qr = lv_qrcode_create(s_tut_ov);
    lv_qrcode_set_size(s_tut_qr, 84);
    lv_qrcode_set_dark_color(s_tut_qr, lv_color_black());
    lv_qrcode_set_light_color(s_tut_qr, lv_color_white());
    lv_obj_set_style_border_color(s_tut_qr, lv_color_white(), 0);
    lv_obj_set_style_border_width(s_tut_qr, 4, 0);

    lv_obj_t *br = box(s_tut_ov, LV_FLEX_FLOW_ROW);
    lv_obj_set_width(br, LV_PCT(100));
    lv_obj_set_flex_align(br, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(br, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *sk = button(br, "Skip", tut_skip_cb, NULL);
    lv_obj_set_size(sk, 80, 40);
    s_tut_next = button(br, "Next", tut_next_cb, NULL);
    lv_obj_set_size(s_tut_next, 112, 40);
    lv_obj_set_style_bg_color(s_tut_next, lv_color_hex(COLOR_ACCENT), 0);
    lv_obj_add_flag(s_tut_ov, LV_OBJ_FLAG_HIDDEN);
}

/* called from the main tick: auto-start once, "try it" checks, hide while an alarm rings */
static void tut_poll(void)
{
    if (!s_tut_ov) return;
    if (s_tut_i < 0) {
        static int wait;
        if (s_cfg.tut_seen || alarm_is_ringing() || !lv_obj_has_flag(s_wifi_ov, LV_OBJ_FLAG_HIDDEN) ||
            !lv_obj_has_flag(s_cal_ov, LV_OBJ_FLAG_HIDDEN) || ++wait < 30) return;     /* ~3 s after start */
        tut_start();
        return;
    }
    if (alarm_is_ringing()) { lv_obj_add_flag(s_tut_ov, LV_OBJ_FLAG_HIDDEN); return; }
    lv_obj_remove_flag(s_tut_ov, LV_OBJ_FLAG_HIDDEN);
    int tr = s_tut[s_tut_i].trial;
    bool ok = false;
    if (tr == TRY_PAGE)  ok = s_tut_ev[0] != s_tut_base[0];
    if (tr == TRY_HOME)  ok = s_tut_ev[1] != s_tut_base[1];
    if (tr == TRY_VOL)   ok = s_tut_ev[2] != s_tut_base[2];
    if (tr == TRY_QUICK) ok = current_page() == PG_SETTINGS;
    if (ok && !s_tut_done_try) {
        s_tut_done_try = true;
        lv_label_set_text(s_tut_txt, LV_SYMBOL_OK "  Nice! That's it.");
        lv_obj_set_style_text_color(s_tut_txt, lv_color_hex(0x3ECF8E), 0);
        s_tut_adv_at = esp_timer_get_time() + 1500000;
    }
    if (s_tut_adv_at && esp_timer_get_time() > s_tut_adv_at) {
        s_tut_adv_at = 0;
        if (tr == TRY_QUICK) goto_page(PG_CLOCK, true);
        tut_show(s_tut_i + 1);
    }
}

static void create_cal_overlay(void)
{
    s_cal_ov = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_cal_ov);
    lv_obj_set_size(s_cal_ov, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_cal_ov, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_cal_ov, LV_OPA_COVER, 0);
    lv_obj_add_flag(s_cal_ov, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(s_cal_ov, cal_press_cb, LV_EVENT_PRESSED, NULL);

    s_cal_lbl = label(s_cal_ov, &lv_font_montserrat_14, 0xFFFFFF);
    lv_obj_set_style_text_align(s_cal_lbl, LV_TEXT_ALIGN_CENTER, 0);

    s_cal_tgt = lv_obj_create(s_cal_ov);             /* 40x40 "+" target */
    lv_obj_remove_style_all(s_cal_tgt);
    lv_obj_set_size(s_cal_tgt, 40, 40);
    lv_obj_remove_flag(s_cal_tgt, LV_OBJ_FLAG_CLICKABLE);
    for (int k = 0; k < 2; k++) {
        lv_obj_t *bar = lv_obj_create(s_cal_tgt);
        lv_obj_remove_style_all(bar);
        lv_obj_set_style_bg_color(bar, lv_color_hex(COLOR_WARN), 0);
        lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
        lv_obj_set_size(bar, k ? 2 : 40, k ? 40 : 2);
        lv_obj_center(bar);
        lv_obj_remove_flag(bar, LV_OBJ_FLAG_CLICKABLE);
    }
    lv_obj_t *ring = lv_obj_create(s_cal_tgt);
    lv_obj_remove_style_all(ring);
    lv_obj_set_size(ring, 14, 14);
    lv_obj_center(ring);
    lv_obj_set_style_radius(ring, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(ring, 2, 0);
    lv_obj_set_style_border_color(ring, lv_color_white(), 0);
    lv_obj_remove_flag(ring, LV_OBJ_FLAG_CLICKABLE);

    s_cal_dot = lv_obj_create(s_cal_ov);
    lv_obj_remove_style_all(s_cal_dot);
    lv_obj_set_size(s_cal_dot, 12, 12);
    lv_obj_set_style_radius(s_cal_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s_cal_dot, lv_color_hex(COLOR_OK), 0);
    lv_obj_set_style_bg_opa(s_cal_dot, LV_OPA_COVER, 0);
    lv_obj_remove_flag(s_cal_dot, LV_OBJ_FLAG_CLICKABLE);

    s_cal_btns = box(s_cal_ov, LV_FLEX_FLOW_ROW);
    lv_obj_set_width(s_cal_btns, 228);
    lv_obj_align(s_cal_btns, LV_ALIGN_BOTTOM_MID, 0, -6);
    lv_obj_set_flex_align(s_cal_btns, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *b1 = button(s_cal_btns, "Again", cal_again_cb, NULL);
    lv_obj_set_size(b1, 70, 40);
    lv_obj_t *b2 = button(s_cal_btns, "Reset", cal_reset_cb, NULL);
    lv_obj_set_size(b2, 70, 40);
    lv_obj_t *b3 = button(s_cal_btns, "Done", cal_done_cb, NULL);
    lv_obj_set_size(b3, 70, 40);
    lv_obj_set_style_bg_color(b3, lv_color_hex(COLOR_ACCENT), 0);
}

/* ---- PWR hold hint ---- */
static lv_obj_t *s_hold_box, *s_hold_lbl, *s_hold_bar;

static void create_hold_hint(void)
{
    s_hold_box = lv_obj_create(lv_layer_top());
    lv_obj_set_size(s_hold_box, 210, 96);
    lv_obj_center(s_hold_box);
    lv_obj_set_style_bg_color(s_hold_box, lv_color_hex(0x181B22), 0);
    lv_obj_set_style_border_color(s_hold_box, lv_color_hex(0x3A404C), 0);
    lv_obj_set_style_radius(s_hold_box, 14, 0);
    lv_obj_set_style_pad_all(s_hold_box, 10, 0);
    lv_obj_remove_flag(s_hold_box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_hold_box, LV_OBJ_FLAG_HIDDEN);
    s_hold_lbl = label(s_hold_box, &lv_font_montserrat_14, 0xFFFFFF);
    lv_obj_set_width(s_hold_lbl, LV_PCT(100));
    lv_obj_set_style_text_align(s_hold_lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_hold_lbl, LV_ALIGN_TOP_MID, 0, 0);
    s_hold_bar = lv_bar_create(s_hold_box);
    lv_obj_set_size(s_hold_bar, LV_PCT(100), 8);
    lv_obj_align(s_hold_bar, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_bar_set_range(s_hold_bar, 0, 6000);
}

static void update_hold_hint(void)
{
    int ms = s_hold_ms;
    show(s_hold_box, ms != 0);
    if (!ms) return;
    char b[64];
    uint32_t col = COLOR_ACCENT;
    if (ms < 0) {
        snprintf(b, sizeof(b), LV_SYMBOL_POWER "  Switching off...");
        col = COLOR_WARN;
        ms = 6000;
    } else if (ms < 3000) {
        snprintf(b, sizeof(b), "Keep holding\n3 s = screen off\n6 s = shut down");
    } else {
        snprintf(b, sizeof(b), "Release: screen off\nKeep holding: off in %d", (6000 - ms + 999) / 1000);
        col = COLOR_WARN;
    }
    set_text_if(s_hold_lbl, b);
    lv_bar_set_value(s_hold_bar, ms, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(s_hold_bar, lv_color_hex(col), LV_PART_INDICATOR);
}

/* restart needs a second tap within 3 s */
static lv_obj_t *q_restart_lbl;
static int64_t q_restart_armed_until;
static void q_restart_cb(lv_event_t *e)
{
    int64_t now = esp_timer_get_time();
    if (now < q_restart_armed_until) {
        lv_label_set_text(q_restart_lbl, "Restarting...");
        lv_refr_now(NULL);
        health_user_restart("Restart (quick settings)");
        esp_restart();
    }
    q_restart_armed_until = now + 3000000;
    lv_label_set_text(q_restart_lbl, LV_SYMBOL_WARNING "  Tap again to restart");
}

static lv_obj_t *q_switch_row(lv_obj_t *parent, const char *name)
{
    lv_obj_t *row = box(parent, LV_FLEX_FLOW_ROW);
    lv_obj_set_size(row, LV_PCT(100), 44);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *l = label(row, &lv_font_montserrat_20, 0xFFFFFF);
    lv_label_set_text(l, name);

    lv_obj_t *sw = lv_switch_create(row);
    lv_obj_set_size(sw, 64, 34);
    lv_obj_set_style_bg_color(sw, lv_color_hex(0x30343C), LV_PART_MAIN);
    lv_obj_set_style_bg_color(sw, lv_color_hex(COLOR_ACCENT), LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_set_ext_click_area(sw, 10);
    lv_obj_add_event_cb(sw, q_switch_cb, LV_EVENT_VALUE_CHANGED, NULL);
    return sw;
}

static lv_obj_t *s_adv;                     /* Advanced settings sub-page */
static lv_obj_t *q_click_btn;
static void q_click_refresh(void)
{
    lv_label_set_text(lv_obj_get_child(q_click_btn, 0), s_cfg.tap_click ? LV_SYMBOL_AUDIO "  Click sound: On" : LV_SYMBOL_MUTE "  Click sound: Off");
    lv_obj_set_style_bg_color(q_click_btn, lv_color_hex(s_cfg.tap_click ? COLOR_ACCENT : 0x262A33), 0);
}
/* ---- rotation in Advanced settings ---- */
static lv_obj_t *q_rot_btn, *q_rrev_btn, *q_fdinv_btn, *q_rcal_btn;
static int64_t q_rcal_msg_until;
static void q_rot_refresh(void)
{
    static const char *names[] = { "0\xC2\xB0", "90\xC2\xB0", "180\xC2\xB0", "270\xC2\xB0", "Auto" };
    int m = s_cfg.rot_mode <= ROT_AUTO ? s_cfg.rot_mode : 0;
    lv_label_set_text_fmt(lv_obj_get_child(q_rot_btn, 0), LV_SYMBOL_LOOP "  Rotation: %s", names[m]);
    lv_label_set_text(lv_obj_get_child(q_rrev_btn, 0), s_cfg.rot_reverse ? "Reverse auto-rotate: On" : "Reverse auto-rotate: Off");
    lv_obj_set_style_bg_color(q_rrev_btn, lv_color_hex(s_cfg.rot_reverse ? COLOR_ACCENT : 0x262A33), 0);
    lv_label_set_text(lv_obj_get_child(q_fdinv_btn, 0), s_cfg.facedown_inv ? "Reverse face-down: On" : "Reverse face-down: Off");
    lv_obj_set_style_bg_color(q_fdinv_btn, lv_color_hex(s_cfg.facedown_inv ? COLOR_ACCENT : 0x262A33), 0);
    if (!q_rcal_msg_until) lv_label_set_text(lv_obj_get_child(q_rcal_btn, 0), LV_SYMBOL_GPS "  Calibrate upright");
}
static void q_rot_save(void)
{
    EXT_RAM_BSS_ATTR static clock_settings_t c;
    settings_get(&c);
    c.rot_mode = s_cfg.rot_mode;
    c.rot_reverse = s_cfg.rot_reverse;
    c.facedown_inv = s_cfg.facedown_inv;
    c.rot_ref = s_cfg.rot_ref;
    settings_set(&c);
    ui_settings_changed();
    q_rot_refresh();
}
static void q_rot_cb(lv_event_t *e)   { s_cfg.rot_mode = (s_cfg.rot_mode + 1) % (ROT_AUTO + 1); q_rot_save(); }
static void q_rrev_cb(lv_event_t *e)  { s_cfg.rot_reverse = !s_cfg.rot_reverse; q_rot_save(); }
static void q_fdinv_cb(lv_event_t *e) { s_cfg.facedown_inv = !s_cfg.facedown_inv; q_rot_save(); }
static void q_rcal_cb(lv_event_t *e)
{
    float ang;
    bool flat;
    const char *msg;
    if (!imu_get_angle(&ang, &flat)) msg = "No motion sensor";
    else if (flat) msg = "Stand it upright first";
    else {
        s_cfg.rot_ref = (int16_t)lroundf(ang);
        s_cfg.rot_mode = ROT_AUTO;
        q_rot_save();
        msg = LV_SYMBOL_OK "  Calibrated, Auto on";
    }
    lv_label_set_text(lv_obj_get_child(q_rcal_btn, 0), msg);
    q_rcal_msg_until = esp_timer_get_time() + 3000000;
}

static void q_click_cb(lv_event_t *e)
{
    s_cfg.tap_click = !s_cfg.tap_click;
    q_click_refresh();
    EXT_RAM_BSS_ATTR static clock_settings_t c;
    settings_get(&c);
    c.tap_click = s_cfg.tap_click;
    settings_set(&c);
}
static void q_adv_open_cb(lv_event_t *e)  { lv_obj_scroll_to_y(s_adv, 0, LV_ANIM_OFF); lv_obj_remove_flag(s_adv, LV_OBJ_FLAG_HIDDEN); lv_obj_move_foreground(s_adv); }
static void q_adv_close_cb(lv_event_t *e) { lv_obj_add_flag(s_adv, LV_OBJ_FLAG_HIDDEN); }

static void create_settings_page(lv_obj_t *t)
{
    /* the whole tile scrolls vertically; left/right swipes still change page */
    lv_obj_set_flex_flow(t, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(t, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scroll_dir(t, LV_DIR_VER);
    lv_obj_set_style_pad_hor(t, 14, 0);
    lv_obj_set_style_pad_row(t, 8, 0);

    lv_obj_t *title = label(t, &lv_font_montserrat_14, COLOR_DIM);
    lv_label_set_text(title, LV_SYMBOL_SETTINGS "  Quick settings");
    lv_obj_set_style_pad_top(title, 6, 0);

    lvl_block(t, "Brightness", &q_bri_ctl, false);
    lvl_block(t, "Volume", &q_vol_ctl, true);
    q_ann = q_switch_row(t, "Announce");
    q_night = q_switch_row(t, "Night mode");
    q_nface = q_switch_row(t, "Red at night");
    q_knock = q_switch_row(t, "Wake on noise");

    lv_obj_t *fl = label(t, &lv_font_montserrat_20, 0xFFFFFF);
    lv_label_set_text(fl, "Clock face");
    lv_obj_set_width(fl, LV_PCT(100));

    static const char *faces[] = { "Digital", "Analog", "Big", "" };
    q_face = lv_buttonmatrix_create(t);
    lv_buttonmatrix_set_map(q_face, faces);
    lv_buttonmatrix_set_button_ctrl_all(q_face, LV_BUTTONMATRIX_CTRL_CHECKABLE);
    lv_buttonmatrix_set_one_checked(q_face, true);
    lv_obj_set_size(q_face, LV_PCT(100), 52);
    lv_obj_set_style_pad_all(q_face, 4, 0);
    lv_obj_set_style_pad_gap(q_face, 5, 0);
    lv_obj_set_style_bg_color(q_face, lv_color_hex(0x181B22), 0);
    lv_obj_set_style_border_width(q_face, 0, 0);
    lv_obj_set_style_bg_color(q_face, lv_color_hex(0x262A33), LV_PART_ITEMS);
    lv_obj_set_style_bg_color(q_face, lv_color_hex(COLOR_ACCENT), LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_set_style_text_color(q_face, lv_color_white(), LV_PART_ITEMS);
    lv_obj_set_style_text_font(q_face, &lv_font_montserrat_14, LV_PART_ITEMS);
    lv_obj_add_event_cb(q_face, q_face_cb, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t *sk = button(t, "", q_skip_cb, NULL);
    lv_obj_set_size(sk, LV_PCT(100), 46);
    q_skip_lbl = lv_obj_get_child(sk, 0);
    lv_label_set_long_mode(q_skip_lbl, LV_LABEL_LONG_DOT);
    lv_obj_set_width(q_skip_lbl, 200);
    lv_obj_set_style_text_align(q_skip_lbl, LV_TEXT_ALIGN_CENTER, 0);

    lv_obj_t *advb = button(t, LV_SYMBOL_SETTINGS "  Advanced settings  " LV_SYMBOL_RIGHT, q_adv_open_cb, NULL);
    lv_obj_set_size(advb, LV_PCT(100), 46);

    lv_obj_t *tutb = button(t, LV_SYMBOL_EYE_OPEN "  Tutorial", q_tut_cb, NULL);
    lv_obj_set_size(tutb, LV_PCT(100), 46);

    lv_obj_t *wb = button(t, LV_SYMBOL_WIFI "  Wi-Fi setup", q_wifi_cb, NULL);
    lv_obj_set_size(wb, LV_PCT(100), 46);

    lv_obj_t *rb = button(t, LV_SYMBOL_REFRESH "  Restart", q_restart_cb, NULL);
    lv_obj_set_size(rb, LV_PCT(100), 46);
    lv_obj_set_style_bg_color(rb, lv_color_hex(0x5A1F1F), 0);
    q_restart_lbl = lv_obj_get_child(rb, 0);

    q_off.base = LV_SYMBOL_POWER "  Shut down";
    q_off.taps_needed = 2;
    lv_obj_t *ob = button(t, q_off.base, q_confirm_cb, &q_off);
    lv_obj_set_size(ob, LV_PCT(100), 46);
    lv_obj_set_style_bg_color(ob, lv_color_hex(0x5A1F1F), 0);
    q_off.lbl = lv_obj_get_child(ob, 0);

    /* Advanced settings: a full-screen sub-page over the quick settings */
    s_adv = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_adv);
    lv_obj_set_size(s_adv, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_adv, lv_color_hex(0x0F1115), 0);
    lv_obj_set_style_bg_opa(s_adv, LV_OPA_COVER, 0);
    lv_obj_add_flag(s_adv, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_flex_flow(s_adv, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s_adv, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_all(s_adv, 10, 0);
    lv_obj_set_style_pad_row(s_adv, 8, 0);
    lv_obj_set_scroll_dir(s_adv, LV_DIR_VER);
    lv_obj_t *ac = s_adv;
    lv_obj_t *back = button(ac, LV_SYMBOL_LEFT "  Advanced settings", q_adv_close_cb, NULL);
    lv_obj_set_size(back, LV_PCT(100), 40);
    lv_obj_set_style_bg_color(back, lv_color_hex(0x181B22), 0);
    lv_obj_t *tb = button(ac, LV_SYMBOL_VOLUME_MAX "  Test announcement", q_test_cb, NULL);
    lv_obj_set_size(tb, LV_PCT(100), 46);

    lv_obj_t *ab = button(ac, LV_SYMBOL_BELL "  Test alarm", q_alarm_cb, NULL);
    lv_obj_set_size(ab, LV_PCT(100), 46);

    q_upd_btn = button(ac, "", q_upd_cb, NULL);
    lv_obj_set_size(q_upd_btn, LV_PCT(100), 46);
    lv_obj_set_style_bg_color(q_upd_btn, lv_color_hex(0x1E6B3A), 0);
    q_upd_lbl = lv_obj_get_child(q_upd_btn, 0);
    lv_label_set_long_mode(q_upd_lbl, LV_LABEL_LONG_DOT);
    lv_obj_set_width(q_upd_lbl, 200);
    lv_obj_set_style_text_align(q_upd_lbl, LV_TEXT_ALIGN_CENTER, 0);

    lv_obj_t *rh = label(ac, &lv_font_montserrat_14, COLOR_DIM);
    lv_label_set_text(rh, "Screen rotation: stand the clock the way you use it, then Calibrate.");
    lv_obj_set_width(rh, LV_PCT(100));
    lv_label_set_long_mode(rh, LV_LABEL_LONG_WRAP);
    q_rot_btn = button(ac, "", q_rot_cb, NULL);
    lv_obj_set_size(q_rot_btn, LV_PCT(100), 46);
    q_rcal_btn = button(ac, "", q_rcal_cb, NULL);
    lv_obj_set_size(q_rcal_btn, LV_PCT(100), 46);
    q_rrev_btn = button(ac, "", q_rrev_cb, NULL);
    lv_obj_set_size(q_rrev_btn, LV_PCT(100), 40);
    q_fdinv_btn = button(ac, "", q_fdinv_cb, NULL);
    lv_obj_set_size(q_fdinv_btn, LV_PCT(100), 40);
    q_rot_refresh();

    q_click_btn = button(ac, "", q_click_cb, NULL);
    lv_obj_set_size(q_click_btn, LV_PCT(100), 46);
    q_click_refresh();

    lv_obj_t *cb = button(ac, LV_SYMBOL_EDIT "  Touch calibration", q_cal_cb, NULL);
    lv_obj_set_size(cb, LV_PCT(100), 46);

    q_reset.base = LV_SYMBOL_TRASH "  Factory reset";
    q_reset.taps_needed = 3;
    lv_obj_t *fb = button(ac, q_reset.base, q_confirm_cb, &q_reset);
    lv_obj_set_size(fb, LV_PCT(100), 46);
    lv_obj_set_style_bg_color(fb, lv_color_hex(0x8C1C1C), 0);
    q_reset.lbl = lv_obj_get_child(fb, 0);

    lv_obj_t *pad = lv_obj_create(ac);                /* room to scroll the last button clear */
    lv_obj_remove_style_all(pad);
    lv_obj_set_size(pad, 10, 8);
    lv_obj_add_flag(s_adv, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *ver = label(t, &lv_font_montserrat_14, COLOR_DIM);
    lv_label_set_text_fmt(ver, "Desk Clock v%s", esp_app_get_description()->version);
    lv_obj_set_style_margin_top(ver, 4, 0);
    lv_obj_set_style_margin_bottom(ver, 18, 0);

    q_save_timer = lv_timer_create(q_save_cb, 1000, NULL);
    lv_timer_pause(q_save_timer);
}

static void sync_settings_widgets(void)
{
    if (s_user_editing) return;
    if (s_cfg.ann_mute) lv_obj_remove_state(q_ann, LV_STATE_CHECKED);
    else                lv_obj_add_state(q_ann, LV_STATE_CHECKED);
    if (s_cfg.night_en) lv_obj_add_state(q_night, LV_STATE_CHECKED);
    else                lv_obj_remove_state(q_night, LV_STATE_CHECKED);
    if (s_cfg.night_face) lv_obj_add_state(q_nface, LV_STATE_CHECKED);
    else                  lv_obj_remove_state(q_nface, LV_STATE_CHECKED);
    if (s_cfg.tap_wake) lv_obj_add_state(q_knock, LV_STATE_CHECKED);
    else                lv_obj_remove_state(q_knock, LV_STATE_CHECKED);
    lvl_refresh(&q_bri_ctl);
    lvl_refresh(&q_vol_ctl);
    lv_buttonmatrix_set_button_ctrl(q_face, s_cfg.clock_face <= FACE_BIG ? s_cfg.clock_face : 0,
                                    LV_BUTTONMATRIX_CTRL_CHECKED);
}

/* ======================================================================== */
/* timer / stopwatch page                                                   */
/* ======================================================================== */

static int64_t now_ms(void) { return esp_timer_get_time() / 1000; }

static void t_refresh_buttons(void)
{
    set_text_if(t_start_lbl, t_running ? LV_SYMBOL_PAUSE " Pause" : LV_SYMBOL_PLAY " Start");
    show(t_adj, !t_stopwatch);
}

static void t_mode_cb(lv_event_t *e)
{
    bool sw = lv_buttonmatrix_get_selected_button(t_mode) == 1;
    if (sw == t_stopwatch) return;
    t_stopwatch = sw;
    t_running = false;
    t_done = false;
    t_refresh_buttons();
}

static void t_adjust_cb(lv_event_t *e)
{
    int delta = (int)(intptr_t)lv_event_get_user_data(e);
    if (t_running) return;
    int secs = (t_left_ms > 0 ? t_left_ms / 1000 : s_cfg.timer_secs) + delta;
    if (secs < 60) secs = 60;
    if (secs > 99 * 60) secs = 99 * 60;
    s_cfg.timer_secs = (uint16_t)secs;
    t_left_ms = secs * 1000;
    t_done = false;
    q_changed();                                  /* remember the duration */
}

static void t_start_cb(lv_event_t *e)
{
    int64_t n = now_ms();
    if (t_stopwatch) {
        if (t_running) t_sw_acc_ms += n - t_sw_start_us;
        else           t_sw_start_us = n;
        t_running = !t_running;
    } else {
        if (t_running) {
            t_left_ms = (int32_t)(t_end_us - n);
            t_running = false;
        } else {
            if (t_left_ms <= 0) t_left_ms = s_cfg.timer_secs * 1000;
            t_end_us = n + t_left_ms;
            t_running = true;
            t_done = false;
        }
    }
    t_refresh_buttons();
}

static void t_reset_cb(lv_event_t *e)
{
    t_running = false;
    t_done = false;
    if (t_stopwatch) t_sw_acc_ms = 0;
    else             t_left_ms = s_cfg.timer_secs * 1000;
    t_refresh_buttons();
}

/* ---- kitchen timers: 4 named presets that run at the same time ---- */
static lv_obj_t *kt_btn[KT_COUNT], *kt_lbl[KT_COUNT], *kt_ov, *kt_ov_lbl;
static int64_t kt_end[KT_COUNT];            /* 0 = idle */
static volatile int kt_req = -1;            /* toggle request from the dashboard */
static int kt_alert = -1;                   /* timer whose "ready" message is shown */
static int64_t kt_beep_at;

int ui_kt_left(int i)
{
    if (i < 0 || i >= KT_COUNT || !kt_end[i]) return -1;
    int64_t l = (kt_end[i] - esp_timer_get_time()) / 1000000;
    return l > 0 ? (int)l : 0;
}
void ui_kt_toggle(int i) { kt_req = i; }

/* soonest running countdown (timer page or kitchen timers), for the clock face */
static bool timer_summary(char *out, size_t sz)
{
    int best = -1, cnt = 0; const char *name = "Timer";
    if (t_running && !t_stopwatch) {
        int64_t l = (t_end_us - esp_timer_get_time()) / 1000000;
        best = l > 0 ? (int)l : 0; cnt++;
    }
    for (int i = 0; i < KT_COUNT; i++) {
        int l = ui_kt_left(i);
        if (l < 0) continue;
        cnt++;
        if (best < 0 || l < best) { best = l; name = s_cfg.kt_name[i][0] ? s_cfg.kt_name[i] : "Timer"; }
    }
    if (best < 0) return false;
    char t[16];
    if (best >= 3600) snprintf(t, sizeof(t), "%d:%02d:%02d", best / 3600, best / 60 % 60, best % 60);
    else              snprintf(t, sizeof(t), "%d:%02d", best / 60, best % 60);
    snprintf(out, sz, LV_SYMBOL_BELL " %.14s %s%s", name, t, cnt > 1 ? " +" : "");
    return true;
}

static void kt_ok_cb(lv_event_t *e);
static void kt_toggle(int i)
{
    if (kt_alert == i) { kt_ok_cb(NULL); return; }
    if (kt_end[i]) kt_end[i] = 0;                                   /* stop */
    else kt_end[i] = esp_timer_get_time() + (int64_t)s_cfg.kt_secs[i] * 1000000;
}
static void kt_btn_cb(lv_event_t *e) { kt_toggle((int)(intptr_t)lv_event_get_user_data(e)); }
static void kt_ok_cb(lv_event_t *e)
{
    if (kt_alert >= 0) kt_end[kt_alert] = 0;
    kt_alert = -1;
    lv_obj_add_flag(kt_ov, LV_OBJ_FLAG_HIDDEN);
    audio_abort();
}

static void update_kitchen_timers(void)
{
    int r = kt_req;
    if (r >= 0) { kt_req = -1; if (r < KT_COUNT) kt_toggle(r); }
    int64_t now = esp_timer_get_time();
    for (int i = 0; i < KT_COUNT; i++) {
        char b[40];
        int l = ui_kt_left(i);
        if (l < 0) snprintf(b, sizeof(b), "%s\n%d:%02d", s_cfg.kt_name[i], s_cfg.kt_secs[i] / 60, s_cfg.kt_secs[i] % 60);
        else       snprintf(b, sizeof(b), "%s\n" LV_SYMBOL_PLAY " %d:%02d", s_cfg.kt_name[i], l / 60, l % 60);
        set_text_if(kt_lbl[i], b);
        lv_obj_set_style_bg_color(kt_btn[i], lv_color_hex(l < 0 ? 0x262A33 : l == 0 ? 0x8C1C1C : 0x1F4E8C), 0);
        if (l == 0 && kt_alert < 0) {                               /* ready */
            kt_alert = i;
            kt_beep_at = 0;
            elog("Kitchen timer done: %s", s_cfg.kt_name[i]);
        }
    }
    if (kt_alert >= 0) {
        char b[48];
        snprintf(b, sizeof(b), LV_SYMBOL_BELL "\n%s is ready!", s_cfg.kt_name[kt_alert]);
        set_text_if(kt_ov_lbl, b);
        lv_obj_remove_flag(kt_ov, LV_OBJ_FLAG_HIDDEN);
        if (now > kt_beep_at && !alarm_is_ringing()) {               /* beeps every 15 s */
            audio_timer_done();
            kt_beep_at = now + 15LL * 1000000;
        }
        if (now - kt_end[kt_alert] > 180LL * 1000000) kt_ok_cb(NULL); /* gives up after 3 min */
        ui_note_activity();
    }
}

static void create_kitchen_timers(lv_obj_t *col)
{
    lv_obj_t *h = label(col, &lv_font_montserrat_14, COLOR_DIM);
    lv_label_set_text(h, LV_SYMBOL_LIST "  Kitchen timers");
    lv_obj_set_style_pad_top(h, 10, 0);
    lv_obj_t *grid = box(col, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_width(grid, LV_PCT(100));
    lv_obj_set_style_pad_gap(grid, 8, 0);
    lv_obj_set_style_pad_bottom(grid, 14, 0);
    lv_obj_set_flex_align(grid, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    for (int i = 0; i < KT_COUNT; i++) {
        kt_btn[i] = button(grid, "", kt_btn_cb, (void *)(intptr_t)i);
        lv_obj_set_size(kt_btn[i], 100, 52);
        kt_lbl[i] = lv_obj_get_child(kt_btn[i], 0);
        lv_obj_set_style_text_align(kt_lbl[i], LV_TEXT_ALIGN_CENTER, 0);
    }
    /* "Pasta is ready!" message */
    kt_ov = lv_obj_create(lv_layer_top());
    lv_obj_set_size(kt_ov, 200, 130);
    lv_obj_center(kt_ov);
    lv_obj_set_style_bg_color(kt_ov, lv_color_hex(0x181B22), 0);
    lv_obj_set_style_border_color(kt_ov, lv_color_hex(COLOR_WARN), 0);
    lv_obj_set_style_border_width(kt_ov, 2, 0);
    lv_obj_set_style_radius(kt_ov, 14, 0);
    lv_obj_remove_flag(kt_ov, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(kt_ov, LV_OBJ_FLAG_HIDDEN);
    kt_ov_lbl = label(kt_ov, &lv_font_montserrat_20, 0xFFFFFF);
    lv_obj_set_style_text_align(kt_ov_lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(kt_ov_lbl, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_t *ok = button(kt_ov, "OK", kt_ok_cb, NULL);
    lv_obj_set_size(ok, 90, 36);
    lv_obj_align(ok, LV_ALIGN_BOTTOM_MID, 0, 0);
}

static void create_timer_page(lv_obj_t *t)
{
    lv_obj_t *col = box(t, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_width(col, LV_PCT(100));
    lv_obj_set_flex_align(col, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(col, 5, 0);
    lv_obj_set_style_pad_hor(col, 12, 0);
    lv_obj_align(col, LV_ALIGN_TOP_MID, 0, 2);

    static const char *modes[] = { "Timer", "Stopwatch", "" };
    t_mode = lv_buttonmatrix_create(col);
    lv_buttonmatrix_set_map(t_mode, modes);
    lv_buttonmatrix_set_button_ctrl_all(t_mode, LV_BUTTONMATRIX_CTRL_CHECKABLE);
    lv_buttonmatrix_set_one_checked(t_mode, true);
    lv_buttonmatrix_set_button_ctrl(t_mode, 0, LV_BUTTONMATRIX_CTRL_CHECKED);
    lv_obj_set_size(t_mode, LV_PCT(100), 32);
    lv_obj_set_style_pad_all(t_mode, 3, 0);
    lv_obj_set_style_pad_gap(t_mode, 4, 0);
    lv_obj_set_style_bg_color(t_mode, lv_color_hex(0x181B22), 0);
    lv_obj_set_style_border_width(t_mode, 0, 0);
    lv_obj_set_style_bg_color(t_mode, lv_color_hex(0x262A33), LV_PART_ITEMS);
    lv_obj_set_style_bg_color(t_mode, lv_color_hex(COLOR_ACCENT), LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_set_style_text_color(t_mode, lv_color_white(), LV_PART_ITEMS);
    lv_obj_set_style_text_font(t_mode, &lv_font_montserrat_14, LV_PART_ITEMS);
    lv_obj_add_event_cb(t_mode, t_mode_cb, LV_EVENT_VALUE_CHANGED, NULL);

    t_time = label(col, &lv_font_montserrat_48, 0xFFFFFF);
    t_status = label(col, &lv_font_montserrat_14, COLOR_WARN);

    t_adj = box(col, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(t_adj, 8, 0);
    static const int adj[] = { -60, 60, 300 };
    static const char *adj_t[] = { "-1m", "+1m", "+5m" };
    for (int i = 0; i < 3; i++) {
        lv_obj_t *b = button(t_adj, adj_t[i], t_adjust_cb, (void *)(intptr_t)adj[i]);
        lv_obj_set_size(b, 66, 48);
        lv_obj_set_style_text_font(lv_obj_get_child(b, 0), &lv_font_montserrat_20, 0);
    }

    lv_obj_t *row = box(col, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(row, 10, 0);
    lv_obj_t *st = button(row, "", t_start_cb, NULL);
    lv_obj_set_size(st, 118, 48);
    lv_obj_set_style_text_font(lv_obj_get_child(st, 0), &lv_font_montserrat_20, 0);
    lv_obj_set_style_bg_color(st, lv_color_hex(0x1F6F43), 0);
    t_start_lbl = lv_obj_get_child(st, 0);
    lv_obj_t *rs = button(row, LV_SYMBOL_REFRESH " Reset", t_reset_cb, NULL);
    lv_obj_set_size(rs, 92, 48);
    lv_obj_set_style_text_font(lv_obj_get_child(rs, 0), &lv_font_montserrat_20, 0);

    create_kitchen_timers(col);

    t_left_ms = s_cfg.timer_secs * 1000;
    t_refresh_buttons();
}

static void update_timer(void)
{
    char buf[24];
    int64_t n = now_ms();
    int64_t ms;

    if (t_stopwatch) {
        ms = t_sw_acc_ms + (t_running ? n - t_sw_start_us : 0);
        int m = (int)(ms / 60000), s = (int)(ms / 1000 % 60), cs = (int)(ms / 100 % 10);
        if (m >= 60) snprintf(buf, sizeof(buf), "%d:%02d:%02d", m / 60, m % 60, s);
        else         snprintf(buf, sizeof(buf), "%02d:%02d.%d", m, s, cs);
        set_text_if(t_status, "");
    } else {
        if (t_running) {
            ms = t_end_us - n;
            if (ms <= 0) {                                   /* finished */
                ms = 0;
                t_running = false;
                t_left_ms = 0;
                t_done = true;
                t_refresh_buttons();
                audio_timer_done();
                s_screen_off = false;
                goto_page(PG_TIMER, true);
            }
        } else {
            ms = t_left_ms > 0 ? t_left_ms : (t_done ? 0 : s_cfg.timer_secs * 1000);
        }
        int secs = (int)((ms + 999) / 1000);
        snprintf(buf, sizeof(buf), "%02d:%02d", secs / 60, secs % 60);
        set_text_if(t_status, t_done ? "Time's up!" : "");
    }
    lv_obj_set_style_text_color(t_time, lv_color_hex(t_done ? COLOR_RED : 0xFFFFFF), 0);
    set_text_if(t_time, buf);
}

/* ======================================================================== */
/* network / device page                                                    */
/* ======================================================================== */

static void create_net_page(lv_obj_t *t)
{
    static const char *keys[NI_COUNT] = { "Wi-Fi", "Signal", "IP", "Web", "Time", "Battery", "microSD", "Uptime" };
    lv_obj_t *col = box(t, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_width(col, LV_PCT(100));
    lv_obj_set_style_pad_row(col, 5, 0);
    lv_obj_set_style_pad_hor(col, 14, 0);
    lv_obj_align(col, LV_ALIGN_TOP_MID, 0, 4);

    lv_obj_t *title = label(col, &lv_font_montserrat_20, 0xFFFFFF);
    lv_label_set_text(title, LV_SYMBOL_WIFI "  Network");

    for (int i = 0; i < NI_COUNT; i++) {
        lv_obj_t *row = box(col, LV_FLEX_FLOW_ROW);
        lv_obj_set_width(row, LV_PCT(100));
        lv_obj_t *k = label(row, &lv_font_montserrat_14, COLOR_DIM);
        lv_obj_set_width(k, 66);
        lv_label_set_text(k, keys[i]);
        n_val[i] = label(row, &lv_font_montserrat_14, 0xE8E8E8);
        lv_obj_set_flex_grow(n_val[i], 1);
        lv_obj_set_height(n_val[i], 17);               /* single line ... */
        lv_label_set_long_mode(n_val[i], LV_LABEL_LONG_DOT);   /* ... cut with "..." */
    }
}

static void update_net_page(void)
{
    net_status_t ns;
    net_get_status(&ns);
    char buf[64];

    if (ns.sta_connected) {
        set_text_if(n_val[NI_SSID], ns.ssid);
        snprintf(buf, sizeof(buf), "%d dBm (%s)", ns.rssi, rssi_text(ns.rssi));
        set_text_if(n_val[NI_SIGNAL], buf);
        set_text_if(n_val[NI_IP], ns.sta_ip);
        snprintf(buf, sizeof(buf), "%s.local", ns.hostname);
        set_text_if(n_val[NI_ADDR], buf);
    } else if (ns.ap_active) {
        snprintf(buf, sizeof(buf), "Setup: %s", ns.ap_ssid);
        set_text_if(n_val[NI_SSID], buf);
        set_text_if(n_val[NI_SIGNAL], "pass: " SETUP_AP_PASS);
        set_text_if(n_val[NI_IP], "192.168.4.1");
        set_text_if(n_val[NI_ADDR], "http://192.168.4.1");
    } else {
        set_text_if(n_val[NI_SSID], ns.ssid[0] ? ns.ssid : "-");
        set_text_if(n_val[NI_SIGNAL], "not connected");
        set_text_if(n_val[NI_IP], "-");
        set_text_if(n_val[NI_ADDR], "-");
    }

    if (ns.time_synced) {
        struct tm tm;
        time_t ls = ns.last_sync;
        localtime_r(&ls, &tm);
        strftime(buf, sizeof(buf), "synced %H:%M", &tm);
    } else {
        snprintf(buf, sizeof(buf), "waiting for NTP");
    }
    set_text_if(n_val[NI_SYNC], buf);

    battery_t b;
    power_get(&b);
    char eta[32];
    power_eta_text(&b, eta, sizeof(eta));
    if (eta[0]) snprintf(buf, sizeof(buf), "%d%%  %s", b.percent, eta);
    else snprintf(buf, sizeof(buf), "%d%%  %.2f V%s", b.percent, b.voltage,
                  b.charging ? "  charging" : (b.on_battery ? "" : "  USB"));
    set_text_if(n_val[NI_BATT], buf);

    char chime[64];
    if (storage_mounted())
        snprintf(buf, sizeof(buf), "%.1f GB%s%s", storage_size_mb() / 1024.0f,
                 storage_find_sound(SD_MOUNT "/chime", chime, sizeof(chime)) ? ", " : "",
                 chime[0] ? chime + sizeof(SD_MOUNT) : "");
    else
        snprintf(buf, sizeof(buf), "no card");
    set_text_if(n_val[NI_SD], buf);

    uint32_t up = (uint32_t)(esp_timer_get_time() / 1000000);
    snprintf(buf, sizeof(buf), "%lud %luh  RAM %u/%uK", (unsigned long)(up / 86400),
             (unsigned long)(up % 86400 / 3600), (unsigned)(health_int_free() / 1024),
             (unsigned)(health_int_min() / 1024));
    set_text_if(n_val[NI_FW], buf);
}

/* ======================================================================== */
/* sensors page                                                             */
/* ======================================================================== */

static lv_obj_t *se_orient, *se_bar[3], *se_axis_val[3], *se_temp, *se_snd_bar, *se_snd_val, *se_tap;
static lv_obj_t *se_bat, *se_chart;
static lv_chart_series_t *se_ser;

static lv_obj_t *se_heading(lv_obj_t *p, const char *t)
{
    lv_obj_t *l = label(p, &lv_font_montserrat_14, COLOR_ACCENT);
    lv_label_set_text(l, t);
    lv_obj_set_style_pad_top(l, 6, 0);
    return l;
}

static lv_obj_t *se_bar_row(lv_obj_t *p, const char *name, int min, int max, lv_obj_t **val)
{
    lv_obj_t *row = box(p, LV_FLEX_FLOW_ROW);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *k = label(row, &lv_font_montserrat_14, COLOR_DIM);
    lv_label_set_text(k, name);
    lv_obj_set_width(k, 22);
    lv_obj_t *b = lv_bar_create(row);
    lv_obj_set_size(b, 120, 10);
    lv_bar_set_range(b, min, max);
    if (min < 0) lv_bar_set_mode(b, LV_BAR_MODE_SYMMETRICAL);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x30343C), LV_PART_MAIN);
    lv_obj_set_style_bg_color(b, lv_color_hex(COLOR_ACCENT), LV_PART_INDICATOR);
    *val = label(row, &lv_font_montserrat_14, 0xE8E8E8);
    lv_obj_set_width(*val, 56);
    lv_obj_set_style_text_align(*val, LV_TEXT_ALIGN_RIGHT, 0);
    return b;
}

static void create_sensors_page(lv_obj_t *t)
{
    lv_obj_set_flex_flow(t, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(t, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_scroll_dir(t, LV_DIR_VER);
    lv_obj_set_style_pad_hor(t, 14, 0);
    lv_obj_set_style_pad_row(t, 4, 0);

    lv_obj_t *title = label(t, &lv_font_montserrat_20, 0xFFFFFF);
    lv_label_set_text(title, LV_SYMBOL_EYE_OPEN "  Sensors");
    lv_obj_set_style_pad_top(title, 4, 0);

    se_heading(t, "Motion");
    se_orient = label(t, &lv_font_montserrat_14, 0xE8E8E8);
    const char *ax[3] = { "X", "Y", "Z" };
    for (int i = 0; i < 3; i++) se_bar[i] = se_bar_row(t, ax[i], -100, 100, &se_axis_val[i]);
    se_temp = label(t, &lv_font_montserrat_14, 0xE8E8E8);

    se_heading(t, "Sound");
    se_snd_bar = se_bar_row(t, LV_SYMBOL_AUDIO, -80, 0, &se_snd_val);
    se_tap = label(t, &lv_font_montserrat_14, COLOR_DIM);

    se_heading(t, "Battery (last hour)");
    se_bat = label(t, &lv_font_montserrat_14, 0xE8E8E8);
    se_chart = lv_chart_create(t);
    lv_obj_set_size(se_chart, LV_PCT(100), 90);
    lv_chart_set_type(se_chart, LV_CHART_TYPE_LINE);
    lv_chart_set_point_count(se_chart, BAT_HIST);
    lv_chart_set_axis_range(se_chart, LV_CHART_AXIS_PRIMARY_Y, 330, 425);   /* 3.30 .. 4.25 V */
    lv_chart_set_div_line_count(se_chart, 4, 0);
    lv_obj_set_style_bg_color(se_chart, lv_color_hex(0x14171D), 0);
    lv_obj_set_style_border_width(se_chart, 0, 0);
    lv_obj_set_style_line_color(se_chart, lv_color_hex(0x262A33), LV_PART_MAIN);
    lv_obj_set_style_size(se_chart, 0, 0, LV_PART_INDICATOR);              /* no dots */
    lv_obj_set_style_margin_bottom(se_chart, 18, 0);
    se_ser = lv_chart_add_series(se_chart, lv_color_hex(COLOR_OK), LV_CHART_AXIS_PRIMARY_Y);
    lv_chart_set_all_values(se_chart, se_ser, LV_CHART_POINT_NONE);
}

static void update_sensors_page(void)
{
    char buf[64];
    if (imu_present()) {
        float x, y, z, ang;
        bool flat;
        imu_get_accel(&x, &y, &z);
        imu_get_angle(&ang, &flat);
        const char *pose = imu_face_down() ? "face down" : (flat ? "lying flat" : "upright");
        snprintf(buf, sizeof(buf), "%s, rotated %d\xC2\xB0", pose,
                 (int)lv_display_get_rotation(lv_display_get_default()) * 90);
        set_text_if(se_orient, buf);
        float v[3] = { x, y, z };
        for (int i = 0; i < 3; i++) {
            lv_bar_set_value(se_bar[i], rround(v[i] * 100), LV_ANIM_OFF);
            snprintf(buf, sizeof(buf), "%+.2fg", v[i]);
            set_text_if(se_axis_val[i], buf);
        }
        snprintf(buf, sizeof(buf), "Chip temperature  %.1f\xC2\xB0" "C", imu_get_temp());
        set_text_if(se_temp, buf);
    } else {
        set_text_if(se_orient, "Motion sensor not found");
    }

    if (mic_ok()) {
        float db = mic_level_dbfs();
        lv_bar_set_value(se_snd_bar, rround(db < -80 ? -80 : db), LV_ANIM_OFF);
        snprintf(buf, sizeof(buf), "%d dB", rround(db));
        set_text_if(se_snd_val, buf);
    } else {
        set_text_if(se_snd_val, "n/a");
    }
    if (s_last_tap_us) {
        int ago = (int)((esp_timer_get_time() - s_last_tap_us) / 1000000);
        snprintf(buf, sizeof(buf), "Last noise / movement: %ds ago", ago);
    } else {
        snprintf(buf, sizeof(buf), s_cfg.tap_wake ? "Clap or move the clock to test" : "Wake on noise is off");
    }
    set_text_if(se_tap, buf);

    battery_t b;
    power_get(&b);
    char eta[32];
    power_eta_text(&b, eta, sizeof(eta));
    snprintf(buf, sizeof(buf), "%.2f V  %d%%  %s", b.voltage, b.percent,
             eta[0] ? eta : b.charging ? "charging" : (b.on_battery ? "on battery" : "USB"));
    set_text_if(se_bat, buf);
    EXT_RAM_BSS_ATTR static float h[BAT_HIST];
    static int64_t last_chart;
    int64_t now_us = esp_timer_get_time();
    if (last_chart && now_us - last_chart < 10LL * 1000 * 1000) return;   /* graph: every 10 s */
    last_chart = now_us;
    int n = power_history(h, BAT_HIST);
    for (int i = 0; i < BAT_HIST; i++) {
        int idx = i - (BAT_HIST - n);                 /* newest on the right */
        lv_chart_set_series_value_by_id(se_chart, se_ser, i, idx >= 0 ? rround(h[idx] * 100) : LV_CHART_POINT_NONE);
    }
    lv_chart_refresh(se_chart);
}

/* ======================================================================== */
/* rotation, brightness, settings                                           */
/* ======================================================================== */

static void update_rotation(void)
{
    int want;
    if (s_cfg.rot_mode == ROT_AUTO) {
        want = imu_auto_rotation();
        if (want < 0) return;                 /* flat / unknown: keep current */
    } else {
        want = s_cfg.rot_mode <= ROT_FIXED_270 ? s_cfg.rot_mode : 0;
    }
    lv_display_t *d = lv_display_get_default();
    if ((int)lv_display_get_rotation(d) != want) {
        lv_display_set_rotation(d, (lv_display_rotation_t)want);
        s_last_sec = -1;
    }
}

static bool is_night(const struct tm *tm, bool valid)
{
    if (!valid || !s_cfg.night_en) return false;
    if (s_cfg.night_sun) {
        weather_t w;
        weather_get(&w);
        if (w.valid && w.sunrise_min >= 0 && w.sunset_min >= 0) {
            int m = tm->tm_hour * 60 + tm->tm_min;
            return m < w.sunrise_min || m >= w.sunset_min;
        }
    }
    return hour_in_range(tm->tm_hour, s_cfg.night_from, s_cfg.night_to);
}

static void update_brightness(const struct tm *tm, bool valid)
{
    uint8_t target;
    bool face_down = s_cfg.facedown_off && imu_face_down();

    bool night = is_night(tm, valid);
    if (night != s_night_active) {
        s_night_active = night;
        apply_face();
    }

    float sun = valid ? sunrise_progress(time(NULL)) : -1;
    if (face_down) sun = -1;
    update_sunrise(sun, tm);

    if (sun >= 0) {
        target = (uint8_t)(3 + sun * 97);           /* 3 % -> 100 % */
        s_screen_off = false;
    } else if (alarm_is_ringing() || t_done || kt_alert >= 0) {
        target = s_cfg.brightness < 40 ? 40 : s_cfg.brightness;   /* always visible */
        s_screen_off = false;
    } else if (face_down) {
        target = 0;
    } else if (s_screen_off) {
        target = esp_timer_get_time() < s_wake_until ? (is_night(tm, valid) ? 15 : s_cfg.brightness) : 0;
    } else {
        target = is_night(tm, valid) ? s_cfg.night_bri : s_cfg.brightness;
        battery_t b;
        power_get(&b);
        if (s_cfg.bat_dim && b.on_battery && target) {
            target = target * BAT_DIM_PCT / 100;            /* scales, so adjusting still works */
            if (target < 3) target = 3;
        }
        if (target == 0 && esp_timer_get_time() < s_wake_until) target = 15;   /* night brightness 0 */

        /* screen timeout on battery */
        int64_t now = esp_timer_get_time();
        if (b.on_battery && s_cfg.scr_timeout && target && now > s_wake_until &&
            now - s_activity_us > (int64_t)s_cfg.scr_timeout * 60 * 1000000LL) {
            target = 0;
            s_timed_out = true;
        } else {
            s_timed_out = false;
        }
    }
    if (s_hold_ms && target < 30) target = 30;          /* PWR hold hint must be readable */
    if (target != display_get_brightness()) display_set_brightness(target);
    if (s_wake_catch) {
        bool dark = target == 0;
        if (dark != !lv_obj_has_flag(s_wake_catch, LV_OBJ_FLAG_HIDDEN)) {
            if (dark) lv_obj_remove_flag(s_wake_catch, LV_OBJ_FLAG_HIDDEN);
            else      lv_obj_add_flag(s_wake_catch, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

static int effective_face(void)
{
    return (s_night_active && s_cfg.night_face) ? FACE_BIG : s_cfg.clock_face;
}

/* face visibility + colours (normal, or dim red when the night face is active) */
static void apply_face(void)
{
    bool red = s_night_active && s_cfg.night_face;
    int face = effective_face();
    show(f_digital, face == FACE_DIGITAL);
    show(f_analog, face == FACE_ANALOG);
    show(f_big, face == FACE_BIG);

    bool guess = clocksave_state() == TIME_ESTIMATE;      /* time after a power-off: amber until synced */
    lv_color_t col = red ? lv_color_hex(0xD01818) : (guess ? lv_color_hex(COLOR_WARN) : lv_color_hex(s_cfg.color));
    lv_obj_set_style_text_color(c_time, col, 0);
    lv_obj_set_style_text_color(c_sec, col, 0);
    lv_obj_set_style_text_color(b_hh, col, 0);
    lv_obj_set_style_text_color(b_mm, lv_color_mix(col, lv_color_black(), 190), 0);
    lv_obj_set_style_text_color(b_date, red ? lv_color_hex(0x701010) : lv_color_hex(COLOR_DIM), 0);
    lv_obj_set_style_line_color(a_hand[0], col, 0);
    lv_obj_set_style_line_color(a_hand[1], col, 0);

    /* keep the bar and page dots from glowing at night */
    lv_obj_set_style_opa(s_bar, red ? LV_OPA_40 : LV_OPA_COVER, 0);
    lv_obj_set_style_opa(s_dots_box, red ? LV_OPA_20 : LV_OPA_COVER, 0);
    lv_obj_set_style_opa(c_bottom, red ? LV_OPA_50 : LV_OPA_COVER, 0);
    s_last_sec = -1;
}

static void apply_settings(void)
{
    EXT_RAM_BSS_ATTR static clock_settings_t old;   /* static, in PSRAM: ~2.5 KB */
    old = s_cfg;
    bool keep_local = s_user_editing;
    uint8_t bri = s_cfg.brightness, vol = s_cfg.volume;
    settings_get(&s_cfg);
    if (q_click_btn) q_click_refresh();
    if (q_rot_btn) q_rot_refresh();
    if (keep_local) { s_cfg.brightness = bri; s_cfg.volume = vol; }

    apply_face();
    show(c_sec, s_cfg.show_sec);
    show(c_ampm, !s_cfg.h24);
    show(c_side, s_cfg.show_sec || !s_cfg.h24);
    show(c_date, s_cfg.show_date);
    show(c_weekday, s_cfg.show_date);
    show(a_date, s_cfg.show_date);

    /* status bar position: tiles get padding so content never sits under the bar */
    int pad_top = 0, pad_bot = 0;
    show(s_bar, s_cfg.status_pos != STATUS_HIDDEN);
    if (s_cfg.status_pos == STATUS_TOP) {
        lv_obj_align(s_bar, LV_ALIGN_TOP_MID, 0, 0);
        lv_obj_align(s_dots_box, LV_ALIGN_BOTTOM_MID, 0, -4);
        pad_top = BAR_H;
        pad_bot = 16;
    } else if (s_cfg.status_pos == STATUS_BOTTOM) {
        lv_obj_align(s_bar, LV_ALIGN_BOTTOM_MID, 0, 0);
        lv_obj_align(s_dots_box, LV_ALIGN_BOTTOM_MID, 0, -BAR_H - 2);
        pad_bot = BAR_H + 16;
    } else {
        lv_obj_align(s_dots_box, LV_ALIGN_BOTTOM_MID, 0, -4);
        pad_bot = 16;
    }
    for (int i = 0; i < PAGE_COUNT; i++) {
        lv_obj_set_style_pad_top(s_tiles[i], pad_top, 0);
        lv_obj_set_style_pad_bottom(s_tiles[i], pad_bot, 0);
    }

    if (!s_cal_ov || lv_obj_has_flag(s_cal_ov, LV_OBJ_FLAG_HIDDEN))   /* not while calibrating */
        display_touch_offset(s_cfg.touch_dx, s_cfg.touch_dy);
    static bool placed;
    if (!placed || memcmp(old.page_order, s_cfg.page_order, PAGE_MAX) || old.page_mask != s_cfg.page_mask) {
        placed = true;
        layout_pages();
    }

    if (!t_running && !t_done && !t_stopwatch) t_left_ms = s_cfg.timer_secs * 1000;
    sync_settings_widgets();

    if (old.temp_f != s_cfg.temp_f || old.wind_mph != s_cfg.wind_mph ||
        old.lat != s_cfg.lat || old.lon != s_cfg.lon || strcmp(old.city, s_cfg.city)) {
        weather_refresh();
    }
    s_wx_seq = UINT32_MAX;   /* redraw weather */
    s_last_sec = -1;         /* redraw clock */
}

/* ======================================================================== */
/* events + main tick                                                       */
/* ======================================================================== */


/* ======================================================================== */
/* radio page                                                               */
/* ======================================================================== */

static lv_obj_t *r_name, *r_status, *r_play_lbl, *r_sleep_bm, *r_sleep_lbl, *r_hint;
static int r_sel = -1;                      /* station shown (before Play) */
static const int r_sleep_min[4] = { 0, 15, 30, 60 };

static int r_next_station(int from, int dir)
{
    if (!dir && radio_usable(from)) return from;
    for (int k = 1; k <= RADIO_TOTAL; k++) {
        int i = ((from + (dir ? dir : 1) * k) % RADIO_TOTAL + RADIO_TOTAL) % RADIO_TOTAL;
        if (radio_usable(i)) return i;
    }
    return from;
}

static void update_radio_page(void)
{
    if (r_sel < 0 || !radio_usable(r_sel)) r_sel = radio_is_on() ? radio_station() : r_next_station(radio_station(), 0);
    if (radio_is_on()) r_sel = radio_station();
    set_text_if(r_name, radio_name(r_sel));
    bool web = false;
    for (int i = 0; i < RADIO_COUNT; i++) if (radio_usable(i)) web = true;
    show(r_hint, !web);

    const char *st = radio_status();
    if (!strcmp(st, "Playing") && radio_title()[0]) st = radio_title();   /* song title from the station */
    set_text_if(r_status, st);
    uint32_t col = (!strcmp(st, "Playing") || st == radio_title()) ? COLOR_OK :
                   (!strcmp(st, "Stopped") || !strcmp(st, "Connecting...")) ? COLOR_DIM : COLOR_WARN;
    lv_obj_set_style_text_color(r_status, lv_color_hex(col), 0);
    set_text_if(r_play_lbl, radio_is_on() ? LV_SYMBOL_STOP "  Stop" : LV_SYMBOL_PLAY "  Play");

    int left = radio_sleep_left();
    char b[32];
    if (left) snprintf(b, sizeof(b), "Sleep: off in %d min", left);
    else      snprintf(b, sizeof(b), "Sleep timer");
    set_text_if(r_sleep_lbl, b);
    if (!left && lv_buttonmatrix_get_selected_button(r_sleep_bm) != 0)
        lv_buttonmatrix_set_button_ctrl(r_sleep_bm, 0, LV_BUTTONMATRIX_CTRL_CHECKED);
    lvl_refresh(&r_vol_ctl);
}

static void r_play_cb(lv_event_t *e)
{
    if (radio_is_on()) radio_stop();
    else {
        radio_play(r_sel);
        int i = lv_buttonmatrix_get_selected_button(r_sleep_bm);
        if (i > 0 && i < 4) radio_set_sleep(r_sleep_min[i]);
    }
    update_radio_page();
}

static void r_step_cb(lv_event_t *e)
{
    int dir = (int)(intptr_t)lv_event_get_user_data(e);
    r_sel = r_next_station(r_sel < 0 ? 0 : r_sel, dir);
    if (radio_is_on()) radio_play(r_sel);        /* switch while playing */
    update_radio_page();
}

static void r_sleep_cb(lv_event_t *e)
{
    uint32_t i = lv_buttonmatrix_get_selected_button(r_sleep_bm);
    if (i < 4 && radio_is_on()) radio_set_sleep(r_sleep_min[i]);
    update_radio_page();
}

static void create_radio_page(lv_obj_t *t)
{
    lv_obj_t *col = box(t, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_width(col, 216);
    lv_obj_align(col, LV_ALIGN_TOP_MID, 0, 4);
    lv_obj_set_flex_align(col, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(col, 6, 0);

    lv_obj_t *head = label(col, &lv_font_montserrat_14, COLOR_DIM);
    lv_label_set_text(head, LV_SYMBOL_AUDIO "  Radio");

    lv_obj_t *row = box(col, LV_FLEX_FLOW_ROW);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *prev = button(row, LV_SYMBOL_LEFT, r_step_cb, (void *)(intptr_t)-1);
    lv_obj_set_size(prev, 40, 40);
    r_name = label(row, &lv_font_montserrat_20, 0xFFFFFF);
    lv_obj_set_width(r_name, 128);
    lv_obj_set_style_text_align(r_name, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(r_name, LV_LABEL_LONG_DOT);
    lv_obj_t *next = button(row, LV_SYMBOL_RIGHT, r_step_cb, (void *)(intptr_t)1);
    lv_obj_set_size(next, 40, 40);

    r_status = label(col, &lv_font_montserrat_14, COLOR_DIM);
    lv_obj_set_width(r_status, LV_PCT(100));
    lv_obj_set_style_text_align(r_status, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(r_status, LV_LABEL_LONG_DOT);

    lv_obj_t *play = button(col, "", r_play_cb, NULL);
    lv_obj_set_size(play, LV_PCT(100), 50);
    lv_obj_set_style_bg_color(play, lv_color_hex(0x1F4E8C), 0);
    r_play_lbl = lv_obj_get_child(play, 0);
    lv_obj_set_style_text_font(r_play_lbl, &lv_font_montserrat_20, 0);

    r_hint = label(col, &lv_font_montserrat_14, COLOR_WARN);
    lv_label_set_text(r_hint, "Add stations in the dashboard");

    lv_obj_t *vol = box(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_width(vol, LV_PCT(100));
    lv_obj_set_style_pad_top(vol, 6, 0);
    r_vol_ctl.is_radio = true;
    lvl_block(vol, "Volume", &r_vol_ctl, true);
    r_vol_ctl.is_radio = true;                    /* lvl_block resets is_vol only */

    r_sleep_lbl = label(col, &lv_font_montserrat_14, 0xFFFFFF);
    static const char *map[] = { "Off", "15", "30", "60", "" };
    r_sleep_bm = lv_buttonmatrix_create(col);
    lv_buttonmatrix_set_map(r_sleep_bm, map);
    lv_buttonmatrix_set_button_ctrl_all(r_sleep_bm, LV_BUTTONMATRIX_CTRL_CHECKABLE);
    lv_buttonmatrix_set_one_checked(r_sleep_bm, true);
    lv_buttonmatrix_set_button_ctrl(r_sleep_bm, 0, LV_BUTTONMATRIX_CTRL_CHECKED);
    lv_obj_set_size(r_sleep_bm, LV_PCT(100), 46);
    lv_obj_set_style_bg_opa(r_sleep_bm, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(r_sleep_bm, 0, 0);
    lv_obj_set_style_pad_all(r_sleep_bm, 0, 0);
    lv_obj_set_style_pad_gap(r_sleep_bm, 6, 0);
    lv_obj_set_style_bg_color(r_sleep_bm, lv_color_hex(0x262A33), LV_PART_ITEMS);
    lv_obj_set_style_bg_color(r_sleep_bm, lv_color_hex(COLOR_ACCENT), LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_set_style_text_color(r_sleep_bm, lv_color_white(), LV_PART_ITEMS);
    lv_obj_set_style_shadow_width(r_sleep_bm, 0, LV_PART_ITEMS);
    lv_obj_set_style_margin_bottom(r_sleep_bm, 8, 0);
    lv_obj_add_event_cb(r_sleep_bm, r_sleep_cb, LV_EVENT_VALUE_CHANGED, NULL);
}

/* ======================================================================== */
/* world & events page                                                      */
/* ======================================================================== */

static lv_obj_t *wc_row[WORLD_COUNT], *wc_name[WORLD_COUNT], *wc_time[WORLD_COUNT], *wc_diff[WORLD_COUNT];
static lv_obj_t *ev_row[EVENT_COUNT], *ev_name[EVENT_COUNT], *ev_left[EVENT_COUNT], *ev_none;

static lv_obj_t *two_col_row(lv_obj_t *parent, lv_obj_t **l1, lv_obj_t **l2, lv_obj_t **r,
                             const lv_font_t *rf, uint32_t rcol)
{
    lv_obj_t *row = box(parent, LV_FLEX_FLOW_ROW);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *left = box(row, LV_FLEX_FLOW_COLUMN);
    *l1 = label(left, &lv_font_montserrat_20, 0xFFFFFF);
    lv_obj_set_width(*l1, 120);
    lv_label_set_long_mode(*l1, LV_LABEL_LONG_DOT);
    *l2 = label(left, &lv_font_montserrat_14, COLOR_DIM);
    *r = label(row, rf, rcol);
    return row;
}

static lv_obj_t *mo_canvas, *mo_phase, *mo_next, *mo_sun;
#define MO_SZ 40
EXT_RAM_BSS_ATTR static uint8_t mo_buf[MO_SZ * MO_SZ * 2];

/* moon age in days (0 = new moon), from a known new moon (2000-01-06 18:14 UTC) */
static double moon_age(time_t t)
{
    const double P = 29.530588853;
    double a = fmod((double)(t - 947182440) / 86400.0, P);
    return a < 0 ? a + P : a;
}

static void draw_moon(double age)
{
    const double P = 29.530588853;
    double th = 2 * M_PI * age / P, k = cos(th);
    bool waxing = age < P / 2;
    float r = MO_SZ / 2.0f - 1;
    for (int y = 0; y < MO_SZ; y++) {
        for (int x = 0; x < MO_SZ; x++) {
            float dx = x + 0.5f - MO_SZ / 2.0f, dy = y + 0.5f - MO_SZ / 2.0f;
            if (dx * dx + dy * dy > r * r) { lv_canvas_set_px(mo_canvas, x, y, lv_color_black(), LV_OPA_COVER); continue; }
            float w = sqrtf(r * r - dy * dy), xt = (float)k * w;
            bool lit = waxing ? dx > xt : dx < -xt;
            lv_canvas_set_px(mo_canvas, x, y, lit ? lv_color_hex(0xEDE6C8) : lv_color_hex(0x2A2D35), LV_OPA_COVER);
        }
    }
    lv_obj_invalidate(mo_canvas);
}

static void update_sun_moon(bool valid)
{
    if (!valid) return;
    time_t now = time(NULL);
    const double P = 29.530588853;
    double age = moon_age(now);
    static int last_q = -1;
    int q = (int)(age * 4);                          /* redraw every ~6 h */
    if (q != last_q) { last_q = q; draw_moon(age); }
    static const char *names[8] = { "New moon", "Waxing crescent", "First quarter", "Waxing gibbous",
                                    "Full moon", "Waning gibbous", "Last quarter", "Waning crescent" };
    int idx = (int)((age / P) * 8 + 0.5) % 8;
    int illum = (int)((1 - cos(2 * M_PI * age / P)) / 2 * 100 + 0.5);
    char b[96];
    snprintf(b, sizeof(b), "%s\n%d %% lit", names[idx], illum);
    set_text_if(mo_phase, b);
    double to_full = fmod(P / 2 - age + P, P), to_new = P - age;
    int df = (int)(to_full + 0.5), dn = (int)(to_new + 0.5);
    if (df == 0 || (idx == 4)) snprintf(b, sizeof(b), "New moon in %d days", dn);
    else snprintf(b, sizeof(b), "Full moon in %d day%s", df, df == 1 ? "" : "s");
    set_text_if(mo_next, b);

    EXT_RAM_BSS_ATTR static weather_t w;
    weather_get(&w);
    if (w.valid && w.sunset_min > w.sunrise_min) {
        int len = w.sunset_min - w.sunrise_min;
        snprintf(b, sizeof(b), LV_SYMBOL_UP " %02d:%02d   " LV_SYMBOL_DOWN " %02d:%02d\nDay length %dh %02dm",
                 w.sunrise_min / 60, w.sunrise_min % 60, w.sunset_min / 60, w.sunset_min % 60, len / 60, len % 60);
        set_text_if(mo_sun, b);
    }
    show(mo_sun, w.valid && w.sunset_min > w.sunrise_min);
}

static void update_world_page(const struct tm *here, bool valid)
{
    update_sun_moon(valid);
    time_t now = time(NULL);
    long here_off = (long)(tm_to_epoch(here) - now);      /* seconds east of UTC, here */
    for (int i = 0; i < WORLD_COUNT; i++) {
        const world_clock_t *w = &s_cfg.world[i];
        bool on = w->name[0] && w->tz[0];
        show(wc_row[i], on);
        if (!on) continue;
        set_text_if(wc_name[i], w->name);
        if (!valid) { set_text_if(wc_time[i], "--:--"); set_text_if(wc_diff[i], ""); continue; }
        struct tm t;
        world_localtime(w->tz, now, &t);
        char b[32];
        int h = t.tm_hour;
        if (s_cfg.h24) snprintf(b, sizeof(b), "%02d:%02d", h, t.tm_min);
        else snprintf(b, sizeof(b), "%d:%02d%s", h % 12 ? h % 12 : 12, t.tm_min, h < 12 ? "a" : "p");
        set_text_if(wc_time[i], b);

        /* difference from here, and the day if it differs */
        long off = (long)(tm_to_epoch(&t) - now) - here_off;
        long a = labs(off);
        const char *day = t.tm_yday != here->tm_yday ? (off > 0 ? ", tomorrow" : ", yesterday") : "";
        if (off == 0)       snprintf(b, sizeof(b), "same time");
        else if (a % 3600)  snprintf(b, sizeof(b), "%c%ld:%02ld h%s", off < 0 ? '-' : '+', a / 3600, a % 3600 / 60, day);
        else                snprintf(b, sizeof(b), "%c%ld h%s", off < 0 ? '-' : '+', a / 3600, day);
        set_text_if(wc_diff[i], b);
    }

    int shown = 0;
    for (int i = 0; i < EVENT_COUNT; i++) {
        const event_cfg_t *e = &s_cfg.events[i];
        int d = valid ? event_days_left(e, here) : -1;
        show(ev_row[i], d >= 0);
        if (d < 0) continue;
        shown++;
        set_text_if(ev_name[i], e->name);
        char b[24];
        if (d == 0)      snprintf(b, sizeof(b), "today!");
        else if (d == 1) snprintf(b, sizeof(b), "tomorrow");
        else             snprintf(b, sizeof(b), "%d days", d);
        set_text_if(ev_left[i], b);
        lv_obj_set_style_text_color(ev_left[i], lv_color_hex(d <= 1 ? COLOR_OK : COLOR_ACCENT), 0);
        lv_obj_t *dl = lv_obj_get_child(lv_obj_get_child(ev_row[i], 0), 1);
        static const char *mn[12] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
        if (e->year) snprintf(b, sizeof(b), "%d %s %d", e->day, mn[e->month - 1], e->year);
        else         snprintf(b, sizeof(b), "%d %s, every year", e->day, mn[e->month - 1]);
        set_text_if(dl, b);
    }
    show(ev_none, shown == 0);
}

static void create_world_page(lv_obj_t *t)
{
    lv_obj_t *col = box(t, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_width(col, 212);
    lv_obj_align(col, LV_ALIGN_TOP_MID, 0, 4);
    lv_obj_set_style_pad_row(col, 6, 0);
    lv_obj_set_style_pad_bottom(col, 10, 0);

    lv_obj_t *h = label(col, &lv_font_montserrat_14, COLOR_DIM);
    lv_label_set_text(h, LV_SYMBOL_GPS "  World clock");
    for (int i = 0; i < WORLD_COUNT; i++)
        wc_row[i] = two_col_row(col, &wc_name[i], &wc_diff[i], &wc_time[i], &lv_font_montserrat_28, COLOR_ACCENT);

    h = label(col, &lv_font_montserrat_14, COLOR_DIM);
    lv_label_set_text(h, LV_SYMBOL_BELL "  Events");
    lv_obj_set_style_pad_top(h, 6, 0);
    for (int i = 0; i < EVENT_COUNT; i++) {
        lv_obj_t *d;
        ev_row[i] = two_col_row(col, &ev_name[i], &d, &ev_left[i], &lv_font_montserrat_20, COLOR_ACCENT);
        show(ev_row[i], false);
    }
    ev_none = label(col, &lv_font_montserrat_14, COLOR_DIM);
    lv_label_set_text(ev_none, "No events - add them\nin the dashboard");
    lv_obj_t *mh = label(col, &lv_font_montserrat_14, COLOR_DIM);
    lv_label_set_text(mh, LV_SYMBOL_EYE_OPEN "  Sun & moon");
    lv_obj_set_style_pad_top(mh, 6, 0);
    lv_obj_t *mrow = box(col, LV_FLEX_FLOW_ROW);
    lv_obj_set_width(mrow, LV_PCT(100));
    lv_obj_set_style_pad_column(mrow, 12, 0);
    lv_obj_set_flex_align(mrow, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    mo_canvas = lv_canvas_create(mrow);
    lv_canvas_set_buffer(mo_canvas, mo_buf, MO_SZ, MO_SZ, LV_COLOR_FORMAT_RGB565);
    lv_canvas_fill_bg(mo_canvas, lv_color_black(), LV_OPA_COVER);
    mo_phase = label(mrow, &lv_font_montserrat_14, 0xFFFFFF);
    mo_next = label(col, &lv_font_montserrat_14, COLOR_ACCENT);
    mo_sun = label(col, &lv_font_montserrat_14, COLOR_DIM);
    lv_obj_set_style_pad_bottom(mo_sun, 8, 0);
}

static void clock_clicked(lv_event_t *e) { ui_show_info(); }

static void tile_changed(lv_event_t *e)
{
    s_tut_ev[0]++;
    update_dots();
    s_last_sec = -1;
}

/* any touch wakes a screen that was switched off with PWR */
static void any_touch(lv_event_t *e) { ui_note_activity(); }

static void wake_catch_cb(lv_event_t *e)
{
    ui_note_activity();
    s_screen_off = false;
    s_timed_out = false;
    s_wake_until = esp_timer_get_time() + 10LL * 1000 * 1000;   /* lit even at night brightness 0 */
    lv_obj_add_flag(s_wake_catch, LV_OBJ_FLAG_HIDDEN);
    if (!alarm_is_ringing() && audio_is_announcing()) audio_abort();
}

static void any_press(lv_event_t *e)
{
    ui_note_activity();
    if (s_screen_off) s_screen_off = false;
    if (!alarm_is_ringing() && audio_is_announcing()) audio_abort();   /* a tap silences an announcement */
}

/* ---- "Updating" screen: covers everything and takes all touches while firmware installs ---- */
static lv_obj_t *s_upd_ov, *s_upd_title, *s_upd_bar, *s_upd_pct, *s_upd_note;
static int64_t s_upd_err_until;

static void create_upd_overlay(void)
{
    s_upd_ov = lv_obj_create(lv_layer_sys());          /* above the tutorial and every other overlay */
    lv_obj_remove_style_all(s_upd_ov);
    lv_obj_set_size(s_upd_ov, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_upd_ov, lv_color_hex(0x0F1115), 0);
    lv_obj_set_style_bg_opa(s_upd_ov, LV_OPA_COVER, 0);
    lv_obj_add_flag(s_upd_ov, LV_OBJ_FLAG_CLICKABLE);    /* swallows touches */
    lv_obj_remove_flag(s_upd_ov, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *ic = label(s_upd_ov, &lv_font_montserrat_48, COLOR_ACCENT);
    lv_label_set_text(ic, LV_SYMBOL_REFRESH);
    lv_obj_align(ic, LV_ALIGN_TOP_MID, 0, 28);
    s_upd_title = label(s_upd_ov, &lv_font_montserrat_20, 0xFFFFFF);
    lv_obj_align(s_upd_title, LV_ALIGN_TOP_MID, 0, 92);
    s_upd_bar = lv_bar_create(s_upd_ov);
    lv_obj_set_size(s_upd_bar, 190, 14);
    lv_obj_align(s_upd_bar, LV_ALIGN_TOP_MID, 0, 130);
    lv_obj_set_style_bg_color(s_upd_bar, lv_color_hex(0x262A33), 0);
    lv_obj_set_style_bg_color(s_upd_bar, lv_color_hex(COLOR_ACCENT), LV_PART_INDICATOR);
    s_upd_pct = label(s_upd_ov, &lv_font_montserrat_20, 0xFFFFFF);
    lv_obj_align(s_upd_pct, LV_ALIGN_TOP_MID, 0, 152);
    s_upd_note = label(s_upd_ov, &lv_font_montserrat_14, 0x8B92A0);
    lv_obj_set_width(s_upd_note, 210);
    lv_obj_set_style_text_align(s_upd_note, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(s_upd_note, LV_LABEL_LONG_WRAP);
    lv_obj_align(s_upd_note, LV_ALIGN_TOP_MID, 0, 186);
    lv_obj_add_flag(s_upd_ov, LV_OBJ_FLAG_HIDDEN);
}

/* true = the update screen is up: the rest of the tick is skipped, so the CPU goes to the update */
static bool upd_screen_poll(void)
{
    if (!s_upd_ov) return false;
    update_status_t u;
    update_get(&u);
    int64_t now = esp_timer_get_time();
    if (u.installing && !alarm_is_ringing()) {
        if (!s_upd_shown) {
            s_upd_shown = true;
            s_upd_err_until = 0;
            if (radio_is_on()) radio_stop();
            audio_abort();
            s_screen_off = false;
            lv_obj_set_style_text_color(s_upd_note, lv_color_hex(0x8B92A0), 0);
            lv_label_set_text(s_upd_note, "Don't unplug the clock.\nIt restarts by itself.");
            lv_obj_remove_flag(s_upd_ov, LV_OBJ_FLAG_HIDDEN);
        }
        if (u.latest[0]) lv_label_set_text_fmt(s_upd_title, "Updating to v%s", u.latest);
        else lv_label_set_text(s_upd_title, "Updating...");
        lv_bar_set_value(s_upd_bar, u.progress, LV_ANIM_OFF);
        lv_label_set_text_fmt(s_upd_pct, "%d %%", u.progress);
        uint8_t b = s_cfg.brightness < 30 ? 30 : s_cfg.brightness;
        if (display_get_brightness() != b) display_set_brightness(b);
        return true;
    }
    if (s_upd_shown) {                                   /* finished without a restart: it failed */
        s_upd_shown = false;
        if (u.err[0] && !alarm_is_ringing()) {
            lv_label_set_text(s_upd_title, "Update failed");
            lv_obj_set_style_text_color(s_upd_note, lv_color_hex(COLOR_WARN), 0);
            lv_label_set_text_fmt(s_upd_note, "%s\nThe clock keeps its current version.", u.err);
            s_upd_err_until = now + 5000000;
            return true;
        }
        lv_obj_add_flag(s_upd_ov, LV_OBJ_FLAG_HIDDEN);
    }
    if (s_upd_err_until) {
        if (now < s_upd_err_until && !alarm_is_ringing()) return true;
        s_upd_err_until = 0;
        lv_obj_add_flag(s_upd_ov, LV_OBJ_FLAG_HIDDEN);
    }
    return false;
}

static void tick_cb(lv_timer_t *t)
{
    if (upd_screen_poll()) return;
    vol_buttons_poll();
    if (q_rcal_msg_until && esp_timer_get_time() > q_rcal_msg_until) { q_rcal_msg_until = 0; q_rot_refresh(); }
    if (s_adv && alarm_is_ringing() && !lv_obj_has_flag(s_adv, LV_OBJ_FLAG_HIDDEN)) lv_obj_add_flag(s_adv, LV_OBJ_FLAG_HIDDEN);
    if (s_dirty) {
        s_dirty = false;
        apply_settings();
    }

    int req = s_page_req;
    if (req) {
        s_page_req -= req;
        if (s_screen_off || s_timed_out) {
            s_screen_off = false;              /* first press only wakes the screen */
            s_timed_out = false;
            ui_note_activity();
        } else {
            step_page(req);
        }
    }

    update_weather();
    static int air_div;
    if (current_page() == PG_WEATHER && ++air_div % 20 == 0) update_air();

    bool knock = mic_take_double_knock();
    bool tap = imu_take_double_tap();
    bool own_activity = esp_timer_get_time() - s_activity_us < 1500000;   /* button clicks / touches */
    bool dark = display_get_brightness() == 0;                           /* only a dark screen wakes */
    if ((knock || tap) && dark && !audio_is_playing() && !own_activity) {
        s_last_tap_us = esp_timer_get_time();
        if (s_cfg.tap_wake) s_wake_until = s_last_tap_us + 10LL * 1000 * 1000;
    }
    static int qs_div;
    if (current_page() == PG_SETTINGS && ++qs_div % 10 == 0) { lvl_refresh(&q_bri_ctl); lvl_refresh(&q_vol_ctl); q_skip_refresh(); q_upd_refresh(); }   /* battery note */
    static int sens_div;
    if (current_page() == PG_SENSORS && ++sens_div % 2 == 0) update_sensors_page();

    confirm_tick(&q_off);
    confirm_tick(&q_reset);
    update_hold_hint();
    update_kitchen_timers();
    if (alarm_is_ringing() && !lv_obj_has_flag(s_wifi_ov, LV_OBJ_FLAG_HIDDEN)) wifi_setup_close_cb(NULL);
    if (alarm_is_ringing() && !lv_obj_has_flag(s_cal_ov, LV_OBJ_FLAG_HIDDEN)) {
        lv_obj_add_flag(s_cal_ov, LV_OBJ_FLAG_HIDDEN);
        display_touch_offset(s_cfg.touch_dx, s_cfg.touch_dy);
    }
    int ps = s_pwr_short;
    if (ps) {
        s_pwr_short = 0;
        if (ps == 1 || s_screen_off || s_timed_out) {            /* dark: only wake */
            s_screen_off = false;
            s_timed_out = false;
            s_wake_until = esp_timer_get_time() + 10LL * 1000 * 1000;
        } else {
            if (!lv_obj_has_flag(s_wifi_ov, LV_OBJ_FLAG_HIDDEN)) wifi_setup_close_cb(NULL);
            if (!lv_obj_has_flag(s_cal_ov, LV_OBJ_FLAG_HIDDEN)) {     /* cancel: keep the old correction */
                lv_obj_add_flag(s_cal_ov, LV_OBJ_FLAG_HIDDEN);
                display_touch_offset(s_cfg.touch_dx, s_cfg.touch_dy);
            }
            goto_page(s_cfg.start_page, true);
            if (s_adv) lv_obj_add_flag(s_adv, LV_OBJ_FLAG_HIDDEN);
            s_tut_ev[1]++;
        }
    }
    tut_poll();
    {   /* first start without Wi-Fi: show the QR setup screen once */
        static bool auto_shown;
        net_status_t ns;
        net_get_status(&ns);
        if (!auto_shown && ns.ap_active && !s_cfg.ssid[0]) { auto_shown = true; wifi_setup_open(); }
    }

    if (q_restart_armed_until && esp_timer_get_time() > q_restart_armed_until) {
        q_restart_armed_until = 0;
        lv_label_set_text(q_restart_lbl, LV_SYMBOL_REFRESH "  Restart");
    }

    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    /* before the first sync (and with nothing remembered) the clock is at 1970 */
    bool valid = clocksave_state() != TIME_NONE || tm.tm_year + 1900 >= 2024;
    static time_state_t last_ts = TIME_NONE;
    if (clocksave_state() != last_ts) {           /* e.g. estimate -> synced: back to normal colour */
        last_ts = clocksave_state();
        apply_face();
    }

    update_brightness(&tm, valid);
    if (current_page() == PG_TIMER || t_running) update_timer();

    if (tm.tm_sec == s_last_sec) return;
    s_last_sec = tm.tm_sec;

    if (valid) s_next_alarm = alarm_next(now);
    update_rotation();
    update_alarm_overlay(&tm);
    update_status_bar(&tm, valid);
    update_clock(&tm, valid);
    if (current_page() == PG_NET) update_net_page();
    if (current_page() == PG_RADIO) update_radio_page();
    if (current_page() == PG_WORLD) update_world_page(&tm, valid);
}

void ui_init(void)
{
    settings_get(&s_cfg);

    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);

    s_tv = lv_tileview_create(scr);
    lv_obj_set_style_bg_color(s_tv, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_tv, LV_OPA_COVER, 0);
    lv_obj_set_scrollbar_mode(s_tv, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_event_cb(s_tv, tile_changed, LV_EVENT_VALUE_CHANGED, NULL);

    for (int i = 0; i < PAGE_COUNT; i++) {
        lv_dir_t dir = (lv_dir_t)((i > 0 ? LV_DIR_LEFT : 0) | (i < PAGE_COUNT - 1 ? LV_DIR_RIGHT : 0));
        s_tiles[i] = lv_tileview_add_tile(s_tv, i, 0, dir);
        lv_obj_set_scrollbar_mode(s_tiles[i], LV_SCROLLBAR_MODE_OFF);
    }
    /* pages that scroll vertically show a thin scroll bar on the right edge */
    const int scrolling[6] = { PG_SETTINGS, PG_WEATHER, PG_SENSORS, PG_WORLD, PG_RADIO, PG_TIMER };
    for (int i = 0; i < 6; i++) {
        lv_obj_t *t = s_tiles[scrolling[i]];
        lv_obj_set_scrollbar_mode(t, LV_SCROLLBAR_MODE_AUTO);
        lv_obj_set_style_width(t, 4, LV_PART_SCROLLBAR);
        lv_obj_set_style_radius(t, 2, LV_PART_SCROLLBAR);
        lv_obj_set_style_bg_color(t, lv_color_hex(0x8A8A8A), LV_PART_SCROLLBAR);
        lv_obj_set_style_bg_opa(t, LV_OPA_70, LV_PART_SCROLLBAR);
        lv_obj_set_style_pad_right(t, 3, LV_PART_SCROLLBAR);
    }
    lv_obj_remove_flag(s_tiles[PG_CLOCK], LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(s_tiles[PG_NET], LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_tiles[PG_CLOCK], LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_tiles[PG_CLOCK], clock_clicked, LV_EVENT_SHORT_CLICKED, NULL);

    create_settings_page(s_tiles[PG_SETTINGS]);
    create_clock_page(s_tiles[PG_CLOCK]);
    create_weather_page(s_tiles[PG_WEATHER]);
    create_timer_page(s_tiles[PG_TIMER]);
    create_net_page(s_tiles[PG_NET]);
    create_sensors_page(s_tiles[PG_SENSORS]);
    create_radio_page(s_tiles[PG_RADIO]);
    create_world_page(s_tiles[PG_WORLD]);
    create_sunrise_overlay();     /* below the status bar and the alarm overlay */
    create_status_bar();
    create_alarm_overlay();

    lv_indev_t *indev = lv_indev_get_next(NULL);
    if (indev) {
        lv_indev_add_event_cb(indev, any_press, LV_EVENT_PRESSED, NULL);
        lv_indev_add_event_cb(indev, any_touch, LV_EVENT_PRESSING, NULL);
        lv_indev_add_event_cb(indev, any_touch, LV_EVENT_RELEASED, NULL);
    }

    apply_settings();                         /* also places the pages */
    s_dirty = false;
    goto_page(s_cfg.start_page, false);
    update_dots();
    create_wifi_overlay();
    create_cal_overlay();
    create_tut_overlay();
    create_upd_overlay();
    create_hold_hint();

    /* created last so it sits above everything on the top layer */
    s_wake_catch = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_wake_catch);
    lv_obj_set_size(s_wake_catch, LV_PCT(100), LV_PCT(100));
    lv_obj_add_flag(s_wake_catch, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(s_wake_catch, wake_catch_cb, LV_EVENT_PRESSED, NULL);
    ui_note_activity();

    lv_timer_create(tick_cb, 100, NULL);
    tick_cb(NULL);
}
