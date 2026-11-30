#pragma once
/* Generated: Piper TTS (en_US lessac medium), 16 kHz mono s16le */
#include <stdint.h>

typedef enum {
    CLIP_IT_IS,
    CLIP_OCLOCK,
    CLIP_HUNDRED,
    CLIP_AM,
    CLIP_PM,
    CLIP_OH,
    CLIP_N0,
    CLIP_N1,
    CLIP_N2,
    CLIP_N3,
    CLIP_N4,
    CLIP_N5,
    CLIP_N6,
    CLIP_N7,
    CLIP_N8,
    CLIP_N9,
    CLIP_N10,
    CLIP_N11,
    CLIP_N12,
    CLIP_N13,
    CLIP_N14,
    CLIP_N15,
    CLIP_N16,
    CLIP_N17,
    CLIP_N18,
    CLIP_N19,
    CLIP_N20,
    CLIP_N21,
    CLIP_N22,
    CLIP_N23,
    CLIP_N25,
    CLIP_N30,
    CLIP_N35,
    CLIP_N40,
    CLIP_N45,
    CLIP_N50,
    CLIP_N55,
    CLIP_W_DEGREES,
    CLIP_W_MINUS,
    CLIP_W_CLEAR,
    CLIP_W_PARTLY,
    CLIP_W_CLOUDY,
    CLIP_W_FOG,
    CLIP_W_DRIZZLE,
    CLIP_W_RAIN,
    CLIP_W_HEAVY_RAIN,
    CLIP_W_SNOW,
    CLIP_W_SHOWERS,
    CLIP_W_STORM,
    CLIP_W_FREEZING,
    CLIP_W_RAIN_SOON,
    CLIP_COUNT
} voice_clip_t;

static const struct { uint32_t off, len; } voice_clip_tab[CLIP_COUNT] = {
    {       0,  12728 },  /* IT_IS */
    {   12728,  19692 },  /* OCLOCK */
    {   32420,  15966 },  /* HUNDRED */
    {   48386,  12906 },  /* AM */
    {   61292,  18270 },  /* PM */
    {   79562,  11942 },  /* OH */
    {   91504,  14938 },  /* N0 */
    {  106442,  12236 },  /* N1 */
    {  118678,  13556 },  /* N2 */
    {  132234,  12552 },  /* N3 */
    {  144786,  12458 },  /* N4 */
    {  157244,  13464 },  /* N5 */
    {  170708,  16762 },  /* N6 */
    {  187470,  13762 },  /* N7 */
    {  201232,  13466 },  /* N8 */
    {  214698,  17224 },  /* N9 */
    {  231922,  13918 },  /* N10 */
    {  245840,  17286 },  /* N11 */
    {  263126,  16824 },  /* N12 */
    {  279950,  19628 },  /* N13 */
    {  299578,  17766 },  /* N14 */
    {  317344,  17936 },  /* N15 */
    {  335280,  18780 },  /* N16 */
    {  354060,  20136 },  /* N17 */
    {  374196,  19022 },  /* N18 */
    {  393218,  20612 },  /* N19 */
    {  413830,  13286 },  /* N20 */
    {  427116,  20606 },  /* N21 */
    {  447722,  20848 },  /* N22 */
    {  468570,  21580 },  /* N23 */
    {  490150,  24908 },  /* N25 */
    {  515058,  13578 },  /* N30 */
    {  528636,  21624 },  /* N35 */
    {  550260,  13638 },  /* N40 */
    {  563898,  22158 },  /* N45 */
    {  586056,  15202 },  /* N50 */
    {  601258,  24692 },  /* N55 */
    {  625950,  20320 },  /* W_DEGREES */
    {  646270,  16940 },  /* W_MINUS */
    {  663210,  27264 },  /* W_CLEAR */
    {  690474,  29028 },  /* W_PARTLY */
    {  719502,  16046 },  /* W_CLOUDY */
    {  735548,  13970 },  /* W_FOG */
    {  749518,  15386 },  /* W_DRIZZLE */
    {  764904,  16276 },  /* W_RAIN */
    {  781180,  22156 },  /* W_HEAVY_RAIN */
    {  803336,  13998 },  /* W_SNOW */
    {  817334,  17738 },  /* W_SHOWERS */
    {  835072,  28444 },  /* W_STORM */
    {  863516,  26408 },  /* W_FREEZING */
    {  889924,  44118 },  /* W_RAIN_SOON */
};
