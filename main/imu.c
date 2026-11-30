#include "imu.h"
#include "alarm.h"
#include "display.h"
#include "settings.h"

#include <math.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"

static const char *TAG = "imu";

#define QMI_ADDR_A      0x6B
#define QMI_ADDR_B      0x6A
#define REG_WHO_AM_I    0x00
#define REG_CTRL1       0x02
#define REG_CTRL2       0x03
#define REG_CTRL7       0x08
#define REG_AX_L        0x35
#define REG_TEMP_L      0x33
#define REG_RESET       0x60

#define LSB_PER_G       8192.0f   /* ±4 g range */
#define FLAT_LIMIT_G    0.55f     /* less than this in the screen plane = lying flat */
#define SNAP_DEG        30.0f     /* must be within ±30° of a quadrant to switch */
#define STABLE_MS       700

static i2c_master_dev_handle_t s_dev;
static volatile float s_angle;
static volatile bool  s_flat = true;
static volatile int   s_rot = -1;
static volatile bool  s_ok;
static volatile bool  s_facedown;
static volatile float s_az;

static esp_err_t wr(uint8_t reg, uint8_t val)
{
    uint8_t b[2] = { reg, val };
    return i2c_master_transmit(s_dev, b, 2, 100);
}

static esp_err_t rd(uint8_t reg, uint8_t *data, size_t len)
{
    return i2c_master_transmit_receive(s_dev, &reg, 1, data, len, 100);
}

static bool probe(i2c_master_bus_handle_t bus, uint8_t addr)
{
    i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = addr,
        .scl_speed_hz = 400000,
    };
    if (i2c_master_bus_add_device(bus, &cfg, &s_dev) != ESP_OK) return false;
    uint8_t id = 0;
    if (rd(REG_WHO_AM_I, &id, 1) == ESP_OK && id == 0x05) return true;
    i2c_master_bus_rm_device(s_dev);
    s_dev = NULL;
    return false;
}

static int quadrant(float rel)
{
    /* rel in 0..360 -> nearest multiple of 90 if close enough, else -1 */
    int q = (int)lroundf(rel / 90.0f) % 4;
    float diff = fabsf(rel - q * 90.0f);
    if (diff > 180) diff = 360 - diff;
    return diff <= SNAP_DEG ? q : -1;
}

static volatile float s_ax, s_ay, s_temp;
static volatile bool  s_dtap;

/* sensitivity 0 = low, 1 = medium, 2 = high: jolt in g that counts as a tap */
static float tap_threshold(int sens)
{
    static const float t[3] = { 0.20f, 0.10f, 0.05f };
    return t[(sens >= 0 && sens <= 2) ? sens : 1];
}

static void imu_task(void *arg)
{
    int cand = -1, stable_ms = 0, fd_ms = 0, tick = 0;
    float lx = 0, ly = 0, lz = 1;               /* low-pass (gravity) */
    int   tap_len = -1;                         /* samples above threshold, -1 = idle */
    int64_t first_tap_us = 0;
    bool  primed = false;

    while (1) {
        uint8_t raw[6];
        vTaskDelay(pdMS_TO_TICKS(10));           /* ~100 Hz */
        if (rd(REG_AX_L, raw, 6) != ESP_OK) continue;
        float ax = (int16_t)(raw[0] | raw[1] << 8) / LSB_PER_G;
        float ay = (int16_t)(raw[2] | raw[3] << 8) / LSB_PER_G;
        float az = (int16_t)(raw[4] | raw[5] << 8) / LSB_PER_G;

        if (!primed) { lx = ax; ly = ay; lz = az; primed = true; }
        lx += (ax - lx) * 0.05f;
        ly += (ay - ly) * 0.05f;
        lz += (az - lz) * 0.05f;

        const clock_settings_t *c = settings_ro();

        /* --- tap detection: a short jolt on top of gravity --- */
        float dx = ax - lx, dy = ay - ly, dz = az - lz;
        float jolt = sqrtf(dx * dx + dy * dy + dz * dz);
        int64_t now = esp_timer_get_time();

        /* --- shake: lots of strong movement within 2 s (stops an alarm) --- */
        {
            static int energy;                      /* decays, grows with strong jolts */
            energy += jolt > 0.6f ? 4 : 0;
            if (energy > 0) energy--;
            if (energy > 120) {                     /* ~1 s of real shaking */
                energy = 0;
                if (alarm_is_ringing()) alarm_shaken();
            }
        }
        if (tap_len < 0) {
            if (jolt > tap_threshold(c->tap_sens)) { tap_len = 0; s_dtap = true; }   /* any bump / pick-up wakes */
        } else if (jolt > tap_threshold(c->tap_sens) * 0.5f) {
            if (++tap_len > 8) tap_len = 100;                 /* long shake: not a tap */
        } else {
            if (tap_len <= 8) {
                int gap = (int)((now - first_tap_us) / 1000);
                if (first_tap_us && gap >= 100 && gap <= 700) { s_dtap = true; first_tap_us = 0; }
                else first_tap_us = now;
            } else {
                first_tap_us = 0;
            }
            tap_len = -1;
        }
        if (first_tap_us && now - first_tap_us > 700000) first_tap_us = 0;

        /* --- everything below runs at ~5 Hz on the smoothed values --- */
        if (++tick % 20) continue;
        s_ax = lx; s_ay = ly; s_az = lz;
        uint8_t t[2];
        if (rd(REG_TEMP_L, t, 2) == ESP_OK) s_temp = (int16_t)(t[0] | t[1] << 8) / 256.0f;

        /* face down: gravity along +Z (-Z if "reversed" is ticked), held for 1 s */
        bool down_now = c->facedown_inv ? lz < -0.8f : lz > 0.8f;
        if (down_now) {
            if (fd_ms < 1000) fd_ms += 200;
            if (fd_ms >= 1000) s_facedown = true;
        } else {
            fd_ms = 0;
            s_facedown = false;
        }

        float gxy = sqrtf(lx * lx + ly * ly);
        float ang = atan2f(ly, lx) * 180.0f / (float)M_PI;
        if (ang < 0) ang += 360;
        s_angle = ang;
        s_flat = gxy < FLAT_LIMIT_G;

        int q = -1;
        if (!s_flat) {
            float rel = ang - c->rot_ref;
            /* tested on the real board: this direction is correct unticked */
            if (!c->rot_reverse) rel = -rel;
            while (rel < 0) rel += 360;
            while (rel >= 360) rel -= 360;
            q = quadrant(rel);
        }
        if (q >= 0 && q == cand) {
            stable_ms += 200;
            if (stable_ms >= STABLE_MS) s_rot = q;
        } else {
            cand = q;
            stable_ms = 0;
        }
    }
}

void imu_init(void)
{
    i2c_master_bus_handle_t bus = display_get_i2c_bus();
    if (!bus || !(probe(bus, QMI_ADDR_A) || probe(bus, QMI_ADDR_B))) {
        ESP_LOGW(TAG, "QMI8658 not found, auto-rotate disabled");
        return;
    }
    wr(REG_RESET, 0xB0);
    vTaskDelay(pdMS_TO_TICKS(30));
    wr(REG_CTRL1, 0x40);      /* register address auto-increment */
    wr(REG_CTRL2, 0x15);      /* accel ±4 g, ~117 Hz */
    wr(REG_CTRL7, 0x01);      /* accelerometer on, gyro off */
    s_ok = true;
    if (xTaskCreateWithCaps(imu_task, "imu", 3072, NULL, 2, NULL, MALLOC_CAP_SPIRAM) != pdPASS)   /* PSRAM stack */
        ESP_LOGE(TAG, "imu task: out of memory");
    ESP_LOGI(TAG, "QMI8658 ready");
}

bool imu_present(void) { return s_ok; }

bool imu_get_angle(float *deg, bool *flat)
{
    if (!s_ok) return false;
    *deg = s_angle;
    *flat = s_flat;
    return true;
}

int imu_auto_rotation(void) { return s_ok ? s_rot : -1; }

bool imu_face_down(void) { return s_ok && s_facedown; }

float imu_get_z(void) { return s_az; }

void imu_get_accel(float *x, float *y, float *z) { *x = s_ax; *y = s_ay; *z = s_az; }
float imu_get_temp(void) { return s_temp; }
bool imu_take_double_tap(void) { bool d = s_dtap; s_dtap = false; return d; }
