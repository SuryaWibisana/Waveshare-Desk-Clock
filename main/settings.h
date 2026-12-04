#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef enum {
    DATE_FMT_YMD = 0,   /* 2026.11.29 */
    DATE_FMT_DMY = 1,   /* 29.11.2026 */
    DATE_FMT_MDY = 2,   /* 11/29/2026 */
} date_fmt_t;

#define ALARM_COUNT 4
#define RADIO_COUNT 4
#define WORLD_COUNT 3
#define EVENT_COUNT 6
#define KT_COUNT    4          /* kitchen timers */
#define PAGE_MAX    8

typedef struct { char name[24]; char url[128]; } radio_station_t;
typedef struct { char name[20]; char tz[48]; } world_clock_t;
typedef struct { char name[24]; uint8_t month, day; uint16_t year; } event_cfg_t;   /* year 0 = every year */

/* page ids (order and visibility are configurable) */
typedef enum { PG_SETTINGS = 0, PG_CLOCK, PG_WEATHER, PG_TIMER, PG_NET, PG_SENSORS, PG_RADIO, PG_WORLD,
               PAGE_IDS } page_id_t;

typedef struct {
    bool     en;
    uint8_t  hour, min;
    uint8_t  days;              /* bit0 = Sunday ... bit6 = Saturday, 0 = once */
    uint8_t  sound;             /* 0 = chime + voice, 1 = alarm.wav from microSD */
} alarm_cfg_t;

typedef struct {
    /* Network */
    char     ssid[33];
    char     pass[65];
    char     hostname[32];      /* mDNS name -> http://<hostname>.local */

    /* Time */
    char     tz_name[48];       /* e.g. "Europe/Budapest" (display only) */
    char     tz[64];            /* POSIX TZ string, e.g. "CET-1CEST,M3.5.0,M10.5.0/3" */
    char     ntp[64];           /* NTP server */
    bool     h24;
    bool     show_sec;
    bool     show_date;
    uint8_t  date_fmt;          /* date_fmt_t */

    /* Display */
    uint8_t  brightness;        /* 1..100 % */
    uint32_t color;             /* 0xRRGGBB colour of the time digits */
    bool     night_en;
    uint8_t  night_from;        /* hour 0..23 */
    uint8_t  night_to;          /* hour 0..23 */
    uint8_t  night_bri;         /* 0..100 %, 0 = backlight off */

    /* ---- v2 fields (appended: older saved settings still load) ---- */

    /* Status bar / navigation */
    uint8_t  status_pos;        /* status_pos_t */
    bool     swap_btns;         /* swap MINUS/PLUS page direction */

    /* Time announcements */
    uint8_t  ann_interval;      /* minutes: 0 = off, 5,10,15,30,60; 45 = at :45 past each hour */
    uint8_t  ann_style;         /* ann_style_t */
    uint8_t  volume;            /* 0..100 */
    uint8_t  quiet_mode;        /* quiet_mode_t */
    uint8_t  quiet_from;        /* hour */
    uint8_t  quiet_to;          /* hour */

    /* Weather */
    char     city[48];
    float    lat;
    float    lon;
    bool     temp_f;            /* Fahrenheit */
    bool     wind_mph;

    /* ---- v3 fields ---- */
    uint8_t  rot_mode;          /* rot_mode_t */
    bool     rot_reverse;       /* auto-rotate turns the wrong way -> flip */
    int16_t  rot_ref;           /* gravity angle (deg) recorded when upright */
    bool     sd_chime;          /* play /sdcard/chime.wav instead of built-in chime */

    /* ---- v4 fields ---- */
    bool     ann_mute;          /* announcements muted (keeps interval) */
    uint8_t  clock_face;        /* face_t */
    bool     night_sun;         /* night mode from sunset to sunrise (weather data) */
    bool     facedown_off;      /* screen off while lying face down */
    bool     facedown_inv;      /* sensor mounted the other way round */
    bool     bat_dim;           /* limit brightness when running on battery */
    uint16_t timer_secs;        /* last used countdown duration */
    alarm_cfg_t alarms[ALARM_COUNT];

    /* ---- v5 fields ---- */
    bool     night_face;        /* dim red big-digit face during night mode */
    uint8_t  sunrise_min;       /* wake-up light: minutes before an alarm, 0 = off */
    bool     auth_en;           /* dashboard password required */
    char     auth_pass[33];     /* user name is "admin" */
    char     alarm_file[ALARM_COUNT][40];  /* sound file per alarm (relative to the card), "" = alarm.mp3/.wav */

    /* ---- v6 fields ---- */
    bool     tap_wake;          /* double knock/tap wakes a dark screen for 10 s */
    uint8_t  tap_sens;          /* 0 low, 1 medium, 2 high */

    /* ---- v7 fields ---- */
    uint8_t  gentle_mask;       /* bit i: alarm i fades in over 30 s */
    uint8_t  speak_weather;     /* 0 off, 1 after announcements, 2 after alarms, 3 both */
    uint8_t  scr_timeout;       /* minutes without touch on battery before the screen turns off, 0 = never */
    radio_station_t stations[RADIO_COUNT];
    uint8_t  radio_last;        /* last played station */
    world_clock_t world[WORLD_COUNT];
    event_cfg_t events[EVENT_COUNT];
    bool     warn_en;           /* weather warnings */
    int8_t   warn_frost;        /* deg C: warn if the minimum is at or below */
    uint8_t  warn_wind;         /* km/h gusts */
    uint8_t  warn_rain;         /* mm per day */
    uint8_t  warn_heat;         /* deg C maximum */
    uint8_t  page_order[PAGE_MAX];
    uint8_t  page_mask;         /* bit per page id: shown */
    uint8_t  start_page;        /* page id shown after power-on */
    uint8_t  radio_vol;         /* radio volume 0..100 */

    /* ---- v8 fields ---- */
    uint8_t  v8_mark;           /* V8_MARK when the fields below were saved (old blobs may hold padding here) */
    uint8_t  ticker_mask;       /* clock page bottom line: bit0 rain, bit1 warnings, bit2 radio, bit3 events */
    uint8_t  event_days;        /* show the next event when it is this many days away or less, 0 = always */
    int8_t   touch_dx, touch_dy;  /* touch calibration offset (panel pixels, unrotated) */
    uint8_t  skip_mask;         /* alarms whose next ring is skipped once */
    uint8_t  holiday_mask;      /* alarms that don't ring on Hungarian public holidays */
    bool     shake_stop;        /* a ringing alarm stops only when the clock is shaken */
    char     kt_name[KT_COUNT][16];   /* kitchen timers */
    uint16_t kt_secs[KT_COUNT];
    char     voice[40];         /* voice pack on the card (voices/<name>.pcm), "" = built-in */
    bool     briefing;          /* "Good morning..." after an alarm is stopped */
    uint8_t  brief_mark;        /* BRIEF_MARK once briefing has its default */
    bool     smooth_sec;        /* analog face: second hand sweeps instead of ticking */
    bool     sec_ring;          /* digital faces: a ring around the edge that fills with the seconds */
    uint8_t  sec_mark;          /* 0xC1 once the two above have their defaults */
    bool     tap_click;         /* short click sound on button taps */
    uint8_t  click_mark;        /* 0xC2 once tap_click has its default */
    bool     tut_seen;          /* the on-screen tutorial was finished or skipped */
    uint8_t  tut_mark;          /* 0xC3: set after v1.14 so the tutorial shows once */
} clock_settings_t;

typedef enum { FACE_DIGITAL = 0, FACE_ANALOG = 1, FACE_BIG = 2 } face_t;
typedef enum { ROT_FIXED_0 = 0, ROT_FIXED_90, ROT_FIXED_180, ROT_FIXED_270, ROT_AUTO } rot_mode_t;

typedef enum { STATUS_HIDDEN = 0, STATUS_TOP = 1, STATUS_BOTTOM = 2 } status_pos_t;
typedef enum { ANN_VOICE = 0, ANN_CHIME = 1, ANN_CHIME_VOICE = 2 } ann_style_t;
typedef enum { QUIET_NONE = 0, QUIET_NIGHT = 1, QUIET_CUSTOM = 2 } quiet_mode_t;

/* true if `hour` lies in [from, to) – handles ranges across midnight */
static inline bool hour_in_range(int hour, int from, int to)
{
    if (from == to) return false;
    if (from < to) return hour >= from && hour < to;
    return hour >= from || hour < to;
}

/* Read-only view of the live settings, no copy and no lock. Use it for single
   scalar fields in tasks with small stacks (a value may be one save behind). */
const clock_settings_t *settings_ro(void);

/* Load from NVS (or defaults). Call once after nvs_flash_init(). */
void settings_init(void);

/* Thread-safe copy of the current settings. */
void settings_get(clock_settings_t *out);

/* Replace the settings, persist to NVS. */
void settings_set(const clock_settings_t *in);

/* Fill with factory defaults. */
void settings_defaults(clock_settings_t *out);

/* Erase stored settings (factory reset). */
void settings_reset(void);
