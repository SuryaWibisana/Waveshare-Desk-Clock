/* minimp3 (CC0, https://github.com/lieff/minimp3) - MP3 decoder implementation
 *
 * minimp3 normally keeps a 16 KB scratch buffer on the stack for every frame,
 * which overflows the small FreeRTOS task stacks (crackling + crash). We patch
 * it to use one buffer allocated once in PSRAM instead (only one sound plays
 * at a time - the audio code holds a lock).
 */
#include <stddef.h>
#include "esp_heap_caps.h"

static void *mp3_scratch(size_t sz)
{
    static void *buf;
    if (!buf) buf = heap_caps_malloc(sz, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) buf = heap_caps_malloc(sz, MALLOC_CAP_8BIT);
    return buf;
}

#define MINIMP3_SCRATCH_ALLOC(sz) mp3_scratch(sz)
#define MINIMP3_IMPLEMENTATION
#define MINIMP3_ONLY_MP3
#define MINIMP3_NO_SIMD
#include "minimp3.h"
