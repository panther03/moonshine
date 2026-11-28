#include "susamune/kana_text.h"
#define MOONSHINE_HUD_STYLE_OWNER
#include "susamune/creation_extras.hxx"
#include "susamune/extra_hud_styles.h"
#include "susamune/split_stats.hxx"
#include "susamune/menu_palette.hxx"
#include "susamune/hud_editor_preview.hxx"
#include "susamune/gradient_motion.hxx"
#include "susamune/native_hud_precision.hxx"
#include "susamune/retail_input.hxx"

#include "Dolphin/mem.h"
#include "Dolphin/printf.h"
#include "Dolphin/string.h"
#include "JSystem/J2D/J2DPicture.hxx"
#include "SMS/Player/MarioGamePad.hxx"
#include "SMS/System/MarDirector.hxx"
#include "SMS/System/Application.hxx"
#include "susamune/glyphs.hxx"
#include "susamune/menu.hxx"
#include "susamune/menu_theme.hxx"
#include "susamune/japanese_ui.hxx"
#include "susamune/packed_text.hxx"
#include "susamune/rng_control.hxx"
#include "susamune/settings.hxx"

const char gCreationLettersLower[33] = "abcdefghijklmnopqrstuvwxyz.,!?-_";
const char gCreationLettersUpper[33] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ.,!?-_";
const char gCreationSymbols[33] = "0123456789+-*/=()[]<>!?:;'\"_#.&@";

namespace {

typedef JUtility::TColor Color;

const u32 kHudPaneTags[] = {
    't_ba', 'c_ba', 'r_ba', 'd_ba', 'm_ba', 's_ba', 'm_tx',
    '\0m_x', 'm_n1', 'm_n2', 'm_n3', 't_n1', 't_n2', 't_n3', 't_n4',
    't_n5', 't_n6', 't_n7', 't_n8', 't_n9', 't_n0', 't_c1', 't_c2',
    't_c3', 't_tx',
};
const u8 kHudPaneColors[] = {
    SUSAMUNE_CREATION_TIMER_BG, SUSAMUNE_CREATION_COIN_BG,
    SUSAMUNE_CREATION_RED_BG,
    SUSAMUNE_CREATION_BLUE_BG, SUSAMUNE_CREATION_LIVES_BG,
    SUSAMUNE_CREATION_SHINES_BG, SUSAMUNE_CREATION_LIFE_TEXT,
    SUSAMUNE_CREATION_LIFE_TEXT, SUSAMUNE_CREATION_LIFE_TEXT,
    SUSAMUNE_CREATION_LIFE_TEXT, SUSAMUNE_CREATION_LIFE_TEXT,
    SUSAMUNE_CREATION_TIMER_CHAR_FIRST + 0,
    SUSAMUNE_CREATION_TIMER_CHAR_FIRST + 1,
    SUSAMUNE_CREATION_TIMER_CHAR_FIRST + 2,
    SUSAMUNE_CREATION_TIMER_CHAR_FIRST + 3,
    SUSAMUNE_CREATION_TIMER_CHAR_FIRST + 4,
    SUSAMUNE_CREATION_TIMER_CHAR_FIRST + 5,
    SUSAMUNE_CREATION_TIMER_CHAR_FIRST + 6,
    SUSAMUNE_CREATION_TIMER_CHAR_FIRST + 7,
    SUSAMUNE_CREATION_TIMER_CHAR_FIRST + 8,
    SUSAMUNE_CREATION_TIMER_CHAR_FIRST + 9,
    SUSAMUNE_CREATION_TIMER_CHAR_FIRST + 10,
    SUSAMUNE_CREATION_TIMER_CHAR_FIRST + 11,
    SUSAMUNE_CREATION_TIMER_CHAR_FIRST + 12,
    SUSAMUNE_CREATION_TIMER_LABEL,
};
static_assert(sizeof(kHudPaneTags) / sizeof(kHudPaneTags[0]) ==
                  CreationExtras::HUD_PANE_COUNT,
              "HUD pane cache changed");
static_assert(sizeof(kHudPaneColors) / sizeof(kHudPaneColors[0]) ==
                  CreationExtras::HUD_PANE_COUNT,
              "HUD colour table changed");

constexpr char kNativeTimerNames[] =
    "Normal digit 1\0Normal digit 2\0Normal digit 3\0Normal digit 4\0"
    "Normal digit 5\0Normal digit 6\0Countdown digit 1\0Countdown digit 2\0"
    "Countdown digit 3\0Countdown digit 4\0Separator 1\0Separator 2\0Separator 3\0"
    "TIME image\0Background streak";

int nativeTimerColorSlot(int target) {
    return target < 14 ? SUSAMUNE_CREATION_TIMER_CHAR_FIRST + target
                       : SUSAMUNE_CREATION_TIMER_BG;
}

CreationStyle defaultNativeTimerStyle() {
    return CreationStyle{640, 480, 100, 255, 0, 0, 0, 0, 100, 0xff};
}

constexpr char kMenuText[] =
    "HUD\0FLUDD water\0Coin streak\0Red coin streak\0Blue coin streak\0"
    "Lives streak\0Shines streak\0Life counter\0CUSTOM TEXT\0"
    "Word 1 text\0Word 1 style\0Word 1 visible\0"
    "Word 2 text\0Word 2 style\0Word 2 visible\0"
    "Word 3 text\0Word 3 style\0Word 3 visible\0"
    "MOD MENU\0Menu colours\0Achievement popup\0"
    "System notifications\0IL PB popup\0Stage session counter\0Streak failure banner";

u8 sHudBeforeWarning[CreationExtras::HUD_PANE_COUNT][2][3];
u8 sWaterBeforeWarning[2][3];
bool sHudWarningApplied;
bool sHudWarningSnapshotValid;

struct HealthPaneState {
    J2DPicture *picture;
    Color white;
    Color black;
    bool visible;
    u8 alphaCopy;
};
struct HealthDrawState {
    HealthPaneState panes[19];
    J2DPane *root;
    J2DPane *group;
    J2DPane *background;
    u8 rootAlpha;
    u8 rootAlphaCopy;
    u8 groupAlphaCopy;
    u8 backgroundAlphaCopy;
    bool rootVisible;
    bool groupVisible;
    bool active;
};
HealthDrawState sHealthDraw __attribute__((section(".foxtrot.bss")));
static_assert(__builtin_offsetof(TGCConsole2, mHealthPoints) == 0x17C,
              "retail health picture pairs moved");

const u8 kHealthDefaults[2][3] = {{255, 255, 255}, {0, 255, 255}};

constexpr int packedEntries(const char *pool, u32 bytes) {
    int count = 1;
    for (u32 i = 0; i + 1 < bytes; i++)
        if (!pool[i]) count++;
    return count;
}
static_assert(packedEntries(kMenuText, sizeof(kMenuText)) ==
                  CreationExtras::MENU_ROW_COUNT,
              "Creation menu row table changed");
static_assert(packedEntries(kNativeTimerNames, sizeof(kNativeTimerNames)) == 15,
              "Sunshine timer colour table changed");

const char kWallkickNames[] =
    "1st\0" "2nd\0" "3rd\0" "4th\0" "5th\0" "6th\0" "Late";
const char kRolloutNames[] = "1f\0" "2f\0" "3f\0" "4f\0" "5f";
const char kGbTimingNames[] = "Early\0On time\0Late\0Check jump";
const char kButtslideNames[] = "Ready\0Waiting";
const char kSwimTimingNames[] = "0f\0" "1f\0" "2f\0" "3f\0" "4f\0" "5f\0" "6f or later";
const char kDeltaNames[] = "Behind\0Tied\0Ahead\0Gold";
const u8 kPracticeColors[] = {4, 7, 2, 7, 4};

const char *practiceColorNames(unsigned display) {
    if (display == SUSAMUNE_PRACTICE_DISPLAY_COUNT + MOONSHINE_HUD_SWIM) return kSwimTimingNames;
    if (display == SUSAMUNE_PRACTICE_DISPLAY_COUNT + MOONSHINE_HUD_STAGE_DELTA) return kDeltaNames;
    return display == 0 ? kGbTimingNames : display == 1 ? kWallkickNames : kButtslideNames;
}

inline int clampi(int value, int lo, int hi) {
    if (value < lo) return lo;
    if (value > hi) return hi;
    return value;
}

void copyRgb(u8 dst[3], const u8 src[3]) {
    for (int c = 0; c < 3; c++) dst[c] = src[c];
}

void saveRgb(u8 dst[3], const Color &src) {
    dst[0] = src.r;
    dst[1] = src.g;
    dst[2] = src.b;
}

void loadRgb(Color &dst, const u8 src[3]) {
    dst.r = src[0];
    dst.g = src[1];
    dst.b = src[2];
}

void makeRed(Color &dst) {
    dst.r = 255;
    dst.g = 0;
    dst.b = 0;
}

bool isRed(const Color &color) {
    return color.r == 255 && color.g == 0 && color.b == 0;
}

void snapshotWarningColors(J2DPicture *const *pictures) {
    for (u32 i = 0; i < CreationExtras::HUD_PANE_COUNT; i++) {
        J2DPicture *picture = pictures[i];
        if (!picture) continue;
        saveRgb(sHudBeforeWarning[i][0], picture->mColorMask);
        saveRgb(sHudBeforeWarning[i][1], picture->mColorOverlay);
    }
    if (!gpMarDirector || !gpMarDirector->mGCConsole) return;
    saveRgb(sWaterBeforeWarning[0],
            gpMarDirector->mGCConsole->mWaterLeftPanelColor);
    saveRgb(sWaterBeforeWarning[1],
            gpMarDirector->mGCConsole->mWaterRightPanelColor);
}

bool sameRgb(const u8 a[3], const u8 b[3]) {
    return a[0] == b[0] && a[1] == b[1] && a[2] == b[2];
}

void clampStyle(CreationStyle &style) {
    style.x = (u16)clampi(style.x, 0, 640);
    style.y = (u16)clampi(style.y, 0, 456);
    style.scale = (u8)clampi(style.scale, 50, 200);
    style.textBrightness = (u8)clampi(style.textBrightness, 25, 200);
    if (style.padding != 0xff)
        style.padding = (u8)clampi(style.padding, 0, 16);
}

void loadStyle(CreationStyle &style, const volatile void *source) {
    memcpy(&style, const_cast<const void *>(source), sizeof(style));
    clampStyle(style);
}

void storeStyle(volatile void *destination, const CreationStyle &style) {
    memcpy(const_cast<void *>(destination), &style, sizeof(style));
}

void loadMovementOverlay(
    CreationStyle &style, u8 (*rgb)[3], int colors,
    const volatile SusamuneMovementOverlayStyleCfg *source) {
    loadStyle(style, &source->x);
    memcpy(rgb, (const void *)source->rgb, colors * 3);
}

void storeMovementOverlay(
    volatile SusamuneMovementOverlayStyleCfg *destination,
    const CreationStyle &style, const u8 (*rgb)[3], int colors) {
    storeStyle(&destination->x, style);
    memcpy((void *)destination->rgb, rgb, colors * 3);
}

}  // namespace

CreationExtras &gCreationExtras = *reinterpret_cast<CreationExtras *>(
    SUSAMUNE_MEM2_CREATION_RUNTIME_PPC_BASE);
static_assert(sizeof(CreationExtras) <= SUSAMUNE_CREATION_RUNTIME_SIZE,
              "Creation extras exceed their MEM2 runtime window");

const char *wallkickDisplayLabel(int index) {
    return PackedText::at(kWallkickNames, index);
}

const char *practiceDisplayName(unsigned display) {
    if (display == SUSAMUNE_PRACTICE_DISPLAY_COUNT + MOONSHINE_HUD_SWIM) return Settings::name(SETTING_SWIM_DISPLAY);
    if (display == SUSAMUNE_PRACTICE_DISPLAY_COUNT + MOONSHINE_HUD_STAGE_DELTA) return Settings::name(SETTING_STAGE_DELTA);
    return display == 0 ? Settings::name(SETTING_GB_SKIP_DISPLAY) :
           display == 1 ? Settings::name(SETTING_JUMP_DISPLAY) : "Buttslide";
}

void formatPracticeDisplay(char *out, unsigned capacity, unsigned display,
                           unsigned color, unsigned frames, unsigned qf, float y, float v) {
#if defined(SUSAMUNE_VERSION_JP)
#define practiceFormat JapaneseUi::format
#else
#define practiceFormat snprintf
#endif
    JapaneseUi::TextBuffer translation;
    if (display == SUSAMUNE_PRACTICE_DISPLAY_COUNT + MOONSHINE_HUD_SWIM) {
        practiceFormat(out, capacity, "Swim %uf", frames);
    } else if (display == SUSAMUNE_PRACTICE_DISPLAY_GB) {
        practiceFormat(out, capacity, "%s %u%sf Y%.0f V%.1f",
            JapaneseUi::text(PackedText::at(kGbTimingNames, color), translation),
            frames, frames == 255 ? "+" : "", y, v);
    } else {
        const char frame[] = {static_cast<char>('0' + frames), 'f', 0};
        const bool jump = display == SUSAMUNE_PRACTICE_DISPLAY_JUMP;
        const char *label = jump ? color == 6 ? "Late" : frame : PackedText::at(kButtslideNames, color);
        practiceFormat(out, capacity, jump ? "%s qf%u" : "%s", JapaneseUi::text(label, translation), qf);
    }
#undef practiceFormat
}

namespace {
// Bit 7 keeps numeric/network identifiers on the Latin keyboard.
int keyboardPages(u8 page) { return !(page & 0x80) && JapaneseUi::available() ? 5 : 2; }
int keyboardCount(u8 page) { return (page & 0x7f) == 4 ? 27 : 32; }
void keyboardGlyph(u8 page, bool upper, unsigned index, char *out) {
    page &= 0x7f;
    out[0] = out[1] = out[2] = 0;
    if (index >= (unsigned)keyboardCount(page)) return;
    if (page < 2) {
        out[0] = (page ? gCreationSymbols : upper ? gCreationLettersUpper : gCreationLettersLower)[index];
    } else {
        const unsigned i = (page - 2) * 32 + index;
        if (i < 83) {
            out[0] = upper ? (char)0x83 : (char)0x82;
            out[1] = upper ? (char)(0x40 + i + (i >= 63)) : (char)(0x9f + i);
        } else {
            static const u8 punctuation[] = {0x5b,0x41,0x42,0x45,0x75,0x76,0x48,0x49};
            out[0] = (char)0x81; out[1] = punctuation[i - 83];
        }
    }
}
}

void drawCreationKeyboard(Menu *menu, const char *title, const char *text,
                          u8 pageIndex, bool uppercase, u8 cursor) {
    MenuTheme::panel(menu, 70, 164, 500, 262, title);
    const Color ink = MenuTheme::textColor(), muted = MenuTheme::textColor(true);
    if (text) {
        menu->fillBox(86, 201, 468, 24, Color(49, 110, 76, 255));
        menu->drawText(text, 98, 204, 14, 14, Color(255, 248, 209, 255));
    }
    const u8 page = (pageIndex & 0x7f) % keyboardPages(pageIndex);
    const int count = keyboardCount(page);
    for (int i = 0; i < count; ++i) {
        const int x = 112 + (i % 8) * 46, y = 232 + (i / 8) * 37;
        if (i == cursor) MenuTheme::selection(menu, x - 9, y - 5, 32, 29);
        char one[3]; keyboardGlyph(page, uppercase, i, one);
        menu->drawText(one, x, y, 18, 18, i == cursor ? Color(255,255,255,255) : ink);
    }
    menu->drawText("D-pad Select   A Type   B Delete   X Space",86,379,10,10,muted);
    char label[64];
    JapaneseUi::TextBuffer current, alternate;
    snprintf(label,sizeof(label),"L" SUSAMUNE_GLYPH_SLASH "R: %s %u/%u   Y: %s",
        JapaneseUi::text(page < 2 ? "English" : uppercase ? "Katakana" : "Hiragana", current),
        page < 2 ? page + 1 : page - 1, page < 2 ? 2u : 3u,
        page < 2 ? "a/A" : JapaneseUi::text(uppercase ? "Hiragana" : "Katakana", alternate));
    menu->drawText(label,86,392,10,10,muted);
    menu->drawText("START: Keep   " SUSAMUNE_GLYPH_X " " SUSAMUNE_GLYPH_AMP " START: Cancel   " SUSAMUNE_GLYPH_Z ": Clear",
                   86,407,10,10,ink);
}

bool updateCreationKeyboardText(TMarioGamePad *pad, char *text, u8 &length,
                                u8 capacity, u8 &pageIndex, bool &uppercase,
                                u8 &cursor) {
    return updateCreationKeyboardButtons(pad->mButtons.mRapidInput,text,length,
                                         capacity,pageIndex,uppercase,cursor);
}

bool updateCreationKeyboardButtons(u32 pressed, char *text, u8 &length,
                                   u8 capacity, u8 &pageIndex, bool &uppercase,
                                   u8 &cursor) {
    bool changed = false;
    const u8 mode = pageIndex & 0x80;
    u8 page = (pageIndex & 0x7f) % keyboardPages(pageIndex);
    int count = keyboardCount(page);
    cursor %= count;
    if (pressed & TMarioGamePad::DPAD_LEFT) cursor = (cursor + count - 1) % count;
    else if (pressed & TMarioGamePad::DPAD_RIGHT) cursor = (cursor + 1) % count;
    else if (pressed & TMarioGamePad::DPAD_UP) cursor = (cursor + count - 8) % count;
    else if (pressed & TMarioGamePad::DPAD_DOWN) cursor = (cursor + 8) % count;
    if (pressed & (TMarioGamePad::L | TMarioGamePad::R)) {
        const int pages = keyboardPages(pageIndex);
        page = (page + ((pressed & TMarioGamePad::L) ? pages - 1 : 1)) % pages;
        cursor = 0;
    }
    pageIndex = mode | page;
    if (pressed & TMarioGamePad::Y) uppercase = !uppercase;
    if ((pressed & TMarioGamePad::B) && length) {
        unsigned at = 0, last = 0;
        while (at < length) { last = at; const unsigned code = MoonshineKanaCode(text + at,length - at); at += code >= 128 ? 2 : 1; }
        length = last; text[length] = 0; changed = true;
    }
    char one[3] = {' ',0,0};
    if (pressed & TMarioGamePad::A) keyboardGlyph(page,uppercase,cursor,one);
    if ((pressed & (TMarioGamePad::X | TMarioGamePad::A)) && length <= capacity) {
        const unsigned bytes = one[1] ? 2 : 1;
        if (one[0] && bytes <= (unsigned)(capacity - length)) {
            for (unsigned i = 0; i < bytes; ++i) text[length++] = one[i];
            text[length] = 0; changed = true;
        }
    }
    return changed;
}

CreationStyle CreationExtras::defaultWordStyle(int index) {
    return CreationStyle{
        220, (u16)(80 + index * 42), 100, 255,
        0, 0, 0, 128, 100, 2,
    };
}

static CreationStyle defaultRecentIlStyle() {
    return CreationStyle{
        382, 92, 100, 255,
        12, 20, 34, 205, 100, 10,
    };
}

static CreationStyle defaultSavestateFeedbackStyle() {
    return CreationStyle{
        30, 418, 80, 255,
        0, 0, 0, 200, 100, 8,
    };
}

static CreationStyle defaultAchievementBannerStyle() {
    return CreationStyle{
        115, 96, 100, 255,
        0, 0, 0, 225, 100, 4,
    };
}

static CreationStyle defaultToastStyle() {
    return CreationStyle{
        20, 412, 100, 255,
        0, 0, 0, 200, 100, 6,
    };
}

static CreationStyle defaultPbBannerStyle() {
    return CreationStyle{
        320, 42, 100, 255,
        90, 58, 4, 230, 100, 10,
    };
}

static CreationStyle defaultStageSessionStyle() {
    return CreationStyle{
        570, 40, 100, 255,
        8, 12, 20, 210, 100, 8,
    };
}

CreationStyle CreationExtras::defaultWallkickStyle() {
    return CreationStyle{
        300, 106, 90, 255,
        0, 0, 0, 185, 100, 5,
    };
}

const CreationStyle &CreationExtras::defaultPracticeStyle(unsigned display) {
    static const CreationStyle styles[] = {
        {300, 106, 90, 255, 0, 0, 0, 185, 100, 5},
        {300, 132, 90, 255, 0, 0, 0, 185, 100, 5},
        {300, 156, 70, 255, 0, 0, 0, 128, 100, 2},
        {300, 180, 90, 255, 0, 0, 0, 185, 100, 5},
        {262, 412, 100, 255, 0, 0, 0, 185, 100, 5},
    };
    return styles[display];
}

__attribute__((section(".foxtrot.text"))) void CreationExtras::resetDefaults() {
    Creation::fillWhite(mColors, SUSAMUNE_CREATION_COLOR_COUNT);
    Creation::fillWhite(mDefaultColors, SUSAMUNE_CREATION_COLOR_COUNT);
    const u8 menuBg[] = {230, 230, 190};
    copyRgb(mColors[SUSAMUNE_CREATION_MENU_BG], menuBg);
    copyRgb(mDefaultColors[SUSAMUNE_CREATION_MENU_BG], menuBg);
    for (int word = 0; word < SUSAMUNE_CREATION_WORD_COUNT; word++) {
        mWordStyle[word] = defaultWordStyle(word);
        Creation::fillWhite(mWordRgb[word], SUSAMUNE_CREATION_WORD_CHARS);
        snprintf(mWords[word], SUSAMUNE_CREATION_WORD_TEXT_SIZE,
                 "Custom Text %d", word + 1);
        mWordLength[word] = (u8)strlen(mWords[word]);
        mWordVisible[word] = 0;
        mWordGradient[word] = 0x20;
    }
    mRecentIlStyle = defaultRecentIlStyle();
    Creation::fillWhite(mRecentIlRgb, 1);
    mSavestateFeedbackStyle = defaultSavestateFeedbackStyle();
    Creation::fillWhite(mSavestateFeedbackRgb, 1);
    mWallkickStyle = defaultWallkickStyle();
    Creation::fillWhite(mWallkickRgb, SUSAMUNE_WALLKICK_STYLE_COLOR_COUNT);
    mRolloutStyle = defaultWallkickStyle();
    Creation::fillWhite(mRolloutRgb, SUSAMUNE_ROLLOUT_STYLE_COLOR_COUNT);
    mDustStyle = defaultWallkickStyle();
    Creation::fillWhite(mDustRgb, SUSAMUNE_DUST_STYLE_COLOR_COUNT);
    MoonshineHudStylesInit(MOONSHINE_HUD_STYLES_LIVE);
    memset(mPracticeDisplays, 0, sizeof(mPracticeDisplays));
    for (unsigned i = 0; i < SUSAMUNE_PRACTICE_DISPLAY_COUNT; ++i) {
        storeStyle(&mPracticeDisplays[i].x, defaultPracticeStyle(i));
        Creation::fillWhite(mPracticeDisplays[i].rgb, SUSAMUNE_PRACTICE_DISPLAY_COLOR_COUNT);
    }
    mAchievementBannerStyle = defaultAchievementBannerStyle();
    mToastStyle = defaultToastStyle();
    mPbBannerStyle = defaultPbBannerStyle();
    mStageSessionStyle = defaultStageSessionStyle();
    MoonshineFailureStyleInit(&mFailureBanner);
    mNativeTimerStyle = defaultNativeTimerStyle();
    mNativeGradient = 0;
    mNativeTimerCustomMask = 0;
    memcpy(mHealthRgb, kHealthDefaults, sizeof(mHealthRgb));
    for (u32 i = 0; i < sizeof(mHudPictures) / sizeof(mHudPictures[0]); i++)
        mHudPictures[i] = nullptr;
    mHudScreen = nullptr;
    mColorStyle = CreationStyle{
        0xffff, 0xffff, 100, 255, 0, 0, 0, 0xff, 100, 0xff,
    };
    mPreviewPaneCount = 0;
    mPreviewVisible = 0;
    mEditor.reset();
    mEditTitle = nullptr;
    mEditMode = EDIT_NONE;
    mKeyboard = false;
    mUppercase = false;
    mKeyboardConfirm = 0;
    mColorPresent = 0;
    mColorPresentBeforeEdit = 0;
    mTimerLabelVisible = 1;
    mDirty = false;
    mDirtyBeforeEdit = false;
}

void CreationExtras::clampWord(int index) {
    CreationStyle &s = mWordStyle[index];
    clampStyle(s);
    mWordLength[index] = (u8)clampi(mWordLength[index], 0,
                                    SUSAMUNE_CREATION_WORD_CHARS);
    mWords[index][mWordLength[index]] = '\0';
    mWordVisible[index] = mWordVisible[index] ? 1 : 0;
}

void CreationExtras::adopt(const volatile SusamuneCreationCfg *src) {
    if (!src || src->magic != SUSAMUNE_CREATION_CFG_MAGIC ||
        src->version != SUSAMUNE_CREATION_CFG_VERSION) return;
    const u8 gradient = src->reservedAchievement0 & 7;
    mNativeGradient = (src->reservedAchievement0 & 0xf8) == 0xd0 && gradient <= 6
        ? gradient == 6 ? 0x40 : gradient : 0;
    for (int i = 0; i < SUSAMUNE_CREATION_COLOR_COUNT; i++) {
        if (src->colorPresent & SUSAMUNE_CREATION_COLOR(i))
            for (int c = 0; c < 3; c++) mColors[i][c] = src->rgb[i][c];
    }
    mColorPresent = src->colorPresent &
                    ((1u << SUSAMUNE_CREATION_COLOR_COUNT) - 1u);
    mNativeTimerCustomMask = 0;
    for (unsigned i = 0; i < 15; ++i)
        if (mColorPresent & SUSAMUNE_CREATION_COLOR(nativeTimerColorSlot(i)))
            mNativeTimerCustomMask |= 1u << i;
    if (src->healthStyleMagic == SUSAMUNE_CREATION_HEALTH_STYLE_MAGIC) {
        for (int i = 0; i < 2; ++i) {
            const u32 bit = SUSAMUNE_CREATION_COLOR(SUSAMUNE_CREATION_HEALTH_COLOR + i);
            if (src->colorPresent & bit) {
                memcpy(mHealthRgb[i], (const void *)src->healthRgb[i], 3);
                mColorPresent |= bit;
            }
        }
    }
    mColorPresent &=
        ~SUSAMUNE_CREATION_COLOR(SUSAMUNE_CREATION_LEGACY_WATER_TEXT) &
        ~SUSAMUNE_CREATION_COLOR(SUSAMUNE_CREATION_LEGACY_MARIO_HAT);
    if (src->timerLabelVisiblePresent)
        mTimerLabelVisible = src->timerLabelVisible ? 1 : 0;
    if (src->recentIlPositionPresent) {
        mRecentIlStyle.x = src->recentIlX;
        mRecentIlStyle.y = src->recentIlY;
        mRecentIlStyle.scale = src->recentIlScale;
        clampStyle(mRecentIlStyle);
    }
    if (src->reserved0 == SUSAMUNE_CREATION_RECENT_STYLE_MAGIC) {
        for (int c = 0; c < 3; c++)
            mRecentIlRgb[0][c] = src->recentIlTextRgb[c];
        mRecentIlStyle.textA = src->recentIlTextA;
        mRecentIlStyle.bgR = src->recentIlBgR;
        mRecentIlStyle.bgG = src->recentIlBgG;
        mRecentIlStyle.bgB = src->recentIlBgB;
        mRecentIlStyle.bgA = src->recentIlBgA;
        mRecentIlStyle.textBrightness = src->recentIlTextBrightness;
        mRecentIlStyle.padding = src->recentIlPadding;
        clampStyle(mRecentIlStyle);
    }
    if (src->savestateStyleMagic ==
        SUSAMUNE_CREATION_SAVESTATE_STYLE_MAGIC) {
        loadStyle(mSavestateFeedbackStyle, &src->savestateX);
        memcpy(mSavestateFeedbackRgb, (const void *)src->savestateTextRgb,
               sizeof(mSavestateFeedbackRgb));
    }
    if (src->achievementStyleMagic ==
        SUSAMUNE_CREATION_ACHIEVEMENT_STYLE_MAGIC) {
        mAchievementBannerStyle.x = src->achievementX;
        mAchievementBannerStyle.y = src->achievementY;
        mAchievementBannerStyle.scale = src->achievementScale;
        clampStyle(mAchievementBannerStyle);
    }
    if (src->stageSessionStyleMagic ==
        SUSAMUNE_CREATION_STAGE_SESSION_STYLE_MAGIC) {
        mStageSessionStyle.x = src->stageSessionX;
        mStageSessionStyle.y = src->stageSessionY;
        mStageSessionStyle.scale = src->stageSessionScale;
        clampStyle(mStageSessionStyle);
    }
    for (int word = 0; word < SUSAMUNE_CREATION_WORD_COUNT; word++) {
        const volatile SusamuneCreationWordCfg &in = src->words[word];
        loadStyle(mWordStyle[word], &in.x);
        mWordVisible[word] = in.visible;
        mWordLength[word] = in.length;
        memcpy(mWords[word], (const void *)in.text, sizeof(mWords[word]));
        memcpy(mWordRgb[word], (const void *)in.rgb, sizeof(mWordRgb[word]));
        const u8 gradient = in.reserved;
        const u8 motion = SusamuneWordMotion(gradient, src->stageSessionReserved, word);
        mWordGradient[word] = (gradient & 0x80) && (gradient & 7) <= 5 &&
            motion < GradientMotion::Count && ((gradient >> 5) & 3) <= 2
            ? GradientMotion::wordOptions(gradient & 7, (gradient >> 5) & 3, motion) : 0x20;
        clampWord(word);
    }
    mDirty = false;
}

void CreationExtras::stageInto(volatile SusamuneCreationCfg *dst) const {
    memset((void *)dst, 0, sizeof(*dst));
    dst->magic = SUSAMUNE_CREATION_CFG_MAGIC;
    dst->version = SUSAMUNE_CREATION_CFG_VERSION;
    dst->reserved0 = SUSAMUNE_CREATION_RECENT_STYLE_MAGIC;
    dst->colorPresent = mColorPresent;
    dst->healthStyleMagic = SUSAMUNE_CREATION_HEALTH_STYLE_MAGIC;
    memcpy((void *)dst->healthRgb, mHealthRgb, sizeof(mHealthRgb));
    dst->recentIlScale = mRecentIlStyle.scale;
    dst->recentIlX = mRecentIlStyle.x;
    dst->recentIlY = mRecentIlStyle.y;
    dst->recentIlPositionPresent = 1;
    dst->timerLabelVisible = mTimerLabelVisible;
    dst->timerLabelVisiblePresent = 1;
    memcpy((void *)dst->rgb, mColors, sizeof(mColors));
    // The word byte keeps its PR20 marker; its extra motion bit lives here.
    dst->stageSessionReserved = 0xa0;
    for (int word = 0; word < SUSAMUNE_CREATION_WORD_COUNT; word++) {
        volatile SusamuneCreationWordCfg &out = dst->words[word];
        storeStyle(&out.x, mWordStyle[word]);
        out.visible = mWordVisible[word]; out.length = mWordLength[word];
        memcpy((void *)out.text, mWords[word], sizeof(mWords[word]));
        memcpy((void *)out.rgb, mWordRgb[word], sizeof(mWordRgb[word]));
        const u8 options = mWordGradient[word];
        const u8 motion = GradientMotion::wordMotion(options);
        out.reserved = 0x80 | GradientMotion::wordStops(options) |
            (GradientMotion::wordSpeed(options) << 5) | ((motion & 3) << 3);
        dst->stageSessionReserved = SusamuneWordMotionExtra(dst->stageSessionReserved, word, motion);
    }
    for (int c = 0; c < 3; c++)
        dst->recentIlTextRgb[c] = mRecentIlRgb[0][c];
    dst->recentIlTextA = mRecentIlStyle.textA;
    dst->recentIlBgR = mRecentIlStyle.bgR;
    dst->recentIlBgG = mRecentIlStyle.bgG;
    dst->recentIlBgB = mRecentIlStyle.bgB;
    dst->recentIlBgA = mRecentIlStyle.bgA;
    dst->recentIlTextBrightness = mRecentIlStyle.textBrightness;
    dst->recentIlPadding = mRecentIlStyle.padding;
    dst->savestateStyleMagic = SUSAMUNE_CREATION_SAVESTATE_STYLE_MAGIC;
    storeStyle(&dst->savestateX, mSavestateFeedbackStyle);
    memcpy((void *)dst->savestateTextRgb, mSavestateFeedbackRgb,
           sizeof(mSavestateFeedbackRgb));
    dst->achievementStyleMagic =
        SUSAMUNE_CREATION_ACHIEVEMENT_STYLE_MAGIC;
    dst->reservedAchievement0 = 0xd0 | (mNativeGradient == 0x40 ? 6 : mNativeGradient);
    dst->achievementX = mAchievementBannerStyle.x;
    dst->achievementY = mAchievementBannerStyle.y;
    dst->achievementScale = mAchievementBannerStyle.scale;
    dst->stageSessionStyleMagic =
        SUSAMUNE_CREATION_STAGE_SESSION_STYLE_MAGIC;
    dst->stageSessionX = mStageSessionStyle.x;
    dst->stageSessionY = mStageSessionStyle.y;
    dst->stageSessionScale = mStageSessionStyle.scale;
}

void CreationExtras::adoptWallkick(
    const volatile SusamuneWallkickStyleCfg *src) {
    mFailureBanner.magic = 0;
    if (!src || src->magic != SUSAMUNE_WALLKICK_STYLE_MAGIC ||
        src->version == 0 || src->version > SUSAMUNE_WALLKICK_STYLE_VERSION)
        return;
    loadStyle(mWallkickStyle, &src->x);
    memcpy(&mFailureBanner, (const void *)src->reserved1, 8);
    memcpy(mWallkickRgb, (const void *)src->rgb, sizeof(mWallkickRgb));
    if (src->version >= 2 &&
        src->nativeTimerModesMagic == SUSAMUNE_NATIVE_TIMER_MODES_MAGIC &&
        !(src->nativeTimerCustomMask[0] & 0x80))
        mNativeTimerCustomMask = (u16)src->nativeTimerCustomMask[0] << 8 |
                                src->nativeTimerCustomMask[1];
    if (src->version >= 2 &&
        src->notificationStyleMagic == SUSAMUNE_NOTIFICATION_STYLE_MAGIC) {
        mToastStyle.x = src->toastX;
        mToastStyle.y = src->toastY;
        mToastStyle.scale = src->toastScale;
        mPbBannerStyle.x = src->pbPopupX;
        mPbBannerStyle.y = src->pbPopupY;
        mPbBannerStyle.scale = src->pbPopupScale;
        clampStyle(mToastStyle);
        clampStyle(mPbBannerStyle);
    }
}

void CreationExtras::stageWallkickInto(
    volatile SusamuneWallkickStyleCfg *dst) const {
    dst->magic = SUSAMUNE_WALLKICK_STYLE_MAGIC;
    dst->version = SUSAMUNE_WALLKICK_STYLE_VERSION;
    dst->reserved0 = 0;
    storeStyle(&dst->x, mWallkickStyle);
    memcpy((void *)dst->rgb, mWallkickRgb, sizeof(mWallkickRgb));
    dst->notificationStyleMagic = SUSAMUNE_NOTIFICATION_STYLE_MAGIC;
    dst->toastX = mToastStyle.x;
    dst->toastY = mToastStyle.y;
    dst->toastScale = mToastStyle.scale;
    dst->reservedNotification0 = 0;
    dst->pbPopupX = mPbBannerStyle.x;
    dst->pbPopupY = mPbBannerStyle.y;
    dst->pbPopupScale = mPbBannerStyle.scale;
    dst->nativeTimerModesMagic = SUSAMUNE_NATIVE_TIMER_MODES_MAGIC;
    dst->nativeTimerCustomMask[0] = (u8)(mNativeTimerCustomMask >> 8);
    dst->nativeTimerCustomMask[1] = (u8)mNativeTimerCustomMask;
    memcpy((void *)dst->reserved1, &mFailureBanner, 8);
}

void CreationExtras::adoptMovement(
    const volatile SusamuneMovementStyleCfg *src) {
    if (!src || src->magic != SUSAMUNE_MOVEMENT_STYLE_MAGIC ||
        src->version == 0 || src->version > SUSAMUNE_MOVEMENT_STYLE_VERSION)
        return;
    loadMovementOverlay(mRolloutStyle, mRolloutRgb,
                        SUSAMUNE_ROLLOUT_STYLE_COLOR_COUNT, &src->rollout);
    loadMovementOverlay(mDustStyle, mDustRgb,
                        SUSAMUNE_DUST_STYLE_COLOR_COUNT, &src->dust);
}

void CreationExtras::stageMovementInto(
    volatile SusamuneMovementStyleCfg *dst) const {
    memset((void *)dst, 0, sizeof(*dst));
    dst->magic = SUSAMUNE_MOVEMENT_STYLE_MAGIC;
    dst->version = SUSAMUNE_MOVEMENT_STYLE_VERSION;
    storeMovementOverlay(&dst->rollout, mRolloutStyle, mRolloutRgb,
                         SUSAMUNE_ROLLOUT_STYLE_COLOR_COUNT);
    storeMovementOverlay(&dst->dust, mDustStyle, mDustRgb,
                         SUSAMUNE_DUST_STYLE_COLOR_COUNT);
}

void CreationExtras::adoptPracticeDisplays(
    const volatile SusamunePracticeDisplayStyleCfg *src) {
    const bool valid = src && src->magic == SUSAMUNE_PRACTICE_DISPLAY_STYLE_MAGIC &&
        src->version == SUSAMUNE_PRACTICE_DISPLAY_STYLE_VERSION &&
        src->count == SUSAMUNE_PRACTICE_DISPLAY_COUNT;
    if (valid) {
        memcpy(mPracticeDisplays, (const void *)src->entries, sizeof(mPracticeDisplays));
        memcpy(reinterpret_cast<u8 *>(&mFailureBanner) + 8, (const void *)src->reserved, 12);
    } else {
        mFailureBanner.magic = 0;
    }
    if (!MoonshineFailureStyleValid(&mFailureBanner)) {
        MoonshineFailureStyleInit(&mFailureBanner);
        mFailureBanner.x = gSettings.get(SETTING_STREAK_FAILURE_X) * 20 + 12;
        mFailureBanner.y = gSettings.get(SETTING_STREAK_FAILURE_Y) * 20 + 7;
        mFailureBanner.scale = 50 + gSettings.get(SETTING_STREAK_FAILURE_SIZE) * 10;
    }
    clampStyle(*reinterpret_cast<CreationStyle *>(&mFailureBanner.x));
    if (!valid) return;
    static const SusamunePracticeDisplayStyle inherited = {
        300, 106, 90, 255, 0, 0, 0, 185, 100, 5,
        {{255, 255, 255}, {255, 255, 255}, {255, 255, 255}, {255, 255, 255},
         {255, 255, 255}, {255, 255, 255}, {255, 255, 255}}, {0, 0, 0},
    };
    for (unsigned i = 0; i < SUSAMUNE_PRACTICE_DISPLAY_COUNT; ++i) {
        clampStyle(*reinterpret_cast<CreationStyle *>(&mPracticeDisplays[i].x));
        memset(mPracticeDisplays[i].reserved, 0, sizeof(mPracticeDisplays[i].reserved));
        // Separate only untouched defaults inherited from the old shared display.
        if (memcmp(&mPracticeDisplays[i], &inherited, sizeof(inherited)) == 0)
            storeStyle(&mPracticeDisplays[i].x, defaultPracticeStyle(i));
    }
}

void CreationExtras::stagePracticeDisplaysInto(
    volatile SusamunePracticeDisplayStyleCfg *dst) const {
    memset((void *)dst, 0, sizeof(*dst));
    dst->magic = SUSAMUNE_PRACTICE_DISPLAY_STYLE_MAGIC;
    dst->version = SUSAMUNE_PRACTICE_DISPLAY_STYLE_VERSION;
    dst->count = SUSAMUNE_PRACTICE_DISPLAY_COUNT;
    memcpy((void *)dst->entries, mPracticeDisplays, sizeof(mPracticeDisplays));
    memcpy((void *)dst->reserved, reinterpret_cast<const u8 *>(&mFailureBanner) + 8, 12);
}

void CreationExtras::adoptNativeTimer(
    const volatile SusamuneNativeTimerStyleCfg *src) {
    mNativeTimerStyle = defaultNativeTimerStyle();
    const int x = gSettings.get(SETTING_NATIVE_TIMER_X);
    const int y = gSettings.get(SETTING_NATIVE_TIMER_Y);
    const int scale = gSettings.get(SETTING_NATIVE_TIMER_SCALE);
    mNativeTimerStyle.x += (clampi(x, 0, 32) - 16) * 10;
    mNativeTimerStyle.y += (clampi(y, 0, 24) - 12) * 10;
    mNativeTimerStyle.scale = 50 + clampi(scale, 0, 10) * 10;
    if (!src) return;
    if (src->present & SUSAMUNE_NATIVE_TIMER_PRESENT_X)
        mNativeTimerStyle.x = (u16)clampi(src->x, 0, 1280);
    if (src->present & SUSAMUNE_NATIVE_TIMER_PRESENT_Y)
        mNativeTimerStyle.y = (u16)clampi(src->y, 0, 960);
    if (src->present & SUSAMUNE_NATIVE_TIMER_PRESENT_SCALE)
        mNativeTimerStyle.scale = (u8)clampi(src->scale, 50, 200);
    if (src->present & SUSAMUNE_NATIVE_TIMER_PRESENT_ALPHA)
        mNativeTimerStyle.textA = src->textA;
    if (src->present & SUSAMUNE_NATIVE_TIMER_PRESENT_BRIGHTNESS)
        mNativeTimerStyle.textBrightness = (u8)clampi(src->textBrightness, 25, 200);
}

void applyPictureRgb(J2DPicture *picture, const u8 rgb[3], bool replaceHue) {
    loadRgb(picture->mColorMask, rgb);
    // Equal RGB endpoints replace texture hue; their alpha stays retail.
    if (replaceHue) loadRgb(picture->mColorOverlay, rgb);
}

void CreationExtras::stageNativeTimerInto(
    volatile SusamuneNativeTimerStyleCfg *dst) const {
    dst->x = mNativeTimerStyle.x;
    dst->y = mNativeTimerStyle.y;
    dst->scale = mNativeTimerStyle.scale;
    dst->textA = mNativeTimerStyle.textA;
    dst->textBrightness = mNativeTimerStyle.textBrightness;
    dst->present = SUSAMUNE_NATIVE_TIMER_PRESENT_ALL;
}

void CreationExtras::onStageSetup() {
    sHudWarningApplied = false;
    sHudWarningSnapshotValid = false;
    memset(mHudPictures, 0, sizeof(mHudPictures));
    mHudScreen = nullptr;
    if (!gpMarDirector || !gpMarDirector->mGCConsole ||
        !gpMarDirector->mGCConsole->mMainScreen) return;
    J2DScreen *screen = gpMarDirector->mGCConsole->mMainScreen;
    mHudScreen = screen;
    mPreviewPaneCount = 0;
    mPreviewVisible = 0;
    u32 captured = 0;
    for (u32 i = 0; i < HUD_PANE_COUNT; i++) {
        J2DPane *pane = screen->search(kHudPaneTags[i]);
        if (pane && pane->mTypeMagic == 'PIC1') {
            mHudPictures[i] = static_cast<J2DPicture *>(pane);
            const u32 bit = SUSAMUNE_CREATION_COLOR(kHudPaneColors[i]);
            if (!(captured & bit)) {
                const JUtility::TColor &original = mHudPictures[i]->mColorMask;
                mDefaultColors[kHudPaneColors[i]][0] = original.r;
                mDefaultColors[kHudPaneColors[i]][1] = original.g;
                mDefaultColors[kHudPaneColors[i]][2] = original.b;
                if (!(mColorPresent & bit))
                    copyRgb(mColors[kHudPaneColors[i]],
                            mDefaultColors[kHudPaneColors[i]]);
                captured |= bit;
            }
        }
    }

    const JUtility::TColor water[] = {
        gpMarDirector->mGCConsole->mWaterLeftPanelColor,
        gpMarDirector->mGCConsole->mWaterRightPanelColor,
    };
    for (int i = 0; i < 2; i++) {
        mWaterFillDefault[i][0] = water[i].r;
        mWaterFillDefault[i][1] = water[i].g;
        mWaterFillDefault[i][2] = water[i].b;
    }
    if (!(mColorPresent & SUSAMUNE_CREATION_COLOR(
              SUSAMUNE_CREATION_FLUDD_WATER))) {
        copyRgb(mDefaultColors[SUSAMUNE_CREATION_FLUDD_WATER],
                mWaterFillDefault[0]);
        copyRgb(mColors[SUSAMUNE_CREATION_FLUDD_WATER],
                mWaterFillDefault[0]);
    }

    // A same-scenario savestate may outlive a restart of this stage heap.
    snapshotWarningColors(mHudPictures);
    sHudWarningSnapshotValid = true;
    applyHud();
}

void CreationExtras::onSavestateLoaded() {
    if (!gpMarDirector || !gpMarDirector->mGCConsole ||
        gpMarDirector->mGCConsole->mMainScreen != mHudScreen) return;
    applyHud();
}

void CreationExtras::applyHud() {
    const bool warning = rngControlInvalidatesIl();
    if (warning) {
        if (!sHudWarningApplied) {
            snapshotWarningColors(mHudPictures);
            sHudWarningApplied = true;
            sHudWarningSnapshotValid = true;
        }
        for (u32 i = 0; i < HUD_PANE_COUNT; i++) {
            J2DPicture *picture = mHudPictures[i];
            if (!picture) continue;
            makeRed(picture->mColorMask);
            makeRed(picture->mColorOverlay);
        }
        if (!mTimerLabelVisible && mHudPictures[HUD_PANE_COUNT - 1])
            mHudPictures[HUD_PANE_COUNT - 1]->mIsVisible = false;
        if (gpMarDirector && gpMarDirector->mGCConsole) {
            makeRed(gpMarDirector->mGCConsole->mWaterLeftPanelColor);
            makeRed(gpMarDirector->mGCConsole->mWaterRightPanelColor);
        }
        return;
    }

    if (sHudWarningApplied) {
        for (u32 i = 0; i < HUD_PANE_COUNT; i++) {
            J2DPicture *picture = mHudPictures[i];
            if (!picture) continue;
            loadRgb(picture->mColorMask, sHudBeforeWarning[i][0]);
            loadRgb(picture->mColorOverlay, sHudBeforeWarning[i][1]);
        }
        if (gpMarDirector && gpMarDirector->mGCConsole) {
            loadRgb(gpMarDirector->mGCConsole->mWaterLeftPanelColor,
                    sWaterBeforeWarning[0]);
            loadRgb(gpMarDirector->mGCConsole->mWaterRightPanelColor,
                    sWaterBeforeWarning[1]);
        }
        sHudWarningApplied = false;
    } else if (sHudWarningSnapshotValid) {
        // A savestate made while assisted can restore red stage-heap panes
        // after the setting itself has been turned off.
        for (u32 i = 0; i < HUD_PANE_COUNT; i++) {
            J2DPicture *picture = mHudPictures[i];
            if (!picture || !isRed(picture->mColorMask) ||
                !isRed(picture->mColorOverlay)) continue;
            loadRgb(picture->mColorMask, sHudBeforeWarning[i][0]);
            loadRgb(picture->mColorOverlay, sHudBeforeWarning[i][1]);
        }
        if (gpMarDirector && gpMarDirector->mGCConsole &&
            isRed(gpMarDirector->mGCConsole->mWaterLeftPanelColor) &&
            isRed(gpMarDirector->mGCConsole->mWaterRightPanelColor)) {
            loadRgb(gpMarDirector->mGCConsole->mWaterLeftPanelColor,
                    sWaterBeforeWarning[0]);
            loadRgb(gpMarDirector->mGCConsole->mWaterRightPanelColor,
                    sWaterBeforeWarning[1]);
        }
    }

    for (u32 i = 0; i < HUD_PANE_COUNT; i++) {
        J2DPicture *picture = mHudPictures[i];
        if (!picture) continue;
        if (i == 0 || i >= 11) continue;  // Native timer colour is lent only during draw.
        if (!(mColorPresent &
              SUSAMUNE_CREATION_COLOR(kHudPaneColors[i]))) continue;
        const u8 *rgb = mColors[kHudPaneColors[i]];
        const u8 color = kHudPaneColors[i];
        applyPictureRgb(picture, rgb, i >= 11 ||
            (color >= SUSAMUNE_CREATION_TIMER_BG && color <= SUSAMUNE_CREATION_SHINES_BG));
    }

    if (!mTimerLabelVisible && mHudPictures[HUD_PANE_COUNT - 1])
        mHudPictures[HUD_PANE_COUNT - 1]->mIsVisible = false;

    if (!gpMarDirector || !gpMarDirector->mGCConsole ||
        !(mColorPresent & SUSAMUNE_CREATION_COLOR(
              SUSAMUNE_CREATION_FLUDD_WATER))) return;
    const u8 *rgb = mColors[SUSAMUNE_CREATION_FLUDD_WATER];
    JUtility::TColor *fill[] = {
        &gpMarDirector->mGCConsole->mWaterLeftPanelColor,
        &gpMarDirector->mGCConsole->mWaterRightPanelColor,
    };
    const bool original = sameRgb(
        rgb, mDefaultColors[SUSAMUNE_CREATION_FLUDD_WATER]);
    for (int i = 0; i < 2; i++) {
        fill[i]->r = original ? mWaterFillDefault[i][0] : rgb[0];
        fill[i]->g = original ? mWaterFillDefault[i][1] : rgb[1];
        fill[i]->b = original ? mWaterFillDefault[i][2] : rgb[2];
    }
}

void CreationExtras::update() {
    // The cached panes live in the stage heap. Do not follow them while that
    // heap is being torn down or rebuilt by the setup thread.
    if (!gpMarDirector || gpMarDirector->_260 == 0 ||
        gpMarDirector->mCurState != TMarDirector::STATE_NORMAL ||
        !gpMarDirector->mGCConsole ||
        gpMarDirector->mGCConsole->mMainScreen != mHudScreen) return;
    applyHud();
}

void CreationExtras::draw(Menu *menu) const {
    if (!menu) return;
    for (int i = 0; i < SUSAMUNE_CREATION_WORD_COUNT; i++) {
        if (!mWordVisible[i] || !mWordLength[i]) continue;
        Creation::drawTextBox(menu, mWordStyle[i], mWordRgb[i],
                              SUSAMUNE_CREATION_WORD_CHARS, mWords[i], false, 0xffff, mWordGradient[i]);
    }
}

bool CreationExtras::menuRowSeparator(int row) {
    return row == 0 || row == 8 || row == 18;
}

const char *CreationExtras::menuRowName(int row) {
    return row >= 0 && row < MENU_ROW_COUNT
               ? PackedText::at(kMenuText, row) : "";
}

const char *CreationExtras::menuRowValue(int row) const {
    if (row >= 9 && row <= 17) {
        const int local = row - 9;
        if (local % 3 == 2)
            return mWordVisible[local / 3] ? "On" : "Off";
    }
    return menuRowSeparator(row) ? "" : "Edit";
}

void CreationExtras::beginColorEditor(int first, int count, const char *title,
                                      const char *names) {
    if (editing()) return;
    if (first == SUSAMUNE_CREATION_TIMER_BG || first == SUSAMUNE_CREATION_TIMER_LABEL) {
        beginNativeTimerEditor();
        mEditor.selectTarget(first == SUSAMUNE_CREATION_TIMER_BG ? 15 : 14);
        return;
    }
    mDirtyBeforeEdit = mDirty;
    mColorPresentBeforeEdit = mColorPresent;
    mEditMode = EDIT_COLOR;
    mEditFirst = (u8)first;
    mEditCount = (u8)count;
    mEditTitle = title;
    mColorStyle.y = first >= SUSAMUNE_CREATION_COIN_BG &&
        first <= SUSAMUNE_CREATION_LIFE_TEXT && first != SUSAMUNE_CREATION_RED_BG
            ? 50 : 0xffff;
    if (first == SUSAMUNE_CREATION_MENU_BG) {
        mEditMode = EDIT_MENU_PALETTE;
        auto &palette = *MOONSHINE_MENU_PALETTE_LIVE;
        if (!(palette.custom & (1u << MENU_PAPER)))
            memcpy(palette.rgb[MENU_PAPER], menuBackground(), 3);
        mEditor.begin(&mColorStyle, palette.rgb, mColorBackup, MENU_COLOUR_COUNT,
                      MENU_COLOUR_COUNT, MenuPalette::names(), CreationEditor::CAP_TEXT_COLOR |
                      CreationEditor::CAP_COLOR_MODE | CreationEditor::CAP_RGB_ENABLES_CUSTOM,
                      &palette.custom);
        mEditor.selectTarget(1);
        mEditor.setOriginalColourSetting(SETTING_MENU_CUSTOM_BACKGROUND);
        mColorStyle.y = 0;
    } else {
    mEditor.begin(&mColorStyle, mColors + first, mColorBackup + first,
                  (u16)count, (u16)count, names ? names : title,
                  CreationEditor::CAP_TEXT_COLOR);
    }
}

bool CreationExtras::nativeTimerColorsEnabled() const {
    if (gSettings.getBool(SETTING_NATIVE_VERTICAL_GRADIENT) || GradientMotion::mode(true)) return true;
    for (unsigned i = 0; i < 15; ++i)
        if ((mNativeTimerCustomMask & (1u << i)) ||
            (mColorPresent & SUSAMUNE_CREATION_COLOR(nativeTimerColorSlot(i))))
            return true;
    return false;
}

const u8 *CreationExtras::nativeTimerRgb(const J2DPane *pane, bool *custom) const {
    if (rngControlInvalidatesIl()) return nullptr;
    for (unsigned i = 0; i < 15; ++i) {
        const unsigned picture = i == 14 ? 0 : i + 11;
        const unsigned slot = nativeTimerColorSlot(i);
        const bool flat = mNativeTimerCustomMask & (1u << i);
        if (mHudPictures[picture] == pane &&
            (flat || (mColorPresent & SUSAMUNE_CREATION_COLOR(slot)))) {
            if (custom) *custom = flat;
            return mColors[slot];
        }
    }
    return nullptr;
}

bool CreationExtras::nativeTimerGradient(const J2DPane *pane, u8 colors[2][3]) const {
    const bool vertical = gSettings.getBool(SETTING_NATIVE_VERTICAL_GRADIENT);
    const u8 motion = GradientMotion::mode(true);
    const bool expanded = NativeHudPrecision::normalDigits() == 7;
    if ((!vertical && !motion && !(expanded && mNativeGradient)) || rngControlInvalidatesIl())
        return false;
    for (unsigned i = 0; i < 13; ++i) {
        if (mHudPictures[11 + i] != pane) continue;
        const bool countdown = (i >= 6 && i < 10) || i == 12;
        if (countdown && !vertical && !motion) return false;
        if (expanded && !countdown && !vertical) {
            // Palette storage stays six digits; only the visible span grows.
            // Separators lie halfway between their neighbouring digit colours.
            static const u8 positions[] = {0, 2, 3, 4, 6, 7, 8, 10, 12};
            u8 palette[9][3];
            for (unsigned p = 0; p < 9; ++p) {
                const unsigned position = positions[p] * 5;
                const unsigned first = position / 12;
                const unsigned next = first < 5 ? first + 1 : first;
                const unsigned weight = position % 12;
                for (unsigned c = 0; c < 3; ++c)
                    palette[p][c] = (mColors[nativeTimerColorSlot(first)][c] * (12 - weight) +
                        mColors[nativeTimerColorSlot(next)][c] * weight + 6) / 12;
            }
            const unsigned slot = i == 10 ? 2 : i == 11 ? 5 :
                i < 2 ? i : i < 4 ? i + 1 :
                (i == 5 && NativeHudPrecision::extraDigit()) ? 8 : i + 2;
            GradientMotion::sample(palette, 9, slot, motion,
                motion ? GradientMotion::phase(true) : 0, colors[0]);
            copyRgb(colors[1], colors[0]);
        } else if (!motion) {
            if (!vertical) return false;
            copyRgb(colors[0], mColors[nativeTimerColorSlot(countdown ? 6 : 0)]);
            copyRgb(colors[1], mColors[nativeTimerColorSlot(countdown ? 9 : 5)]);
        } else {
            // Palette order follows the visible digits, including their separators.
            static const u8 order[] = {0, 1, 10, 2, 3, 11, 4, 5, 6, 7, 12, 8, 9};
            u8 palette[8][3];
            const unsigned first = countdown ? 8 : 0, count = countdown ? 5 : 8;
            unsigned slot = 0;
            for (unsigned p = 0; p < count; ++p) {
                copyRgb(palette[p], mColors[nativeTimerColorSlot(order[first + p])]);
                if (order[first + p] == i) slot = p;
            }
            const u16 phase = GradientMotion::phase(true);
            GradientMotion::sample(palette, count, vertical ? 0 : slot, motion, phase, colors[0]);
            GradientMotion::sample(palette, count, vertical ? count - 1 : slot, motion, phase, colors[1]);
        }
        return true;
    }
    return false;
}

bool CreationExtras::beginHudDraw(J2DScreen *screen) {
    if (sHealthDraw.active || !screen || screen != mHudScreen ||
        RetailInput::stageDirector() != gpMarDirector ||
        !gpMarDirector || !gpMarDirector->_260 || !gpMarDirector->mGCConsole)
        return false;
    TGCConsole2 *console = gpMarDirector->mGCConsole;
    if (console->mMainScreen != screen) return false;
    if (mEditMode == EDIT_COLOR && mEditor.editing() &&
        HudEditorPreview::beginDraw(console, mEditFirst)) return true;
    // Retail console mode selects the air palette even during its transitions.
    const u32 mode = reinterpret_cast<const u32 *>(console)[0x18 / 4];
    const bool preview = mEditMode == EDIT_HEALTH && mEditor.editing();
    const unsigned color = preview ? mEditFirst :
        (mode == 4 || mode == 5 || mode == 6 || mode == 8 || mode == 9);
    if (!preview && !(mColorPresent & SUSAMUNE_CREATION_COLOR(
                          SUSAMUNE_CREATION_HEALTH_COLOR + color))) return false;
    J2DPane *root = screen->search('\0l_0');
    J2DPane *label = screen->search('l_tx');
    J2DPane *group = screen->search('lm_0');
    J2DPane *background = screen->search('l_ba');
    if (!root || (!root->mIsVisible && !preview) || !label || label->mTypeMagic != 'PIC1' ||
        !group || !background)
        return false;
    for (unsigned i = 0; i < 19; ++i) {
        J2DPicture *picture = i == 18 ? static_cast<J2DPicture *>(label) :
            (i & 1) ? console->mHealthPoints[i / 2].mInactivePicture :
                      console->mHealthPoints[i / 2].mActivePicture;
        if (!picture || picture->mTypeMagic != 'PIC1') return false;
        sHealthDraw.panes[i].picture = picture;
    }
    sHealthDraw.root = root;
    sHealthDraw.group = group;
    sHealthDraw.background = background;
    sHealthDraw.rootAlpha = root->mAlpha;
    sHealthDraw.rootAlphaCopy = root->mAlphaCopy;
    sHealthDraw.rootVisible = root->mIsVisible;
    sHealthDraw.groupVisible = group->mIsVisible;
    sHealthDraw.groupAlphaCopy = group->mAlphaCopy;
    sHealthDraw.backgroundAlphaCopy = background->mAlphaCopy;
    sHealthDraw.active = true;
    for (unsigned i = 0; i < 19; ++i) {
        HealthPaneState &saved = sHealthDraw.panes[i];
        J2DPicture *picture = saved.picture;
        saved.white = picture->mColorMask;
        saved.black = picture->mColorOverlay;
        saved.visible = picture->mIsVisible;
        saved.alphaCopy = picture->mAlphaCopy;
        if (!(i & 1)) applyPictureRgb(picture, mHealthRgb[color], true);
        if (preview) picture->mIsVisible = !(i & 1);
    }
    if (preview) {
        root->mIsVisible = true;
        group->mIsVisible = true;
        root->mAlpha = 255;
    }
    return true;
}

void CreationExtras::endHudDraw() {
    HudEditorPreview::endDraw();
    if (!sHealthDraw.active) return;
    for (unsigned i = 0; i < 19; ++i) {
        const HealthPaneState &saved = sHealthDraw.panes[i];
        saved.picture->mColorMask = saved.white;
        saved.picture->mColorOverlay = saved.black;
        saved.picture->mIsVisible = saved.visible;
        saved.picture->mAlphaCopy = saved.alphaCopy;
    }
    sHealthDraw.root->mAlpha = sHealthDraw.rootAlpha;
    sHealthDraw.root->mAlphaCopy = sHealthDraw.rootAlphaCopy;
    sHealthDraw.root->mIsVisible = sHealthDraw.rootVisible;
    sHealthDraw.group->mIsVisible = sHealthDraw.groupVisible;
    sHealthDraw.group->mAlphaCopy = sHealthDraw.groupAlphaCopy;
    sHealthDraw.background->mAlphaCopy = sHealthDraw.backgroundAlphaCopy;
    sHealthDraw.active = false;
}

void CreationExtras::beginHealthEditor(bool underwater) {
    if (editing()) return;
    mDirtyBeforeEdit = mDirty;
    mColorPresentBeforeEdit = mColorPresent;
    mEditMode = EDIT_HEALTH;
    mEditFirst = underwater ? 1 : 0;
    mEditCount = 1;
    mEditTitle = underwater ? "Underwater air colour" : "Health colour";
    mColorStyle.y = 50;
    mEditor.begin(&mColorStyle, mHealthRgb + mEditFirst, mColorBackup, 1, 1,
                  mEditTitle, CreationEditor::CAP_TEXT_COLOR);
}

void CreationExtras::beginNativeTimerEditor() {
    if (editing()) return;
    mDirtyBeforeEdit = mDirty;
    mColorPresentBeforeEdit = mColorPresent;
    // Word scratch is idle while this editor owns the shared Creation editor.
    for (int i = 0; i < 15; ++i) {
        copyRgb(mWordBackup[i], mColors[nativeTimerColorSlot(i)]);
        copyRgb(mWordBackup[15 + i], mDefaultColors[nativeTimerColorSlot(i)]);
    }
    mEditFirst = 0;
    mEditCount = 15;
    mEditMode = EDIT_NATIVE_TIMER;
    mEditTitle = "Sunshine timer";
    mEditor.begin(&mNativeTimerStyle, mWordBackup, mWordBackup + 30, 15, 15,
                  kNativeTimerNames, CreationEditor::CAP_POSITION |
                  CreationEditor::CAP_SCALE | CreationEditor::CAP_TEXT_ALPHA |
                  CreationEditor::CAP_BRIGHTNESS | CreationEditor::CAP_TEXT_COLOR |
                  CreationEditor::CAP_OFFSET_POSITION | CreationEditor::CAP_COLOR_MODE |
                  CreationEditor::CAP_GRADIENT | CreationEditor::CAP_TIMER_GRADIENT,
                  &mNativeTimerCustomMask);
    mEditor.setGradientDirectionSetting(SETTING_NATIVE_VERTICAL_GRADIENT);
    mEditor.setGradientOptions(&mNativeGradient);
}

void CreationExtras::beginTimerCharacterEditor() {
    beginNativeTimerEditor();
}

void CreationExtras::restoreHudDefaults() {
    if (!gpMarDirector || gpMarDirector->_260 == 0 ||
        !gpMarDirector->mGCConsole ||
        gpMarDirector->mGCConsole->mMainScreen != mHudScreen) return;
    memcpy(mColors, mDefaultColors, sizeof(mColors));
    mColorPresent = (1u << SUSAMUNE_CREATION_COLOR_COUNT) - 1u;
    mColorPresent &= ~((((1u << 14) - 1u) << 9) | (1u << 2));
    mNativeTimerCustomMask = 0;
    mTimerLabelVisible = 1;
    applyHud();
    if (mHudPictures[HUD_PANE_COUNT - 1])
        mHudPictures[HUD_PANE_COUNT - 1]->mIsVisible = true;
}

__attribute__((section(".foxtrot.text"))) void CreationExtras::beginOverlayEditor(EditMode mode, unsigned display) {
    if (editing() || display >= sizeof(kPracticeColors)) return;
    struct Target { u16 style, rgb; u8 colors; };
#define OVERLAY_TARGET(style, rgb, count) {__builtin_offsetof(CreationExtras, style), __builtin_offsetof(CreationExtras, rgb), count}
    static const Target targets[] = {
        OVERLAY_TARGET(mRecentIlStyle, mRecentIlRgb, 1),
        OVERLAY_TARGET(mSavestateFeedbackStyle, mSavestateFeedbackRgb, 1),
        OVERLAY_TARGET(mWallkickStyle, mWallkickRgb, SUSAMUNE_WALLKICK_STYLE_COLOR_COUNT),
        OVERLAY_TARGET(mRolloutStyle, mRolloutRgb, SUSAMUNE_ROLLOUT_STYLE_COLOR_COUNT),
        OVERLAY_TARGET(mDustStyle, mDustRgb, SUSAMUNE_DUST_STYLE_COLOR_COUNT),
        OVERLAY_TARGET(mAchievementBannerStyle, mRecentIlRgb, 1),
        OVERLAY_TARGET(mToastStyle, mRecentIlRgb, 1),
        OVERLAY_TARGET(mPbBannerStyle, mRecentIlRgb, 1),
        OVERLAY_TARGET(mStageSessionStyle, mRecentIlRgb, 1),
    };
#undef OVERLAY_TARGET
    static const u8 settings[] = {SETTING_SAVESTATE_FEEDBACK, SETTING_WALLKICK_DISPLAY,
        SETTING_ROLLOUT_DISPLAY, SETTING_DUST_DISPLAY};
    static const char titles[] = "Achievement popup\0System notifications\0IL PB popup\0Stage session counter";
    CreationStyle *style;
    u8 (*rgb)[3];
    const char *names = nullptr;
    if (mode == EDIT_FAILURE_BANNER) {
        style = reinterpret_cast<CreationStyle *>(&mFailureBanner.x);
        rgb = mFailureBanner.rgb;
        mEditCount = 1;
        mEditTitle = "Streak failure banner";
    } else if (mode == EDIT_PRACTICE_DISPLAY) {
        SusamunePracticeDisplayStyle &cfg = display < SUSAMUNE_PRACTICE_DISPLAY_COUNT
            ? mPracticeDisplays[display] : MOONSHINE_HUD_STYLES_LIVE->entries[display - SUSAMUNE_PRACTICE_DISPLAY_COUNT];
        style = reinterpret_cast<CreationStyle *>(&cfg.x);
        rgb = cfg.rgb;
        mEditCount = kPracticeColors[display];
        mEditTitle = practiceDisplayName(display);
        names = practiceColorNames(display);
    } else {
        const Target &target = targets[mode - EDIT_RECENT_ILS];
        style = reinterpret_cast<CreationStyle *>(reinterpret_cast<u8 *>(this) + target.style);
        rgb = reinterpret_cast<u8 (*)[3]>(reinterpret_cast<u8 *>(this) + target.rgb);
        mEditCount = target.colors;
        mEditTitle = mode == EDIT_RECENT_ILS ? "Recent IL display" :
            mode <= EDIT_DUST ? Settings::name((SettingId)settings[mode - EDIT_SAVESTATE_FEEDBACK]) :
            PackedText::at(titles, mode - EDIT_ACHIEVEMENT_BANNER);
        if (mode >= EDIT_WALLKICK && mode <= EDIT_DUST)
            names = mode == EDIT_ROLLOUT ? kRolloutNames : kWallkickNames;
    }
    mDirtyBeforeEdit = mDirty;
    mEditMode = mode;
    mEditFirst = display;
    const bool positionOnly = mode >= EDIT_ACHIEVEMENT_BANNER && mode <= EDIT_STAGE_SESSION;
    mEditor.begin(style, rgb, mColorBackup, mEditCount, names ? mEditCount : 0, names,
        positionOnly ? CreationEditor::CAP_POSITION | CreationEditor::CAP_SCALE : CreationEditor::CAP_ALL);
}

void CreationExtras::beginRecentIlEditor() { beginOverlayEditor(EDIT_RECENT_ILS); }
void CreationExtras::beginSavestateFeedbackEditor() { beginOverlayEditor(EDIT_SAVESTATE_FEEDBACK); }
void CreationExtras::beginWallkickEditor() { beginOverlayEditor(EDIT_WALLKICK); }
void CreationExtras::beginRolloutEditor() { beginOverlayEditor(EDIT_ROLLOUT); }
void CreationExtras::beginDustEditor() { beginOverlayEditor(EDIT_DUST); }
void CreationExtras::beginPracticeDisplayEditor(unsigned display) { beginOverlayEditor(EDIT_PRACTICE_DISPLAY, display); }
void CreationExtras::beginAchievementBannerEditor() { beginOverlayEditor(EDIT_ACHIEVEMENT_BANNER); }
void CreationExtras::beginToastEditor() { beginOverlayEditor(EDIT_TOAST); }
void CreationExtras::beginPbBannerEditor() { beginOverlayEditor(EDIT_PB_BANNER); }
void CreationExtras::beginFailureBannerEditor() { beginOverlayEditor(EDIT_FAILURE_BANNER); }
void CreationExtras::beginStageSessionEditor() { beginOverlayEditor(EDIT_STAGE_SESSION); }

#pragma clang section text=".foxtrot.text"
void CreationExtras::drawFailureBanner(Menu *menu, const char *name, const char *status) const {
    const CreationStyle &style = *reinterpret_cast<const CreationStyle *>(&mFailureBanner.x);
    int titleSize = 15 * style.scale / 100;
    int statusSize = 13 * style.scale / 100;
    const int pad = style.padding == 0xff ? 0 : style.padding;
    while (titleSize > 8 && Creation::textWidth(name, titleSize) > 616 - pad * 2) --titleSize;
    while (statusSize > 8 && Creation::textWidth(status, statusSize) > 616 - pad * 2) --statusSize;
    const int titleWidth = Creation::textWidth(name, titleSize);
    const int statusWidth = Creation::textWidth(status, statusSize);
    const int width = titleWidth > statusWidth ? titleWidth : statusWidth;
    const int gap = 6;
    const int height = titleSize + gap + statusSize;
    const int x = clampi(style.x, pad + 4, 636 - pad - width);
    const int y = clampi(style.y, pad + 4, 440 - pad - height);
    if (style.padding != 0xff)
        menu->fillBox(x - pad, y - pad, width + pad * 2, height + pad * 2,
                      Color(style.bgR, style.bgG, style.bgB, style.bgA));
    Creation::drawTextLine(menu, style, mFailureBanner.rgb, 1, name,
                           x, y, titleSize, 0, false);
    Creation::drawTextLine(menu, style, mFailureBanner.rgb, 1, status,
                           x, y + titleSize + gap, statusSize, 0, false);
}
#pragma clang section text=""

void CreationExtras::drawSavestateFeedback(Menu *menu,
                                           const char *message) const {
    Creation::drawTextBox(menu, mSavestateFeedbackStyle,
                          mSavestateFeedbackRgb, 1, message);
}

static __attribute__((noinline)) void drawMovementFeedback(
    Menu *menu, const char *message, const CreationStyle &style,
    const u8 (*rgb)[3], int color, unsigned colors) {
    Creation::drawTextBox(menu, style, rgb + clampi(color, 0, colors - 1), 1, message);
}

void CreationExtras::drawWallkickDisplay(Menu *menu, const char *message,
                                         int color) const {
    drawMovementFeedback(menu, message, mWallkickStyle, mWallkickRgb, color,
                         SUSAMUNE_WALLKICK_STYLE_COLOR_COUNT);
}

void CreationExtras::drawRolloutDisplay(Menu *menu, const char *message,
                                        int color) const {
    drawMovementFeedback(menu, message, mRolloutStyle, mRolloutRgb, color,
                         SUSAMUNE_ROLLOUT_STYLE_COLOR_COUNT);
}

void CreationExtras::drawDustDisplay(Menu *menu, const char *message,
                                     int color) const {
    drawMovementFeedback(menu, message, mDustStyle, mDustRgb, color,
                         SUSAMUNE_DUST_STYLE_COLOR_COUNT);
}

void CreationExtras::drawPracticeDisplay(Menu *menu, const char *message,
                                        unsigned display, int color) const {
    if (display >= sizeof(kPracticeColors)) return;
    const SusamunePracticeDisplayStyle &cfg = display < SUSAMUNE_PRACTICE_DISPLAY_COUNT
        ? mPracticeDisplays[display] : MOONSHINE_HUD_STYLES_LIVE->entries[display - SUSAMUNE_PRACTICE_DISPLAY_COUNT];
    drawMovementFeedback(menu, message, *reinterpret_cast<const CreationStyle *>(&cfg.x),
                         cfg.rgb, color, kPracticeColors[display]);
}

static void drawNotification(Menu *menu, const char *message,
                             const CreationStyle &style, unsigned kind) {
    if (!menu || !message || !message[0]) return;
    const bool pb = kind == 1, session = kind == 2;
    const int scale = style.scale;
    const int baseSize = pb ? 22 : session ? 18 : 16;
    int size = clampi((baseSize * scale + 50) / 100, baseSize / 2, baseSize * 2);
    const int padX = ((pb ? 14 : session ? 9 : 10) * scale + 50) / 100;
    const int padY = ((pb ? 10 : session ? 5 : 6) * scale + 50) / 100;
    if (!session) {
        while (size > baseSize / 2 && Menu::textWidth(message, size) + padX * 2 > 640)
            --size;
    }
    const int w = Menu::textWidth(message, size) + padX * 2;
    const int h = pb ? (42 * scale + 50) / 100 : size + padY * 2;
    const int x = clampi((int)style.x - (pb ? w / 2 : 0), 0, 640 - w);
    const int y = clampi(style.y, 0, 480 - h);
    const int bar = clampi(((pb ? 4 : 3) * scale + 50) / 100, 1, pb ? 8 : 6);
    menu->fillBox(x, y, w, h, session ? Color(style.bgR, style.bgG, style.bgB, style.bgA) :
                  pb ? Color(90, 58, 4, 230) : Color(0, 0, 0, 200));
    menu->fillBox(x, y, bar, h, pb ? Color(255, 196, 40, 255) :
                  session ? Color(80, 180, 255, 255) : Color(90, 170, 255, 255));
    menu->drawText(message, x + padX, y + padY, size, size,
                   pb ? Color(255, 239, 178, 255) : Color(255, 255, 255, session ? style.textA : 255));
}

void CreationExtras::drawToast(Menu *menu, const char *message) const {
    drawNotification(menu, message, mToastStyle, 0);
}

void CreationExtras::drawPbBanner(Menu *menu, const char *message) const {
    drawNotification(menu, message, mPbBannerStyle, 1);
}

void CreationExtras::drawStageSessionCounter(Menu *menu, const char *message) const {
    drawNotification(menu, message, mStageSessionStyle, 2);
}

void CreationExtras::toggleTimerLabel() {
    mTimerLabelVisible ^= 1;
    mDirty = true;
    if (mHudPictures[HUD_PANE_COUNT - 1])
        mHudPictures[HUD_PANE_COUNT - 1]->mIsVisible = mTimerLabelVisible != 0;
}

void CreationExtras::beginWordEditor(int index) {
    if (editing()) return;
    mDirtyBeforeEdit = mDirty;
    mEditMode = EDIT_WORD_STYLE;
    mEditFirst = 0;
    mEditWord = (u8)index;
    mEditTitle = "Custom text style";
    const u16 glyphs = Creation::glyphCount(mWords[index]);
    mEditor.begin(&mWordStyle[index], mWordRgb[index], mWordBackup,
                  SUSAMUNE_CREATION_WORD_CHARS, glyphs, nullptr,
                  CreationEditor::CAP_ALL | (glyphs > 1 ? CreationEditor::CAP_GRADIENT : 0));
    mEditor.setGradientOptions(&mWordGradient[index], true);
}

void CreationExtras::beginKeyboard(int index) {
    if (editing()) return;
    mDirtyBeforeEdit = mDirty;
    mEditWord = (u8)index;
    for (int i = 0; i < SUSAMUNE_CREATION_WORD_TEXT_SIZE; i++)
        mTextBackup[i] = mWords[index][i];
    mKeyboardCursor = 0;
    mKeyboardPage = 0;
    mKeyboardConfirm = 0;
    mUppercase = false;
    mKeyboard = true;
}

void CreationExtras::adjustMenuRow(int row, int direction) {
    (void)direction;
    if (row >= 1 && row <= 7) {
        const int color = row == 1 ? SUSAMUNE_CREATION_FLUDD_WATER
                                   : SUSAMUNE_CREATION_COIN_BG + row - 2;
        beginColorEditor(color, 1, menuRowName(row));
    } else if (row >= 9 && row <= 17) {
        const int local = row - 9;
        const int word = local / 3;
        if (local % 3 == 0) beginKeyboard(word);
        else if (local % 3 == 1) beginWordEditor(word);
        else {
            mWordVisible[word] = !mWordVisible[word];
            mDirty = true;
        }
    } else if (row == 19) {
        beginColorEditor(SUSAMUNE_CREATION_MENU_BG, 1, menuRowName(row));
    } else if (row == 20) {
        beginAchievementBannerEditor();
    } else if (row == 21) {
        beginToastEditor();
    } else if (row == 22) {
        beginPbBannerEditor();
    } else if (row == 23) {
        beginStageSessionEditor();
    } else if (row == 24) {
        beginFailureBannerEditor();
    }
}

void CreationExtras::updateEditor(TMarioGamePad *pad) {
    if (mKeyboard) {
        updateKeyboard(pad);
        return;
    }
    if (!mEditor.editing()) return;
    if (mEditMode == EDIT_MENU_PALETTE) {
        mColorStyle.y = mEditor.target() == MENU_FOOTER + 1 ? 0xffff : 0;
        const u8 result = mEditor.update(pad, mColorStyle, MoonshineMenuDefaults, MENU_COLOUR_COUNT);
        if (result & CreationEditor::UPDATE_CHANGED) mDirty = true;
        if (result & CreationEditor::UPDATE_CANCELLED) mDirty = mDirtyBeforeEdit;
        if (!mEditor.editing()) mEditMode = EDIT_NONE;
        return;
    }
    if (mEditMode == EDIT_HEALTH) {
        const u8 result = mEditor.update(pad, mColorStyle, kHealthDefaults + mEditFirst);
        if (result & CreationEditor::UPDATE_CHANGED) {
            mColorPresent |= SUSAMUNE_CREATION_COLOR(SUSAMUNE_CREATION_HEALTH_COLOR + mEditFirst);
            mDirty = true;
        }
        if (result & CreationEditor::UPDATE_CANCELLED) {
            mColorPresent = mColorPresentBeforeEdit;
            mDirty = mDirtyBeforeEdit;
        }
        if (!mEditor.editing()) {
            mColorStyle.y = 0xffff;
            mEditMode = EDIT_NONE;
        }
        return;
    }
    if (mEditMode == EDIT_NATIVE_TIMER) {
        const u8 result = mEditor.update(pad, defaultNativeTimerStyle(),
                                         mWordBackup + 15, 15);
        if (result & (CreationEditor::UPDATE_CHANGED | CreationEditor::UPDATE_CANCELLED)) {
            for (int i = 0; i < 15; ++i) {
                const int slot = nativeTimerColorSlot(i);
                if (((result & CreationEditor::UPDATE_COLOR_CHANGED) ||
                     ((result & CreationEditor::UPDATE_MODE_CHANGED) &&
                      (mNativeTimerCustomMask & (1u << i)))) &&
                    (!mEditor.target() || mEditor.target() == i + 1))
                    mColorPresent |= SUSAMUNE_CREATION_COLOR(slot);
                copyRgb(mColors[slot], mWordBackup[i]);
            }
            mDirty = true;
            if (result & CreationEditor::UPDATE_CANCELLED) {
                mDirty = mDirtyBeforeEdit;
                mColorPresent = mColorPresentBeforeEdit;
            }
            applyHud();
        }
        if (!mEditor.editing()) mEditMode = EDIT_NONE;
        return;
    }
    static const u8 kOverlayDefaults[1][3] = {{255, 255, 255}};
    const bool overlayStyle = (mEditMode >= EDIT_RECENT_ILS && mEditMode <= EDIT_STAGE_SESSION) ||
                              mEditMode == EDIT_PRACTICE_DISPLAY || mEditMode == EDIT_FAILURE_BANNER;
    const bool stageDelta = mEditMode == EDIT_PRACTICE_DISPLAY &&
        mEditFirst == SUSAMUNE_PRACTICE_DISPLAY_COUNT + MOONSHINE_HUD_STAGE_DELTA;
    static const u8 deltaColors[][3] = MOONSHINE_LEVEL_SPLIT_COLOURS;
    const u8 (*defaults)[3] = stageDelta ? deltaColors : mEditMode == EDIT_WORD_STYLE
                                  ? mDefaultColors
        : overlayStyle ? kOverlayDefaults : mDefaultColors + mEditFirst;
    const CreationStyle defaultStyle =
        mEditMode == EDIT_WORD_STYLE ? defaultWordStyle(mEditWord)
        : mEditMode == EDIT_RECENT_ILS ? defaultRecentIlStyle()
        : mEditMode == EDIT_SAVESTATE_FEEDBACK
              ? defaultSavestateFeedbackStyle()
        : (mEditMode >= EDIT_WALLKICK && mEditMode <= EDIT_DUST) ? defaultWallkickStyle()
        : mEditMode == EDIT_PRACTICE_DISPLAY ? defaultPracticeStyle(mEditFirst)
        : mEditMode == EDIT_ACHIEVEMENT_BANNER
              ? defaultAchievementBannerStyle()
        : mEditMode == EDIT_TOAST ? defaultToastStyle()
        : mEditMode == EDIT_PB_BANNER ? defaultPbBannerStyle()
        : mEditMode == EDIT_STAGE_SESSION ? defaultStageSessionStyle()
        : mEditMode == EDIT_FAILURE_BANNER ? CreationStyle{162, 357, 100, 255, 8, 12, 20, 210, 100, 10}
                                          : mColorStyle;
    const u8 result = mEditor.update(
        pad, defaultStyle, defaults,
        stageDelta || (mEditMode != EDIT_WORD_STYLE && !overlayStyle) ? mEditCount : 1);
    if (result & CreationEditor::UPDATE_CHANGED) {
        if (mEditMode == EDIT_WORD_STYLE) {
            clampWord(mEditWord);
        } else if (!overlayStyle) {
            for (int i = 0; i < mEditCount; i++) {
                const int slot = mEditFirst + i;
                mColorPresent |= SUSAMUNE_CREATION_COLOR(slot);
            }
        }
        mDirty = true;
        applyHud();
    }
    if (result & CreationEditor::UPDATE_CANCELLED) {
        mDirty = mDirtyBeforeEdit;
        if (mEditMode != EDIT_WORD_STYLE && !overlayStyle) {
            mColorPresent = mColorPresentBeforeEdit;
            const u32 savedPresent = mColorPresent;
            for (int i = 0; i < mEditCount; i++)
                mColorPresent |= SUSAMUNE_CREATION_COLOR(mEditFirst + i);
            applyHud();
            mColorPresent = savedPresent;
        }
    }
    if (!mEditor.editing()) {
        mEditMode = EDIT_NONE;
    }
}

void CreationExtras::updateKeyboard(TMarioGamePad *pad) {
    const u32 pressed = pad->mButtons.mRapidInput;
    if (mKeyboardConfirm) {
        if (pressed & TMarioGamePad::A) {
            if (mKeyboardConfirm == 1) {
                mDirty = true;
                mKeyboard = false;
            } else if (mKeyboardConfirm == 2) {
                for (int i = 0; i < SUSAMUNE_CREATION_WORD_TEXT_SIZE; i++)
                    mWords[mEditWord][i] = mTextBackup[i];
                mWordLength[mEditWord] = (u8)strlen(mWords[mEditWord]);
                mDirty = mDirtyBeforeEdit;
                mKeyboard = false;
            } else {
                mWords[mEditWord][0] = '\0';
                mWordLength[mEditWord] = 0;
                mDirty = true;
            }
            mKeyboardConfirm = 0;
        } else if (pressed & TMarioGamePad::B) {
            mKeyboardConfirm = 0;
        }
        return;
    }
    if (pressed & TMarioGamePad::START) {
        mKeyboardConfirm = (pad->mButtons.mInput & TMarioGamePad::X) ? 2 : 1;
        return;
    }
    if (pressed & TMarioGamePad::Z) {
        mKeyboardConfirm = 3;
        return;
    }
    if (updateCreationKeyboardText(
            pad, mWords[mEditWord], mWordLength[mEditWord],
            SUSAMUNE_CREATION_WORD_CHARS, mKeyboardPage, mUppercase,
            mKeyboardCursor))
        mDirty = true;
}

void CreationExtras::drawKeyboard(Menu *menu) const {
    const int word = mEditWord;
    Creation::drawTextBox(menu, mWordStyle[word], mWordRgb[word],
                          SUSAMUNE_CREATION_WORD_CHARS, mWords[word], false, 0xffff, mWordGradient[word]);
    char status[64];
    snprintf(status, sizeof(status),
             "Custom text %d   %u" SUSAMUNE_GLYPH_SLASH "%u", word + 1,
             mWordLength[word], SUSAMUNE_CREATION_WORD_CHARS);
    drawCreationKeyboard(menu, status, nullptr, mKeyboardPage, mUppercase,
                         mKeyboardCursor);
    if (mKeyboardConfirm) {
        menu->fillBox(128, 272, 384, 78, Color(8, 11, 20, 250));
        const char *prompt = mKeyboardConfirm == 1 ? "Keep this text?"
                             : mKeyboardConfirm == 2 ? "Discard text changes?"
                                                     : "Clear this text?";
        menu->drawText(prompt, 320 - Menu::textWidth(prompt, 15) / 2,
                       286, 15, 15, Color(255, 255, 255, 255));
        const char *answer = SUSAMUNE_GLYPH_A " Confirm    "
                             SUSAMUNE_GLYPH_B " Go Back";
        menu->drawText(answer, 320 - Menu::textWidth(answer, 12) / 2,
                       320, 12, 12, Color(190, 220, 255, 255));
    }
}

__attribute__((section(".foxtrot.text"))) void CreationExtras::drawEditor(Menu *menu) const {
    if (mKeyboard) {
        drawKeyboard(menu);
        return;
    }
    if (!mEditor.editing()) return;
    if (mEditMode == EDIT_MENU_PALETTE) {
        mEditor.draw(menu, "Menu colours", "");
        return;
    }
    if (mEditMode == EDIT_FAILURE_BANNER) {
        drawFailureBanner(menu, "Noki 6 Full Reds", "Target missed - streak 0" SUSAMUNE_GLYPH_SLASH "3");
        mEditor.draw(menu, mEditTitle, "Target missed - streak 0" SUSAMUNE_GLYPH_SLASH "3");
        return;
    }
    if (mEditMode == EDIT_WORD_STYLE) {
        const int word = mEditWord;
        const u16 selected = mEditor.target() ? mEditor.target() - 1 : 0xffff;
        Creation::drawTextBox(menu, mWordStyle[word], mWordRgb[word],
                              SUSAMUNE_CREATION_WORD_CHARS, mWords[word],
                              false, selected, mWordGradient[word]);
        mEditor.draw(menu, mEditTitle, mWords[word]);
        return;
    }
    if (mEditMode == EDIT_RECENT_ILS) {
        mEditor.draw(menu, mEditTitle, "Recent ILs");
        return;
    }
    if (mEditMode == EDIT_SAVESTATE_FEEDBACK) {
        drawSavestateFeedback(menu, "Stage layout changed - save again");
        mEditor.draw(menu, mEditTitle, "Stage layout changed - save again");
        return;
    }
    if ((mEditMode >= EDIT_WALLKICK && mEditMode <= EDIT_DUST) ||
        mEditMode == EDIT_PRACTICE_DISPLAY) {
        const u16 target = mEditor.target();
        const int color = target ? target - 1 : 0;
        char formatted[80];
        const char *preview;
        if (mEditMode == EDIT_PRACTICE_DISPLAY && mEditFirst == SUSAMUNE_PRACTICE_DISPLAY_COUNT + MOONSHINE_HUD_STAGE_DELTA) {
            static const char previews[] = "+1.250\0" "0.000\0-1.250\0-2.000";
            preview = PackedText::at(previews, color);
            SplitStats::drawStageDeltaText(menu, preview, color);
            mEditor.draw(menu, mEditTitle, nullptr);
            return;
        }
        if (mEditMode == EDIT_PRACTICE_DISPLAY && mEditFirst == SUSAMUNE_PRACTICE_DISPLAY_COUNT + MOONSHINE_HUD_SWIM) {
            formatPracticeDisplay(formatted, sizeof(formatted), mEditFirst, color, color, 0, 0.0f, 0.0f);
            preview = formatted;
        } else if (mEditMode == EDIT_PRACTICE_DISPLAY) {
            const unsigned frames = mEditFirst == SUSAMUNE_PRACTICE_DISPLAY_GB ?
                (color == 0 ? 8 : color == 2 ? 10 : 9) : color + 1;
            formatPracticeDisplay(formatted, sizeof(formatted), mEditFirst, color, frames, 0,
                                  color == 3 ? 400.0f : 404.0f, color == 3 ? 5.0f : 6.0f);
            preview = formatted;
        } else preview = PackedText::at(mEditMode == EDIT_ROLLOUT ? kRolloutNames : kWallkickNames, color);
        if (mEditMode == EDIT_PRACTICE_DISPLAY) drawPracticeDisplay(menu, preview, mEditFirst, color);
        else if (mEditMode == EDIT_WALLKICK) drawWallkickDisplay(menu, preview, color);
        else if (mEditMode == EDIT_ROLLOUT) drawRolloutDisplay(menu, preview, color);
        else drawDustDisplay(menu, preview, color);
        mEditor.draw(menu, mEditTitle, preview);
        return;
    }
    if (mEditMode == EDIT_ACHIEVEMENT_BANNER) {
        mEditor.draw(menu, mEditTitle, "Achievement preview");
        return;
    }
    if (mEditMode == EDIT_TOAST) {
        drawToast(menu, "System notification preview");
        mEditor.draw(menu, mEditTitle, "System notification preview");
        return;
    }
    if (mEditMode == EDIT_PB_BANNER) {
        drawPbBanner(menu, "New PB!  1:23.456");
        mEditor.draw(menu, mEditTitle, "New PB!  1:23.456");
        return;
    }
    if (mEditMode == EDIT_STAGE_SESSION) {
        drawStageSessionCounter(menu, "3/5");
        mEditor.draw(menu, mEditTitle, "3/5");
        return;
    }
    mEditor.draw(menu, mEditTitle, mEditTitle);
}
