#pragma once
#include "esp_err.h"
#include <time.h>

/* Init ES8311 codec + amplifier and start the announcement scheduler.
   Needs the I2C bus from display_init(). */
esp_err_t audio_init(void);

/* Announce the current time right now (used by the dashboard test button).
   Ignores interval and quiet hours. Safe from any task. */
void audio_announce_now(void);

/* Short beep at the current volume (volume slider feedback). */
void audio_beep(void);
void audio_beep_max(void);
void audio_set_beep_volume(int v);  /* volume for the next beep (before the setting is saved) */  /* three quick beeps: volume is at maximum */
void audio_click(void);     /* short, quiet tap click (skipped while anything plays) */

/* Three beeps: countdown timer finished. */
void audio_timer_done(void);

/* One alarm cycle (chime or alarm.wav, then the time). Blocking; called by alarm.c. */
void audio_alarm_cycle(const struct tm *tm, int sound, const char *file);

/* Cut a playing alarm sound short (stop / snooze). */
void audio_abort(void);

#include <stdbool.h>
#include "esp_codec_dev.h"

/* Microphone device (ES7210, 16 kHz mono), NULL if not available. */
esp_codec_dev_handle_t audio_mic_dev(void);

/* Sound is playing now (or just finished): the mic should ignore what it hears. */
bool audio_is_playing(void);

/* An announcement / beep / test sound is playing (false for the radio):
   buttons and taps silence it instead of doing their normal job. */
bool audio_is_announcing(void);

/* Gentle alarm: fade the volume in from quiet to `target` over 30 s
   (call with on=true when the alarm starts, on=false when it ends). */
void audio_alarm_ramp(bool on, int target);

/* Radio playback (used by radio.c): start playing the open stream on the
   audio task, stop it, and change the volume while it plays. */
void audio_radio_start(void);
void audio_radio_stop(void);
void audio_set_volume_now(int v);

/* (Re)load the voice chosen in the settings (built-in or a pack on the card). */
void audio_voice_reload(void);

/* Morning briefing (after an alarm is stopped): greeting, weather, today's high,
   next event, "have a nice day". Needs the briefing words in the voice. */
void audio_briefing(void);
