/* Sentences for the Czech and Indonesian voice packs (word lists: tools/gen_voice.py). */
#include "speech_lang.h"
#include "voice_langs.h"
#include <string.h>
#include <math.h>

#define C(n) o->clip(n)

bool sp_supported(const char *l) { return !strcmp(l, "cs") || !strcmp(l, "id"); }

/* ---------------- Czech ---------------- */
/* 1 -> singular, 2..4 -> "few", else (0, 5+) -> "many" */
static int cs_form(int n) { return n == 1 ? 0 : (n >= 2 && n <= 4) ? 1 : 2; }

static void cs_num(const sp_out_t *o, int n, bool masc)
{
    if (n < 0) n = -n;
    if (n <= 19) {
        if (masc && n == 1) C(CS_N1M);
        else if (masc && n == 2) C(CS_N2M);
        else C(CS_N0 + n);
        return;
    }
    if (n > 59) n = 59;
    static const int tens[4] = { CS_N20, CS_N30, CS_N40, CS_N50 };
    C(tens[n / 10 - 2]);
    if (n % 10) {
        int u = n % 10;
        if (masc && u == 1) C(CS_N1M); else if (masc && u == 2) C(CS_N2M); else C(CS_N0 + u);
    }
}

/* "Je sedm hodin třicet minut", "Jsou dvě hodiny", "Je jedna hodina" (24-hour) */
static void cs_time(const sp_out_t *o, const struct tm *tm)
{
    int h = tm->tm_hour, m = tm->tm_min, f = cs_form(h);
    C(f == 1 ? CS_ARE : CS_IS);
    cs_num(o, h, false);
    C(f == 0 ? CS_HOUR1 : f == 1 ? CS_HOUR24 : CS_HOUR5);
    if (m) {
        int g = cs_form(m);
        cs_num(o, m, false);
        C(g == 0 ? CS_MIN1 : g == 1 ? CS_MIN24 : CS_MIN5);
    }
}

static void cs_degrees(const sp_out_t *o, int t)
{
    if (t < 0) { C(CS_MINUS); t = -t; }
    if (t > 59) t = 59;
    int f = cs_form(t);
    cs_num(o, t, true);
    C(f == 0 ? CS_DEG1 : f == 1 ? CS_DEG24 : CS_DEG5);
}

/* ---------------- Indonesian ---------------- */
static void id_num(const sp_out_t *o, int n)
{
    if (n < 0) n = -n;
    if (n > 99) n = 99;
    if (n <= 11) { C(ID_N0 + n); return; }                 /* nol .. sebelas */
    if (n < 20) { C(ID_N0 + n - 10); C(ID_BELAS); return; } /* dua belas .. sembilan belas */
    if (n / 10 == 1) C(ID_N10); else { C(ID_N0 + n / 10); C(ID_PULUH); }
    if (n % 10) C(ID_N0 + n % 10);
}

/* "Sekarang pukul tujuh lewat tiga puluh menit" / "... pukul tujuh tepat" (24-hour) */
static void id_time(const sp_out_t *o, const struct tm *tm)
{
    C(ID_NOW);
    id_num(o, tm->tm_hour);
    if (tm->tm_min) { C(ID_PAST); id_num(o, tm->tm_min); C(ID_MINUTES); }
    else C(ID_EXACT);
}

/* ---------------- shared ---------------- */
static int cond_index(int c)   /* 0 clear 1 partly 2 cloudy 3 fog 4 drizzle 5 rain 6 heavy 7 snow 8 showers 9 storm 10 freezing */
{
    if (c <= 1) return 0;
    if (c == 2) return 1;
    if (c == 3) return 2;
    if (c == 45 || c == 48) return 3;
    if (c >= 51 && c <= 55) return 4;
    if (c == 56 || c == 57 || c == 66 || c == 67) return 10;
    if (c == 65 || c == 82) return 6;
    if (c >= 61 && c <= 63) return 5;
    if (c >= 71 && c <= 77) return 7;
    if (c == 80 || c == 81 || c == 85 || c == 86) return 8;
    if (c >= 95) return 9;
    return 2;
}

void sp_time(const char *l, const sp_out_t *o, const struct tm *tm)
{
    if (!strcmp(l, "cs")) cs_time(o, tm); else id_time(o, tm);
}

void sp_weather(const char *l, const sp_out_t *o, const weather_t *w)
{
    static const int cs_c[11] = { CS_CLEAR, CS_PARTLY, CS_CLOUDY, CS_FOG, CS_DRIZZLE, CS_RAIN, CS_HEAVY_RAIN, CS_SNOW, CS_SHOWERS, CS_STORM, CS_FREEZING };
    static const int id_c[11] = { ID_CLEAR, ID_PARTLY, ID_CLOUDY, ID_FOG, ID_DRIZZLE, ID_RAIN, ID_HEAVY_RAIN, ID_SNOW, ID_SHOWERS, ID_STORM, ID_FREEZING };
    bool cs = !strcmp(l, "cs");
    int t = (int)lroundf(w->temp), k = cond_index(w->code);
    o->silence(250);
    if (cs) cs_degrees(o, t);
    else { C(ID_TEMP); if (t < 0) C(ID_MINUS); id_num(o, t); C(ID_DEG); }
    o->silence(120);
    C(cs ? cs_c[k] : id_c[k]);
    if (!w->rain_now && w->rain_in_min > 0 && k != 5 && k != 6) { o->silence(120); C(cs ? CS_RAIN_SOON : ID_RAIN_SOON); }
}

void sp_greeting(const char *l, const sp_out_t *o, int h)
{
    if (!strcmp(l, "cs")) C(h < 12 ? CS_GOOD_MORNING : h < 18 ? CS_GOOD_AFTERNOON : CS_GOOD_EVENING);
    else C(h < 11 ? ID_GOOD_MORNING : h < 15 ? ID_GOOD_AFTERNOON : h < 18 ? ID_GOOD_LATE_AFTERNOON : ID_GOOD_EVENING);
}

void sp_high(const char *l, const sp_out_t *o, int t)
{
    if (!strcmp(l, "cs")) { C(CS_HIGH_TODAY); cs_degrees(o, t); }
    else { C(ID_HIGH_TODAY); if (t < 0) C(ID_MINUS); id_num(o, t); C(ID_DEG); }
}

void sp_event(const char *l, const sp_out_t *o, int d)
{
    bool cs = !strcmp(l, "cs");
    if (d == 0) { C(cs ? CS_EVENT_TODAY : ID_EVENT_TODAY); return; }
    if (d == 1) { C(cs ? CS_EVENT_TOMORROW : ID_EVENT_TOMORROW); return; }
    if (cs) { int f = cs_form(d); C(CS_EVENT_IN); cs_num(o, d, true); C(f == 0 ? CS_DAY1 : f == 1 ? CS_DAYS24 : CS_DAYS5); }
    else { C(ID_EVENT_IN); id_num(o, d); C(ID_DAYS); }
}

void sp_nice_day(const char *l, const sp_out_t *o) { C(!strcmp(l, "cs") ? CS_NICE_DAY : ID_NICE_DAY); }
