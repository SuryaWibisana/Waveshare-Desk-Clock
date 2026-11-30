#pragma once
#include <stdbool.h>

/*
 * Microphone: sound level meter and double-knock detection.
 * Audio is only measured on the device (loudness per 10 ms), never stored or sent.
 */
void mic_init(void);

bool  mic_ok(void);
float mic_level_dbfs(void);       /* current level, dBFS (-90 .. 0) */
bool  mic_take_double_knock(void);/* true once after two knocks were heard */
