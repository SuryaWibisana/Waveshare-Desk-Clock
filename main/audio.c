#include "audio.h"
#include "update.h"
#include "esp_attr.h"
#include "board.h"
#include "display.h"
#include "settings.h"
#include "voice_clips.h"
#include "storage.h"

#include <stdio.h>
#include <strings.h>
#include "esp_heap_caps.h"
#include "minimp3.h"

#include <math.h>
#include <string.h>
#include <time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "alarm.h"
#include "weather.h"
#include "clocksave.h"
#include "radio.h"
#include "worldtime.h"
#include "speech_lang.h"
#include "voice_langs.h"
#include <stdlib.h>
#include "esp_log.h"
#include "esp_check.h"
#include "driver/i2s_std.h"
#include "esp_codec_dev.h"
#include "esp_codec_dev_defaults.h"
#include "driver/i2s_tdm.h"
#include "driver/gpio.h"
#include "esp_timer.h"

static const char *TAG = "audio";

#define SAMPLE_RATE   16000
#define GAP_MS        70          /* silence between words */

extern const uint8_t voice_pcm_start[] asm("_binary_voice_pcm_start");
extern const uint8_t voice_pcm_end[]   asm("_binary_voice_pcm_end");

static esp_codec_dev_handle_t s_out;
static QueueHandle_t s_q;
static SemaphoreHandle_t s_lock;     /* one user of the codec at a time */

/* The speaker distorts above ~80 % codec volume: 100 % in the UI is 80 % at the codec. */
#define VOL_CAP 80
#define HW_VOL(v) ((v) * VOL_CAP / 100)

enum { REQ_ANNOUNCE = 1, REQ_BEEP, REQ_BEEP3, REQ_CLICK, REQ_TIMER, REQ_RADIO, REQ_VOICE, REQ_BRIEF };

/* ---------------- low level ---------------- */

/*
 * Speaker (ES8311) and microphone (ES7210) share one I2S bus, so the port runs
 * in duplex: TX in standard mode, RX in TDM mode (same setup as Waveshare's
 * factory demo). Both devices stay open all the time so the mic can listen
 * continuously; the amplifier (PA_CTRL) is switched on only while playing.
 */
static esp_codec_dev_handle_t s_in;
static volatile bool s_abort;          /* stop a long sound early (alarm stop / snooze) */
static volatile bool s_playing;
static volatile int64_t s_play_end_us;

static esp_err_t codec_init(void)
{
    i2c_master_bus_handle_t bus = display_get_i2c_bus();
    ESP_RETURN_ON_FALSE(bus, ESP_ERR_INVALID_STATE, TAG, "no I2C bus");

    /* amplifier enable: off until we play something */
    const gpio_config_t pa = { .pin_bit_mask = 1ULL << PIN_PA_CTRL, .mode = GPIO_MODE_OUTPUT };
    gpio_config(&pa);
    gpio_set_level(PIN_PA_CTRL, 0);

    i2s_chan_handle_t tx = NULL, rx = NULL;
    i2s_chan_config_t chan_cfg = {
        .id = I2S_NUM_0,
        .role = I2S_ROLE_MASTER,
        .dma_desc_num = 8,                   /* 8 x 15 ms = 120 ms buffered */
        .dma_frame_num = 240,
        .auto_clear_after_cb = true,         /* silence when we stop feeding */
        .auto_clear_before_cb = false,
        .intr_priority = 0,
    };
    ESP_RETURN_ON_ERROR(i2s_new_channel(&chan_cfg, &tx, &rx), TAG, "i2s channels");

    i2s_std_config_t std_cfg = {
        .clk_cfg = {
            .sample_rate_hz = SAMPLE_RATE,
            .clk_src = I2S_CLK_SRC_DEFAULT,
            .ext_clk_freq_hz = 0,
            .mclk_multiple = I2S_MCLK_MULTIPLE_256,
        },
        .slot_cfg = {
            .data_bit_width = I2S_DATA_BIT_WIDTH_16BIT, .slot_bit_width = I2S_SLOT_BIT_WIDTH_AUTO,
            .slot_mode = I2S_SLOT_MODE_STEREO, .slot_mask = I2S_STD_SLOT_BOTH,
            .ws_width = I2S_DATA_BIT_WIDTH_16BIT, .ws_pol = false, .bit_shift = true,
            .left_align = true, .big_endian = false, .bit_order_lsb = false,
        },
        .gpio_cfg = {
            .mclk = PIN_I2S_MCLK, .bclk = PIN_I2S_BCLK, .ws = PIN_I2S_LRCK,
            .dout = PIN_I2S_DOUT, .din = I2S_GPIO_UNUSED,
        },
    };
    i2s_tdm_config_t tdm_cfg = {
        .clk_cfg = {
            .sample_rate_hz = SAMPLE_RATE,
            .clk_src = I2S_CLK_SRC_DEFAULT,
            .ext_clk_freq_hz = 0,
            .mclk_multiple = I2S_MCLK_MULTIPLE_256,
            .bclk_div = 8,
        },
        .slot_cfg = {
            .data_bit_width = I2S_DATA_BIT_WIDTH_16BIT, .slot_bit_width = I2S_SLOT_BIT_WIDTH_AUTO,
            .slot_mode = I2S_SLOT_MODE_STEREO,
            .slot_mask = I2S_TDM_SLOT0 | I2S_TDM_SLOT1 | I2S_TDM_SLOT2 | I2S_TDM_SLOT3,
            .ws_width = I2S_TDM_AUTO_WS_WIDTH, .ws_pol = false, .bit_shift = true,
            .left_align = false, .big_endian = false, .bit_order_lsb = false,
            .skip_mask = false, .total_slot = I2S_TDM_AUTO_SLOT_NUM,
        },
        .gpio_cfg = {
            .mclk = PIN_I2S_MCLK, .bclk = PIN_I2S_BCLK, .ws = PIN_I2S_LRCK,
            .dout = I2S_GPIO_UNUSED, .din = PIN_I2S_DIN,
        },
    };
    ESP_RETURN_ON_ERROR(i2s_channel_init_std_mode(tx, &std_cfg), TAG, "i2s tx");
    ESP_RETURN_ON_ERROR(i2s_channel_init_tdm_mode(rx, &tdm_cfg), TAG, "i2s rx");

    audio_codec_i2s_cfg_t i2s_cfg = { .port = I2S_NUM_0, .rx_handle = rx, .tx_handle = tx };
    const audio_codec_data_if_t *data_if = audio_codec_new_i2s_data(&i2s_cfg);
    const audio_codec_gpio_if_t *gpio_if = audio_codec_new_gpio();

    /* speaker */
    audio_codec_i2c_cfg_t i2c_cfg = { .port = TOUCH_I2C_PORT, .addr = ES8311_CODEC_DEFAULT_ADDR, .bus_handle = bus };
    const audio_codec_ctrl_if_t *out_ctrl = audio_codec_new_i2c_ctrl(&i2c_cfg);
    ESP_RETURN_ON_FALSE(data_if && gpio_if && out_ctrl, ESP_FAIL, TAG, "codec interfaces");
    es8311_codec_cfg_t es_cfg = {
        .ctrl_if    = out_ctrl,
        .gpio_if    = gpio_if,
        .codec_mode = ESP_CODEC_DEV_WORK_MODE_DAC,
        .pa_pin     = -1,                  /* we switch the amplifier ourselves */
        .use_mclk   = true,
        .hw_gain    = { .pa_voltage = 5.0, .codec_dac_voltage = 3.3 },
    };
    const audio_codec_if_t *out_if = es8311_codec_new(&es_cfg);
    ESP_RETURN_ON_FALSE(out_if, ESP_FAIL, TAG, "ES8311 not found");
    esp_codec_dev_cfg_t out_dev = { .dev_type = ESP_CODEC_DEV_TYPE_OUT, .codec_if = out_if, .data_if = data_if };
    s_out = esp_codec_dev_new(&out_dev);
    ESP_RETURN_ON_FALSE(s_out, ESP_FAIL, TAG, "codec dev");
    esp_codec_set_disable_when_closed(s_out, false);

    esp_codec_dev_sample_info_t fs = { .bits_per_sample = 16, .channel = 1, .sample_rate = SAMPLE_RATE };
    ESP_RETURN_ON_FALSE(esp_codec_dev_open(s_out, &fs) == ESP_CODEC_DEV_OK, ESP_FAIL, TAG, "speaker open");
    esp_codec_dev_set_out_vol(s_out, 0);

    /* microphone (optional: the clock works without it) */
    i2c_cfg.addr = ES7210_CODEC_DEFAULT_ADDR;
    const audio_codec_ctrl_if_t *in_ctrl = audio_codec_new_i2c_ctrl(&i2c_cfg);
    es7210_codec_cfg_t mic_cfg = {
        .ctrl_if = in_ctrl,
        .mic_selected = ES7210_SEL_MIC1 | ES7210_SEL_MIC2 | ES7210_SEL_MIC3 | ES7210_SEL_MIC4,
    };
    const audio_codec_if_t *in_if = in_ctrl ? es7210_codec_new(&mic_cfg) : NULL;
    if (in_if) {
        esp_codec_dev_cfg_t in_dev = { .dev_type = ESP_CODEC_DEV_TYPE_IN, .codec_if = in_if, .data_if = data_if };
        s_in = esp_codec_dev_new(&in_dev);
    }
    if (s_in) {
        esp_codec_set_disable_when_closed(s_in, false);
        esp_codec_dev_sample_info_t mfs = {
            .bits_per_sample = 16, .channel = 4, .channel_mask = ESP_CODEC_DEV_MAKE_CHANNEL_MASK(0),
            .sample_rate = SAMPLE_RATE,
        };
        if (esp_codec_dev_open(s_in, &mfs) == ESP_CODEC_DEV_OK) {
            esp_codec_dev_set_in_channel_gain(s_in, ESP_CODEC_DEV_MAKE_CHANNEL_MASK(0), 30.0);
        } else {
            s_in = NULL;
        }
    }
    if (!s_in) ESP_LOGW(TAG, "Microphone not available");
    return ESP_OK;
}

esp_codec_dev_handle_t audio_mic_dev(void) { return s_in; }

/* gentle alarm: the volume rises from quiet to the target over RAMP_US */
#define RAMP_US   (30LL * 1000 * 1000)
#define RAMP_MIN  15
static volatile bool    s_ramp_on;
static volatile int     s_ramp_target;
static volatile int64_t s_ramp_start;
static int s_vol_now = -1;

static void ramp_update(void)
{
    if (!s_ramp_on) return;
    int64_t t = esp_timer_get_time() - s_ramp_start;
    int v = t >= RAMP_US ? s_ramp_target
                         : RAMP_MIN + (int)((s_ramp_target - RAMP_MIN) * t / RAMP_US);
    if (v < RAMP_MIN) v = RAMP_MIN;
    if (v != s_vol_now) {
        s_vol_now = v;
        esp_codec_dev_set_out_vol(s_out, HW_VOL(v));
    }
}

void audio_alarm_ramp(bool on, int target)
{
    s_ramp_target = target;
    s_ramp_start = esp_timer_get_time();
    s_vol_now = -1;
    s_ramp_on = on;
}

/* true while sound plays and for a moment after (the mic should ignore it) */
static volatile bool s_click_warm;          /* amplifier kept on briefly after a tap click */
static volatile bool s_click_pending;       /* one click queued: further taps don't pile up */
static int64_t s_warm_until;                /* amplifier stays on until then (tap clicks, beeps) */
static volatile int s_beep_vol = -1;        /* volume for the next beep, set by the UI */
void audio_set_beep_volume(int v) { s_beep_vol = v; }

bool audio_is_playing(void)
{
    if (s_click_warm) return false;         /* only tap clicks: not "a sound playing" */
    return s_playing || esp_timer_get_time() < s_play_end_us;
}

#define QUICK_FADE (SAMPLE_RATE / 10)          /* 0.1 s fade when interrupted */

/* write a buffer; if a stop arrives, fade it out quickly and report false */
static volatile bool s_in_radio;       /* the radio is playing (not as an alarm) */
#define MIX_ON   (SAMPLE_RATE * 70 / 1000)    /* radio "max volume" beeps: 70 ms on */
#define MIX_OFF  (SAMPLE_RATE * 60 / 1000)    /*                              60 ms off */
#define MIX_LEN  (3 * MIX_ON + 2 * MIX_OFF)
static volatile int s_mix_pos = -1;           /* >= 0: three beeps being mixed into the radio */

static void mix_beeps(int16_t *buf, size_t n)
{
    int p = s_mix_pos;
    if (p < 0) return;
    for (size_t i = 0; i < n && p < MIX_LEN; i++, p++) {
        int k = p % (MIX_ON + MIX_OFF);
        if (k >= MIX_ON) continue;
        float env = k < 80 ? k / 80.0f : (k > MIX_ON - 160 ? (MIX_ON - k) / 160.0f : 1.0f);
        float t = sinf(2.0f * (float)M_PI * 880.0f * k / SAMPLE_RATE) * env * 9000.0f;
        int v = (int)buf[i] / 3 + (int)t;
        buf[i] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
    }
    s_mix_pos = p >= MIX_LEN ? -1 : p;
}

static int out_write(void *buf, int len)
{
    ramp_update();
    if (s_in_radio) mix_beeps((int16_t *)buf, (size_t)len / sizeof(int16_t));
    return esp_codec_dev_write(s_out, buf, len);
}

static bool write_pcm(int16_t *buf, size_t n, int *fade)
{
    if (s_abort && *fade < 0) *fade = QUICK_FADE;
    if (*fade >= 0) {
        size_t i;
        for (i = 0; i < n && *fade > 0; i++, (*fade)--) buf[i] = (int16_t)((int)buf[i] * *fade / QUICK_FADE);
        if (i) out_write(buf, i * sizeof(int16_t));
        return false;
    }
    out_write(buf, n * sizeof(int16_t));
    return true;
}

static void play(const int16_t *pcm, size_t samples)
{
    /* esp_codec_dev_write needs a writable buffer: copy in chunks */
    static int16_t buf[512];
    int fade = -1;
    while (samples) {
        size_t n = samples > 512 ? 512 : samples;
        memcpy(buf, pcm, n * sizeof(int16_t));
        if (!write_pcm(buf, n, &fade) && fade <= 0) return;
        pcm += n;
        samples -= n;
    }
}

static void play_silence(int ms)
{
    static int16_t zero[256];
    int samples = SAMPLE_RATE * ms / 1000;
    while (samples > 0) {
        int n = samples > 256 ? 256 : samples;
        out_write(zero, n * sizeof(int16_t));
        samples -= n;
    }
}

/* ---- voices: the built-in one, or a voice pack from the card ----
   pack file: "DCV1", u32 clip count, count x (u32 offset, u32 length), PCM (16 kHz mono s16le) */
typedef struct { uint32_t off, len; } clip_ent_t;
static const uint8_t    *s_vbase;          /* NULL = built-in */
static const clip_ent_t *s_vtab;
static uint32_t          s_vcount;         /* clips in the pack */
static char              s_vlang[4] = "en"; /* language of the voice: "en", "cs", "id" */
static uint8_t          *s_vpack;          /* PSRAM copy of the pack */
static char              s_vname[40];

static void voice_load(const char *name)
{
    if (!strcmp(name, s_vname) && (s_vbase || !name[0])) return;
    uint8_t *old = s_vpack;
    s_vbase = NULL; s_vtab = NULL; s_vpack = NULL;
    strcpy(s_vlang, "en");
    free(old);
    snprintf(s_vname, sizeof(s_vname), "%s", name);
    if (!name[0]) { ESP_LOGI(TAG, "Voice: built-in"); return; }

    char path[80];
    snprintf(path, sizeof(path), SD_MOUNT "/voices/%s.pcm", name);
    FILE *f = fopen(path, "rb");
    if (!f) { ESP_LOGW(TAG, "Voice %s: no file on the card, using the built-in voice", name); return; }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *buf = size > 8 && size < 4 * 1024 * 1024 ? heap_caps_malloc(size, MALLOC_CAP_SPIRAM) : NULL;
    bool ok = buf && fread(buf, 1, size, f) == (size_t)size;
    fclose(f);
    /* DCV1: English. DCV2: + 4-byte language code */
    bool v2 = ok && !memcmp(buf, "DCV2", 4);
    ok = ok && (v2 || !memcmp(buf, "DCV1", 4));
    uint32_t n = ok ? *(uint32_t *)(buf + 4) : 0;
    char lang[4] = "en";
    if (ok && v2) { memcpy(lang, buf + 8, 3); lang[3] = 0; }
    size_t tab_at = v2 ? 12 : 8, hdr = tab_at + (size_t)n * 8;
    uint32_t max = !strcmp(lang, "cs") ? CS_COUNT : !strcmp(lang, "id") ? ID_COUNT : CLIP_COUNT;
    if (ok && strcmp(lang, "en") && !sp_supported(lang)) ok = false;
    ok = ok && n > 0 && n <= max && hdr < (size_t)size;   /* older packs: missing words are skipped / built-in */
    const clip_ent_t *tab = ok ? (const clip_ent_t *)(buf + tab_at) : NULL;
    for (uint32_t i = 0; ok && i < n; i++)
        if ((uint64_t)tab[i].off + tab[i].len > (uint64_t)(size - hdr)) ok = false;
    if (!ok) {
        ESP_LOGW(TAG, "Voice %s: not a valid voice pack for this firmware", name);
        free(buf);
        return;
    }
    s_vpack = buf;
    s_vtab = tab;
    s_vcount = n;
    memcpy(s_vlang, lang, 4);
    s_vbase = buf + hdr;
    ESP_LOGI(TAG, "Voice: %s (%ld KB)", name, size / 1024);
}

static bool foreign(void) { return strcmp(s_vlang, "en") != 0; }

/* word n of a pack in another language (no built-in fallback: different word list) */
static void play_pack_word(int n)
{
    if (s_abort || !s_vbase || n < 0 || (uint32_t)n >= s_vcount) return;
    play((const int16_t *)(s_vbase + s_vtab[n].off), s_vtab[n].len / 2);
    play_silence(GAP_MS);
}
static bool sp_aborted(void) { return s_abort; }
static void sp_silence(int ms) { play_silence(ms); }
static const sp_out_t SP_OUT = { play_pack_word, sp_silence, sp_aborted };

static void play_clip(voice_clip_t c)
{
    if (s_abort) return;
    if (s_vbase && (uint32_t)c < s_vcount) {
        play((const int16_t *)(s_vbase + s_vtab[c].off), s_vtab[c].len / 2);
    } else {
        const int16_t *pcm = (const int16_t *)(voice_pcm_start + voice_clip_tab[c].off);
        play(pcm, voice_clip_tab[c].len / 2);
    }
    play_silence(GAP_MS);
}

/* Two soft bell-like tones (E6 -> C6) with exponential decay. */
static void play_chime(void)
{
    static int16_t buf[256];
    const float notes[2] = { 1318.5f, 1046.5f };
    const int len = SAMPLE_RATE * 55 / 100;          /* 0.55 s per note */
    int fade = -1;
    for (int k = 0; k < 2 && !(s_abort && fade == 0); k++) {
        float ph = 0, dph = 2.0f * (float)M_PI * notes[k] / SAMPLE_RATE;
        for (int i = 0; i < len;) {
            int n = 0;
            for (; n < 256 && i < len; n++, i++) {
                float t = (float)i / SAMPLE_RATE;
                float env = expf(-5.0f * t) * (i < 80 ? i / 80.0f : 1.0f);
                float v = sinf(ph) + 0.3f * sinf(2 * ph) + 0.1f * sinf(3 * ph);
                buf[n] = (int16_t)(v * env * 9000.0f);
                ph += dph;
                if (ph > 2 * (float)M_PI) ph -= 2 * (float)M_PI;
            }
            if (!write_pcm(buf, n, &fade) && fade <= 0) break;
        }
    }
    if (!s_abort) play_silence(250);
}

/* ---------------- sound files from the microSD ---------------- */



/* buttons / taps stop announcements; the radio has its own Stop */
void audio_abort(void) { if (!s_in_radio) s_abort = true; }

/* streaming linear resampler: any rate, mono in -> 16 kHz mono out */
typedef struct {
    float   step, frac;
    int16_t prev, cur;
    int16_t out[512];
    int     on;
    uint32_t emitted, max_out;
    int     fade;                      /* samples left in the fade-out, -1 = none */
} rs_t;

#define FADE_SAMPLES (SAMPLE_RATE / 10)       /* 0.1 s fade when stopped */

static void rs_init(rs_t *r, uint32_t in_rate, float max_seconds)
{
    memset(r, 0, sizeof(*r));
    r->step = (float)in_rate / SAMPLE_RATE;
    r->max_out = max_seconds > 0 ? (uint32_t)(max_seconds * SAMPLE_RATE) : UINT32_MAX;   /* 0 = no limit */
    r->fade = -1;
}

static void rs_flush(rs_t *r)
{
    if (r->on) out_write(r->out, r->on * sizeof(int16_t));
    r->on = 0;
}

/* returns false when the length limit is reached or a stop has faded out */
static bool rs_push(rs_t *r, int16_t x)
{
    r->prev = r->cur;
    r->cur = x;
    while (r->frac <= 1.0f) {
        float v = r->prev + (r->cur - r->prev) * r->frac;
        if (s_abort && r->fade < 0) r->fade = FADE_SAMPLES;      /* stop pressed: fade out */
        if (r->fade >= 0) {
            v = v * r->fade / FADE_SAMPLES;
            if (r->fade-- == 0) return false;
        }
        r->out[r->on++] = (int16_t)v;
        r->frac += r->step;
        if (r->on == 512) {
            out_write(r->out, sizeof(r->out));
            r->on = 0;
        }
        if (++r->emitted >= r->max_out) return false;
    }
    r->frac -= 1.0f;
    return true;
}

/* WAV: 16-bit PCM, mono or stereo, 8-48 kHz */
static bool play_wav(const char *path, float max_s)
{
    FILE *f = fopen(path, "rb");
    if (!f) return false;

    uint8_t h[12];
    if (fread(h, 1, 12, f) != 12 || memcmp(h, "RIFF", 4) || memcmp(h + 8, "WAVE", 4)) {
        fclose(f);
        return false;
    }
    uint16_t fmt = 0, ch = 0, bits = 0;
    uint32_t rate = 0, data_len = 0;
    bool have_fmt = false, have_data = false;
    while (!have_data) {                         /* walk the chunks */
        uint8_t c[8];
        if (fread(c, 1, 8, f) != 8) break;
        uint32_t len = c[4] | c[5] << 8 | c[6] << 16 | (uint32_t)c[7] << 24;
        if (!memcmp(c, "fmt ", 4) && len >= 16) {
            uint8_t b[16];
            if (fread(b, 1, 16, f) != 16) break;
            fmt = b[0] | b[1] << 8;
            ch = b[2] | b[3] << 8;
            rate = b[4] | b[5] << 8 | b[6] << 16 | (uint32_t)b[7] << 24;
            bits = b[14] | b[15] << 8;
            have_fmt = true;
            fseek(f, len - 16 + (len & 1), SEEK_CUR);
        } else if (!memcmp(c, "data", 4)) {
            data_len = len;
            have_data = true;
        } else {
            fseek(f, len + (len & 1), SEEK_CUR);
        }
    }
    if (!have_fmt || !have_data || fmt != 1 || bits != 16 || ch < 1 || ch > 2 || rate < 8000 || rate > 48000) {
        ESP_LOGW(TAG, "%s: need 16-bit PCM WAV, mono/stereo, 8-48 kHz", path);
        fclose(f);
        return false;
    }

    EXT_RAM_BSS_ATTR static rs_t rs;
    static int16_t in[512 * 2];
    rs_init(&rs, rate, max_s);
    uint32_t frames = data_len / (2 * ch);
    bool go = true;
    while (go && frames) {
        uint32_t want = frames > 512 ? 512 : frames;
        size_t n = fread(in, 2 * ch, want, f);
        if (!n) break;
        frames -= n;
        for (size_t i = 0; go && i < n; i++)
            go = rs_push(&rs, ch == 2 ? (int16_t)(((int)in[2 * i] + in[2 * i + 1]) / 2) : in[i]);
    }
    rs_flush(&rs);
    fclose(f);
    return true;
}

/* MP3: any bitrate, mono/stereo, decoded with minimp3 */
/* MP3 decoder fed by a byte source: returns bytes read, 0 at the end */
typedef int (*src_read_t)(void *ctx, uint8_t *buf, int len);

static void send_req(uint8_t r);

static bool play_mp3_src(src_read_t rd, void *ctx, float max_s)
{
    const size_t IN_SZ = 16 * 1024;
    uint8_t *in = heap_caps_malloc(IN_SZ, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    mp3dec_t *dec = heap_caps_malloc(sizeof(mp3dec_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    int16_t *pcm = heap_caps_malloc(MINIMP3_MAX_SAMPLES_PER_FRAME * sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    EXT_RAM_BSS_ATTR static rs_t rs;
    bool ok = false, started = false, go = true;
    uint32_t rate = 0;
    if (!in || !dec || !pcm) goto out;

    mp3dec_init(dec);
    size_t have = 0;
    bool eof = false;
    while (go && !(s_abort && !started)) {
        if (!eof && have < IN_SZ / 2) {                      /* refill */
            int n = rd(ctx, in + have, (int)(IN_SZ - have));
            if (n <= 0) eof = true;
            else have += n;
        }
        if (have == 0) break;
        mp3dec_frame_info_t info;
        int samples = mp3dec_decode_frame(dec, in, (int)have, pcm, &info);
        if (info.frame_bytes == 0) {                          /* need more data / garbage */
            if (eof) break;
            if (have == IN_SZ) have = 0;                      /* no sync in a full buffer: drop */
            continue;
        }
        memmove(in, in + info.frame_bytes, have - info.frame_bytes);
        have -= info.frame_bytes;
        if (samples <= 0) continue;
        if (!started || (uint32_t)info.hz != rate) {          /* a stream may change rate */
            if (started) rs_flush(&rs);
            uint32_t emitted = started ? rs.emitted : 0, max_out = 0;
            rs_init(&rs, info.hz, max_s);
            if (started) { max_out = rs.max_out; rs.emitted = emitted; rs.max_out = max_out; }
            rate = info.hz;
            started = ok = true;
        }
        for (int i = 0; go && i < samples; i++)
            go = rs_push(&rs, info.channels == 2 ? (int16_t)(((int)pcm[2 * i] + pcm[2 * i + 1]) / 2) : pcm[i]);
    }
    if (started) rs_flush(&rs);
out:
    free(in);
    free(dec);
    free(pcm);
    return ok;
}

static int file_read(void *ctx, uint8_t *buf, int len) { return (int)fread(buf, 1, len, (FILE *)ctx); }

static bool play_mp3(const char *path, float max_s)
{
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    /* skip an ID3v2 tag (album art etc.) */
    uint8_t id3[10];
    if (fread(id3, 1, 10, f) == 10 && !memcmp(id3, "ID3", 3)) {
        uint32_t sz = (id3[6] & 0x7F) << 21 | (id3[7] & 0x7F) << 14 | (id3[8] & 0x7F) << 7 | (id3[9] & 0x7F);
        fseek(f, 10 + sz, SEEK_SET);
    } else {
        fseek(f, 0, SEEK_SET);
    }
    bool ok = play_mp3_src(file_read, f, max_s);
    if (!ok) ESP_LOGW(TAG, "%s: not a playable MP3", path);
    fclose(f);
    return ok;
}

static int radio_src(void *ctx, uint8_t *buf, int len) { return radio_stream_read(buf, len); }

static bool play_file(const char *path, float max_s)
{
    size_t l = strlen(path);
    bool ok = (l > 4 && !strcasecmp(path + l - 4, ".mp3")) ? play_mp3(path, max_s) : play_wav(path, max_s);
    if (ok) play_silence(200);
    return ok;
}

/* number 0..59 using the available word clips */
static void say_number(int n)
{
    if (n <= 23)                        { play_clip(CLIP_N0 + n); return; }
    switch (n) {
    case 25: play_clip(CLIP_N25); return;
    case 30: play_clip(CLIP_N30); return;
    case 35: play_clip(CLIP_N35); return;
    case 40: play_clip(CLIP_N40); return;
    case 45: play_clip(CLIP_N45); return;
    case 50: play_clip(CLIP_N50); return;
    case 55: play_clip(CLIP_N55); return;
    }
    int tens = n / 10 * 10, ones = n % 10;   /* e.g. 37 -> "thirty" "seven" */
    say_number(tens);
    if (ones) play_clip(CLIP_N0 + ones);
}

static void say_minutes(int m, bool h24)
{
    if (m == 0) {
        play_clip(h24 ? CLIP_HUNDRED : CLIP_OCLOCK);
    } else if (m < 10) {
        play_clip(CLIP_OH);
        play_clip(CLIP_N0 + m);
    } else {
        say_number(m);
    }
}

static bool codec_begin(int volume)
{
    if (!s_out) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_playing = true;
    s_abort = false;                       /* a stop only applies to the sound playing then */
    if (!s_ramp_on) esp_codec_dev_set_out_vol(s_out, HW_VOL(volume));
    s_vol_now = -1;
    gpio_set_level(PIN_PA_CTRL, 1);        /* amplifier on */
    play_silence(120);                     /* let it settle */
    return true;
}

static void codec_end(void)
{
    play_silence(200);                     /* flush the DMA buffer */
    gpio_set_level(PIN_PA_CTRL, 0);        /* amplifier off */
    esp_codec_dev_set_out_vol(s_out, 0);
    s_play_end_us = esp_timer_get_time() + 400000;
    s_playing = false;
    xSemaphoreGive(s_lock);
}

static void say_time(const struct tm *tm, bool h24)
{
    if (foreign()) { sp_time(s_vlang, &SP_OUT, tm); return; }
    play_clip(CLIP_IT_IS);
    if (h24) {
        say_number(tm->tm_hour);
        say_minutes(tm->tm_min, true);
    } else {
        int h = tm->tm_hour % 12;
        say_number(h == 0 ? 12 : h);
        say_minutes(tm->tm_min, false);
        play_clip(tm->tm_hour < 12 ? CLIP_AM : CLIP_PM);
    }
}

/* "3 degrees, cloudy, rain expected soon" (only with fresh weather data) */
static void say_weather(void)
{
    EXT_RAM_BSS_ATTR static weather_t w;  /* off the task stack, in PSRAM */
    weather_get(&w);
    if (!w.valid || time(NULL) - w.updated > 3 * 3600 || s_abort) return;
    if (foreign()) { sp_weather(s_vlang, &SP_OUT, &w); return; }

    play_silence(250);
    int t = (int)lroundf(w.temp);
    if (t < 0) { play_clip(CLIP_W_MINUS); t = -t; }
    if (t > 59) t = 59;
    say_number(t);
    play_clip(CLIP_W_DEGREES);
    play_silence(120);

    voice_clip_t cond;
    int c = w.code;
    if (c <= 1) cond = CLIP_W_CLEAR;
    else if (c == 2) cond = CLIP_W_PARTLY;
    else if (c == 3) cond = CLIP_W_CLOUDY;
    else if (c == 45 || c == 48) cond = CLIP_W_FOG;
    else if (c >= 51 && c <= 55) cond = CLIP_W_DRIZZLE;
    else if (c == 56 || c == 57 || c == 66 || c == 67) cond = CLIP_W_FREEZING;
    else if (c == 65 || c == 82) cond = CLIP_W_HEAVY_RAIN;
    else if (c >= 61 && c <= 63) cond = CLIP_W_RAIN;
    else if (c >= 71 && c <= 77) cond = CLIP_W_SNOW;
    else if (c == 80 || c == 81 || c == 85 || c == 86) cond = CLIP_W_SHOWERS;
    else if (c >= 95) cond = CLIP_W_STORM;
    else cond = CLIP_W_CLOUDY;
    play_clip(cond);

    if (!w.rain_now && w.rain_in_min > 0 && cond != CLIP_W_RAIN && cond != CLIP_W_HEAVY_RAIN) {
        play_silence(120);
        play_clip(CLIP_W_RAIN_SOON);
    }
}

/* "Good morning. It's 3 degrees, cloudy. Today's high is 6 degrees.
    Your next event is in 24 days. Have a nice day." */
static void briefing(void)
{
#if VOICE_HAS_BRIEFING
    const clock_settings_t *cfg = settings_ro();
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    if (!codec_begin(cfg->volume)) return;
    bool fl = foreign();
    play_silence(400);
    if (fl) sp_greeting(s_vlang, &SP_OUT, tm.tm_hour);
    else play_clip(tm.tm_hour < 12 ? CLIP_GOOD_MORNING : tm.tm_hour < 18 ? CLIP_GOOD_AFTERNOON : CLIP_GOOD_EVENING);
    play_silence(200);
    say_weather();
    EXT_RAM_BSS_ATTR static weather_t w;
    weather_get(&w);
    if (w.valid && !s_abort) {
        play_silence(200);
        int t = (int)lroundf(w.day[0].tmax);
        if (fl) sp_high(s_vlang, &SP_OUT, t);
        else {
            play_clip(CLIP_HIGH_TODAY);
            if (t < 0) { play_clip(CLIP_W_MINUS); t = -t; }
            say_number(t > 59 ? 59 : t);
            play_clip(CLIP_W_DEGREES);
        }
    }
    int days;
    if (!s_abort && event_next(cfg->events, EVENT_COUNT, &tm, &days) >= 0 && days <= 60) {
        play_silence(200);
        if (fl) sp_event(s_vlang, &SP_OUT, days);
        else if (days == 0) play_clip(CLIP_EVENT_TODAY);
        else if (days == 1) play_clip(CLIP_EVENT_TOMORROW);
        else { play_clip(CLIP_EVENT_IN); say_number(days > 59 ? 59 : days); play_clip(CLIP_DAYS); }
    }
    if (!s_abort) { play_silence(200); if (fl) sp_nice_day(s_vlang, &SP_OUT); else play_clip(CLIP_NICE_DAY); }
    codec_end();
#endif
}

/* custom sound from the card if available, otherwise the built-in chime */
static void sound_or_chime(const char *path, float max_s)
{
    if (!(path && path[0] && play_file(path, max_s)) && !s_abort) play_chime();
}

static void announce(const struct tm *tm, const clock_settings_t *cfg)
{
    ESP_LOGI(TAG, "Announce %02d:%02d", tm->tm_hour, tm->tm_min);
    if (!codec_begin(cfg->volume)) return;
    if (cfg->ann_style != ANN_VOICE) {
        char path[64] = "";
        if (cfg->sd_chime) storage_find_sound(SD_MOUNT "/chime", path, sizeof(path));
        sound_or_chime(path, 15);
    }
    if (cfg->ann_style != ANN_CHIME) say_time(tm, cfg->h24);
    if (cfg->speak_weather & 1) say_weather();
    codec_end();
}

static void beeps(int volume, float freq, int ms, int count, int gap_ms);
static void beep(int volume, float freq, int ms) { beeps(volume, freq, ms, 1, 0); }

static void beeps(int volume, float freq, int ms, int count, int gap_ms)
{
    static int16_t buf[256];
    /* Keep the amplifier on between beeps and clicks: switching it off and on again
       for every volume step pops and crackles. */
    if (s_click_warm) {
        if (!s_ramp_on) esp_codec_dev_set_out_vol(s_out, HW_VOL(volume));
        s_abort = false;
    } else {
        if (!codec_begin(volume)) return;
        s_click_warm = true;
    }
    int bfade = -1;
    for (int k = 0; k < count; k++) {
    if (k) play_silence(gap_ms);
    int len = SAMPLE_RATE * ms / 1000;
    float ph = 0, dph = 2.0f * (float)M_PI * freq / SAMPLE_RATE;
    for (int i = 0; i < len;) {
        int n = 0;
        for (; n < 256 && i < len; n++, i++) {
            float env = i < 160 ? i / 160.0f : (i > len - 400 ? (len - i) / 400.0f : 1.0f);
            buf[n] = (int16_t)(sinf(ph) * env * 9000.0f);
            ph += dph;
            if (ph > 2 * (float)M_PI) ph -= 2 * (float)M_PI;
        }
        if (!write_pcm(buf, n, &bfade) && bfade <= 0) break;
    }
    }
    s_warm_until = esp_timer_get_time() + 1500000;    /* closed by the audio task when idle */
}

void audio_alarm_cycle(const struct tm *tm, int sound, const char *file)
{
    const clock_settings_t *cfg = settings_ro();
    int vol = cfg->volume < 50 ? 50 : cfg->volume;      /* alarms are never too quiet */
    if (!codec_begin(vol)) return;

    char path[80] = "";
    if (sound == 2) {                   /* internet radio, falls back to the chime */
        int st = (file && !strncmp(file, "radio:", 6)) ? atoi(file + 6) : 0;
        bool ok = radio_stream_open(st) && radio_stream_wait(8000) &&
                  play_mp3_src(radio_src, NULL, 60);
        if (!ok && !s_abort) play_chime();
        if (!s_abort) say_time(tm, cfg->h24);
        if (!s_abort && (cfg->speak_weather & 2)) say_weather();
        codec_end();
        return;
    }
    if (sound == 1) {
        if (file && file[0]) snprintf(path, sizeof(path), SD_MOUNT "/%s", file);
        if (!path[0] || !storage_file_exists(path)) storage_find_sound(SD_MOUNT "/alarm", path, sizeof(path));
    }
    sound_or_chime(path, 60);           /* stop/snooze cut everything at once */
    if (!s_abort) say_time(tm, cfg->h24);
    if (!s_abort && (cfg->speak_weather & 2)) say_weather();
    codec_end();
}

/* ---------------- scheduling ---------------- */

static bool is_due(int hour, int min, const clock_settings_t *c)
{
    if (c->ann_interval == 0) return false;
    if (c->ann_interval == 45) return min == 45;
    if (c->ann_interval > 60) return false;
    if (c->ann_interval == 60) return min == 0;
    return min % c->ann_interval == 0;
}

static bool is_quiet(int hour, const clock_settings_t *c)
{
    switch (c->quiet_mode) {
    case QUIET_NIGHT:
        if (!c->night_en) return false;
        if (c->night_sun) {                      /* night mode follows sunset/sunrise */
            weather_t w;
            weather_get(&w);
            time_t now = time(NULL);
            struct tm tm;
            localtime_r(&now, &tm);
            int m = tm.tm_hour * 60 + tm.tm_min;
            if (w.valid && w.sunrise_min >= 0 && w.sunset_min >= 0) return m < w.sunrise_min || m >= w.sunset_min;
        }
        return hour_in_range(hour, c->night_from, c->night_to);
    case QUIET_CUSTOM: return hour_in_range(hour, c->quiet_from, c->quiet_to);
    default:           return false;
    }
}

/* sleep sounds, generated: 0 rain (pink noise), 1 sea (brown noise in slow waves), 2 white noise */
static void play_noise(int kind)
{
    EXT_RAM_BSS_ATTR static int16_t blk[320];
    uint32_t x = 0x9E3779B9u;
    float b0 = 0, b1 = 0, b2 = 0, b3 = 0, b4 = 0, b5 = 0, b6 = 0, br = 0, lp = 0;
    uint32_t n = 0;
    radio_set_playing(true);
    while (!s_abort && radio_is_on() && !radio_sleep_due()) {
        int k = radio_noise_kind();                          /* switched with < > while playing */
        if (k < 0) break;                                    /* switched to a web station */
        if (k != kind) { kind = k; b0 = b1 = b2 = b3 = b4 = b5 = b6 = br = lp = 0; }
        for (int i = 0; i < 320; i++, n++) {
            x ^= x << 13; x ^= x >> 17; x ^= x << 5;
            float w = (int32_t)x * (1.0f / 2147483648.0f);
            float v;
            if (kind == 0) {                                  /* pink (Paul Kellet) */
                b0 = 0.99886f * b0 + w * 0.0555179f; b1 = 0.99332f * b1 + w * 0.0750759f;
                b2 = 0.96900f * b2 + w * 0.1538520f; b3 = 0.86650f * b3 + w * 0.3104856f;
                b4 = 0.55000f * b4 + w * 0.5329522f; b5 = -0.7616f * b5 - w * 0.0168980f;
                v = (b0 + b1 + b2 + b3 + b4 + b5 + b6 + w * 0.5362f) * 0.09f;
                b6 = w * 0.115926f;
                lp += (v - lp) * 0.6f;                        /* soften the hiss */
                v = lp;
            } else if (kind == 1) {                           /* brown noise, waves of ~10 s */
                br = (br + 0.02f * w) / 1.02f;
                float ph = (float)(n % (SAMPLE_RATE * 10)) / (SAMPLE_RATE * 10);
                float env = 0.25f + 0.75f * (0.5f - 0.5f * cosf(6.2831853f * ph));
                v = br * 3.2f * env;
            } else {
                v = w * 0.16f;
            }
            if (v > 0.95f) v = 0.95f;
            if (v < -0.95f) v = -0.95f;
            blk[i] = (int16_t)(v * 32767);
        }
        out_write(blk, sizeof(blk));
    }
    radio_set_playing(false);
}

/* plays the radio until it is stopped (Stop, sleep timer, alarm) */
static void play_radio(void)
{
    if (!radio_is_on()) return;
    s_in_radio = true;
    if (codec_begin(radio_volume())) {
        if (radio_noise_kind() >= 0) {
            play_noise(radio_noise_kind());
        } else if (radio_stream_wait(15000)) {
            radio_set_playing(true);
            play_mp3_src(radio_src, NULL, 0);
            radio_set_playing(false);
        }
        codec_end();
    }
    s_in_radio = false;
    xQueueReset(s_q);                   /* beeps / requests queued meanwhile are stale */
    radio_audio_ended();
}

/* a short sound that a button or tap may cut off (not the radio, which has its own Stop) */
bool audio_is_announcing(void) { return audio_is_playing() && !s_in_radio; }

void audio_radio_start(void) { send_req(REQ_RADIO); }
void audio_voice_reload(void) { send_req(REQ_VOICE); }
void audio_briefing(void)     { send_req(REQ_BRIEF); }
void audio_radio_stop(void)  { if (s_in_radio) s_abort = true; }
void audio_set_volume_now(int v)
{
    if (s_out && s_in_radio && !s_ramp_on) esp_codec_dev_set_out_vol(s_out, HW_VOL(v));
}

static void audio_task(void *arg)
{
    int last_key = -1;
    while (1) {
        uint8_t req = 0;
        xQueueReceive(s_q, &req, pdMS_TO_TICKS(s_click_warm ? 40 : 500));
        if (s_click_warm && req != REQ_CLICK && req != REQ_BEEP && req != REQ_BEEP3 &&
            (req || esp_timer_get_time() > s_warm_until)) {
            s_click_warm = false;                     /* idle, or a real sound: amplifier off */
            codec_end();
        }
        if (s_click_warm && !req) continue;           /* still warm: the codec (and its lock) is ours */

        const clock_settings_t *cfg = settings_ro();

        if (req == REQ_RADIO) { play_radio(); continue; }
        if (req == REQ_BRIEF) { if (!radio_is_on()) briefing(); continue; }
        if (req == REQ_VOICE) {                       /* load the chosen voice (not while a sound plays) */
            xSemaphoreTake(s_lock, portMAX_DELAY);
            voice_load(settings_ro()->voice);
            xSemaphoreGive(s_lock);
            continue;
        }
        if (req == REQ_CLICK) {
            /* the amplifier stays on for 1.5 s after a click, so quick taps click at once
               instead of each waiting for the amplifier to start and stop */
            s_click_pending = false;
            if (radio_is_on() || s_in_radio) continue;
            if (!s_click_warm) {
                if (!codec_begin(cfg->volume / 2 + 5)) continue;
                s_click_warm = true;
            }
            s_abort = false;
            static int16_t cbuf[SAMPLE_RATE * 22 / 1000];
            const int len = (int)(sizeof(cbuf) / sizeof(cbuf[0]));
            for (int i = 0; i < len; i++) {
                float env = i < 40 ? i / 40.0f : (i > len - 120 ? (len - i) / 120.0f : 1.0f);
                cbuf[i] = (int16_t)(sinf(2.0f * (float)M_PI * 2400.0f * i / SAMPLE_RATE) * env * 9000.0f);
            }
            int f = -1;
            write_pcm(cbuf, len, &f);
            s_warm_until = esp_timer_get_time() + 1500000;
            continue;
        }
        int bvol = s_beep_vol >= 0 ? s_beep_vol : cfg->volume;
        if (req == REQ_BEEP || req == REQ_BEEP3) s_beep_vol = -1;
        if (req == REQ_BEEP3) { if (!radio_is_on()) beeps(bvol, 880.0f, 70, 3, 60); continue; }
        if (req == REQ_BEEP)  { if (!radio_is_on()) beep(bvol, 880.0f, 150); continue; }
        if (req == REQ_TIMER) {
            if (!alarm_is_ringing()) {
                for (int i = 0; i < 3; i++) beep(cfg->volume < 50 ? 50 : cfg->volume, 1318.5f, 350);
            }
            continue;
        }

        time_t now = time(NULL);
        struct tm tm;
        localtime_r(&now, &tm);
        if (!clocksave_trusted()) continue;          /* never announce a guessed time */

        if (req == REQ_ANNOUNCE) {
            announce(&tm, cfg);
            continue;
        }

        int key = tm.tm_yday * 1440 + tm.tm_hour * 60 + tm.tm_min;
        if (key != last_key && tm.tm_sec < 5 && is_due(tm.tm_hour, tm.tm_min, cfg)) {
            last_key = key;
            if (!cfg->ann_mute && !is_quiet(tm.tm_hour, cfg) && !alarm_is_ringing() && !update_busy()) announce(&tm, cfg);
        }
    }
}

static void send_req(uint8_t r)
{
    if (s_q) xQueueSend(s_q, &r, 0);
}

void audio_announce_now(void) { send_req(REQ_ANNOUNCE); }
void audio_beep(void)         { send_req(REQ_BEEP); }
void audio_beep_max(void)     { if (s_in_radio) s_mix_pos = 0; else send_req(REQ_BEEP3); }
void audio_click(void)        { if (!s_click_pending) { s_click_pending = true; send_req(REQ_CLICK); } }
void audio_timer_done(void)   { radio_stop(); send_req(REQ_TIMER); }

esp_err_t audio_init(void)
{
    esp_err_t err = codec_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Audio disabled (%s)", esp_err_to_name(err));
        return err;
    }
    s_lock = xSemaphoreCreateMutex();
    s_q = xQueueCreate(4, sizeof(uint8_t));
    if (xTaskCreate(audio_task, "audio", 6144, NULL, 6, NULL) != pdPASS)   /* above LVGL: no dropouts */
        ESP_LOGE(TAG, "audio task: out of memory");
    ESP_LOGI(TAG, "Audio ready (%d voice clips)", CLIP_COUNT);
    audio_voice_reload();                        /* voice pack from the card, if chosen */
    return ESP_OK;
}
