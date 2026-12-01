#pragma once
#include <stdbool.h>
#include <time.h>
#include "weather.h"

/* Sentences for voice packs in other languages (Czech "cs", Indonesian "id").
   English stays in audio.c. clip() plays word number n of the pack. */
typedef struct {
    void (*clip)(int n);
    void (*silence)(int ms);
    bool (*aborted)(void);
} sp_out_t;

bool sp_supported(const char *lang);
void sp_time(const char *lang, const sp_out_t *o, const struct tm *tm);
void sp_weather(const char *lang, const sp_out_t *o, const weather_t *w);
void sp_greeting(const char *lang, const sp_out_t *o, int hour);
void sp_high(const char *lang, const sp_out_t *o, int temp);
void sp_event(const char *lang, const sp_out_t *o, int days);
void sp_nice_day(const char *lang, const sp_out_t *o);
