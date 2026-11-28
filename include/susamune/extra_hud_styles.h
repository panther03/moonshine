#ifndef MOONSHINE_EXTRA_HUD_STYLES_H
#define MOONSHINE_EXTRA_HUD_STYLES_H
#include "susamune/susamune_cfg.h"

#define MOONSHINE_HUD_STYLES_MAGIC 0x48554431u
#define MOONSHINE_HUD_STYLES_FLAG 0x80000000u
#define MOONSHINE_HUD_STYLES_SIZE 96u
#define MOONSHINE_HUD_STYLES_OFFSET (SUSAMUNE_SPLIT_STATS_CFG_OFFSET - 2u * MOONSHINE_HUD_STYLES_SIZE)
#define MOONSHINE_HUD_SWIM 0u
#define MOONSHINE_HUD_STAGE_DELTA 1u
#define MOONSHINE_LEVEL_SPLIT_COLOURS {{245,95,85}, {245,248,255}, {120,220,150}, {255,196,40}}
struct MoonshineHudStyles {
    unsigned int magic;
    unsigned char showStageDelta, reserved[3];
    struct SusamunePracticeDisplayStyle entries[2];
    unsigned char padding[16];
};
#define MOONSHINE_HUD_STYLES_PHYS ((struct MoonshineHudStyles *)(SUSAMUNE_MEM2_CFG_PHYS_BASE + MOONSHINE_HUD_STYLES_OFFSET))
#if defined(IS_EMULATOR) && IS_EMULATOR
#define MOONSHINE_HUD_STYLES_BASE (SUSAMUNE_DOLPHIN_RUNTIME_PPC_BASE + MOONSHINE_HUD_STYLES_OFFSET)
#else
#define MOONSHINE_HUD_STYLES_BASE (SUSAMUNE_MEM2_CFG_PPC_BASE + MOONSHINE_HUD_STYLES_OFFSET)
#endif
#define MOONSHINE_HUD_STYLES_STAGE ((struct MoonshineHudStyles *)MOONSHINE_HUD_STYLES_BASE)
#define MOONSHINE_HUD_STYLES_LIVE ((struct MoonshineHudStyles *)(MOONSHINE_HUD_STYLES_BASE + MOONSHINE_HUD_STYLES_SIZE))
typedef char moonshine_hud_styles_size[(sizeof(struct MoonshineHudStyles) == MOONSHINE_HUD_STYLES_SIZE && (MOONSHINE_HUD_STYLES_OFFSET & 31u) == 0) ? 1 : -1];

static inline int MoonshineHudStylesValid(const struct MoonshineHudStyles *s) {
    unsigned i;
    if (!s || s->magic != MOONSHINE_HUD_STYLES_MAGIC || s->showStageDelta > 1) return 0;
    for (i = 0; i < 2; ++i) {
        const struct SusamunePracticeDisplayStyle *value = &s->entries[i];
        if (value->x > 640 || value->y > 480 || value->scale < 50 || value->scale > 200 ||
            value->textBrightness < 25 || value->textBrightness > 200 ||
            (value->padding > 16 && value->padding != 255)) return 0;
    }
    return 1;
}

#if defined(__powerpc__) && !defined(MOONSHINE_HUD_STYLE_OWNER)
void MoonshineHudStylesInit(struct MoonshineHudStyles *s);
#else
#if !defined(__powerpc__)
static inline
#endif
void MoonshineHudStylesInit(struct MoonshineHudStyles *s) {
    static const unsigned char splitColors[][3] = MOONSHINE_LEVEL_SPLIT_COLOURS;
    unsigned i;
    unsigned char *bytes = (unsigned char *)s;
    for (i = 0; i < sizeof(*s); ++i) bytes[i] = 0;
    s->magic = MOONSHINE_HUD_STYLES_MAGIC;
    for (i = 0; i < 2; ++i) {
        struct SusamunePracticeDisplayStyle *style = &s->entries[i];
        style->x = i ? 262 : 300;
        style->y = i ? 412 : 180;
        style->scale = i ? 100 : 90;
        style->textA = 255;
        style->bgA = 185;
        style->textBrightness = 100;
        style->padding = 5;
    }
    bytes = (unsigned char *)s->entries[MOONSHINE_HUD_SWIM].rgb;
    for (i = 0; i < sizeof(s->entries[0].rgb); ++i) bytes[i] = 255;
    bytes = (unsigned char *)s->entries[MOONSHINE_HUD_STAGE_DELTA].rgb;
    for (i = 0; i < sizeof(splitColors); ++i) bytes[i] = ((const unsigned char *)splitColors)[i];
}
#endif
#endif
