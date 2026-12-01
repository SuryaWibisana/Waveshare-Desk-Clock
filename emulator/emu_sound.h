#pragma once
#include <stdbool.h>
/* Emulator sound: the clock's announcements, alarms, beeps and radio played
   through the browser (Web Audio). No-ops in the native build. */
void emu_sound_announce(void);
void emu_sound_beep(void);
void emu_sound_timer(void);
void emu_sound_abort(void);
bool emu_sound_busy(void);
void emu_sound_radio(int station);     /* -1 = stop */
void emu_sound_radio_vol(int v);
void emu_sound_tick(void);             /* every loop: scheduled announcements, alarm on/off */
