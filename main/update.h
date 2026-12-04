#pragma once
#include <stdbool.h>

/* Updates from GitHub: the clock checks the "Latest build" release once a day
   (and on request), and can download and install it by itself. */
void update_init(void);
void update_check_now(void);
void update_install(void);              /* download + install + restart */

typedef struct {
    char latest[16];                    /* newest version on GitHub, "" = unknown */
    bool available;                     /* newer than this firmware */
    bool checking, installing;
    int  progress;                      /* 0..100 while installing */
    char err[48];
} update_status_t;
void update_get(update_status_t *out);
bool update_busy(void);                  /* a firmware update is being installed (GitHub or upload) */
void update_upload_begin(const char *ver); /* dashboard .bin upload: shows the same "Updating" screen */
void update_upload_progress(int pct);
void update_upload_end(const char *err); /* NULL = OK (restart follows) */

/* Voice packs from GitHub's "Voice packs" release, saved to voices/ on the card */
#define VOICE_MAX 16
#define VOICE_NAME_LEN 31
typedef struct {
    bool listed, busy;
    int  count;
    char names[VOICE_MAX][VOICE_NAME_LEN + 1];   /* available on GitHub */
    char current[VOICE_NAME_LEN + 1];            /* downloading now */
    int  progress;
    char err[48];
} voice_dl_t;
void voice_dl_list(void);
void voice_dl_get(const char *name);             /* "*" = all */
void voice_dl_status(voice_dl_t *out);
