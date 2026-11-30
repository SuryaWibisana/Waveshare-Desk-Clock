#pragma once
#include <stdbool.h>
#include <stdint.h>

/* Internet radio: MP3 streams over HTTP/HTTPS, stations from the settings.
   After the RADIO_COUNT web stations come RADIO_NOISE built-in sleep sounds
   (rain, sea, white noise), generated on the clock - no internet needed. */
#include "settings.h"
#define RADIO_NOISE  3
#define RADIO_TOTAL  (RADIO_COUNT + RADIO_NOISE)
void radio_init(void);

void radio_play(int station);         /* start (or switch to) a station */
void radio_stop(void);
bool radio_is_on(void);               /* playing or connecting */
int  radio_station(void);             /* current / last station */
const char *radio_status(void);       /* "Connecting...", "Playing", "Stopped", error text */

void radio_set_sleep(int minutes);    /* 0 = off */
int  radio_sleep_left(void);          /* minutes, 0 = off */

int  radio_volume(void);
void radio_set_volume(int v);         /* live, saved in the settings */

/* --- for audio.c --- */
bool radio_stream_open(int station);  /* network side only (alarm use) */
void radio_stream_close(void);
bool radio_stream_wait(int ms);       /* wait until enough is buffered */
int  radio_stream_read(uint8_t *buf, int len);   /* 0 = stream over / stopped */
void radio_set_playing(bool on);
void radio_audio_ended(void);

const char *radio_name(int station);  /* station name or "Rain" / "Sea" / "White noise" */
bool radio_usable(int station);       /* has an address, or is a sleep sound */
int  radio_noise_kind(void);          /* 0 rain, 1 sea, 2 white noise, -1 = a web station */
const char *radio_title(void);        /* song title sent by the station, "" if none */
bool radio_sleep_due(void);           /* sleep timer ran out (stops the radio) */
