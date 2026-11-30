#pragma once
#include <stdbool.h>
#include <stdint.h>

/* Internet radio: MP3 streams over HTTP/HTTPS, stations from the settings. */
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
