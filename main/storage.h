#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#define SD_MOUNT      "/sdcard"
#define SD_CHIME_PATH SD_MOUNT "/chime.wav"
#define SD_ALARM_PATH SD_MOUNT "/alarm.wav"
#define SD_SOUNDS_DIR SD_MOUNT "/sounds"

/* First existing file of <base>.mp3 / <base>.wav (base without extension, e.g.
   SD_MOUNT "/chime"). Returns false if neither exists. */
bool storage_find_sound(const char *base, char *out, size_t out_len);

/* List sound files (*.mp3, *.wav) in /sounds, names relative to the card
   ("sounds/x.mp3"). Returns count, at most max. */
int storage_list_sounds(char names[][40], int max);

/* Mount the microSD card (FAT) if present. Safe to call without a card. */
void storage_init(void);

bool storage_mounted(void);
uint32_t storage_size_mb(void);
bool storage_file_exists(const char *path);
