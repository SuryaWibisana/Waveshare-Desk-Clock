#include "worldtime.h"
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

/* days since 1970-01-01 for a civil date (Howard Hinnant's algorithm) */
static long days_from_civil(int y, int m, int d)
{
    y -= m <= 2;
    long era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (long)doe - 719468;
}

static bool is_leap(int y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }
static int mdays(int y, int m)
{
    static const int d[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    return m == 2 && is_leap(y) ? 29 : d[m - 1];
}

static const char *skip_name(const char *p)
{
    if (*p == '<') {
        while (*p && *p != '>') p++;
        return *p ? p + 1 : p;
    }
    while (isalpha((unsigned char)*p)) p++;
    return p;
}

/* [+-]hh[:mm[:ss]] -> seconds */
static const char *parse_hms(const char *p, long *out, bool *ok)
{
    int sign = 1;
    if (*p == '+') p++;
    else if (*p == '-') { sign = -1; p++; }
    if (!isdigit((unsigned char)*p)) { *ok = false; return p; }
    long h = strtol(p, (char **)&p, 10), m = 0, s = 0;
    if (*p == ':') { p++; m = strtol(p, (char **)&p, 10); }
    if (*p == ':') { p++; s = strtol(p, (char **)&p, 10); }
    *out = sign * (h * 3600 + m * 60 + s);
    *ok = true;
    return p;
}

typedef struct { int m, w, d; long t; bool ok; } rule_t;

static const char *parse_rule(const char *p, rule_t *r)
{
    r->ok = false;
    r->t = 7200;
    if (*p != 'M') return p;                      /* only Mm.w.d rules */
    p++;
    r->m = strtol(p, (char **)&p, 10);
    if (*p++ != '.') return p;
    r->w = strtol(p, (char **)&p, 10);
    if (*p++ != '.') return p;
    r->d = strtol(p, (char **)&p, 10);
    if (*p == '/') { bool ok; p = parse_hms(p + 1, &r->t, &ok); }
    r->ok = r->m >= 1 && r->m <= 12 && r->w >= 1 && r->w <= 5 && r->d >= 0 && r->d <= 6;
    return p;
}

/* seconds since epoch (in "local wall" seconds) of a rule's moment in year y */
static long long rule_time(int y, const rule_t *r)
{
    long first = days_from_civil(y, r->m, 1);
    int wd1 = (int)((first + 4) % 7);             /* 1970-01-01 was a Thursday */
    if (wd1 < 0) wd1 += 7;
    int day = 1 + (r->d - wd1 + 7) % 7 + (r->w - 1) * 7;
    while (day > mdays(y, r->m)) day -= 7;
    return (long long)days_from_civil(y, r->m, day) * 86400 + r->t;
}

bool world_localtime(const char *tz, time_t utc, struct tm *out)
{
    long std_off = 0, dst_off = 0;
    bool ok = false, has_dst = false;
    rule_t a = { 0 }, b = { 0 };

    const char *p = skip_name(tz);
    if (p != tz) {
        p = parse_hms(p, &std_off, &ok);          /* POSIX: west of UTC is positive */
        if (ok && *p && *p != ',') {
            const char *q = skip_name(p);
            if (q != p) {
                has_dst = true;
                dst_off = std_off - 3600;
                p = q;
                if (*p && *p != ',') { bool o2; p = parse_hms(p, &dst_off, &o2); }
                if (*p == ',') p = parse_rule(p + 1, &a);
                if (*p == ',') p = parse_rule(p + 1, &b);
                if (!a.ok || !b.ok) has_dst = false;
            }
        }
    }
    if (!ok) std_off = 0;

    long off = -std_off;                          /* seconds east of UTC */
    if (has_dst) {
        time_t lt = utc - std_off;
        struct tm g;
        gmtime_r(&lt, &g);
        int y = g.tm_year + 1900;
        long long start = rule_time(y, &a) + std_off;     /* start given in standard time */
        long long end = rule_time(y, &b) + dst_off;       /* end given in daylight time */
        bool in = start < end ? (utc >= start && utc < end) : (utc >= start || utc < end);
        if (in) off = -dst_off;
    }
    time_t lt = utc + off;
    gmtime_r(&lt, out);
    out->tm_isdst = 0;
    return ok;
}

int event_days_left(const event_cfg_t *e, const struct tm *today)
{
    if (!e->name[0] || e->month < 1 || e->month > 12 || e->day < 1 || e->day > 31) return -1;
    int y = today->tm_year + 1900;
    long t0 = days_from_civil(y, today->tm_mon + 1, today->tm_mday);
    if (e->year) {
        long d = days_from_civil(e->year, e->month, e->day > mdays(e->year, e->month) ? mdays(e->year, e->month) : e->day) - t0;
        return d < 0 ? -1 : (int)d;
    }
    for (int k = 0; k < 2; k++) {                 /* yearly: this year or next */
        int yy = y + k;
        int dd = e->day > mdays(yy, e->month) ? mdays(yy, e->month) : e->day;   /* 29 Feb */
        long d = days_from_civil(yy, e->month, dd) - t0;
        if (d >= 0) return (int)d;
    }
    return -1;
}

int event_next(const event_cfg_t *ev, int n, const struct tm *today, int *days)
{
    int best = -1, bd = 0;
    for (int i = 0; i < n; i++) {
        int d = event_days_left(&ev[i], today);
        if (d >= 0 && (best < 0 || d < bd)) { best = i; bd = d; }
    }
    if (days) *days = bd;
    return best;
}

time_t tm_to_epoch(const struct tm *t)
{
    return (time_t)days_from_civil(t->tm_year + 1900, t->tm_mon + 1, t->tm_mday) * 86400
           + t->tm_hour * 3600 + t->tm_min * 60 + t->tm_sec;
}
