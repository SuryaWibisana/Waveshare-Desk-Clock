#pragma once
#include <stdbool.h>
#include <time.h>
#include "settings.h"

/* Local time in another zone from a POSIX TZ string ("JST-9",
   "GMT0BST,M3.5.0/1,M10.5.0"), without touching the process TZ.
   Supports <+07>-style names and Mm.w.d DST rules. Returns false if the
   string can't be parsed (out is then UTC). */
bool world_localtime(const char *tz, time_t utc, struct tm *out);

/* Days from today (local date) to the next occurrence of an event:
   0 = today, 1 = tomorrow, -1 = unused / already past. */
int event_days_left(const event_cfg_t *e, const struct tm *today);

/* Index of the nearest upcoming event, -1 if none. */
int event_next(const event_cfg_t *ev, int n, const struct tm *today, int *days);

/* struct tm (as wall-clock fields) -> seconds, like timegm() */
time_t tm_to_epoch(const struct tm *t);
