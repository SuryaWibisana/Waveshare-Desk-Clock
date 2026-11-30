#pragma once
#include <time.h>
extern time_t g_fake_now;
static inline time_t fake_time(time_t *t) { if (t) *t = g_fake_now; return g_fake_now; }
#define time(x) fake_time(x)
