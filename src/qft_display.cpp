#include "susamune/qft_display.hxx"
#include "susamune/section_history.hxx"

#include "Dolphin/string.h"

#include "susamune/menu.hxx"
#include "susamune/mem2_map.h"
#include "susamune/practice_session.hxx"
#include "susamune/qft_timer.hxx"
#include "susamune/settings.hxx"
#include "susamune/gradient_motion.hxx"

// Keep display/editor code in the existing upper span; neither heap moves.
#if defined(__powerpc__)
#pragma clang section text=".foxtrot.text"
#endif

namespace {

bool sAnchorDrawn;
bool sShortHudTime;
int sAnchorWidth;
char sAnchorText[20];

inline int clampi(int value, int lo, int hi) {
    if (value < lo) return lo;
    if (value > hi) return hi;
    return value;
}

}  // namespace

QftDisplay &gQftDisplay = *reinterpret_cast<QftDisplay *>(
    SUSAMUNE_MEM2_CONFIG_RUNTIME_PPC_BASE + SUSAMUNE_CONFIG_QFT_OFFSET);
static_assert(sizeof(QftDisplay) <= SUSAMUNE_CONFIG_QFT_SIZE,
              "QFT display exceeds its MEM2 runtime slot");

#pragma clang section text=""
CreationStyle QftDisplay::defaults() {
    return CreationStyle{
        16, 416, 100, 255,
        0, 0, 0, 128,
        100, 2,
    };
}

void QftDisplay::resetDefaults() {
    SectionHistoryDisplay::adopt(15);
    mStyle           = defaults();
    Creation::fillWhite(mTextRgb, SUSAMUNE_QFT_DISPLAY_TEXT_SLOTS);
    mEditor.reset();
    mDirty           = false;
    mDirtyBeforeEdit = false;
    mLeadingZero     = false;
    mGradientOptions = 0;
    sAnchorDrawn     = false;
    sAnchorWidth     = 0;
    sAnchorText[0]   = '\0';
}

void QftDisplay::beginOverlayFrame() {
    sAnchorDrawn = false;
    sAnchorWidth = 0;
    sAnchorText[0] = '\0';
}

void QftDisplay::clamp() {
    mStyle.x              = (u16)clampi(mStyle.x, 0, 640);
    mStyle.y              = (u16)clampi(mStyle.y, 0, 480);
    mStyle.scale          = (u8)clampi(mStyle.scale, 50, 200);
    mStyle.textBrightness = (u8)clampi(mStyle.textBrightness, 25, 200);
    if (mStyle.padding != 0xff)
        mStyle.padding = (u8)clampi(mStyle.padding, 0, 16);
}

void QftDisplay::adopt(const volatile SusamuneQftDisplayCfg *src) {
    if (!src || src->magic != SUSAMUNE_QFT_DISPLAY_CFG_MAGIC ||
        (src->version != 1 &&
         src->version != SUSAMUNE_QFT_DISPLAY_CFG_VERSION)) {
        return;
    }

    mGradientOptions = src->version == 2 && src->reserved[1] == 0x47 && src->reserved[0] <= 5
        ? src->reserved[0] : 0;
    // Layout profiles predate these setting IDs; their fixed palette tail carries them.
    if (src->reservedV1[0] == 0x47) {
        const SettingId ids[] = {SETTING_QFT_VERTICAL_GRADIENT, SETTING_QFT_GRADIENT_MOTION,
            SETTING_QFT_GRADIENT_SPEED, SETTING_NATIVE_VERTICAL_GRADIENT,
            SETTING_NATIVE_GRADIENT_MOTION, SETTING_NATIVE_GRADIENT_SPEED};
        for (unsigned i = 0; i < 6; ++i)
            if (src->reservedV1[i + 1] < (i % 3 == 1 ? GradientMotion::Count : i % 3 ? 3 : 2))
                gSettings.set(ids[i], src->reservedV1[i + 1]);
    }
    SectionHistoryDisplay::adopt(src->reservedV1[8] == 0x48 ? src->reservedV1[7] : 15);
    const u16 p = src->present;
    if (p & SUSAMUNE_QFT_DISPLAY_X)          mStyle.x = src->x;
    if (p & SUSAMUNE_QFT_DISPLAY_Y)          mStyle.y = src->y;
    if (p & SUSAMUNE_QFT_DISPLAY_SCALE)      mStyle.scale = src->scale;
    if (p & SUSAMUNE_QFT_DISPLAY_TEXT_A)     mStyle.textA = src->textA;
    if (p & SUSAMUNE_QFT_DISPLAY_BG_R)       mStyle.bgR = src->bgR;
    if (p & SUSAMUNE_QFT_DISPLAY_BG_G)       mStyle.bgG = src->bgG;
    if (p & SUSAMUNE_QFT_DISPLAY_BG_B)       mStyle.bgB = src->bgB;
    if (p & SUSAMUNE_QFT_DISPLAY_BG_A)       mStyle.bgA = src->bgA;
    if (p & SUSAMUNE_QFT_DISPLAY_TEXT_BRIGHTNESS)
        mStyle.textBrightness = src->textBrightness;
    if (p & SUSAMUNE_QFT_DISPLAY_PADDING)    mStyle.padding = src->padding;
    if (p & SUSAMUNE_QFT_DISPLAY_LEADING_ZERO)
        mLeadingZero = src->leadingZero != 0;

    for (int i = 0; i < SUSAMUNE_QFT_DISPLAY_TEXT_SLOTS; i++) {
        if (p & SUSAMUNE_QFT_DISPLAY_TEXT_R)
            mTextRgb[i][0] = src->textR;
        if (p & SUSAMUNE_QFT_DISPLAY_TEXT_G)
            mTextRgb[i][1] = src->textG;
        if (p & SUSAMUNE_QFT_DISPLAY_TEXT_B)
            mTextRgb[i][2] = src->textB;
        if (src->version == SUSAMUNE_QFT_DISPLAY_CFG_VERSION &&
            (src->slotPresent & SUSAMUNE_QFT_DISPLAY_SLOT(i))) {
            for (int c = 0; c < 3; c++)
                mTextRgb[i][c] = src->textRgb[i][c];
        }
    }
    clamp();
    mDirty = false;
}

void QftDisplay::stageInto(volatile SusamuneQftDisplayCfg *dst) const {
    dst->magic          = SUSAMUNE_QFT_DISPLAY_CFG_MAGIC;
    dst->version        = SUSAMUNE_QFT_DISPLAY_CFG_VERSION;
    dst->present        = SUSAMUNE_QFT_DISPLAY_ALL;
    dst->x              = mStyle.x;
    dst->y              = mStyle.y;
    dst->scale          = mStyle.scale;
    dst->textR          = mTextRgb[0][0];
    dst->textG          = mTextRgb[0][1];
    dst->textB          = mTextRgb[0][2];
    dst->textA          = mStyle.textA;
    dst->bgR            = mStyle.bgR;
    dst->bgG            = mStyle.bgG;
    dst->bgB            = mStyle.bgB;
    dst->bgA            = mStyle.bgA;
    dst->textBrightness = mStyle.textBrightness;
    dst->padding        = mStyle.padding;
    dst->leadingZero    = mLeadingZero ? 1 : 0;
    for (u32 i = 0; i < sizeof(dst->reservedV1); i++) dst->reservedV1[i] = 0;
    const SettingId ids[] = {SETTING_QFT_VERTICAL_GRADIENT, SETTING_QFT_GRADIENT_MOTION,
        SETTING_QFT_GRADIENT_SPEED, SETTING_NATIVE_VERTICAL_GRADIENT,
        SETTING_NATIVE_GRADIENT_MOTION, SETTING_NATIVE_GRADIENT_SPEED};
    dst->reservedV1[0] = 0x47;
    for (unsigned i = 0; i < 6; ++i) dst->reservedV1[i + 1] = gSettings.get(ids[i]);
    dst->reservedV1[7] = SectionHistoryDisplay::style();
    dst->reservedV1[8] = 0x48;
    dst->slotPresent = SUSAMUNE_QFT_DISPLAY_ALL_SLOTS;
    for (int i = 0; i < SUSAMUNE_QFT_DISPLAY_TEXT_SLOTS; i++) {
        for (int c = 0; c < 3; c++)
            dst->textRgb[i][c] = mTextRgb[i][c];
    }
    dst->reserved[0] = mGradientOptions;
    dst->reserved[1] = 0x47;
}

void QftDisplay::draw(Menu *menu, const char *text) const {
    if (!menu || !text) return;
    const int size = clampi(20 * (int)mStyle.scale / 100, 10, 40);
    sAnchorWidth = Creation::textWidth(text, size);
    strncpy(sAnchorText, text, sizeof(sAnchorText));
    sAnchorText[sizeof(sAnchorText) - 1] = '\0';
    sAnchorDrawn = true;
    Creation::drawTextBox(menu, mStyle, mTextRgb,
                          SUSAMUNE_QFT_DISPLAY_TEXT_SLOTS, text, true);
    if (PracticeSession::assisted() || gQFTTimer.practiceAssisted()) {
        const int labelSize = clampi(size * 3 / 5, 10, 18);
        const int labelWidth = Creation::textWidth("TAS", labelSize);
        const int gap = 6;
        const int pad = mStyle.padding == 0xff ? 0 : mStyle.padding;
        int labelX = mStyle.x + sAnchorWidth + gap + pad;
        int labelY = clampi(mStyle.y + size - labelSize, 0, 478 - labelSize);
        if (labelX + labelWidth + pad + 2 <= 640) {
            sAnchorWidth += gap + labelWidth + pad;
        } else {
            labelX = clampi((int)mStyle.x, 2, 638 - labelWidth);
            labelY = clampi((int)mStyle.y - labelSize - 4, 0, 478 - labelSize);
        }
        menu->fillBox(labelX - 2, labelY, labelWidth + 4, labelSize + 2,
                      JUtility::TColor(8, 17, 31, mStyle.textA));
        menu->drawText("TAS", labelX, labelY, labelSize, labelSize,
                       JUtility::TColor(130, 225, 255, mStyle.textA));
    }
}

void QftDisplay::drawHud(Menu *menu, const char *anchor) const {
    const bool previous = sShortHudTime;
    sShortHudTime = gSettings.twoDecimalTimers();
    if (anchor) draw(menu, anchor);
    else gQFTTimer.draw(menu);
    sShortHudTime = previous;
}

const char *QftDisplay::lastHiddenDigit(const char *text) {
    if (!sShortHudTime || !text || *text < '0' || *text > '9') return nullptr;
    const auto digit = [](char c) { return c >= '0' && c <= '9'; };
    const char *mark = text;
    while (digit(*mark)) ++mark;
    if (mark - text > 12 || *mark != ':' || !digit(mark[1]) || !digit(mark[2]) || mark[3] != '.' ||
        !digit(mark[4]) || !digit(mark[5]) || !digit(mark[6]) || mark[7])
        return nullptr;
    return mark + 6;
}

#pragma clang section text=".foxtrot.text"

bool QftDisplay::verticalGradient(const u8 (*textRgb)[3]) const {
    return textRgb == mTextRgb && gSettings.getBool(SETTING_QFT_VERTICAL_GRADIENT);
}

bool QftDisplay::animatedGradient(const u8 (*textRgb)[3]) const {
    return textRgb == mTextRgb && gSettings.getBool(SETTING_QFT_GRADIENT_MOTION);
}

bool QftDisplay::hasAnchor(const char *text) const {
    return sAnchorDrawn && text && strcmp(sAnchorText, text) == 0;
}

void QftDisplay::drawTasFallback(Menu *menu) const {
    if (!menu || sAnchorDrawn ||
        (!PracticeSession::assisted() && !gQFTTimer.practiceAssisted())) return;
    menu->fillBox(12, 420, 35, 18, JUtility::TColor(8, 17, 31, 210));
    menu->drawText("TAS", 14, 421, 14, 14, JUtility::TColor(130, 225, 255, 255));
}

bool QftDisplay::adjacentStyle(const char *anchorText, const char *text,
                               CreationStyle *out) const {
    if (!hasAnchor(anchorText) || !text || !out) return false;

    const int pad = mStyle.padding == 0xff ? 0 : mStyle.padding;
    const int anchorRight = (int)mStyle.x + sAnchorWidth + pad;
    const int rightX = anchorRight + 10 + pad;
    const int available = 640 - pad - rightX;
    int size = clampi(20 * (int)mStyle.scale / 100, 10, 40);
    while (size >= 10 && Creation::textWidth(text, size) > available) size--;
    if (size < 10) return false;

    *out = mStyle;
    // Keep both backgrounds disjoint; a split delta never swaps sides.
    out->x = (u16)rightX;
    out->scale = (u8)(size * 5);
    return true;
}

void QftDisplay::beginEditor() {
    if (editing()) return;
    mDirtyBeforeEdit = mDirty;
    mEditor.begin(&mStyle, mTextRgb, mBackupRgb,
                  SUSAMUNE_QFT_DISPLAY_TEXT_SLOTS - gSettings.twoDecimalTimers(), 0, nullptr,
                  CreationEditor::CAP_ALL | CreationEditor::CAP_GRADIENT);
    mEditor.setGradientDirectionSetting(SETTING_QFT_VERTICAL_GRADIENT);
    mEditor.setGradientOptions(&mGradientOptions);
}

void QftDisplay::updateEditor(TMarioGamePad *pad) {
    const u8 defaultsRgb[1][3] = {{255, 255, 255}};
    const u8 result = mEditor.update(pad, defaults(), defaultsRgb);
    if (result & CreationEditor::UPDATE_CHANGED) {
        clamp();
        mDirty = true;
    }
    if (result & CreationEditor::UPDATE_CANCELLED) {
        mDirty = mDirtyBeforeEdit;
    }
}

void QftDisplay::drawEditor(Menu *menu) const {
    const u16 selected = mEditor.target() ? mEditor.target() - 1 : 0xffff;
    const bool shortTime = gSettings.twoDecimalTimers();
    const char *preview = shortTime ? "12:34:56" : "12:34:567";
    Creation::drawTextBox(menu, mStyle, mTextRgb,
                          SUSAMUNE_QFT_DISPLAY_TEXT_SLOTS - shortTime, preview,
                          true, selected, mGradientOptions);
    mEditor.draw(menu, "QFT timer editor", preview);
}

void QftDisplay::toggleLeadingZero() {
    mLeadingZero = !mLeadingZero;
    mDirty = true;
}
