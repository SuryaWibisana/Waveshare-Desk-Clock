/* Emulator sound. Builds the same word sequences as main/audio.c
   (say_time / say_weather / announce / alarm cycle) and hands them to the page,
   which plays the real voice clips (voice.pcm) and the chime with Web Audio.
   Keep in step with main/audio.c when the speech changes. */
#include <string.h>
#include <time.h>
#include <math.h>
#include "emu_sound.h"
#include "settings.h"
#include "weather.h"
#include "voice_clips.h"

extern clock_settings_t g_cfg;
extern bool g_ringing;
extern int g_rvol;
extern int g_rstation;

#define GAP_MS 70
#define MAXSEQ 128
static int seq[MAXSEQ * 2];            /* pairs: (offset, length) = clip, (-1, ms) = silence, (-2, 0) = chime */
static int n;

static void clip(int c)  { if (n < MAXSEQ * 2 - 4) { seq[n++] = voice_clip_tab[c].off; seq[n++] = voice_clip_tab[c].len; seq[n++] = -1; seq[n++] = GAP_MS; } }
static void sil(int ms)  { if (n < MAXSEQ * 2 - 2) { seq[n++] = -1; seq[n++] = ms; } }
static void chime(void)  { if (n < MAXSEQ * 2 - 2) { seq[n++] = -2; seq[n++] = 0; } }

static void say_number(int x)
{
    if (x <= 23) { clip(CLIP_N0 + x); return; }
    switch (x) {
    case 25: clip(CLIP_N25); return; case 30: clip(CLIP_N30); return; case 35: clip(CLIP_N35); return;
    case 40: clip(CLIP_N40); return; case 45: clip(CLIP_N45); return; case 50: clip(CLIP_N50); return;
    case 55: clip(CLIP_N55); return;
    }
    say_number(x / 10 * 10);
    if (x % 10) clip(CLIP_N0 + x % 10);
}
static void say_minutes(int m, bool h24)
{
    if (m == 0) clip(h24 ? CLIP_HUNDRED : CLIP_OCLOCK);
    else if (m < 10) { clip(CLIP_OH); clip(CLIP_N0 + m); }
    else say_number(m);
}
static void say_time(const struct tm *tm, bool h24)
{
    clip(CLIP_IT_IS);
    if (h24) { say_number(tm->tm_hour); say_minutes(tm->tm_min, true); }
    else {
        int h = tm->tm_hour % 12;
        say_number(h ? h : 12);
        say_minutes(tm->tm_min, false);
        clip(tm->tm_hour < 12 ? CLIP_AM : CLIP_PM);
    }
}
static void say_weather(void)
{
    weather_t w;
    weather_get(&w);
    if (!w.valid) return;
    sil(250);
    int t = (int)lroundf(w.temp);
    if (t < 0) { clip(CLIP_W_MINUS); t = -t; }
    if (t > 59) t = 59;
    say_number(t);
    clip(CLIP_W_DEGREES);
    sil(120);
    int c = w.code, cond;
    if (c <= 1) cond = CLIP_W_CLEAR; else if (c == 2) cond = CLIP_W_PARTLY; else if (c == 3) cond = CLIP_W_CLOUDY;
    else if (c == 45 || c == 48) cond = CLIP_W_FOG; else if (c >= 51 && c <= 55) cond = CLIP_W_DRIZZLE;
    else if (c == 56 || c == 57 || c == 66 || c == 67) cond = CLIP_W_FREEZING;
    else if (c == 65 || c == 82) cond = CLIP_W_HEAVY_RAIN; else if (c >= 61 && c <= 63) cond = CLIP_W_RAIN;
    else if (c >= 71 && c <= 77) cond = CLIP_W_SNOW; else if (c == 80 || c == 81 || c == 85 || c == 86) cond = CLIP_W_SHOWERS;
    else if (c >= 95) cond = CLIP_W_STORM; else cond = CLIP_W_CLOUDY;
    clip(cond);
    if (!w.rain_now && w.rain_in_min > 0 && cond != CLIP_W_RAIN && cond != CLIP_W_HEAVY_RAIN) { sil(120); clip(CLIP_W_RAIN_SOON); }
}
static struct tm now_tm(void) { time_t t = time(NULL); struct tm tm; localtime_r(&t, &tm); return tm; }

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
EM_JS(void, js_play, (int *p, int count, int vol, int kind), { if (window.EmuSound) EmuSound.play(p, count, vol, kind); });
EM_JS(void, js_beep, (int vol, int times), { if (window.EmuSound) EmuSound.beep(vol, times); });
EM_JS(void, js_abort, (), { if (window.EmuSound) EmuSound.abort(); });
EM_JS(int,  js_busy, (), { return window.EmuSound && EmuSound.busy() ? 1 : 0; });
EM_JS(void, js_radio, (const char *url, int noise, int vol), { if (window.EmuSound) EmuSound.radio(url ? UTF8ToString(url) : "", noise, vol); });
EM_JS(void, js_radio_vol, (int v), { if (window.EmuSound) EmuSound.radioVol(v); });
#else
static void js_play(int *p, int c, int v, int k) {} static void js_beep(int v, int t) {} static void js_abort(void) {}
static int js_busy(void) { return 0; } static void js_radio(const char *u, int n, int v) {} static void js_radio_vol(int v) {}
#endif

void emu_sound_announce(void)
{
    struct tm tm = now_tm();
    n = 0;
    if (g_cfg.ann_style != ANN_VOICE) chime();
    if (g_cfg.ann_style != ANN_CHIME) say_time(&tm, g_cfg.h24);
    if (g_cfg.speak_weather & 1) say_weather();
    js_play(seq, n / 2, g_cfg.volume, 0);
}

/* one alarm cycle: chime, the time (and the weather); the page repeats it while ringing */
#ifdef __EMSCRIPTEN__
EMSCRIPTEN_KEEPALIVE
#endif
int emu_alarm_cycle(void)
{
    if (!g_ringing) return 0;
    struct tm tm = now_tm();
    n = 0;
    chime();
    say_time(&tm, g_cfg.h24);
    if (g_cfg.speak_weather & 2) say_weather();
    sil(1500);
    js_play(seq, n / 2, g_cfg.volume < 50 ? 50 : g_cfg.volume, 1);
    return 1;
}

void emu_sound_beep(void)  { js_beep(g_cfg.volume, 1); }
void emu_sound_timer(void) { js_beep(g_cfg.volume, 3); }
void emu_sound_abort(void) { js_abort(); }
bool emu_sound_busy(void)  { return js_busy(); }

void emu_sound_radio(int st)
{
    if (st < 0) { js_radio(NULL, -1, 0); return; }
    if (st < RADIO_COUNT) js_radio(g_cfg.stations[st].url, -1, g_rvol);
    else js_radio(NULL, st - RADIO_COUNT, g_rvol);
}
void emu_sound_radio_vol(int v) { js_radio_vol(v); }

void emu_sound_tick(void)
{
    static bool was_ringing;
    if (g_ringing && !was_ringing) emu_alarm_cycle();
    if (!g_ringing && was_ringing) js_abort();
    was_ringing = g_ringing;

    static int last_min = -1;                      /* scheduled announcements */
    struct tm tm = now_tm();
    int key = tm.tm_hour * 60 + tm.tm_min;
    if (key == last_min) return;
    bool first = last_min < 0;
    last_min = key;
    if (first || g_ringing || g_cfg.ann_mute || g_cfg.ann_interval == 0) return;
    int iv = g_cfg.ann_interval, m = tm.tm_min;
    bool due = iv == 45 ? m == 45 : iv == 60 ? m == 0 : (iv < 60 && m % iv == 0);
    if (due) emu_sound_announce();
}
