#pragma once
#include <stddef.h>

/* Device log: the clock's own events plus every warning / error message,
   kept in PSRAM across restarts and crashes (not across power-off).
   Shown in the dashboard (Device log) and downloadable from /api/log. */
void elog_init(void);                       /* early in app_main */
void elog(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
size_t elog_read(char *out, size_t max);    /* oldest first, 0-terminated */
void elog_clear(void);
