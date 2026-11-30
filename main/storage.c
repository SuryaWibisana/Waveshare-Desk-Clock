#include "storage.h"

#include <sys/stat.h>
#include <dirent.h>
#include <string.h>
#include <strings.h>
#include <stdio.h>
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"
#include "driver/sdmmc_host.h"

static const char *TAG = "storage";

/* microSD on SDMMC, 4-bit (pins from Waveshare's pinout) */
#define PIN_SD_CLK  GPIO_NUM_16
#define PIN_SD_CMD  GPIO_NUM_15
#define PIN_SD_D0   GPIO_NUM_17
#define PIN_SD_D1   GPIO_NUM_18
#define PIN_SD_D2   GPIO_NUM_13
#define PIN_SD_D3   GPIO_NUM_14

static sdmmc_card_t *s_card;

void storage_init(void)
{
    esp_vfs_fat_sdmmc_mount_config_t mcfg = {
        .format_if_mount_failed = false,
        .max_files = 4,
        .allocation_unit_size = 16 * 1024,
    };
    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
    slot.width = 4;
    slot.clk = PIN_SD_CLK;
    slot.cmd = PIN_SD_CMD;
    slot.d0 = PIN_SD_D0;
    slot.d1 = PIN_SD_D1;
    slot.d2 = PIN_SD_D2;
    slot.d3 = PIN_SD_D3;
    slot.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;

    esp_err_t err = esp_vfs_fat_sdmmc_mount(SD_MOUNT, &host, &slot, &mcfg, &s_card);
    if (err != ESP_OK) {
        s_card = NULL;
        ESP_LOGI(TAG, "No microSD card (%s)", esp_err_to_name(err));
        return;
    }
    char p[64];
    ESP_LOGI(TAG, "microSD mounted, %lu MB, chime: %s", (unsigned long)storage_size_mb(),
             storage_find_sound(SD_MOUNT "/chime", p, sizeof(p)) ? p : "none");
}

bool storage_mounted(void) { return s_card != NULL; }

uint32_t storage_size_mb(void)
{
    if (!s_card) return 0;
    return (uint32_t)(((uint64_t)s_card->csd.capacity * s_card->csd.sector_size) / (1024 * 1024));
}

bool storage_file_exists(const char *path)
{
    struct stat st;
    return s_card && stat(path, &st) == 0;
}

bool storage_find_sound(const char *base, char *out, size_t out_len)
{
    static const char *ext[] = { ".mp3", ".MP3", ".wav", ".WAV" };
    for (int i = 0; i < 4; i++) {
        snprintf(out, out_len, "%s%s", base, ext[i]);
        if (storage_file_exists(out)) return true;
    }
    out[0] = 0;
    return false;
}

int storage_list_sounds(char names[][40], int max)
{
    if (!s_card) return 0;
    DIR *d = opendir(SD_SOUNDS_DIR);
    if (!d) return 0;
    int n = 0;
    struct dirent *e;
    while (n < max && (e = readdir(d)) != NULL) {
        size_t l = strlen(e->d_name);
        if (l < 5 || l > 30) continue;
        const char *x = e->d_name + l - 4;
        if (strcasecmp(x, ".mp3") && strcasecmp(x, ".wav")) continue;
        memcpy(names[n], "sounds/", 7);               /* l <= 30, fits in 40 */
        memcpy(names[n] + 7, e->d_name, l + 1);
        n++;
    }
    closedir(d);
    return n;
}
