#include "susamune/ghost_comparison_native.hxx"
#include "susamune/replay_camera.hxx"
#include "susamune/ghost_recording.hxx"
#include "susamune/ghost_world_runtime.hxx"
#include "susamune/ghost_replay_test.hxx"
#include "susamune/state_save_probe.hxx"
#include "susamune/ghost_context.hxx"
#include "susamune/storage_text.hxx"
// =====================================================================
// menu.cpp
//
// Rendering + navigation for the tabbed mod menu. Everything feature-
// specific is delegated: the warp tabs call into warp.*, the savestate
// tab into settings.*. See menu.hxx for the design.
//
// Memory: the menu owns exactly one J2DTextBox and re-points its mStrPtr
// at borrowed const strings each frame, so it never touches the (nearly
// full) system heap per item. The Menu object itself is placement-new'd
// once into a static BSS buffer -- no persistent heap allocation at all.
// =====================================================================

#include "susamune/menu.hxx"
#include "susamune/menu_theme.hxx"
#include "susamune/menu_search.hxx"
#include "susamune/build_branding.hxx"
#include "susamune/japanese_ui.hxx"
#include "susamune/kana_text.h"
#include <Dolphin/mem.h>
#include "susamune/practice_session.hxx"
#include "susamune/noclip.hxx"
#include "susamune/tas_project.hxx"
#include "susamune/tas_scrub.hxx"
#include "susamune/mem2_map.h"
#include "susamune/binds.hxx"
#include "susamune/creation_extras.hxx"
#include "susamune/mario_colors.hxx"
#include "susamune/fludd_colors.hxx"
#include "susamune/glyphs.hxx"
#include "susamune/input_display.hxx"
#include "susamune/iling.hxx"
#include "susamune/metadata_display.hxx"
#include "susamune/packed_text.hxx"
#include "susamune/attempt_counter.hxx"
#include "susamune/qft_timer.hxx"
#include "susamune/section_history.hxx"
#include "susamune/ghost.hxx"
#include "susamune/ghost_scrub.hxx"
#include "susamune/finish_breakdown.hxx"
#include "susamune/ghost_storage.hxx"
#include "susamune/ghost_trace_share.hxx"
#include "susamune/qft_display.hxx"
#include "susamune/raw_prompt_input.hxx"
#include "susamune/gameplay_speed_editor.hxx"
#include "susamune/records.hxx"
#include "susamune/records_persistence.hxx"
#include "susamune/rng_control.hxx"
#include "susamune/settings.hxx"
#include "susamune/savestate.hxx"
#include "susamune/split_stats.hxx"
#include "susamune/stage_loader.hxx"
#include "susamune/stage_targets.hxx"
#include "susamune/susamune_cfg.h"
#include "susamune/wallkick_display.hxx"
#include "susamune/layout_profiles.hxx"
#include "susamune/live_race.hxx"
#include "susamune/live_ghost.hxx"
#include "susamune/live_transport.hxx"
#include "susamune/live_p2p.hxx"
#include "susamune/movement_timing_display.hxx"
#include "susamune/movement_display.hxx"
#include "susamune/warp_wheel.hxx"
#if ENABLE_DEBUG_WARPS
#include "susamune/debug_warp.hxx"
#endif

#include "Dolphin/string.h"
#include "Dolphin/printf.h"
#include "Dolphin/GX.h"
#include "JSystem/JAudio/JASystem/JASTrackMgr.hxx"
#include "J2D/J2DOrthoGraph.hxx"
#include "J2D/J2DPane.hxx"  // J2DFillBox
#include "J2D/J2DTextBox.hxx"
#include "SMS/MSound/MSound.hxx"
#include "SMS/System/Application.hxx"
#include "SMS/System/MarDirector.hxx"
#include "JKernel/JKRHeap.hxx"  // placement new (operator new(size_t, void*))

#if defined(SUSAMUNE_VERSION_JP)
#define snprintf JapaneseUi::format
#endif

// Presentation occupies the added arena span; fixed timer scratch stays below it.
#pragma clang section text=".foxtrot.text" rodata=".foxtrot.rodata" data=".foxtrot.data" bss=".foxtrot.bss"

extern SavestateManager *gSavestateMgr;

// Objects are placement-new'd into BSS buffers so the menu needs no heap.

namespace {

typedef JUtility::TColor Color;

inline Color col(u8 r, u8 g, u8 b, u8 a) { return Color(r, g, b, a); }
inline int clampi(int value, int lo, int hi) {
    if (value < lo) return lo;
    if (value > hi) return hi;
    return value;
}

// -------- palette (built inline so nothing lives in static storage) -------
inline Color cBackdrop()   { return col(6, 8, 14, 150); }    // full-screen dim
inline Color cPanel()      {
    const u8 *rgb = gCreationExtras.menuBackground();
    return col(rgb[0], rgb[1], rgb[2], 240);
}  // menu body
inline Color cAccent()     { return col(90, 170, 255, 255); }// primary accent
inline Color cTitle()      { return col(238, 242, 252, 255); }
inline Color cTabIdle()    { return col(150, 160, 182, 255); }
inline Color cTabOnText()  { return col(14, 18, 28, 255); }  // text on accent
inline Color cRowSelBg()   { return col(90, 170, 255, 60); } // selected row bar
inline Color cRowSel()     { return col(255, 255, 255, 255); }
inline Color cRow()        { return col(200, 206, 220, 255); }
inline Color cRowDim()     { return col(120, 130, 150, 255); }
inline Color cValue()      { return col(120, 220, 150, 255); }// setting value
inline Color cFooter()     { return col(104, 114, 136, 255); }

const char *settingsStorageError(u32 error) {
#if !IS_EMULATOR
    static const char kErrors[] =
        "storage I/O error\0storage internal error\0storage not ready\0"
        "settings file missing\0settings path missing\0invalid settings filename\0"
        "storage access denied\0settings file already exists\0invalid settings file\0"
        "storage is write-protected\0invalid storage device\0storage not mounted\0"
        "storage has no FAT filesystem\0format aborted\0storage timed out\0"
        "settings file locked\0not enough memory\0too many open files\0"
        "invalid storage parameter";
    return error >= 1 && error <= 19
               ? PackedText::at(kErrors, error - 1)
               : nullptr;
#else
    switch (error) {
    case 2:   return "wrong device in slot B";
    case 3:   return "no card in slot B";
    case 4:   return "settings file missing";
    case 5:   return "slot B card I/O error";
    case 6:   return "slot B card unformatted";
    case 7:   return "settings file already exists";
    case 8:   return "card directory is full";
    case 9:   return "slot B card is full";
    case 10:  return "settings file not writable";
    case 11:  return "slot B card limit reached";
    case 12:  return "settings filename too long";
    case 13:  return "slot B encoding mismatch";
    case 14:  return "card operation canceled";
    case 128: return "fatal slot B card error";
    case 256: return "not enough memory";
    default:  return nullptr;
    }
#endif
}

// -------- font metrics ----------------------------------------------------
// Cached in Menu::Menu so the static textWidth() can reach them. They describe
// the same font drawText() renders with (gpSystemFont), so measuring matches
// what J2DPrint (via J2DTextBox::draw) actually lays out.
JUTFont *sFont        = nullptr;
int      sFontWidth   = 1;      // design cell width; every advance scales by size/this
int      sCharSpacing = 0;      // J2DTextBox's spacing, handed to J2DPrint
bool     sFontFixed   = false;  // font advances every glyph by sFontFixedW
int      sFontFixedW  = 0;

#if defined(SUSAMUNE_VERSION_JP)
// JP's font has no one-byte slash. Keep raw UI/custom text portable without
// making every dynamic format string know the regional encoding.
char *const sFontSafeText =
    reinterpret_cast<char *>(SUSAMUNE_MEM2_MENU_TEXT_PPC_BASE);

const char *fontSafeText(const char *text) {
    u32 bytes = 0;
    u32 slashes = 0;
    const unsigned char *scan =
        reinterpret_cast<const unsigned char *>(text);
    while (*scan) {
        if (sFont && sFont->isLeadByte(*scan) && scan[1]) {
            bytes += 2;
            scan += 2;
        } else {
            if (*scan == '/') slashes++;
            bytes++;
            scan++;
        }
    }
    if (!slashes || bytes + slashes >= SUSAMUNE_MENU_TEXT_SIZE) return text;

    char *out = sFontSafeText;
    scan = reinterpret_cast<const unsigned char *>(text);
    while (*scan) {
        if (sFont && sFont->isLeadByte(*scan) && scan[1]) {
            *out++ = (char)*scan++;
            *out++ = (char)*scan++;
            continue;
        } else if (*scan == '/') {
            *out++ = (char)0x81;
            *out++ = (char)0x5e;
        } else {
            *out++ = (char)*scan;
        }
        scan++;
    }
    *out = '\0';
    return sFontSafeText;
}
#endif

// -------- layout ----------------------------------------------------------
const int PANEL_X = 40;
const int PANEL_Y = 20;
const int PANEL_W = 560;
const int PANEL_H = 400;

const int PAD       = 18;
const int TITLE_SZ  = 20;
const int TAB_SZ    = 18;
const int ROW_SZ    = 16;
const int ROW_H = ROW_SZ + 8;
const int FOOT_SZ   = 12;
const int HELP_H    = 32;

// Common label styles share call setup; keep palette and font constants here.
__attribute__((noinline)) void drawFooterText(Menu *menu, const char *text, int x, int y) {
    menu->drawMenuText(text, x, y, FOOT_SZ, FOOT_SZ, cFooter());
}
__attribute__((noinline)) void drawSelectedText(Menu *menu, const char *text, int x, int y) {
    menu->drawMenuText(text, x, y, ROW_SZ, ROW_SZ, cRowSel());
}
__attribute__((noinline)) void drawDimFooterText(Menu *menu, const char *text, int x, int y) {
    menu->drawMenuText(text, x, y, FOOT_SZ, FOOT_SZ, cRowDim());
}
__attribute__((noinline)) void drawSmallRowText(Menu *menu, const char *text, int x, int y) {
    menu->drawMenuText(text, x, y, 12, 12, cRow());
}
__attribute__((noinline)) void drawSmallFooterText(Menu *menu, const char *text, int x, int y) {
    menu->drawMenuText(text, x, y, 12, 12, cFooter());
}
__attribute__((noinline)) void drawRowValueText(Menu *menu, const char *text, int x, int y) {
    menu->drawMenuText(text, x, y, ROW_SZ, ROW_SZ, cValue());
}

const int TAB_GAP   = 12;  // space between tabs
const int TAB_INNER = 10;  // highlight padding around a tab's text
const int TAB_CHEV  = 16;  // strip margin reserved for the scroll chevrons

const int TAB_STRIP_Y = PANEL_Y + 46;
const int TAB_STRIP_H = 30;
const int CONTENT_Y   = PANEL_Y + 92;
const int FOOTER_Y    = PANEL_Y + PANEL_H - 26;

}  // namespace

// =====================================================================
// Tab interface + concrete tabs
// =====================================================================

class MenuTab {
public:
    virtual const char *title() const              = 0;
    virtual const char *summary() const { return nullptr; }
    virtual void update(Menu *menu, TMarioGamePad *pad) = 0;
    // Render into the content rect [x, x+w) x [y, y+h).
    virtual void draw(Menu *menu, int x, int y, int w, int h) = 0;
    // While true, Menu::update hands the pad to this tab alone: no tab
    // switching, no close combo. The binds tab needs it, since every button
    // it might record is also a menu control.
    virtual bool grabsInput() const { return false; }
    virtual bool suppressesBinds() const { return false; }
    // A live editor can temporarily replace the normal panel while retaining
    // the menu's input grab and stage-freeze behaviour.
    virtual bool fullScreen() const { return false; }
    virtual bool favoriteHint() const { return false; }

    // Nested hubs use a non-negative count as a compact Ready/blocked value.
    virtual int rootAlertCount() const { return -1; }
    virtual void focus() {}
    // Nested pages consume one Back press before their parent closes.
    virtual bool back() { return false; }
    // Protected PB saves may need to route through a nested Ghosts page.
    virtual bool beginProtectedPBSave(Menu *, u32) { return false; }

protected:
    void drawScrollHints(Menu *menu, int x, int y, int w, int h, int start, int end,
                         int count) {
        const int cx = x + w + 10 < 601 ? x + w + 10 : 600;
        if (start > 0) {
            const int top = y + 1;
            const s16 up[6] = {
                (s16)cx,       (s16)top,
                (s16)(cx - 6), (s16)(top + 9),
                (s16)(cx + 6), (s16)(top + 9)
            };
            menu->fillPoly(up, 3, cRowDim());
        }
        if (end < count) {
            const int top = y + h - 12;
            const s16 down[6] = {
                (s16)(cx - 6), (s16)top,
                (s16)(cx + 6), (s16)top,
                (s16)cx,       (s16)(top + 9)
            };
            menu->fillPoly(down, 3, cRowDim());
        }
    }
};

namespace {

// Shared vertical-list helpers so every list-style tab scrolls the same way.
// Keep multi-call helpers out of line; duplicating them costs hundreds of bytes.
// Returns the index of the first row to draw so that `sel` stays visible.
__attribute__((noinline)) int listScrollStart(int sel, int count, int maxRows) {
    if (count <= maxRows) {
        return 0;
    }
    int start = sel - maxRows / 2;
    if (start < 0) {
        start = 0;
    }
    if (start > count - maxRows) {
        start = count - maxRows;
    }
    return start;
}

// Draw the selection highlight bar behind a row.
__attribute__((noinline)) void drawRowHighlight(Menu *menu, int x, int y, int w, int rowH) {
    menu->fillMenuBox(x - 6, y - (rowH - ROW_SZ) / 2, w + 12, rowH, cRowSelBg());
}

__attribute__((noinline)) void drawSectionHeader(Menu *menu, int x, int y, int w,
                                                 const char *label) {
    MenuTheme::rowBreak();
    menu->drawMenuText(label, x + 4, y + 3, 13, 13, cAccent());
    const int lineX = x + 14 + Menu::textWidth(label, 13);
    menu->fillMenuBox(lineX, y + 11, x + w - lineX - 8, 1, cRowDim());
}

// Wrap helper for a cursor over [0, n).
__attribute__((noinline)) int wrap(int v, int n) {
    if (v < 0) {
        v += n;
    } else if (v >= n) {
        v -= n;
    }
    return v;
}

void bgmStatsDraw(Menu *menu) {
    if (!gSettings.getBool(SETTING_SHOW_BGM_SLOTS) || !JASystem::TrackMgr::sRootTrack) {
        return;
    }

    u32 freeRoots = 0;
    for (int i = 0; i < 8; i++) {
        if (!JASystem::TrackMgr::sRootTrack[i]) {
            freeRoots++;
        }
    }

    char text[24];
    snprintf(text, sizeof(text), "RT:%lu S:%lu", freeRoots,
             JASystem::TrackMgr::seqRemain);

    const int size = 16;
    const int tw = Menu::textWidth(text, size);
    const int x    = 640 - 20 - tw;
    const int y    = 480 - 80 - size;
    menu->fillBox(x, y, tw + 1, size + 1, col(0, 0, 0, 180));
    menu->drawText(text, x, y, size, size, col(255, 255, 255, 255));
}

}  // namespace

static void drawValueRow(Menu *menu, int x, int y, int w, const char *name,
                         const char *value, bool selected, bool starred,
                         bool arrow);
static void drawValueRowColored(Menu *menu, int x, int y, int w,
                                const char *name, const char *value,
                                bool selected, bool starred, bool arrow,
                                Color valueColor);
static void drawHelpLine(Menu *menu, int x, int y, int w, int h,
                         const char *text);

// ---------------------------------------------------------------------
// IL and travel practice
// ---------------------------------------------------------------------
class ILingTab : public MenuTab {
    friend class Menu;
public:
    __attribute__((noinline)) ILingTab()
        : mSel(0), mPbPage(false), mConfirmDelete(false), mEditingName(false),
          mNameCursor(0), mNamePage(0), mNameLength(0), mNameUpper(false),
          mChoosingEpisode(false), mEpisodeChoice(0),
          mShowingStats(false), mShowingSegments(false),
          mConfirmGoldDelete(false), mStatsEntry(-1), mStatsSegment(0) {
        mNameBuffer[0] = '\0';
    }

    const char *title() const override { return "ILs"; }
    bool back() override {
        if (!mPbPage) return false;
        mPbPage = false; mSel = 2; return true;
    }
    bool grabsInput() const override {
        return mChoosingEpisode || mConfirmDelete || mEditingName || mShowingStats ||
               gCreationExtras.editing() || (!isOption() &&
                JUTGamePad::mPadStatus[0].mButton == JUTGamePad::START && plazaPickers(selectedEntry()));
    }
    bool suppressesBinds() const override {
        if (grabsInput()) return true;
        u16 consumed = JUTGamePad::A;
        if (isOption()) {
            if (mPbPage && mSel >= 2 && mSel <= 6) consumed |= JUTGamePad::X;
        } else {
            consumed |= JUTGamePad::Y;
            const int entry = selectedEntry();
            if (canChooseStart(entry)) consumed |= JUTGamePad::Z;
            if (plazaPickers(entry)) consumed |= JUTGamePad::START;
            if (ILing::pbQf(selectedEntry()) >= 0) consumed |= JUTGamePad::X;
        }
        const u16 held = JUTGamePad::mPadStatus[0].mButton;
        return (held & consumed) != 0;
    }
    bool fullScreen() const override {
        return mEditingName || mShowingStats || gCreationExtras.editing();
    }

    void update(Menu *menu, TMarioGamePad *pad) override {
        if (gCreationExtras.editing()) {
            gCreationExtras.updateEditor(pad);
            return;
        }
        if (mEditingName) {
            updateNameEditor(pad);
            return;
        }
        if (mChoosingEpisode) {
            const u16 pressed = mPromptInput.update();
            const u32 navigation = menu->navigationInput(pad);
            const int entry = selectedEntry();
            const bool location = (mEpisodeChoice & START_LOCATION) != 0;
            const bool plaza = plazaPickers(entry);
            const bool plazaButton = plaza && (pressed & (JUTGamePad::START | JUTGamePad::Z));
            if (plazaButton || (!plaza && (pressed & JUTGamePad::X) &&
                                hasEpisodePicker(entry) && ILing::startChoiceCount(entry))) {
                const bool next = plazaButton ? (pressed & JUTGamePad::START) != 0 : !location;
                if (next != location) mEpisodeChoice = pickerValue(entry, next);
                return;
            }
            const int count = location ? ILing::startChoiceCount(entry) : 8;
            int choice = mEpisodeChoice & ~START_LOCATION;
            if (navigation & TMarioGamePad::CSTICK_UP)
                choice = wrap(choice - 1, count);
            else if (navigation & TMarioGamePad::CSTICK_DOWN)
                choice = wrap(choice + 1, count);
            mEpisodeChoice = (location ? START_LOCATION : 0) | choice;
            if (pressed & JUTGamePad::A) {
                if (location) ILing::setStartChoice(entry, choice);
                else ILing::setEpisode(entry, choice);
                mChoosingEpisode = false;
                mPromptInput.clear();
            } else if ((pressed & JUTGamePad::B) || (!plaza && (pressed & JUTGamePad::Z))) {
                mChoosingEpisode = false;
                mPromptInput.clear();
            }
            return;
        }
        if (mShowingStats) {
            const u16 pressed = mPromptInput.update();
            if (mConfirmGoldDelete) {
                if (pressed & JUTGamePad::A) {
                    const SplitStats::DeleteGoldResult result =
                        SplitStats::deleteGold(mStatsEntry, mStatsSegment);
                    mConfirmGoldDelete = false;
                    mPromptInput.begin(JUTGamePad::A | JUTGamePad::B |
                                       JUTGamePad::X | JUTGamePad::START);
                    if (result == SplitStats::DELETE_GOLD_OK) {
                        menu->toast(SplitStats::storageState() ==
                                            SplitStats::STORAGE_SESSION
                                        ? "Gold deleted (session only)"
                                        : "Gold deleted");
                    } else if (result == SplitStats::DELETE_GOLD_READ_ONLY) {
                        menu->toast("Stats are read only");
                    } else {
                        menu->toast("No Gold saved");
                    }
                } else if (pressed & JUTGamePad::B) {
                    mConfirmGoldDelete = false;
                    mPromptInput.begin(JUTGamePad::A | JUTGamePad::B |
                                       JUTGamePad::X | JUTGamePad::START);
                }
                return;
            }
            if (!mShowingSegments && (pressed & JUTGamePad::A)) {
                mShowingSegments = true;
                mStatsSegment = 0;
                mPromptInput.begin(JUTGamePad::A | JUTGamePad::B |
                                   JUTGamePad::X | JUTGamePad::START);
            } else if (mShowingSegments && (pressed & JUTGamePad::X)) {
                SplitStats::Summary stats;
                if (!SplitStats::summary(mStatsEntry, &stats) ||
                    mStatsSegment >= stats.segmentCount ||
                    stats.segments[mStatsSegment].goldQf < 0) {
                    menu->toast("No Gold saved");
                } else if (SplitStats::storageState() ==
                           SplitStats::STORAGE_READ_ONLY) {
                    menu->toast("Stats are read only");
                } else {
                    mConfirmGoldDelete = true;
                    mPromptInput.begin(JUTGamePad::A | JUTGamePad::B |
                                       JUTGamePad::X);
                }
            } else if (mShowingSegments && (pressed & JUTGamePad::B)) {
                mShowingSegments = false;
                mPromptInput.begin(JUTGamePad::A | JUTGamePad::B |
                                   JUTGamePad::X | JUTGamePad::START);
            } else if ((!mShowingSegments && (pressed & JUTGamePad::B)) ||
                       (pressed & JUTGamePad::START)) {
                mShowingStats = false;
                mShowingSegments = false;
                mConfirmGoldDelete = false;
                mStatsEntry = -1;
                mPromptInput.clear();
            }
            if (mShowingSegments) {
                SplitStats::Summary stats;
                const u32 navigation = menu->navigationInput(pad);
                if (SplitStats::summary(mStatsEntry, &stats) &&
                    stats.segmentCount > 0) {
                    if (navigation & TMarioGamePad::CSTICK_UP)
                        mStatsSegment = (u8)wrap(
                            (int)mStatsSegment - 1, stats.segmentCount);
                    else if (navigation & TMarioGamePad::CSTICK_DOWN)
                        mStatsSegment = (u8)wrap(
                            (int)mStatsSegment + 1, stats.segmentCount);
                }
            }
            return;
        }
        if (mConfirmDelete) {
            const u16 pressed = mPromptInput.update();
            if (pressed & JUTGamePad::A) {
                SplitStats::onPBDeleted(selectedEntry(), ILing::pbProfile());
                ILing::clearPB(selectedEntry());
                mConfirmDelete = false;
                mPromptInput.clear();
                menu->toast("PB deleted");
            } else if (pressed & JUTGamePad::B) {
                mConfirmDelete = false;
                mPromptInput.clear();
            }
            return;
        }
        const u32 rapid = menu->navigationInput(pad);
        if (mPbPage) {
            if (rapid & TMarioGamePad::CSTICK_UP) mSel = 2 + wrap(mSel - 3, OPTION_COUNT - 2);
            if (rapid & TMarioGamePad::CSTICK_DOWN) mSel = 2 + wrap(mSel - 1, OPTION_COUNT - 2);
            if (rapid & TMarioGamePad::A) activateOption(menu, 1);
            else if ((rapid & TMarioGamePad::X) && mSel <= 6) gSettings.toggleFavorite(optionSetting(mSel));
            return;
        }
        if (rapid & TMarioGamePad::CSTICK_UP) {
            mSel = mSel == OPTION_COUNT ? 2 : wrap(mSel - 1, OPTION_COUNT + ILing::count());
        } else if (rapid & TMarioGamePad::CSTICK_DOWN) {
            mSel = mSel == 2 ? OPTION_COUNT : wrap(mSel + 1, OPTION_COUNT + ILing::count());
        } else if (rapid & TMarioGamePad::CSTICK_LEFT) {
            if (isOption()) {
                jumpFromOptions(-1);
            } else {
                jumpSection(-1);
            }
        } else if (rapid & TMarioGamePad::CSTICK_RIGHT) {
            if (isOption()) {
                jumpFromOptions(+1);
            } else {
                jumpSection(+1);
            }
        }
        if (mPbPage && isOption() && mSel >= 2 && mSel <= 6 &&
            (rapid & TMarioGamePad::X)) {
            const SettingId id = optionSetting(mSel);
            gSettings.toggleFavorite(id);
            menu->toast(gSettings.favorite(id)
                            ? "Added to Shined"
                            : "Removed from Shined");
            return;
        }
        if (rapid & TMarioGamePad::A) {
            if (isOption()) {
                if (mSel == 2) mPbPage = true;
                else activateOption(menu, +1);
            } else {
                const int entry = selectedEntry();
                if (WarpWheel::requestExplicitILStart(entry)) {
                    menu->hide();
                } else {
                    menu->toast("Warps disabled");
                }
            }
        } else if (!isOption() && (rapid & TMarioGamePad::X) &&
                   ILing::pbQf(selectedEntry()) >= 0) {
            mConfirmDelete = true;
            mPromptInput.begin(JUTGamePad::A | JUTGamePad::B);
        } else if (!isOption() &&
                   (((rapid & TMarioGamePad::START) && plazaPickers(selectedEntry())) ||
                    ((rapid & TMarioGamePad::Z) && canChooseStart(selectedEntry())))) {
            if (StageLoader::active()) {
                menu->toast("End the Stageloader session first");
                return;
            }
            const int entry = selectedEntry();
            mEpisodeChoice = pickerValue(entry, plazaPickers(entry)
                ? (rapid & TMarioGamePad::START) != 0 : ILing::startChoiceCount(entry) != 0);
            mChoosingEpisode = true;
            mPromptInput.begin(JUTGamePad::A | JUTGamePad::B | JUTGamePad::X | JUTGamePad::Z | JUTGamePad::START);
        } else if (!isOption() && (rapid & TMarioGamePad::Y)) {
            if (SplitStats::supportsEntry(selectedEntry())) {
                mStatsEntry = selectedEntry();
                mShowingStats = true;
                mShowingSegments = false;
                mConfirmGoldDelete = false;
                mStatsSegment = 0;
                mPromptInput.begin(JUTGamePad::A | JUTGamePad::B |
                                   JUTGamePad::X | JUTGamePad::START);
            } else {
                menu->toast("Split stats coming later");
            }
        }
    }

    void draw(Menu *menu, int x, int y, int w, int h) override {
        if (gCreationExtras.editing()) {
            ILing::drawRecentPreview(menu);
            gCreationExtras.drawEditor(menu);
            return;
        }
        if (mEditingName) {
            drawNameEditor(menu);
            return;
        }
        if (mShowingStats) {
            drawStats(menu);
            return;
        }
        if (mConfirmDelete) {
            const char *question = "Delete PB?";
            const char *entry = ILing::label(selectedEntry());
            const char *hint = SUSAMUNE_GLYPH_A " Yes    " SUSAMUNE_GLYPH_B " No";
            menu->fillMenuBox(x, y + 34, w, 104, JUtility::TColor(36, 30, 20, 245));
            menu->fillMenuBox(x, y + 34, w, 3, cAccent());
            drawSelectedText(menu, question, x + (w - Menu::textWidth(question, ROW_SZ)) / 2, y + 52);
            drawRowValueText(menu, entry, x + (w - Menu::textWidth(entry, ROW_SZ)) / 2, y + 78);
            drawFooterText(menu, hint, x + (w - Menu::textWidth(hint, FOOT_SZ)) / 2, y + 112);
            return;
        }
        if (mPbPage) {
            drawSectionHeader(menu, x, y, w, "PB OPTIONS");
            for (int i = 2; i < OPTION_COUNT; ++i)
                drawValueRow(menu, x, y + (i - 1) * ROW_H, w, optionName(i), optionValue(i),
                             mSel == i, i <= 6 && gSettings.favorite(optionSetting(i)), true);
            drawFooterText(menu, SUSAMUNE_GLYPH_A " Toggle / Edit   " SUSAMUNE_GLYPH_B " Back", x + 4, y + h - FOOT_SZ);
            return;
        }
        const int entries = ILing::count();
        const int listH = h - ROW_H;
        const int maxRows = listH / ROW_H;
        const int rows = menuRowCount(entries);
        const int start = listScrollStart(menuRowForSelection(mSel), rows, maxRows);
        int end = start + maxRows;
        if (end > rows) {
            end = rows;
        }

        int ry = y;
        int row = 0;

        if (row >= start && row < end) {
            drawSectionHeader(menu, x, ry, w, "PB PROFILE");
            ry += ROW_H;
        }
        row++;

        for (int i = 0; i < 2 && row < end; i++, row++) {
            if (row < start) {
                continue;
            }

            const bool selected = i == mSel;
            const char *value = optionValue(i);
            drawValueRow(menu, x, ry, w, optionName(i), value, selected,
                         false, true);
            ry += ROW_H;
        }

        if (ILing::pbProfile() == 0) {
            if (row >= start && row < end) {
                char theory[24];
                const char *value = "Incomplete";
                s32 qf;
                if (ILing::anyPercentTheoryQf(&qf)) {
                    const s32 millis = (qf / 120) * 1001 + ((qf % 120) * 1001) / 120;
                    snprintf(theory, sizeof(theory), "%d:%02d:%02d.%03d",
                             (int)(millis / 3600000),
                             (int)((millis / 60000) % 60),
                             (int)((millis / 1000) % 60),
                             (int)(millis % 1000));
                    value = theory;
                }
                drawValueRow(menu, x, ry, w, "Theoretical best", value,
                             false, false, true);
                ry += ROW_H;
            }
            row++;
        }

        if (row >= start && row < end) {
            drawValueRow(menu, x, ry, w, "PB options", "Open", mSel == 2, false, true);
            ry += ROW_H;
        }
        row++;

        for (int position = 0; position < entries && row < end; position++) {
            if (ILing::beginsMenuGroup(position)) {
                if (row >= start) {
                    drawSectionHeader(menu, x, ry, w,
                                      ILing::menuGroupName(position));
                    ry += ROW_H;
                }
                row++;
                if (row >= end) break;
            }
            if (row < start) {
                row++;
                continue;
            }

            const int entry = ILing::menuEntryAt(position);
            const bool selected = !isOption() &&
                                  position == selectedPosition();
            char pb[64];
            const char *value = "(PB: --)";
            const s32 qf = ILing::pbQf(entry);
            if (qf >= 0) {
                    ILing::formatTime(qf, pb, sizeof(pb),
                                  "(PB: %d:%02d.%03d)");
                value = pb;
            }
            const int location = ILing::startChoice(entry);
            if (location || hasEpisodePicker(entry)) {
                JapaneseUi::TextBuffer translation;
                char time[24];
                if (qf >= 0) ILing::formatTime(qf, time, sizeof(time));
                else snprintf(time, sizeof(time), "--");
                if (location)
                    snprintf(pb, sizeof(pb), "%s  (PB: %s)",
                             JapaneseUi::text(ILing::startChoiceName(entry, location), translation), time);
                else if (ILing::choosesPlazaState(entry))
                    snprintf(pb, sizeof(pb), "%s  (PB: %s)",
                             JapaneseUi::text(ILing::plazaStateName(ILing::selectedEpisode(entry)), translation), time);
                else
                    snprintf(pb, sizeof(pb), "E%d  (PB: %s)",
                             ILing::selectedEpisode(entry) + 1, time);
                value = pb;
            }
            drawValueRow(menu, x, ry, w, ILing::label(entry), value, selected,
                         false, true);
            ry += ROW_H;
            row++;
        }

        drawScrollHints(menu, x, y, w, listH, start, end, rows);
        const int entry = isOption() ? -1 : selectedEntry();
        const int locations = ILing::startChoiceCount(entry);
        const bool plazaChoice = ILing::choosesPlazaState(entry);
        const char *hint = mChoosingEpisode
            ? (locations && !plazaChoice && hasEpisodePicker(entry)
                ? SUSAMUNE_GLYPH_A " Keep  " SUSAMUNE_GLYPH_B " Back  " SUSAMUNE_GLYPH_X " Switch picker"
                : SUSAMUNE_GLYPH_A " Keep  " SUSAMUNE_GLYPH_B " Back  " SUSAMUNE_GLYPH_C " Select")
            : isOption()
            ? SUSAMUNE_GLYPH_A " Toggle" SUSAMUNE_GLYPH_SLASH "Edit  "
              SUSAMUNE_GLYPH_X " Shine  " SUSAMUNE_GLYPH_C
              " U" SUSAMUNE_GLYPH_SLASH "D Select L"
              SUSAMUNE_GLYPH_SLASH "R Section"
            : plazaChoice
            ? SUSAMUNE_GLYPH_A " Start  START Pos.  " SUSAMUNE_GLYPH_Z " State  "
              SUSAMUNE_GLYPH_Y " Stats  " SUSAMUNE_GLYPH_X " Delete"
            : locations
            ? SUSAMUNE_GLYPH_A " Start  " SUSAMUNE_GLYPH_Z " Start location  "
              SUSAMUNE_GLYPH_Y " Stats  " SUSAMUNE_GLYPH_X " Delete"
            : ILing::canChooseEpisode(entry)
            ? SUSAMUNE_GLYPH_A " Start  " SUSAMUNE_GLYPH_Z " Episode  "
              SUSAMUNE_GLYPH_Y " Stats  " SUSAMUNE_GLYPH_X " Delete"
            : SUSAMUNE_GLYPH_A " Start  " SUSAMUNE_GLYPH_X " Delete  "
              SUSAMUNE_GLYPH_Y " Stats  " SUSAMUNE_GLYPH_C " Move";
        drawFooterText(menu, hint, x + 4, y + h - FOOT_SZ);
        if (mChoosingEpisode) {
            const bool location = (mEpisodeChoice & START_LOCATION) != 0;
            const int count = location ? locations : 8;
            const int selected = mEpisodeChoice & ~START_LOCATION;
            const int visible = count < 8 ? count : 8;
            const int first = listScrollStart(selected, count, visible);
            const int width = plazaChoice ? 232 : 172;
            const int dx = x + w - width - 4;
            const int dy = y + 8;
            menu->fillMenuBox(dx, dy, width, (visible + 2) * ROW_H, cPanel());
            menu->fillMenuBox(dx, dy, width, 3, cAccent());
            menu->drawMenuText(location ? "Start location" : plazaChoice ? "PLAZA STATE" : "START EPISODE",
                               dx + 12, dy + 9, FOOT_SZ, FOOT_SZ, cTitle());
            for (int i = first; i < first + visible; ++i) {
                char name[32];
                const char *label = name;
                if (location) label = ILing::startChoiceName(entry, i);
                else if (plazaChoice) label = ILing::plazaStateName(i);
                else snprintf(name, sizeof(name), "Episode %d", i + 1);
                drawValueRow(menu, dx + 4, dy + (i - first + 1) * ROW_H,
                             width - 8, label, "", selected == i, false, true);
            }
            drawScrollHints(menu, dx, dy + ROW_H, width, visible * ROW_H,
                            first, first + visible, count);
        }
    }

private:
    enum { OPTION_COUNT = 8, START_LOCATION = 0x80 };

    static bool hasEpisodePicker(int entry) {
        return ILing::canChooseEpisode(entry) || ILing::choosesPlazaState(entry);
    }
    // Every Plaza state in the IL catalog also has a spawn selector.
    static bool plazaPickers(int entry) { return ILing::choosesPlazaState(entry); }
    static int pickerValue(int entry, bool location) {
        return location ? START_LOCATION | ILing::startChoice(entry) : ILing::selectedEpisode(entry);
    }
    static bool canChooseStart(int entry) {
        return ILing::startChoiceCount(entry) || hasEpisodePicker(entry);
    }

    bool isOption() const { return mSel < OPTION_COUNT; }
    int selectedPosition() const { return mSel - OPTION_COUNT; }
    int selectedEntry() const {
        return ILing::menuEntryAt(selectedPosition());
    }

    static SettingId optionSetting(int option) {
        static const u8 kSettings[5] = {
            SETTING_ILING_RECORDING,
            SETTING_ILING_POPUP,
            SETTING_ILING_FANFARE,
            SETTING_ILING_RECENT,
            SETTING_ILING_SHORT_NAMES,
        };
        return (SettingId)kSettings[option - 2];
    }

    static const char *optionName(int option) {
        static const char kNames[] =
            "PB profile\0Profile name\0Record IL PBs\0PB popup\0PB fanfare\0"
            "Recent IL history\0Recent IL names\0Recent IL display";
        return PackedText::at(kNames, option);
    }

    static const char *optionValue(int option) {
        if (option == 0) return ILing::pbProfileName(ILing::pbProfile());
        if (option == 1) {
            return ILing::pbProfileNameEditable(ILing::pbProfile())
                       ? "Edit"
                       : "Fixed";
        }
        if (option == OPTION_COUNT - 1) {
            return "Edit";
        }
        if (option == OPTION_COUNT - 2) {
            return gSettings.getBool(SETTING_ILING_SHORT_NAMES)
                       ? "Short"
                       : "Long";
        }
        if (option == 2 && gSettings.getBool(SETTING_STAGE_INTRO_SKIP)) {
            return "Off (Intro Skip)";
        }
        return gSettings.valueLabel(optionSetting(option));
    }

    void activateOption(Menu *menu, int direction) {
        if (mSel == 0) {
            ILing::cyclePbProfile(direction);
            menu->toast(ILing::pbProfileName(ILing::pbProfile()));
        } else if (mSel == 1) {
            if (ILing::pbProfileNameEditable(ILing::pbProfile())) {
                beginNameEditor();
            } else {
                menu->toast("This profile name is fixed");
            }
        } else
        if (mSel == OPTION_COUNT - 1) {
            gCreationExtras.beginRecentIlEditor();
        } else {
            gSettings.cycle(optionSetting(mSel), direction);
        }
    }

    void jumpSection(int direction) {
        const int position = selectedPosition();
        int groupFirst = position;
        while (groupFirst > 0 && !ILing::beginsMenuGroup(groupFirst)) {
            groupFirst--;
        }
        const int destination = ILing::jumpMenuGroup(position, direction);
        if ((direction < 0 && groupFirst == 0) ||
            (direction > 0 && destination == 0)) {
            mSel = 0;
            return;
        }
        mSel = OPTION_COUNT + destination;
    }

    void jumpFromOptions(int direction) {
        const int first = direction > 0 ? 0 : ILing::jumpMenuGroup(0, -1);
        mSel = OPTION_COUNT + first;
    }

    static int menuRowForPosition(int position) {
        int row = position;
        for (int i = 0; i <= position; i++) {
            if (ILing::beginsMenuGroup(i)) row++;
        }
        return row;
    }

    static int menuRowCount(int entries) {
        return 4 + theoryRows() +
               menuRowForPosition(entries - 1) + 1;
    }

    static int menuRowForSelection(int selection) {
        if (selection < 2) return 1 + selection;
        if (selection < OPTION_COUNT) return 3 + theoryRows();
        return 4 + theoryRows() +
               menuRowForPosition(selection - OPTION_COUNT);
    }

    static int theoryRows() { return ILing::pbProfile() == 0 ? 1 : 0; }

    void beginNameEditor() {
        const char *name = ILing::pbProfileName(ILing::pbProfile());
        mNameLength = 0;
        while (mNameLength + 1 < SUSAMUNE_ILING_PROFILE_NAME_SIZE &&
               name[mNameLength]) {
            mNameBuffer[mNameLength] = name[mNameLength];
            mNameLength++;
        }
        mNameBuffer[mNameLength] = '\0';
        mNameCursor = 0;
        mNamePage = 0x80;
        mNameUpper = false;
        mEditingName = true;
    }

    void updateNameEditor(TMarioGamePad *pad) {
        const u32 pressed = pad->mButtons.mRapidInput;
        if (pressed & TMarioGamePad::START) {
            if (!(pad->mButtons.mInput & TMarioGamePad::X)) {
                ILing::setPbProfileName(ILing::pbProfile(), mNameBuffer);
            }
            mEditingName = false;
            return;
        }
        if (pressed & TMarioGamePad::Z) {
            mNameLength = 0;
            mNameBuffer[0] = '\0';
            return;
        }
        updateCreationKeyboardText(pad, mNameBuffer, mNameLength,
                                   SUSAMUNE_ILING_PROFILE_NAME_SIZE - 1,
                                   mNamePage, mNameUpper, mNameCursor);
    }

    void drawNameEditor(Menu *menu) const {
        drawCreationKeyboard(menu, "Name PB profile",
                             mNameBuffer[0] ? mNameBuffer : "(Custom profile)",
                             mNamePage, mNameUpper, mNameCursor);
    }

    static void formatStatsTime(s32 qf, char *out, u32 size) {
        if (qf < 0) {
            snprintf(out, size, "--");
            return;
        }
        const u64 millis64 = (u64)(u32)qf * 1001u / 120u;
        const u32 millis = (u32)millis64;
        if (millis < 60000u)
            snprintf(out, size, "%lu.%03lu", millis / 1000u,
                     millis % 1000u);
        else
            snprintf(out, size, "%lu:%02lu.%03lu", millis / 60000u,
                     (millis / 1000u) % 60u, millis % 1000u);
    }

    static void formatPlayedTime(u32 qf, char *out, u32 size) {
        const u64 seconds = ((u64)qf * 1001u) / 120000u;
        snprintf(out, size, "%lu:%02lu:%02lu",
                 (u32)(seconds / 3600u),
                 (u32)((seconds / 60u) % 60u),
                 (u32)(seconds % 60u));
    }

    void drawStats(Menu *menu) const {
        SplitStats::Summary stats;
        if (!SplitStats::summary(mStatsEntry, &stats)) return;

        const int x = 52;
        const int y = 40;
        const int w = 536;
        const int h = mShowingSegments ? 360 : 320;
        menu->fillMenuBox(0, 0, 640, 480, cBackdrop());
        menu->fillMenuBox(x, y, w, h, cPanel());
        menu->fillMenuBox(x, y, w, 3, cAccent());
        menu->drawMenuText(mShowingSegments ? "IL SEGMENTS" : "IL STATS",
                       x + 20, y + 16, TITLE_SZ, TITLE_SZ, cTitle());
        drawSelectedText(menu, stats.routeName, x + 20, y + 47);

        char scope[40];
#if defined(SUSAMUNE_VERSION_JP)
        const char *region = "JP";
#elif defined(SUSAMUNE_VERSION_US)
        const char *region = "US";
#else
        const char *region = "PAL";
#endif
        snprintf(scope, sizeof(scope), "%s / PB: %s", region,
                 ILing::pbProfileName(ILing::pbProfile()));
        drawDimFooterText(menu, scope, x + 20, y + 71);

        int rowY = y + 100;
        if (mShowingSegments) {
            drawSectionHeader(menu, x + 16, rowY, w - 32,
                              "PB SPLIT (SEGMENT) / GOLD");
            rowY += ROW_H;
            for (u8 i = 0; i < stats.segmentCount; i++, rowY += ROW_H) {
                const SplitStats::Summary::Segment &segment = stats.segments[i];
                char label[16];
                char split[20];
                char duration[20];
                char gold[20];
                char value[64];
                if (stats.segmentCount == 1)
                    snprintf(label, sizeof(label), "Terminal");
                else
                    snprintf(label, sizeof(label), "Segment %d", (int)i + 1);
                formatStatsTime(segment.pbSplitQf, split, sizeof(split));
                formatStatsTime(segment.pbSegmentQf, duration,
                                sizeof(duration));
                formatStatsTime(segment.goldQf, gold, sizeof(gold));
                if (i == 0)
                    snprintf(value, sizeof(value), "%s   Gold: %s", split, gold);
                else
                    snprintf(value, sizeof(value), "%s (%ss)   Gold: %s",
                             split, duration, gold);
                drawValueRow(menu, x + 16, rowY, w - 32, label, value,
                             i == mStatsSegment, false, false);
            }
        } else {
            const SplitStats::StorageState storageState =
                SplitStats::storageState();
            static const char *const kStorageNames[] = {
                "Session only", "Read only", "Saving...", "Save failed",
                "SD-backed",
            };
            const char *storage = kStorageNames[storageState];
            menu->drawMenuText(storage,
                           x + w - 20 - Menu::textWidth(storage, FOOT_SZ),
                           y + 71, FOOT_SZ, FOOT_SZ,
                           storageState == SplitStats::STORAGE_FAILED
                               ? col(245, 95, 85, 255)
                               : cRowDim());

            char values[5][32];
            drawSectionHeader(menu, x + 16, rowY, w - 32, "SUMMARY");
            rowY += ROW_H;
            snprintf(values[0], sizeof(values[0]), "%lu", stats.attempts);
            const u32 pct = stats.attempts
                                ? (u32)(((u64)stats.finishes * 10000u) /
                                        stats.attempts)
                                : 0;
            snprintf(values[1], sizeof(values[1]), "%lu (%lu.%02lu pct)",
                     stats.finishes, pct / 100u, pct % 100u);
            snprintf(values[2], sizeof(values[2]), "%lu", stats.golds);
            if (stats.sumBestQf >= 0)
                formatStatsTime(stats.sumBestQf, values[3], sizeof(values[3]));
            else
                snprintf(values[3], sizeof(values[3]), "Incomplete");
            formatPlayedTime(stats.playedQf, values[4], sizeof(values[4]));
            static const char *const kLabels[] = {
                "Total attempts", "Finished", "Golds", "Sum of best",
                "Time played",
            };
            for (u8 i = 0; i < 5; i++, rowY += ROW_H)
                drawValueRow(menu, x + 16, rowY, w - 32,
                             kLabels[i], values[i], false, false, false);
        }

        const char *hint = mShowingSegments
                               ? SUSAMUNE_GLYPH_C " Select   "
                                 SUSAMUNE_GLYPH_X " Delete Gold   "
                                 SUSAMUNE_GLYPH_B " Summary   START Close"
                               : SUSAMUNE_GLYPH_A " Segments   "
                                 SUSAMUNE_GLYPH_B SUSAMUNE_GLYPH_SLASH
                                 "START Back";
        drawFooterText(menu, hint, x + (w - Menu::textWidth(hint, FOOT_SZ)) / 2, y + h - 25);

        if (mConfirmGoldDelete) {
            char question[40];
            snprintf(question, sizeof(question), "Delete Segment %d Gold?",
                     (int)mStatsSegment + 1);
            const char *confirm =
                SUSAMUNE_GLYPH_A " Yes    " SUSAMUNE_GLYPH_B " No";
            menu->fillMenuBox(x + 78, y + 132, w - 156, 104,
                          JUtility::TColor(36, 30, 20, 250));
            menu->fillMenuBox(x + 78, y + 132, w - 156, 3, cAccent());
            drawSelectedText(menu, question, x + (w - Menu::textWidth(question, ROW_SZ)) / 2, y + 153);
            drawFooterText(menu, confirm, x + (w - Menu::textWidth(confirm, FOOT_SZ)) / 2, y + 205);
        }
    }

    int mSel;
    bool mPbPage;
    bool mConfirmDelete;
    RawPromptInput mPromptInput;
    bool mEditingName;
    u8 mNameCursor;
    u8 mNamePage;
    u8 mNameLength;
    bool mNameUpper;
    char mNameBuffer[SUSAMUNE_ILING_PROFILE_NAME_SIZE];
    bool mChoosingEpisode;
    u8 mEpisodeChoice;
    bool mShowingStats;
    bool mShowingSegments;
    bool mConfirmGoldDelete;
    s16 mStatsEntry;
    u8 mStatsSegment;
};

// ---------------------------------------------------------------------
// Ghost library -- paged, console-only asynchronous SD storage.
// ---------------------------------------------------------------------
namespace GhostVisualMenu {
extern const char kOpen[];
const char *entryLabel(const char *label);
const char *entryHelp(const char *help);
bool hiddenSelection(int selection);
int compactRow(int row);
int expandedRow(int row);
bool update(Menu *menu, TMarioGamePad *pad, int &selected, u16 pressed);
void draw(Menu *menu, int x, int y, int w, int h, int selected);
}
// A static table inside an inline member function is emitted as a COMDAT input. A new
// one must not join the frozen mixed .foxtrot.rodata input, whose ownership the pinned
// link cannot split; its own .foxtrot.rodata.<name> section gives it one owner. Ordinary
// links still place it in .foxtrot.rodata.
#define MENU_OWNED_RODATA(name) __attribute__((section(".foxtrot.rodata." name)))

class GhostsTab : public MenuTab {
    friend class Menu;
public:
    GhostsTab()
        : mSel(0), mConfirmDelete(false), mDeleteImported(false),
          mConfirmSave(false),
          mSaveIdentity(0), mChoice(CHOICE_NONE),
          mLaunch(LAUNCH_IDLE), mPBAction(PB_ACTION_NONE), mPBToken(0),
          mProtectedPBToken(0), mProtectedSavePending(false) {
        mSaveName[0] = '\0';
        mPBName[0] = '\0';
        mPrimaryRef.selection = -1;
        mPrimaryRef.identity = {};
        mSecondaryRef.selection = -1;
        mSecondaryRef.identity = {};
    }

    const char *title() const override { return "Ghosts"; }
    bool grabsInput() const override {
        return mConfirmDelete || mConfirmSave || mChoice != CHOICE_NONE ||
               mLaunch != LAUNCH_IDLE || mPBAction != PB_ACTION_NONE ||
               mProtectedPBToken != 0;
    }
    bool suppressesBinds() const override {
        if (grabsInput()) return true;
        const u16 held = JUTGamePad::mPadStatus[0].mButton;
        return (held & (JUTGamePad::A | JUTGamePad::X |
                        JUTGamePad::Y | JUTGamePad::Z)) != 0;
    }

    bool beginProtectedPBSave(Menu *menu, u32 token) override {
        if (GhostRecording::ownsSession() && !GhostRecording::selectForSave(token)) return false;
        char name[SUSAMUNE_GHOST_NAME_SIZE];
        u32 identity = 0;
        if (token == 0 || !Ghost::hasUnsavedPBToken(token) ||
            !Ghost::copySaveableName(name, sizeof(name), &identity) ||
            identity != token) {
            return false;
        }

        mConfirmDelete = false;
        mConfirmSave = false;
        mChoice = CHOICE_NONE;
        mLaunch = LAUNCH_IDLE;
        mPBAction = PB_ACTION_NONE;
        mPBToken = 0;
        mProtectedPBToken = token;
        mProtectedSavePending = false;
        mSaveIdentity = token;
        strncpy(mSaveName, name, sizeof(mSaveName));
        mSaveName[sizeof(mSaveName) - 1] = '\0';
        mPromptInput.begin(JUTGamePad::B);
        prepareProtectedPBSave(menu);
        return true;
    }

    void update(Menu *menu, TMarioGamePad *pad) override {
        if (mChoice == CHOICE_COMPARE) {
            if (mPromptInput.update() & JUTGamePad::B) GhostStorage::cancelComparison();
            if (!GhostStorage::comparisonPending()) {
                mChoice = CHOICE_NONE;
                mPromptInput.clear();
                if (GhostComparisonNative::displaying()) menu->hide();
            }
            return;
        }
        if (mChoice == CHOICE_WEB_WORLDS || mChoice == CHOICE_WEB_LEVELS) {
            const u16 pressed=mPromptInput.update();
            const u32 nav=menu->navigationInput(pad);
            const int first=webGroupStart(mWebGroup);
            const int next=ILing::jumpMenuGroup(first,1);
            const int count=mChoice==CHOICE_WEB_WORLDS?webGroupCount()+1:
                (next?next:ILing::count())-first;
            if(nav&TMarioGamePad::CSTICK_UP)mSel=wrap(mSel-1,count);
            if(nav&TMarioGamePad::CSTICK_DOWN)mSel=wrap(mSel+1,count);
            if(pressed&JUTGamePad::B) {
                if(mChoice==CHOICE_WEB_LEVELS){mChoice=CHOICE_WEB_WORLDS;mSel=mWebGroup+1;}
                else {mChoice=mWebBack;mSel=0;}
            } else if(pressed&JUTGamePad::A) {
                if(mChoice==CHOICE_WEB_WORLDS && mSel) {
                    mWebGroup=mSel-1;mChoice=CHOICE_WEB_LEVELS;mSel=0;
                } else {
                    const int entry=mChoice==CHOICE_WEB_WORLDS?-1:ILing::menuEntryAt(first+mSel);
                    if(GhostStorage::browseOnline(false,entry)){mChoice=CHOICE_ONLINE_GHOSTS;mSel=0;}
                    else menu->toast(storageStatus());
                }
            }
            return;
        }
        if(mChoice==CHOICE_WEB_DESCRIPTION) {
            auto &draft=GhostStorage::uploadDraft();
            const u16 pressed=mPromptInput.update();
            if(pressed&JUTGamePad::START) {
                if(JUTGamePad::mPadStatus[0].mButton&JUTGamePad::X)draft.upload=draft.backup;
                draft.length=strlen(draft.upload.description);
                mChoice=CHOICE_WEB_UPLOAD;mSel=1;
                mPromptInput.begin(JUTGamePad::A|JUTGamePad::B);return;
            }
            if(pressed&JUTGamePad::Z){draft.length=0;draft.upload.description[0]=0;}
            else updateCreationKeyboardButtons(pressed,draft.upload.description,draft.length,
                GHOST_SERVICE_DESCRIPTION_MAX,draft.page,draft.uppercase,draft.cursor);
            return;
        }
        if(mChoice==CHOICE_WEB_ACCOUNT || mChoice==CHOICE_WEB_UPLOAD) {
            const u16 pressed=mPromptInput.update();
            const auto *account=GhostStorage::accountInfo();
            if(pressed&JUTGamePad::B){
                if(mChoice==CHOICE_WEB_UPLOAD) {
                    if(!GhostStorage::closeUpload())return;
                    mChoice=CHOICE_EXPORT; mSel=mPrimaryRef.selection;
                    mPromptInput.begin(JUTGamePad::A | JUTGamePad::B | JUTGamePad::Y | JUTGamePad::Z);
                } else {
                    if(GhostStorage::busy())GhostStorage::closeOnline();
                    mChoice=mAccountBack;mSel=0;
                }
                return;
            }
            if(GhostStorage::busy())return;
            if(mChoice==CHOICE_WEB_UPLOAD) {
                const u32 nav=menu->navigationInput(pad);
                if(nav&(TMarioGamePad::CSTICK_UP|TMarioGamePad::CSTICK_DOWN))mSel^=1;
                if(pressed&JUTGamePad::A) {
                    if(mSel==1) {
                        auto &draft=GhostStorage::uploadDraft();draft.backup=draft.upload;
                        mChoice=CHOICE_WEB_DESCRIPTION;mPromptInput.begin(0xffff);
                    } else if(account->linked) {GhostStorage::uploadOnline(mPrimaryRef.identity);menu->toast(storageStatus());}
                    else {mAccountBack=CHOICE_WEB_UPLOAD;mChoice=CHOICE_WEB_ACCOUNT;GhostStorage::accountAction(GHOST_ACCOUNT_STATUS);}
                }
            } else {
                const u32 nav=menu->navigationInput(pad);
                if(nav&TMarioGamePad::CSTICK_UP)mSel=wrap(mSel-1,3);
                if(nav&TMarioGamePad::CSTICK_DOWN)mSel=wrap(mSel+1,3);
                if(pressed&JUTGamePad::A){GhostStorage::accountAction(mSel==0?GHOST_ACCOUNT_LINK:mSel==1?GHOST_ACCOUNT_POLL:GHOST_ACCOUNT_UNLINK);menu->toast(storageStatus());}
            }
            return;
        }
        if (mChoice == CHOICE_GET_GHOSTS || mChoice == CHOICE_ONLINE_GHOSTS) {
            const u16 pressed = mPromptInput.update();
            const u32 nav = menu->navigationInput(pad);
            if (pressed & JUTGamePad::B) {
                if (mChoice == CHOICE_ONLINE_GHOSTS) GhostStorage::closeOnline();
                mChoice = CHOICE_NONE; mSel = IMPORT_SCAN_SELECTION; mPromptInput.clear();
                return;
            }
            const GhostServicePage *page = GhostStorage::onlinePage();
            const int count = mChoice == CHOICE_GET_GHOSTS ? 3 : page ? page->count : 0;
            if (count) {
                if (nav & TMarioGamePad::CSTICK_UP) mSel = wrap(mSel - 1, count);
                if (nav & TMarioGamePad::CSTICK_DOWN) mSel = wrap(mSel + 1, count);
            }
            if (mChoice == CHOICE_GET_GHOSTS && (pressed & JUTGamePad::A)) {
                if (mSel == 0) {
                    beginWebPicker();
                } else if(mSel==2) {
                    mAccountBack=CHOICE_GET_GHOSTS;mChoice=CHOICE_WEB_ACCOUNT;mSel=0;
                    GhostStorage::accountAction(GHOST_ACCOUNT_STATUS);
                } else {
                    const bool started = GhostStorage::scanImports();
                    menu->toast(started ? "Scanning import folder..." : storageStatus());
                    mChoice = CHOICE_NONE; mSel = IMPORT_SCAN_SELECTION; mPromptInput.clear();
                }
            } else if (mChoice == CHOICE_ONLINE_GHOSTS && !GhostStorage::busy()) {
                if ((pressed & JUTGamePad::A) && count) {
                    GhostStorage::downloadOnline(mSel); menu->toast(storageStatus());
                } else if (pressed & JUTGamePad::Y) {
                    beginWebPicker();
                } else if (pressed & JUTGamePad::L) {
                    GhostStorage::browseOnline(); mSel = 0;
                } else if ((pressed & JUTGamePad::R) && page && page->next[0]) {
                    GhostStorage::browseOnline(true); mSel = 0;
                }
            }
            return;
        }
        if (mChoice == CHOICE_VISUALS) {
            if (GhostVisualMenu::update(menu, pad, mSel, mPromptInput.update())) {
                mChoice = CHOICE_NONE;
                mSel = DISPLAY_ROW;
                mPromptInput.clear();
            }
            return;
        }
        if (mProtectedPBToken != 0 && !mConfirmSave) {
            updateProtectedPBSave(menu, pad);
            return;
        }
        if (mPBAction != PB_ACTION_NONE) {
            updatePBAction(menu);
            return;
        }
        if (updateObserverLaunch(menu, pad)) return;
        if (mChoice != CHOICE_NONE) {
            updateChoice(menu, pad);
            return;
        }
        if (mConfirmDelete) {
            const u16 pressed = mPromptInput.update();
            if (pressed & JUTGamePad::A) {
                const bool started = GhostStorage::remove(mSecondaryRef.identity);
                if (started) {
                    menu->toast("Deleting ghost...");
                } else {
                    menu->toast(storageStatus());
                }
                mConfirmDelete = false;
                mPromptInput.clear();
            } else if (pressed & JUTGamePad::B) {
                mConfirmDelete = false;
                mPromptInput.clear();
            }
            return;
        }
        if (mConfirmSave) {
            const u16 pressed = mPromptInput.update();
            char name[SUSAMUNE_GHOST_NAME_SIZE];
            u32 identity = 0;
            const bool saveable = Ghost::copySaveableName(
                name, sizeof(name), &identity);
            const bool protectedSave = mProtectedPBToken != 0;
            if (protectedSave &&
                (!Ghost::hasUnsavedPBToken(mProtectedPBToken) ||
                 !saveable || identity != mProtectedPBToken)) {
                clearProtectedPBSave();
                return;
            }
            const bool changed = saveable && identity != mSaveIdentity;
            if (saveable) {
                strncpy(mSaveName, name, sizeof(mSaveName));
                mSaveName[sizeof(mSaveName) - 1] = '\0';
            }
            if (changed) {
                if (protectedSave) return;
                mSaveIdentity = identity;
                mPromptInput.begin(JUTGamePad::A | JUTGamePad::B);
                if (pressed & JUTGamePad::A) {
                    menu->toast("Ghost changed; confirm save again");
                }
                return;
            }
            if (pressed & JUTGamePad::A) {
                if (!saveable) {
                    menu->toast("No ghost recording to save");
                    mConfirmSave = false;
                } else if (GhostStorage::saveNew(mSaveIdentity)) {
                    menu->toast("Saving ghost...");
                    mConfirmSave = false;
                    if (protectedSave) {
                        mProtectedSavePending = true;
                        mPromptInput.begin(JUTGamePad::B);
                    }
                } else {
                    menu->toast(storageStatus());
                    mConfirmSave = protectedSave;
                    if (protectedSave)
                        mPromptInput.begin(JUTGamePad::A | JUTGamePad::B);
                }
                if (!mConfirmSave && !mProtectedSavePending)
                    mPromptInput.clear();
            } else if (pressed & JUTGamePad::B) {
                mConfirmSave = false;
                mPromptInput.clear();
                if (protectedSave) cancelProtectedPBSave(menu);
            }
            return;
        }
        const u32 rapid = menu->navigationInput(pad);
        if (rapid & TMarioGamePad::CSTICK_UP) {
            do { mSel = nextLibrarySelection(mSel, -1); }
            while (GhostVisualMenu::hiddenSelection(mSel));
        } else if (rapid & TMarioGamePad::CSTICK_DOWN) {
            do { mSel = nextLibrarySelection(mSel, 1); }
            while (GhostVisualMenu::hiddenSelection(mSel));
        } else if (rapid & TMarioGamePad::CSTICK_LEFT) {
            if (onPageRow()) changePage(menu, -1); else jumpSection(-1);
        } else if (rapid & TMarioGamePad::CSTICK_RIGHT) {
            if (onPageRow()) changePage(menu, 1); else jumpSection(+1);
        }

        if (rapid & TMarioGamePad::Y) {
            const bool imports = mSel >= IMPORT_SCAN_SELECTION;
            const bool started = imports ? GhostStorage::scanImports()
                                         : GhostStorage::refresh();
            if (started) {
                menu->toast(imports ? "Scanning import folder..."
                                    : "Refreshing ghosts...");
            } else {
                menu->toast(storageStatus());
            }
            return;
        }

        if (rapid & TMarioGamePad::A) {
            activate(menu);
        } else if (rapid & TMarioGamePad::Z) {
            share(menu);
        } else if (rapid & TMarioGamePad::X) {
            if (mSel == TARGET_ROW) {
                if (GhostWorldRuntime::active()) {
                    Ghost::stopObserver(); menu->toast("Replay stopped");
                } else if (GhostStorage::busy()) {
                    menu->toast(storageStatus());
                } else {
                    beginPBAction(menu, PB_ACTION_CLEAR_TARGET);
                }
            } else if (isPersonalSlot() || isImportedSlot()) {
                const bool imported = isImportedSlot();
                const int slot = imported ? selectedImportedSlot()
                                          : selectedPersonalSlot();
                const SusamuneGhostSlotInfo *info = imported
                    ? GhostStorage::importedSlot(slot)
                    : GhostStorage::slot(slot);
                if (info && (info->flags & SUSAMUNE_GHOST_SLOT_PRESENT) &&
                    (imported ||
                     !(info->flags & SUSAMUNE_GHOST_SLOT_UNSAFE)) &&
                    !GhostStorage::busy()) {
                    if (!GhostStorage::copyIdentity(imported, slot, &mSecondaryRef.identity)) return;
                    mSecondaryRef.selection = (s16)mSel;
                    mDeleteImported = imported;
                    mConfirmDelete = true;
                    mPromptInput.begin(JUTGamePad::A | JUTGamePad::B);
                }
            }
        }
    }

    void draw(Menu *menu, int x, int y, int w, int h) override {
        if(mChoice==CHOICE_WEB_DESCRIPTION) {
            const auto &draft=GhostStorage::uploadDraft();
            const char *text=draft.upload.description;
            while (draft.upload.description + draft.length - text > 40)
                text += MoonshineKanaCode(text, 2) >= 128 ? 2 : 1;
            drawCreationKeyboard(menu,"Ghost description",text,draft.page,draft.uppercase,draft.cursor);
            char count[32];snprintf(count,sizeof(count),"%u / 240",draft.length);
            menu->drawText(count,460,174,12,14,cValue());return;
        }
        if(mChoice==CHOICE_WEB_ACCOUNT || mChoice==CHOICE_WEB_UPLOAD) {
            const auto *account=GhostStorage::accountInfo();
            drawSectionHeader(menu,x,y,w,mChoice==CHOICE_WEB_UPLOAD?"UPLOAD GHOST":"DELFINO GHOSTS ACCOUNT");
            if(mChoice==CHOICE_WEB_UPLOAD) {
                char name[48];if(!copyRefName(mPrimaryRef,name,sizeof(name)))strcpy(name,"Saved ghost");
                drawValueRow(menu,x,y+ROW_H,w,"Saved ghost",name,false,false,true);
                drawValueRow(menu,x,y+2*ROW_H,w,"Account",account->linked?account->user:"Not linked",false,false,true);
                if (drawUploadProgress(menu, x, y + 4 * ROW_H, w)) return;
                drawValueRow(menu,x,y+4*ROW_H,w,account->linked?"Publish this ghost":"Link account first","",mSel==0,false,true);
                drawValueRow(menu,x,y+5*ROW_H,w,"Add description",GhostStorage::uploadDraft().length?"Edit":"Optional",mSel==1,false,true);
                menu->drawMenuText("Published ghosts are visible to everyone.",x+8,y+3*ROW_H,12,14,cRowDim());
            } else {
                drawValueRow(menu,x,y+ROW_H,w,"Account",account->linked?account->user:"Not linked",false,false,true);
                drawValueRow(menu,x,y+2*ROW_H,w,"Link account",account->pending?account->code:"",mSel==0,false,true);
                drawValueRow(menu,x,y+3*ROW_H,w,"Check link","",mSel==1,false,true);
                drawValueRow(menu,x,y+4*ROW_H,w,"Unlink this Wii","",mSel==2,false,true);
                menu->drawMenuText("On your phone or PC, visit:",x+8,y+5*ROW_H,12,14,cRowDim());
                menu->drawMenuText("zeldocto.github.io/delfino-ghosts/link",x+8,y+6*ROW_H,12,14,cValue());
                if(account->pending)menu->drawMenuText(account->code,x+8,y+7*ROW_H,20,22,cValue());
            }
            drawHelpLine(menu,x,y,w,h,storageStatus());return;
        }
        if(mChoice==CHOICE_WEB_WORLDS || mChoice==CHOICE_WEB_LEVELS) {
            const int first=webGroupStart(mWebGroup),next=ILing::jumpMenuGroup(first,1);
            const int count=mChoice==CHOICE_WEB_WORLDS?webGroupCount()+1:(next?next:ILing::count())-first;
            drawSectionHeader(menu,x,y,w,mChoice==CHOICE_WEB_WORLDS?"Delfino Ghosts":ILing::menuGroupName(first));
            const int listY=y+ROW_H,listH=h-ROW_H-HELP_H,rows=listH/ROW_H;
            const int start=listScrollStart(mSel,count,rows),end=start+rows<count?start+rows:count;
            for(int i=start;i<end;++i) {
                const char *label=mChoice==CHOICE_WEB_WORLDS?
                    (i?ILing::menuGroupName(webGroupStart(i-1)):"All levels"):
                    ILing::label(ILing::menuEntryAt(first+i));
                drawValueRow(menu,x,listY+(i-start)*ROW_H,w,label,"",mSel==i,false,true);
            }
            drawScrollHints(menu,x,listY,w,listH,start,end,count);
            drawHelpLine(menu,x,y,w,h,"Choose where the ghost starts. Other objectives from that scene may appear too.");
            return;
        }
        if (mChoice == CHOICE_GET_GHOSTS) {
            drawSectionHeader(menu, x, y, w, "GET GHOSTS");
            drawValueRow(menu, x, y + ROW_H, w, "Delfino Ghosts", "Browse", mSel == 0, false, true);
            drawValueRow(menu, x, y + 2 * ROW_H, w, "Scan SD imports", "Scan", mSel == 1, false, true);
            drawValueRow(menu,x,y+3*ROW_H,w,"Your account","Link / unlink",mSel==2,false,true);
            drawHelpLine(menu, x, y, w, h, mSel == 0 ?
                "Download compatible ghosts directly from the community. No account needed." :
                mSel==1?"Find MSGT files in your SD import folder.":"Link once to publish your saved ghosts from this Wii.");
            return;
        }
        if (mChoice == CHOICE_ONLINE_GHOSTS) {
            const GhostServicePage *page = GhostStorage::onlinePage();
            const int level=page?(int)(page->reserved>>24)-1:-1;
            drawSectionHeader(menu,x,y,w,level>=0 && level<ILing::count()?ILing::label(level):"Delfino Ghosts");
            if (page) for (u32 i = 0; i < page->count; ++i) {
                char title[32], author[40], time[24];
                const auto &entry = page->entries[i];
                const bool clip = entry.resultQf == SUSAMUNE_GHOST_RESULT_QF_NONE;
                const u32 qf = clip ? entry.durationQf : entry.resultQf;
                // Result QF is absolute; a clip's duration is not a finished-run time.
                // Each 120,000 QFs is exactly 1,001 seconds; split before multiplying.
                const u32 partMillis = ((qf % 120000u) * 1001u) / 120u;
                const u32 seconds = (qf / 120000u) * 1001u + partMillis / 1000u;
                snprintf(time, sizeof(time), "%lu:%02lu.%03lu",
                    seconds / 60u, seconds % 60u, partMillis % 1000u);
                snprintf(title, sizeof(title), "%.28s", entry.title);
                snprintf(author, sizeof(author), "by %.25s%s", entry.author, clip ? " (clip)" : "");
                const int rowY = y + ROW_H + static_cast<int>(i) * (ROW_H + 16);
                drawValueRow(menu, x, rowY, w, title, time, mSel == static_cast<int>(i), false, true);
                menu->drawMenuText(author, x + 16, rowY + ROW_H - 2, 12, 14, cRowDim());
            }
            drawHelpLine(menu, x, y, w, h - 18, GhostStorage::statusText());
            const char *footer = page ? SUSAMUNE_GLYPH_A " Download  " SUSAMUNE_GLYPH_R " Next  "
                SUSAMUNE_GLYPH_L " First  " SUSAMUNE_GLYPH_Y " Level  " SUSAMUNE_GLYPH_B " Back" :
                GhostStorage::busy() ? SUSAMUNE_GLYPH_B " Back" :
                SUSAMUNE_GLYPH_L " Retry  " SUSAMUNE_GLYPH_Y " Level  " SUSAMUNE_GLYPH_B " Back";
            menu->drawMenuText(footer, x + 8, y + h - 12, 12, 14, cRowDim());
            return;
        }
        if (mChoice == CHOICE_VISUALS) {
            GhostVisualMenu::draw(menu, x, y, w, h, mSel);
            return;
        }
        if (mProtectedPBToken != 0 && !mConfirmSave) {
            drawProtectedPBSave(menu, x, y, w);
            return;
        }
        if (mPBAction != PB_ACTION_NONE) {
            drawPBConfirmation(menu, x, y, w);
            return;
        }
        if (mLaunch != LAUNCH_IDLE) {
            drawWatchLoading(menu, x, y, w);
            return;
        }
        if (mChoice == CHOICE_ACTION || mChoice == CHOICE_EXPORT) {
            drawActionChoice(menu, x, y, w);
            return;
        }
        if (mConfirmDelete) {
            drawDeleteConfirmation(menu, x, y, w);
            return;
        }
        if (mConfirmSave) {
            drawSaveConfirmation(menu, x, y, w);
            return;
        }

        const int listH = h - ROW_H - HELP_H;
        const int maxRows = listH / ROW_H;
        const int getRow = GhostVisualMenu::compactRow(IMPORT_SCAN_DISPLAY);
        int selectedRow = GhostVisualMenu::compactRow(selectionRow(mSel));
        selectedRow = selectedRow == getRow ? 1 : selectedRow >= 1 && selectedRow < getRow ? selectedRow + 1 : selectedRow;
        const int displayCount = DISPLAY_ROW_COUNT - 3;
        const int start = listScrollStart(selectedRow, displayCount,
                                          maxRows);
        int end = start + maxRows;
        if (end > displayCount) end = displayCount;

        int ry = y;
        for (int visible = start; visible < end; visible++, ry += ROW_H) {
            const int ordered = visible == 1 ? getRow : visible > 1 && visible <= getRow ? visible - 1 : visible;
            const int row = GhostVisualMenu::expandedRow(ordered);
            if (row == 0) {
                drawSectionHeader(menu, x, ry, w, "GHOST LIBRARY");
            } else if (row == 1) {
                drawValueRow(menu, x, ry, w, rowName(DISPLAY_ROW),
                             GhostVisualMenu::kOpen,
                             mSel == DISPLAY_ROW, false, true);
            } else if (row == 2) {
                drawValueRow(menu, x, ry, w, rowName(OPACITY_ROW),
                             gSettings.valueLabel(SETTING_GHOST_OPACITY),
                             mSel == OPACITY_ROW, false, true);
            } else if (row == 3) {
                drawValueRow(menu, x, ry, w, rowName(APPEARANCE_ROW),
                             gSettings.valueLabel(SETTING_GHOST_APPEARANCE),
                             mSel == APPEARANCE_ROW, false, true);
            } else if (row == 4) {
                drawValueRow(
                    menu, x, ry, w, rowName(AUTO_TARGET_ROW),
                    gSettings.getBool(SETTING_GHOST_LAST_SUCCESS)
                        ? "Last success" : "Last attempt",
                    mSel == AUTO_TARGET_ROW, false, true);
            } else if (row == 5) {
                drawValueRow(
                    menu, x, ry, w, rowName(PB_SAVE_ROW),
                    gSettings.valueLabel(SETTING_PB_GHOST_SAVE_POLICY),
                    mSel == PB_SAVE_ROW, false, true);
            } else if (row == 6) {
                drawValueRow(menu, x, ry, w, rowName(PROFILE_ROW),
                             ILing::pbProfileName(ILing::pbProfile()),
                             mSel == PROFILE_ROW, false, true);
            } else if (row == 7) {
                char target[24];
                targetValue(target, sizeof(target));
                drawValueRow(menu, x, ry, w, rowName(TARGET_ROW), target,
                             mSel == TARGET_ROW, false, true);
            } else if (row == 8) {
                drawValueRow(menu, x, ry, w, rowName(INPUTS_ROW),
                             gSettings.valueLabel(SETTING_GHOST_INPUTS),
                             mSel == INPUTS_ROW, false, true);
            } else if (row == PERSONAL_SUMMARY_DISPLAY) {
                char summary[48];
                catalogSummary(summary, sizeof(summary));
                drawSectionHeader(menu, x, ry, w, summary);
            } else if (row == PERSONAL_PAGE_DISPLAY || row == IMPORTED_PAGE_DISPLAY) {
                const bool imported = row == IMPORTED_PAGE_DISPLAY;
                char page[40];
                pageValue(imported, page, sizeof(page));
                drawValueRow(menu, x, ry, w, rowName(imported ? IMPORTED_PAGE_SELECTION : PERSONAL_PAGE_SELECTION), page,
                    mSel == (imported ? IMPORTED_PAGE_SELECTION : PERSONAL_PAGE_SELECTION), false, true);
            } else if (row == SAVE_NEW_DISPLAY) {
                drawValueRow(menu, x, ry, w, rowName(SAVE_NEW_SELECTION), "New file",
                    mSel == SAVE_NEW_SELECTION, false, true);
            } else if (row >= PERSONAL_DISPLAY_FIRST &&
                       row < IMPORTED_SUMMARY_DISPLAY) {
                int index;
                if (rangeRowSlot(row, PERSONAL_DISPLAY_FIRST, &index)) {
                    drawPersonalSlot(menu, x, ry, w, index);
                } else {
                    drawRangeHeader(menu, x, ry, w, "PERSONAL", index,
                                    PERSONAL_SELECTION_COUNT);
                }
            } else if (row == IMPORTED_SUMMARY_DISPLAY) {
                char summary[64];
                importedSummary(summary, sizeof(summary));
                drawSectionHeader(menu, x, ry, w, summary);
            } else if (row == IMPORT_SCAN_DISPLAY) {
                drawValueRow(menu, x, ry, w, rowName(IMPORT_SCAN_SELECTION),
                             "Open",
                             mSel == IMPORT_SCAN_SELECTION, false, true);
            } else {
                int index;
                if (rangeRowSlot(row, IMPORTED_DISPLAY_FIRST, &index)) {
                    drawImportedSlot(menu, x, ry, w, index);
                } else {
                    drawRangeHeader(menu, x, ry, w, "IMPORTED", index,
                                    IMPORTED_SELECTION_COUNT);
                }
            }
        }

        drawScrollHints(menu, x, y, w, listH, start, end,
                        displayCount);
        const char *help = selectionHelp();
        drawHelpLine(menu, x, y, w, h - ROW_H, GhostTraceShare::busy() ? storageStatus() :
                     mSel == DISPLAY_ROW ? GhostVisualMenu::entryHelp(help) : help);
        const bool settingRow = mSel == DISPLAY_ROW || mSel == OPACITY_ROW ||
                                mSel == APPEARANCE_ROW ||
                                mSel == AUTO_TARGET_ROW ||
                                mSel == PB_SAVE_ROW || mSel == INPUTS_ROW;
        const char *footer = mSel == TARGET_ROW && GhostWorldRuntime::active()
            ? SUSAMUNE_GLYPH_A " Take over    " SUSAMUNE_GLYPH_X " Stop replay"
            : mChoice == CHOICE_SECOND
            ? SUSAMUNE_GLYPH_A " Choose ghost 2  " SUSAMUNE_GLYPH_C
              " L" SUSAMUNE_GLYPH_SLASH "R Section  "
              SUSAMUNE_GLYPH_B " Back"
            : settingRow
              ? SUSAMUNE_GLYPH_A " Change  " SUSAMUNE_GLYPH_C
                " L" SUSAMUNE_GLYPH_SLASH "R Section  "
                SUSAMUNE_GLYPH_Y " Rescan"
            : SUSAMUNE_GLYPH_A " Select  " SUSAMUNE_GLYPH_C
              " L" SUSAMUNE_GLYPH_SLASH "R Section  "
              SUSAMUNE_GLYPH_X " Delete  " SUSAMUNE_GLYPH_Z " Export";
        drawFooterText(menu, footer, x + 4, y + h - FOOT_SZ);
    }

private:
    const char *selectionHelp() const {
        if (onPageRow()) return "C-stick left/right changes pages. A opens the next page.";
        if (mSel == SAVE_NEW_SELECTION) return "Save your latest recording as a new personal ghost.";
        if (mSel == INPUTS_ROW)
            return "Show recorded controller inputs while watching.";
        if (mSel == DISPLAY_ROW)
            return "Shows or hides the selected ghost while racing or watching.";
        if (mSel == OPACITY_ROW)
            return "Changes how transparent the ghost looks in the stage.";
        if (mSel == APPEARANCE_ROW)
            return "Chooses Shadow Mario, Piantissimo or Mario as the ghost model.";
        if (mSel == AUTO_TARGET_ROW)
            return "Chooses whether a restart races the last attempt or success.";
        if (mSel == PB_SAVE_ROW)
            return "Chooses when to save a newly accepted PB ghost.";
        if (mSel == PROFILE_ROW)
            return "Selects which IL profile supplies PBs and ghost names.";
        if (mSel == TARGET_ROW && GhostWorldRuntime::active())
            return "Take control at this frame. Starts paused.";
        if (mSel == TARGET_ROW)
            return "Shows the pinned race ghost; press A or X to clear it.";
        if (mSel == IMPORT_SCAN_SELECTION)
            return STORAGE_TEXT("Browse Delfino Ghosts or scan your SD import folder.",
                "Browse Delfino Ghosts or use manage_data.py to import a replay.");
        if (isPersonalSlot())
            return "Select a saved replay for its available actions.";
        if (isImportedSlot())
            return "Select an imported replay for its available actions.";
        return "Browse saved and imported replays.";
    }

    enum Choice : u8 {
        CHOICE_NONE,
        CHOICE_ACTION,
        CHOICE_SECOND,
        CHOICE_COMPARE,
        CHOICE_VISUALS,
        CHOICE_TIMELINE,
        CHOICE_WATCH_CONTROLS,
        CHOICE_GET_GHOSTS, CHOICE_ONLINE_GHOSTS,
        CHOICE_WEB_WORLDS, CHOICE_WEB_LEVELS,
        CHOICE_WEB_ACCOUNT, CHOICE_WEB_UPLOAD, CHOICE_WEB_DESCRIPTION, CHOICE_EXPORT,
    };

    bool canComparePrimary() const {
        return canWatchPrimary() && mPrimaryRef.identity.profile != SUSAMUNE_GHOST_IMPORTED_PROFILE;
    }

    bool canWatchPrimary() const {
        return (mPrimaryRef.identity.flags & SUSAMUNE_GHOST_SLOT_STREAMED) && GhostRecording::enabled();
    }

    bool canRacePrimary() const {
        return mPrimaryRef.raceAllowed && GhostStorage::identityValid(mPrimaryRef.identity);
    }

    void beginActionChoice() {
        mChoice = CHOICE_ACTION;
        const u16 watch = (canWatchPrimary() ? JUTGamePad::Y : 0) | (canComparePrimary() ? JUTGamePad::X : 0);
        const u16 race = canRacePrimary() ? JUTGamePad::A : 0;
        mPromptInput.begin(JUTGamePad::B | JUTGamePad::Z | watch | race);
    }

    static int webGroupStart(int group) {
        int first=0;while(group-->0)first=ILing::jumpMenuGroup(first,1);return first;
    }
    static int webGroupCount() {
        int count=0,first=0;do{++count;first=ILing::jumpMenuGroup(first,1);}while(first);return count;
    }
    void beginWebPicker() {mWebBack=mChoice;mWebGroup=0;mChoice=CHOICE_WEB_WORLDS;mSel=0;}

    enum Launch : u8 {
        LAUNCH_IDLE,
        LAUNCH_ONE_PRIMARY,
        LAUNCH_TWO_PRIMARY,
        LAUNCH_TWO_SECONDARY,
    };

    enum PBAction : u8 {
        PB_ACTION_NONE,
        PB_ACTION_RACE,
        PB_ACTION_WATCH_ONE,
        PB_ACTION_WATCH_TWO,
        PB_ACTION_CLEAR_TARGET,
    };

    struct GhostRef {
        s16 selection;
        bool raceAllowed = false;
        GhostStorage::Identity identity;
    };

    enum {
        RANGE_SIZE = 10,
        DISPLAY_ROW = 0,
        OPACITY_ROW = 1,
        APPEARANCE_ROW = 2,
        AUTO_TARGET_ROW = 3,
        PB_SAVE_ROW = 4,
        PROFILE_ROW = 5,
        TARGET_ROW = 6,
        INPUTS_ROW = 7,
        PERSONAL_PAGE_SELECTION = 8,
        SAVE_NEW_SELECTION = 9,
        PERSONAL_SELECTION_FIRST = 10,
        PERSONAL_SELECTION_COUNT = SUSAMUNE_GHOST_CATALOG_PAGE_ENTRIES,
        IMPORT_SCAN_SELECTION = PERSONAL_SELECTION_FIRST +
                                PERSONAL_SELECTION_COUNT,
        IMPORTED_PAGE_SELECTION = IMPORT_SCAN_SELECTION + 1,
        IMPORTED_SELECTION_FIRST = IMPORTED_PAGE_SELECTION + 1,
        IMPORTED_SELECTION_COUNT = SUSAMUNE_GHOST_CATALOG_PAGE_ENTRIES,
        SELECTION_COUNT = IMPORTED_SELECTION_FIRST +
                          IMPORTED_SELECTION_COUNT,

        PERSONAL_RANGE_COUNT =
            (PERSONAL_SELECTION_COUNT + RANGE_SIZE - 1) / RANGE_SIZE,
        IMPORTED_RANGE_COUNT =
            (IMPORTED_SELECTION_COUNT + RANGE_SIZE - 1) / RANGE_SIZE,
        PERSONAL_SUMMARY_DISPLAY = 9,
        PERSONAL_PAGE_DISPLAY = PERSONAL_SUMMARY_DISPLAY + 1,
        SAVE_NEW_DISPLAY = PERSONAL_PAGE_DISPLAY + 1,
        PERSONAL_DISPLAY_FIRST = SAVE_NEW_DISPLAY + 1,
        PERSONAL_DISPLAY_COUNT = PERSONAL_SELECTION_COUNT +
                                 PERSONAL_RANGE_COUNT,
        IMPORTED_SUMMARY_DISPLAY = PERSONAL_DISPLAY_FIRST +
                                   PERSONAL_DISPLAY_COUNT,
        IMPORT_SCAN_DISPLAY = IMPORTED_SUMMARY_DISPLAY + 1,
        IMPORTED_PAGE_DISPLAY = IMPORT_SCAN_DISPLAY + 1,
        IMPORTED_DISPLAY_FIRST = IMPORTED_PAGE_DISPLAY + 1,
        DISPLAY_ROW_COUNT = IMPORTED_DISPLAY_FIRST +
                            IMPORTED_SELECTION_COUNT +
                            IMPORTED_RANGE_COUNT,
        SECTION_COUNT = 1 + PERSONAL_RANGE_COUNT + 1 +
                        IMPORTED_RANGE_COUNT,
    };

    static const char *rowName(int selection) {
        if (selection == DISPLAY_ROW) return GhostVisualMenu::entryLabel("Ghost display");
        if (selection == TARGET_ROW) return GhostWorldRuntime::active() ? "Take over here" : "Race target";
        if (selection == SAVE_NEW_SELECTION) return "Save latest ghost";
        if (selection == IMPORT_SCAN_SELECTION) return "Get ghosts";
        if (selection == PERSONAL_PAGE_SELECTION) return "Personal page";
        if (selection == IMPORTED_PAGE_SELECTION) return "Imported page";
        static const char names[] MENU_OWNED_RODATA("ghosts_rows") = "Ghost display\0Ghost opacity\0Ghost appearance\0Auto race target\0PB ghost save\0PB profile\0\0Ghost inputs";
        return PackedText::at(names, selection);
    }

    bool isPersonalSlot() const {
        return mSel >= PERSONAL_SELECTION_FIRST &&
               mSel < IMPORT_SCAN_SELECTION;
    }
    bool isImportedSlot() const {
        return mSel >= IMPORTED_SELECTION_FIRST;
    }
    int selectedPersonalSlot() const {
        return mSel - PERSONAL_SELECTION_FIRST;
    }
    int selectedImportedSlot() const {
        return mSel - IMPORTED_SELECTION_FIRST;
    }
    static int slotDisplayRow(int first, int slot) {
        return first + slot + slot / RANGE_SIZE + 1;
    }
    static int nextLibrarySelection(int selection, int direction) {
        int ordered = selection == IMPORT_SCAN_SELECTION ? 0 : selection < IMPORT_SCAN_SELECTION ? selection + 1 : selection;
        ordered = wrap(ordered + direction, SELECTION_COUNT);
        return ordered == 0 ? IMPORT_SCAN_SELECTION : ordered <= IMPORT_SCAN_SELECTION ? ordered - 1 : ordered;
    }
    static int selectionRow(int selection) {
        if (selection < PERSONAL_PAGE_SELECTION) return selection + 1;
        if (selection == PERSONAL_PAGE_SELECTION) return PERSONAL_PAGE_DISPLAY;
        if (selection == SAVE_NEW_SELECTION) return SAVE_NEW_DISPLAY;
        if (selection < IMPORT_SCAN_SELECTION) {
            return slotDisplayRow(PERSONAL_DISPLAY_FIRST,
                                  selection - PERSONAL_SELECTION_FIRST);
        }
        if (selection == IMPORT_SCAN_SELECTION) return IMPORT_SCAN_DISPLAY;
        if (selection == IMPORTED_PAGE_SELECTION) return IMPORTED_PAGE_DISPLAY;
        return slotDisplayRow(IMPORTED_DISPLAY_FIRST,
                              selection - IMPORTED_SELECTION_FIRST);
    }

    // Each range is one non-selectable heading followed by up to ten slots.
    // Selection IDs remain the storage slot IDs; only their display rows move.
    static bool rangeRowSlot(int row, int first, int *index) {
        const int offset = row - first;
        const int range = offset / (RANGE_SIZE + 1);
        const int within = offset % (RANGE_SIZE + 1);
        if (within == 0) {
            *index = range;
            return false;
        }
        *index = range * RANGE_SIZE + within - 1;
        return true;
    }

    static int sectionSelection(int section) {
        if (section == 0) return DISPLAY_ROW;
        section--;
        if (section < PERSONAL_RANGE_COUNT) {
            return PERSONAL_SELECTION_FIRST + section * RANGE_SIZE;
        }
        section -= PERSONAL_RANGE_COUNT;
        if (section == 0) return IMPORT_SCAN_SELECTION;
        section--;
        return IMPORTED_SELECTION_FIRST + section * RANGE_SIZE;
    }

    bool onPageRow() const {
        return mSel == PERSONAL_PAGE_SELECTION || mSel == IMPORTED_PAGE_SELECTION;
    }

    void changePage(Menu *menu, int direction) {
        const bool imported = mSel == IMPORTED_PAGE_SELECTION;
        const u32 total = GhostStorage::totalCount(imported);
        const u32 pages = total / SUSAMUNE_GHOST_CATALOG_PAGE_ENTRIES +
                          (total % SUSAMUNE_GHOST_CATALOG_PAGE_ENTRIES != 0);
        const u32 current = GhostStorage::pageOffset(imported) / SUSAMUNE_GHOST_CATALOG_PAGE_ENTRIES;
        const u32 next = pages == 0 ? 0 : direction < 0 ?
            (current == 0 ? pages - 1 : current - 1) : (current + 1 >= pages ? 0 : current + 1);
        const bool started = GhostStorage::refreshPage(imported, next * SUSAMUNE_GHOST_CATALOG_PAGE_ENTRIES);
        menu->toast(started ? "Loading ghost page..." : storageStatus());
    }

    static void pageValue(bool imported, char *out, u32 size) {
        const bool ready = imported ? GhostStorage::importedCatalogReady() : GhostStorage::catalogReady();
        if (!ready) { strncpy(out, "Not scanned", size); if (size) out[size - 1] = 0; return; }
        const u32 total = GhostStorage::totalCount(imported);
        u32 pages = total / SUSAMUNE_GHOST_CATALOG_PAGE_ENTRIES + (total % SUSAMUNE_GHOST_CATALOG_PAGE_ENTRIES != 0);
        if (!pages) pages = 1;
        snprintf(out, size, "%lu / %lu", GhostStorage::pageOffset(imported) / SUSAMUNE_GHOST_CATALOG_PAGE_ENTRIES + 1, pages);
    }

    void jumpSection(int direction) {
        if (direction > 0) {
            for (int section = 0; section < SECTION_COUNT; section++) {
                const int selection = sectionSelection(section);
                if (selection > mSel) {
                    mSel = selection;
                    return;
                }
            }
            mSel = sectionSelection(0);
            return;
        }

        for (int section = SECTION_COUNT - 1; section >= 0; section--) {
            const int selection = sectionSelection(section);
            if (selection < mSel) {
                mSel = selection;
                return;
            }
        }
        mSel = sectionSelection(SECTION_COUNT - 1);
    }

    void clearProtectedPBSave() {
        if (GhostRecording::ownsSession()) GhostRecording::selectForSave(0);
        mProtectedPBToken = 0;
        mConfirmSave = false;
        mSaveIdentity = 0;
        mProtectedSavePending = false;
        mPromptInput.clear();
    }

    void cancelProtectedPBSave(Menu *menu) {
        const u32 token = mProtectedPBToken;
        clearProtectedPBSave();
        WarpWheel::resumePBPrompt(token);
        menu->hide();
    }

    void prepareProtectedPBSave(Menu *) {
        if (!Ghost::hasUnsavedPBToken(mProtectedPBToken) || GhostStorage::busy()) return;
        mConfirmSave = true;
        mPromptInput.begin(JUTGamePad::A | JUTGamePad::B);
    }

    void updateProtectedPBSave(Menu *menu, TMarioGamePad *) {
        if (!Ghost::hasUnsavedPBToken(mProtectedPBToken)) {
            clearProtectedPBSave();
            return;
        }
        if (mPromptInput.update() & JUTGamePad::B) {
            cancelProtectedPBSave(menu);
            return;
        }
        if (GhostStorage::busy()) return;
        mProtectedSavePending = false;
        prepareProtectedPBSave(menu);
    }

    static const char *storageStatus() {
        return GhostStorage::statusText();
    }



    static bool selectionImported(int selection) {
        return selection >= IMPORTED_SELECTION_FIRST;
    }

    static int selectionSlot(int selection) {
        return selectionImported(selection)
            ? selection - IMPORTED_SELECTION_FIRST
            : selection - PERSONAL_SELECTION_FIRST;
    }

    static const SusamuneGhostSlotInfo *selectionInfo(int selection) {
        if (selection >= PERSONAL_SELECTION_FIRST &&
            selection < IMPORT_SCAN_SELECTION) {
            return GhostStorage::slot(selectionSlot(selection));
        }
        if (selection >= IMPORTED_SELECTION_FIRST &&
            selection < SELECTION_COUNT) {
            return GhostStorage::importedSlot(selectionSlot(selection));
        }
        return nullptr;
    }

    static bool captureRef(int selection, GhostRef *out) {
        const auto *info = selectionInfo(selection);
        if (!out || !info ||
            !GhostStorage::copyIdentity(selectionImported(selection), selectionSlot(selection), &out->identity) ||
            (out->identity.flags & SUSAMUNE_GHOST_SLOT_UNSAFE)) return false;
        out->selection = static_cast<s16>(selection);
        out->raceAllowed = GhostStorage::canRace(*info);
        return true;
    }

    static bool refStillValid(const GhostRef &ref) {
        return ref.selection >= 0 && GhostStorage::identityValid(ref.identity);
    }

    static bool sameRef(const GhostRef &a, const GhostRef &b) {
        return GhostStorage::sameIdentity(a.identity, b.identity);
    }

    static bool loadRef(const GhostRef &ref, bool observer, bool secondary) {
        if (!refStillValid(ref)) return false;
        return observer ? GhostStorage::loadObserver(ref.identity, secondary) : GhostStorage::load(ref.identity);
    }

    static bool copyRefName(const GhostRef &ref, char *out, u32 size) {
        return refStillValid(ref) && GhostStorage::copyIdentityName(ref.identity, out, size);
    }

    bool copyPBActionName(PBAction action, char *out, u32 size,
                          u32 *token) const {
        return action == PB_ACTION_CLEAR_TARGET
            ? Ghost::copyPlaybackUnsavedPBName(out, size, token)
            : Ghost::copyUnsavedPBName(out, size, token);
    }

    bool refreshPBAction() {
        u32 token = 0;
        char name[SUSAMUNE_GHOST_NAME_SIZE];
        if (!copyPBActionName(mPBAction, name, sizeof(name), &token)) {
            return false;
        }
        mPBToken = token;
        strncpy(mPBName, name, sizeof(mPBName));
        mPBName[sizeof(mPBName) - 1] = '\0';
        mPromptInput.begin(JUTGamePad::A | JUTGamePad::B);
        return true;
    }

    void executePBAction(Menu *menu, PBAction action) {
        switch (action) {
        case PB_ACTION_RACE:
            if (GhostStorage::busy()) {
                menu->toast(storageStatus());
            } else if (!loadRef(mPrimaryRef, false, false)) {
                menu->toast("Ghost row changed; choose again");
            } else {
                menu->toast("Loading ghost to race...");
            }
            mChoice = CHOICE_NONE;
            break;
        case PB_ACTION_WATCH_ONE:
            beginWatch(menu, false);
            break;
        case PB_ACTION_WATCH_TWO:
            beginWatch(menu, true);
            break;
        case PB_ACTION_CLEAR_TARGET:
            if (Ghost::observerActive()) {
                Ghost::stopObserver();
                menu->toast("Ghost watch ended");
            } else {
                Ghost::clearPlayback();
                menu->toast("Ghost race target cleared");
            }
            break;
        default:
            break;
        }
    }

    void finishPBAction(Menu *menu) {
        const PBAction action = mPBAction;
        mPBAction = PB_ACTION_NONE;
        mPBToken = 0;
        mPBName[0] = '\0';
        mPromptInput.clear();
        executePBAction(menu, action);
    }

    void beginPBAction(Menu *menu, PBAction action) {
        mPBAction = action;
        if (!refreshPBAction()) {
            finishPBAction(menu);
            return;
        }
        mChoice = CHOICE_NONE;
        gBinds.suppressUntilRelease();
    }

    void updatePBAction(Menu *menu) {
        if (!Ghost::hasUnsavedPBToken(mPBToken)) {
            if (!refreshPBAction()) finishPBAction(menu);
            return;
        }

        const u16 pressed = mPromptInput.update();
        if (pressed & JUTGamePad::B) {
            const bool returnToChoice = mPBAction == PB_ACTION_RACE ||
                mPBAction == PB_ACTION_WATCH_ONE ||
                mPBAction == PB_ACTION_WATCH_TWO;
            mPBAction = PB_ACTION_NONE;
            mPBToken = 0;
            mPBName[0] = '\0';
            mPromptInput.clear();
            if (returnToChoice) {
                mSel = mPrimaryRef.selection;
                beginActionChoice();
            }
            gBinds.suppressUntilRelease();
            return;
        }
        if (!(pressed & JUTGamePad::A)) return;

        if (!Ghost::discardUnsavedPB(mPBToken)) {
            if (!refreshPBAction()) finishPBAction(menu);
            return;
        }
        if (!refreshPBAction()) finishPBAction(menu);
    }

    void cancelLaunch(Menu *menu, const char *message) {
        Ghost::stopObserver();
        mLaunch = LAUNCH_IDLE;
        mPromptInput.clear();
        if (message) menu->toast(message);
    }

    bool beginWatch(Menu *menu, bool two) {
        // Every Watch attempt leaves the action/second-ghost modal first. A
        // rejected launch must give the surrounding menu its input back.
        mChoice = CHOICE_NONE;
        if (GhostStorage::busy()) {
            menu->toast(storageStatus());
            return false;
        }
        if (!refStillValid(mPrimaryRef) ||
            (two && (!refStillValid(mSecondaryRef) ||
                     sameRef(mSecondaryRef, mPrimaryRef)))) {
            menu->toast("Ghost row changed; choose again");
            return false;
        }
        if (!Ghost::beginObserverPreparation(two)) {
            menu->toast("Watch unavailable in this stage");
            return false;
        }
        if (!loadRef(mPrimaryRef, true, false)) {
            cancelLaunch(menu, storageStatus());
            return false;
        }
        mLaunch = two ? LAUNCH_TWO_PRIMARY : LAUNCH_ONE_PRIMARY;
        mPromptInput.begin(JUTGamePad::A | JUTGamePad::B);
        menu->toast(two ? "Loading ghost 1 of 2..."
                        : "Loading ghost to watch...");
        return true;
    }

    bool finishWatch(Menu *menu, int count) {
        if (!Ghost::startObserver()) {
            const char *reason = count == 2 ? "Ghost routes cannot be watched together" : "Replay could not start";
#if MOONSHINE_GHOST_TRACE
            if (count == 1 && GhostWorldRuntime::startError() == 6)
                reason = STORAGE_TEXT("Remove the GameCube memory card to watch",
                    "Set Dolphin Slot A to None to watch");
#endif
            cancelLaunch(menu, reason);
            return false;
        }
        mLaunch = LAUNCH_IDLE;
        mPromptInput.clear();
        const bool worldReplay = GhostWorldRuntime::active();
        if (worldReplay) mSel = TARGET_ROW;
        menu->hide();
        menu->toast(worldReplay ? "Loading replay - B + Start stops"
            : count == 2 ? "Warping to 2-ghost watch - B/Start exits"
            : "Warping to ghost watch - B/Start exits");
        return true;
    }

    bool updateObserverLaunch(Menu *menu, TMarioGamePad *) {
        if (mLaunch == LAUNCH_IDLE) return false;
        if (mPromptInput.update() & JUTGamePad::B) {
            cancelLaunch(menu, "Ghost watch canceled");
            mPromptInput.clear();
            return true;
        }
        if (!Ghost::observerPreparing()) {
            mLaunch = LAUNCH_IDLE;
            mPromptInput.clear();
            menu->toast(storageStatus());
            return true;
        }
        if (GhostStorage::busy()) return true;

        if (mLaunch == LAUNCH_ONE_PRIMARY) {
            if (!Ghost::observerTrackReady(false)) {
                cancelLaunch(menu, storageStatus());
            } else {
                finishWatch(menu, 1);
            }
            return true;
        }
        if (mLaunch == LAUNCH_TWO_PRIMARY) {
            if (!Ghost::observerTrackReady(false) ||
                !refStillValid(mSecondaryRef) ||
                !loadRef(mSecondaryRef, true, true)) {
                cancelLaunch(menu, "Ghost 2 changed or could not load");
            } else {
                mLaunch = LAUNCH_TWO_SECONDARY;
                menu->toast("Loading ghost 2 of 2...");
            }
            return true;
        }
        if (!Ghost::observerTrackReady(true)) {
            cancelLaunch(menu, storageStatus());
        } else {
            finishWatch(menu, 2);
        }
        return true;
    }

    void beginExportChoice(Menu *menu) {
        if (!GhostStorage::identityValid(mPrimaryRef.identity) ||
            mPrimaryRef.identity.profile == SUSAMUNE_GHOST_IMPORTED_PROFILE) {
            menu->toast("Select a personal ghost to export"); return;
        }
        mChoice = CHOICE_EXPORT;
        const u16 upload = GhostStorage::canUpload(mPrimaryRef.identity) ? JUTGamePad::Y : 0;
        mPromptInput.begin(JUTGamePad::A | JUTGamePad::B | JUTGamePad::Z | upload);
    }

    void updateExportChoice(Menu *menu) {
        const u16 pressed = mPromptInput.update();
        if (pressed & JUTGamePad::B) {
            mChoice = CHOICE_NONE; mSel = mPrimaryRef.selection; mPromptInput.clear(); return;
        }
        if (!(pressed & (JUTGamePad::A | JUTGamePad::Y))) return;
        if (GhostStorage::busy()) { menu->toast(storageStatus()); return; }
        if (!refStillValid(mPrimaryRef)) {
            mChoice = CHOICE_NONE; mSel = mPrimaryRef.selection; mPromptInput.clear();
            menu->toast("Ghost row changed; refresh"); return;
        }
        if (pressed & JUTGamePad::A) {
            const bool started = GhostStorage::exportShare(mPrimaryRef.identity);
            mChoice = CHOICE_NONE; mSel = mPrimaryRef.selection; mPromptInput.clear();
            menu->toast(started ? "Exporting ghost..." : storageStatus());
        } else if (GhostStorage::canUpload(mPrimaryRef.identity) && GhostStorage::beginUploadDraft()) {
            mChoice = CHOICE_WEB_UPLOAD; mSel = 0;
            mPromptInput.begin(JUTGamePad::A | JUTGamePad::B | JUTGamePad::Y);
            GhostStorage::accountAction(GHOST_ACCOUNT_STATUS);
        } else menu->toast(storageStatus());
    }

    void updateChoice(Menu *menu, TMarioGamePad *pad) {
        if (mChoice == CHOICE_EXPORT) { updateExportChoice(menu); return; }
        if (mChoice == CHOICE_ACTION) {
            const u16 pressed = mPromptInput.update();
            if (pressed & JUTGamePad::B) {
                mChoice = CHOICE_NONE;
                mPromptInput.clear();
            } else if(pressed&JUTGamePad::Z) {
                beginExportChoice(menu);
            } else if ((pressed & JUTGamePad::X) && canComparePrimary()) {
                mChoice = CHOICE_SECOND;
                mPromptInput.begin(JUTGamePad::A | JUTGamePad::B);
            } else if ((pressed & JUTGamePad::Y) && canWatchPrimary()) {
                beginPBAction(menu, PB_ACTION_WATCH_ONE);
            } else if ((pressed & JUTGamePad::A) && canRacePrimary()) {
                beginPBAction(menu, PB_ACTION_RACE);
            }
            return;
        }

        const u32 rapid = menu->navigationInput(pad);
        if (rapid & TMarioGamePad::CSTICK_UP) {
            mSel = wrap(mSel - 1, SELECTION_COUNT);
        } else if (rapid & TMarioGamePad::CSTICK_DOWN) {
            mSel = wrap(mSel + 1, SELECTION_COUNT);
        } else if (rapid & TMarioGamePad::CSTICK_LEFT) {
            if (onPageRow()) changePage(menu, -1); else jumpSection(-1);
        } else if (rapid & TMarioGamePad::CSTICK_RIGHT) {
            if (onPageRow()) changePage(menu, 1); else jumpSection(+1);
        }
        const u16 pressed = mPromptInput.update();
        if (pressed & JUTGamePad::B) {
            mSel = mPrimaryRef.selection;
            beginActionChoice();
            return;
        }
        if (pressed & JUTGamePad::A) {
            if (onPageRow()) { changePage(menu, 1); return; }
            if (!captureRef(mSel, &mSecondaryRef)) {
                menu->toast("Choose a saved, validated ghost");
            } else if (sameRef(mSecondaryRef, mPrimaryRef)) {
                menu->toast("Choose a different second ghost");
            } else {
                if (mSecondaryRef.identity.profile == SUSAMUNE_GHOST_IMPORTED_PROFILE) {
                    menu->toast("Choose a saved personal ghost");
                } else if (GhostStorage::beginComparison(mPrimaryRef.identity, mSecondaryRef.identity)) {
                    mChoice = CHOICE_COMPARE;
                    mPromptInput.begin(JUTGamePad::B);
                } else {
                    menu->toast(Ghost::hasUnsavedPB() ? "Save the PB ghost before comparing" : "Could not compare these ghosts");
                }
            }
        }
    }

    void beginNewSave(Menu *menu) {
        if (GhostStorage::busy()) { menu->toast(storageStatus()); return; }
        if (GhostRecording::ownsSession()) {
            GhostRecording::selectForSave(0);
            if (GhostRecording::capturing()) Ghost::prepareStreamDeparture();
        }
        if (!Ghost::copySaveableName(mSaveName, sizeof(mSaveName), &mSaveIdentity)) {
            menu->toast("No ghost recording to save");
            return;
        }
        mConfirmSave = true;
        mPromptInput.begin(JUTGamePad::A | JUTGamePad::B);
    }

    bool isEmptySaveRow() const {
        if (!isPersonalSlot() || !GhostStorage::catalogReady()) return false;
        const SusamuneGhostSlotInfo *info = GhostStorage::slot(selectedPersonalSlot());
        return !info || !(info->flags &
            (SUSAMUNE_GHOST_SLOT_PRESENT | SUSAMUNE_GHOST_SLOT_UNSAFE));
    }

    void activate(Menu *menu) {
        if (mSel == TARGET_ROW && GhostWorldRuntime::active()) {
            if (GhostWorldRuntime::takeOver()) {
                menu->hide();
                menu->toast("Takeover paused - Step or Resume gameplay in Practice");
            } else menu->toast("Watch one ghost in a loaded level before taking over");
            return;
        }
        if (onPageRow()) { changePage(menu, 1); return; }
        if (mSel == SAVE_NEW_SELECTION || isEmptySaveRow()) {
            beginNewSave(menu);
            return;
        }
        if (mSel == INPUTS_ROW) {
            gSettings.cycle(SETTING_GHOST_INPUTS, 1);
            return;
        }
        if (mSel == DISPLAY_ROW) {
            mChoice = CHOICE_VISUALS;
            mSel = 0;
            mPromptInput.begin(JUTGamePad::A | JUTGamePad::B);
            return;
        }
        if (mSel == OPACITY_ROW) {
            gSettings.cycle(SETTING_GHOST_OPACITY, 1);
            return;
        }
        if (mSel == APPEARANCE_ROW) {
            gSettings.cycle(SETTING_GHOST_APPEARANCE, 1);
            return;
        }
        if (mSel == AUTO_TARGET_ROW) {
            gSettings.cycle(SETTING_GHOST_LAST_SUCCESS, 1);
            return;
        }
        if (mSel == PB_SAVE_ROW) {
            gSettings.cycle(SETTING_PB_GHOST_SAVE_POLICY, 1);
            return;
        }
        if (GhostStorage::busy()) {
            menu->toast(storageStatus());
            return;
        }
        if (mSel == PROFILE_ROW) {
            ILing::cyclePbProfile(1);
            menu->toast(ILing::pbProfileName(ILing::pbProfile()));
            return;
        }
        if (mSel == TARGET_ROW) {
            if (Ghost::playbackPinned()) {
                Ghost::unpinPlayback();
                menu->toast("Library ghost unpinned");
            } else {
                menu->toast("No pinned library ghost");
            }
            return;
        }
        if (mSel == IMPORT_SCAN_SELECTION) {
            mChoice = CHOICE_GET_GHOSTS; mSel = 0;
            mPromptInput.begin(JUTGamePad::A | JUTGamePad::B | JUTGamePad::Y | JUTGamePad::R);
            return;
        }

        const bool imported = isImportedSlot();
        const int index = imported ? selectedImportedSlot()
                                   : selectedPersonalSlot();
        const SusamuneGhostSlotInfo *info = imported
            ? GhostStorage::importedSlot(index) : GhostStorage::slot(index);
        if (!info) {
            const bool started = imported ? GhostStorage::refreshImported()
                                          : GhostStorage::refresh();
            if (started) {
                menu->toast(imported ? "Refreshing imports..."
                                     : "Refreshing ghosts...");
            } else {
                menu->toast(storageStatus());
            }
            return;
        }
        if (info->flags & SUSAMUNE_GHOST_SLOT_UNSAFE) {
            menu->toast("Ghost slot is read-only/unsafe");
            return;
        }
        const bool present = info->flags & SUSAMUNE_GHOST_SLOT_PRESENT;
        if (imported) {
            if (!present) {
                menu->toast("No imported ghost in this row");
                return;
            }
            if (!captureRef(mSel, &mPrimaryRef)) {
                menu->toast("Imported ghost changed; rescan");
                return;
            }
            beginActionChoice();
            return;
        }
        if (present) {
            if (!captureRef(mSel, &mPrimaryRef)) {
                menu->toast("Ghost row changed; refresh");
                return;
            }
            beginActionChoice();
            return;
        }
        beginNewSave(menu);
    }

    void share(Menu *menu) {
        if (!isPersonalSlot()) {
            menu->toast(isImportedSlot()
                            ? "Imported files are already shareable"
                            : "Select a personal ghost to export");
            return;
        }
        if (GhostStorage::busy()) {
            menu->toast(storageStatus());
            return;
        }
        const int index = selectedPersonalSlot();
        const SusamuneGhostSlotInfo *info = GhostStorage::slot(index);
        if (!info) {
            if (GhostStorage::refresh()) menu->toast("Refreshing ghosts...");
            else menu->toast(storageStatus());
            return;
        }
        if (info->flags & SUSAMUNE_GHOST_SLOT_UNSAFE) {
            menu->toast("Ghost slot is read-only/unsafe");
            return;
        }
        if (!(info->flags & SUSAMUNE_GHOST_SLOT_PRESENT)) {
            menu->toast("Select a saved ghost to export");
            return;
        }
        if (!captureRef(mSel, &mPrimaryRef)) {
            menu->toast("Ghost row changed; refresh"); return;
        }
        beginExportChoice(menu);
    }

    static void targetValue(char *out, u32 size) {
        Ghost::PlaybackInfo info;
        if (GhostWorldRuntime::active()) {
            snprintf(out, size, "Full-world replay");
        } else if (Ghost::playbackPinned()) {
            strncpy(out, GhostStorage::loadedImported() ? "Imported (pinned)" : "Saved ghost (pinned)", size);
        } else if (Ghost::playbackInfo(&info)) {
            strncpy(out, "Auto target", size);
        } else {
            strncpy(out, "None", size);
        }
        if (size) out[size - 1] = '\0';
        if (size && Ghost::playbackIsTas()) {
            const u32 used = strlen(out);
            if (used + 4 < size) strcpy(out + used, " TAS");
        }
    }

    static void catalogSummary(char *out, u32 size) {
        snprintf(out, size, "PERSONAL  %lu ghosts", GhostStorage::totalCount(false));
    }

    static void importedSummary(char *out, u32 size) {
        snprintf(out, size, "IMPORTED  %lu ghosts", GhostStorage::totalCount(true));
    }

    static const char *regionTag(u8 region) {
        switch (region) {
        case SUSAMUNE_GHOST_REGION_JP: return "[JP]";
        case SUSAMUNE_GHOST_REGION_US: return "[US]";
        case SUSAMUNE_GHOST_REGION_PAL: return "[PAL]";
        default: return "[?]";
        }
    }

    static void drawRangeHeader(Menu *menu, int x, int y, int w,
                                const char *catalog, int range,
                                int slotCount) {
        const bool imported = catalog[0] == 'I';
        const u32 offset = GhostStorage::pageOffset(imported);
        const int first = range * RANGE_SIZE + 1;
        int last = first + RANGE_SIZE - 1;
        if (last > slotCount) last = slotCount;
        char label[48];
        snprintf(label, sizeof(label), "%s %lu-%lu", catalog, offset + first, offset + last);
        drawSectionHeader(menu, x, y, w, label);
    }

    void drawPersonalSlot(Menu *menu, int x, int y, int w, int index) const {
        char name[34];
        char label[40];
        char value[24];
        const SusamuneGhostSlotInfo *info = GhostStorage::slot(index);
        const u32 number = GhostStorage::pageOffset(false) + index + 1;
        GhostStorage::Identity identity;
        const bool haveIdentity = GhostStorage::copyIdentity(false, index, &identity);
        const char *shownValue = GhostStorage::catalogReady() ? "Save latest"
                                                              : "Not scanned";
        if (info && (info->flags & SUSAMUNE_GHOST_SLOT_UNSAFE)) {
            snprintf(label, sizeof(label), "%lu (unavailable)", number);
            shownValue = "Read-only";
        } else if (info && (info->flags & SUSAMUNE_GHOST_SLOT_PRESENT)) {
            if (!GhostStorage::copySlotName(index, name, sizeof(name))) {
                strncpy(name, "Unnamed ghost", sizeof(name));
                name[sizeof(name) - 1] = '\0';
            }
            snprintf(label, sizeof(label), "%lu %s", number, name);
            ILing::formatTime(static_cast<s32>(info->durationQf), value,
                              sizeof(value));
            const bool tas = info->runFlags & SUSAMUNE_GHOST_RUN_TAS;
            if (tas) strcat(value, " TAS");
            shownValue = value;
            if (haveIdentity && GhostStorage::isLoaded(identity) && Ghost::playbackPinned())
                shownValue = tas ? "RACING TAS" : "RACING";
            if (mChoice == CHOICE_SECOND &&
                haveIdentity && GhostStorage::sameIdentity(mPrimaryRef.identity, identity)) {
                shownValue = tas ? "GHOST 1 TAS" : "GHOST 1";
            }
        } else {
            strcpy(label, "-");
        }
        drawValueRow(menu, x, y, w, label, shownValue,
                     isPersonalSlot() && selectedPersonalSlot() == index,
                     false, true);
    }

    void drawImportedSlot(Menu *menu, int x, int y, int w, int index) const {
        char name[24];
        char label[40];
        char value[24];
        const SusamuneGhostSlotInfo *info =
            GhostStorage::importedSlot(index);
        const u32 number = GhostStorage::pageOffset(true) + index + 1;
        GhostStorage::Identity identity;
        const bool haveIdentity = GhostStorage::copyIdentity(true, index, &identity);
        const char *shownValue = GhostStorage::importedCatalogReady()
            ? "Empty" : "Not scanned";
        if (info && (info->flags & SUSAMUNE_GHOST_SLOT_UNSAFE)) {
            snprintf(label, sizeof(label), "%lu (unavailable)", number);
            shownValue = "Rejected";
        } else if (info && (info->flags & SUSAMUNE_GHOST_SLOT_PRESENT)) {
            if (!GhostStorage::copyImportedSlotName(index, name,
                                                    sizeof(name))) {
                strncpy(name, "Unnamed ghost", sizeof(name));
                name[sizeof(name) - 1] = '\0';
            }
            snprintf(label, sizeof(label), "%lu %s %s", number,
                     regionTag(info->region), name);
            ILing::formatTime(static_cast<s32>(info->durationQf), value,
                              sizeof(value));
            const bool tas = info->runFlags & SUSAMUNE_GHOST_RUN_TAS;
            if (tas) strcat(value, " TAS");
            shownValue = value;
            if (haveIdentity && GhostStorage::isLoaded(identity) &&
                Ghost::playbackPinned()) {
                shownValue = tas ? "RACING TAS" : "RACING";
            }
            if (mChoice == CHOICE_SECOND &&
                haveIdentity && GhostStorage::sameIdentity(mPrimaryRef.identity, identity)) {
                shownValue = tas ? "GHOST 1 TAS" : "GHOST 1";
            }
        } else {
            strcpy(label, "-");
        }
        drawValueRow(menu, x, y, w, label, shownValue,
                     isImportedSlot() && selectedImportedSlot() == index,
                     false, true);
    }

    void drawActionChoice(Menu *menu, int x, int y, int w) const {
        char name[48];
        if (!copyRefName(mPrimaryRef, name, sizeof(name))) {
            strncpy(name, "Selected ghost", sizeof(name));
            name[sizeof(name) - 1] = '\0';
        }
        const bool exporting = mChoice == CHOICE_EXPORT;
        const char *title = exporting ? "Export ghost" : "What should this ghost do?";
        const char *actions = exporting
            ? SUSAMUNE_GLYPH_A STORAGE_TEXT(" Save to SD", " PC export help")
            : canRacePrimary() ? SUSAMUNE_GLYPH_A " Race    " SUSAMUNE_GLYPH_Y " Watch"
            : canWatchPrimary() ? SUSAMUNE_GLYPH_Y " Watch" : "Playback unavailable";
        if (!exporting && canComparePrimary())
            actions = canRacePrimary()
                ? SUSAMUNE_GLYPH_A " Race    " SUSAMUNE_GLYPH_Y " Watch    " SUSAMUNE_GLYPH_X " Watch 2"
                : SUSAMUNE_GLYPH_Y " Watch    " SUSAMUNE_GLYPH_X " Watch 2";
        const char *note = exporting
            ? (GhostStorage::canUpload(mPrimaryRef.identity) ? SUSAMUNE_GLYPH_Y " Upload to Delfino Ghosts" : "Share the exported MSGT file")
            : mPrimaryRef.identity.profile == SUSAMUNE_GHOST_IMPORTED_PROFILE ? "Imported file" : SUSAMUNE_GLYPH_Z " Export";
        const char *cancel = SUSAMUNE_GLYPH_B " Cancel";
        menu->fillMenuBox(x, y + 24, w, 150,
                      JUtility::TColor(18, 32, 46, 245));
        menu->fillMenuBox(x, y + 24, w, 3, cAccent());
        drawSelectedText(menu, title, x + (w - Menu::textWidth(title, ROW_SZ)) / 2, y + 42);
        drawRowValueText(menu, name, x + (w - Menu::textWidth(name, ROW_SZ)) / 2, y + 68);
        drawSelectedText(menu, actions, x + (w - Menu::textWidth(actions, ROW_SZ)) / 2, y + 100);
        if (exporting)
            drawSelectedText(menu, note, x + (w - Menu::textWidth(note, ROW_SZ)) / 2, y + 128);
        else
            drawDimFooterText(menu, note, x + (w - Menu::textWidth(note, FOOT_SZ)) / 2, y + 128);
        drawFooterText(menu, cancel, x + (w - Menu::textWidth(cancel, FOOT_SZ)) / 2, y + 150);
    }

    __attribute__((noinline)) static bool drawUploadProgress(Menu *menu, int x, int y, int w) {
        const int percent = GhostStorage::uploadProgress();
        if (percent < -1) return false;
        char value[8]{};
        if (percent >= 0) snprintf(value, sizeof(value), "%d%%", percent);
        drawValueRow(menu, x, y, w, storageStatus(), value, false, false, false);
        if (percent >= 0) {
            const int width = w - 16;
            menu->fillMenuBox(x + 8, y + ROW_H + 4, width, 5, cRowDim());
            const int filled = width * percent / 100;
            if (filled) menu->fillMenuBox(x + 8, y + ROW_H + 4, filled, 5, cValue());
        }
        return true;
    }

    void drawPBConfirmation(Menu *menu, int x, int y, int w) const {
        const char *title = "Discard unsaved PB ghost?";
        const char *note = "The selected ghost action will destroy it.";
        const char *hint = SUSAMUNE_GLYPH_A " Discard and continue    "
                           SUSAMUNE_GLYPH_B " Cancel";
        menu->fillMenuBox(x, y + 24, w, 150,
                      JUtility::TColor(36, 30, 20, 245));
        menu->fillMenuBox(x, y + 24, w, 3, cAccent());
        drawSelectedText(menu, title, x + (w - Menu::textWidth(title, ROW_SZ)) / 2, y + 42);
        int nameSize = ROW_SZ;
        while (nameSize > 12 &&
               Menu::textWidth(mPBName, nameSize) > w - 16) {
            nameSize--;
        }
        menu->drawMenuText(mPBName,
                       x + (w - Menu::textWidth(mPBName, nameSize)) / 2,
                       y + 70, nameSize, nameSize, cValue());
        drawDimFooterText(menu, note, x + (w - Menu::textWidth(note, FOOT_SZ)) / 2, y + 104);
        drawFooterText(menu, hint, x + (w - Menu::textWidth(hint, FOOT_SZ)) / 2, y + 140);
    }

    void drawWatchLoading(Menu *menu, int x, int y, int w) const {
        const char *title = mLaunch == LAUNCH_TWO_SECONDARY
            ? "Loading visual ghost 2 of 2..."
            : mLaunch == LAUNCH_TWO_PRIMARY
                ? "Loading visual ghost 1 of 2..."
                : "Loading visual ghost...";
        const char *note = "Recording is paused while Watch prepares";
        const char *cancel = SUSAMUNE_GLYPH_B " Cancel";
        menu->fillMenuBox(x, y + 34, w, 112,
                      JUtility::TColor(18, 32, 46, 245));
        menu->fillMenuBox(x, y + 34, w, 3, cAccent());
        drawSelectedText(menu, title, x + (w - Menu::textWidth(title, ROW_SZ)) / 2, y + 56);
        drawDimFooterText(menu, note, x + (w - Menu::textWidth(note, FOOT_SZ)) / 2, y + 88);
        drawFooterText(menu, cancel, x + (w - Menu::textWidth(cancel, FOOT_SZ)) / 2, y + 116);
    }

    void drawDeleteConfirmation(Menu *menu, int x, int y, int w) const {
        char name[40];
        const bool copied = GhostStorage::copyIdentityName(mSecondaryRef.identity, name, sizeof(name));
        if (!copied) {
            strncpy(name, "Selected ghost", sizeof(name));
            name[sizeof(name) - 1] = '\0';
        }
        const char *question = mDeleteImported
            ? "Delete imported file from SD?" : "Delete ghost from SD?";
        const char *hint = SUSAMUNE_GLYPH_A " Yes    " SUSAMUNE_GLYPH_B " No";
        menu->fillMenuBox(x, y + 34, w, 104, JUtility::TColor(36, 30, 20, 245));
        menu->fillMenuBox(x, y + 34, w, 3, cAccent());
        drawSelectedText(menu, question, x + (w - Menu::textWidth(question, ROW_SZ)) / 2, y + 52);
        drawRowValueText(menu, name, x + (w - Menu::textWidth(name, ROW_SZ)) / 2, y + 78);
        drawFooterText(menu, hint, x + (w - Menu::textWidth(hint, FOOT_SZ)) / 2, y + 112);
    }

    void drawSaveConfirmation(Menu *menu, int x, int y, int w) const {
        char question[SUSAMUNE_GHOST_NAME_SIZE + 8];
        snprintf(question, sizeof(question), "Save %s?", mSaveName);
        int textSize = ROW_SZ;
        while (textSize > 12 &&
               Menu::textWidth(question, textSize) > w - 16) {
            textSize--;
        }
        const char *destination = "New file in your personal library";
        const char *hint = SUSAMUNE_GLYPH_A " Yes    " SUSAMUNE_GLYPH_B " No";
        menu->fillMenuBox(x, y + 34, w, 104, JUtility::TColor(22, 34, 42, 245));
        menu->fillMenuBox(x, y + 34, w, 3, cAccent());
        menu->drawMenuText(question,
                       x + (w - Menu::textWidth(question, textSize)) / 2,
                       y + 52, textSize, textSize, cRowSel());
        drawRowValueText(menu, destination, x + (w - Menu::textWidth(destination, ROW_SZ)) / 2, y + 80);
        drawFooterText(menu, hint, x + (w - Menu::textWidth(hint, FOOT_SZ)) / 2, y + 112);
    }

    void drawProtectedPBSave(Menu *menu, int x, int y, int w) const {
        const char *title = mProtectedSavePending ? "Saving protected PB ghost..." : "Preparing protected PB save...";
        const char *hint = SUSAMUNE_GLYPH_B " Back to PB protection";
        menu->fillMenuBox(x, y + 34, w, 112, JUtility::TColor(22, 34, 42, 245));
        menu->fillMenuBox(x, y + 34, w, 3, cAccent());
        drawSelectedText(menu, title, x + (w - Menu::textWidth(title, ROW_SZ)) / 2, y + 54);
        drawDimFooterText(menu, storageStatus(), x + 8, y + 86);
        drawFooterText(menu, hint, x + (w - Menu::textWidth(hint, FOOT_SZ)) / 2, y + 116);
    }

    int mSel;
    bool mConfirmDelete;
    bool mDeleteImported;
    bool mConfirmSave;
    u32 mSaveIdentity;
    char mSaveName[SUSAMUNE_GHOST_NAME_SIZE];
    Choice mChoice;
    Choice mWebBack;
    Choice mAccountBack;
    u8 mWebGroup;
    Launch mLaunch;
    PBAction mPBAction;
    u32 mPBToken;
    char mPBName[SUSAMUNE_GHOST_NAME_SIZE];
    u32 mProtectedPBToken;
    bool mProtectedSavePending;
    RawPromptInput mPromptInput;
    GhostRef mPrimaryRef;
    GhostRef mSecondaryRef;
};

// ---------------------------------------------------------------------
// Records -- nested achievement details and regional/global statistics.
// ---------------------------------------------------------------------
namespace {

const char *recordTierName(Records::Tier tier) {
    const char *name = Records::tierName(tier);
    return name ? name : "";
}

Color recordTierColor(Records::Tier tier) {
    switch (tier) {
    case Records::TIER_BRONZE:   return col(205, 127, 50, 255);
    case Records::TIER_SILVER:   return col(205, 215, 225, 255);
    case Records::TIER_GOLD:     return col(255, 196, 40, 255);
    case Records::TIER_DIAMOND:  return col(60, 160, 255, 255);
    case Records::TIER_DEMON:    return col(186, 65, 230, 255);
    case Records::TIER_FRONTIER: return col(60, 210, 100, 255);
    default:                     return cRow();
    }
}

const char *recordText(const char *text, const char *fallback = "") {
    return text && text[0] ? text : fallback;
}

int fittedRecordTextSize(const char *text, int maxWidth, int largest,
                         int smallest) {
    text = recordText(text);
    for (int size = largest; size > smallest; size--) {
        if (Menu::textWidth(text, size) <= maxWidth) return size;
    }
    return smallest;
}

}  // namespace

class RecordsTab : public MenuTab {
    friend class Menu;
public:
    RecordsTab()
        : mPage(PAGE_ROOT), mSel(0), mCategory(0), mAchievement(0), mWorld(0),
          mScope(RecordsPersistence::SCOPE_GLOBAL) {}

    const char *title() const override { return "Records"; }
    bool suppressesBinds() const override {
        u16 consumed = mPage == PAGE_ROOT ? 0 : JUTGamePad::B;
        if (mPage == PAGE_ROOT || mPage == PAGE_ACHIEVEMENT_CATEGORIES ||
            mPage == PAGE_WORLDS ||
            (mPage == PAGE_ACHIEVEMENTS &&
             Records::categoryAchievementCount(
                 (Records::Category)mCategory) > 0)) {
            consumed |= JUTGamePad::A;
        }
        const u16 held = JUTGamePad::mPadStatus[0].mButton;
        return (held & consumed) != 0;
    }
    void update(Menu *menu, TMarioGamePad *pad) override {
        const u32 rapid = menu->navigationInput(pad);
        if ((rapid & TMarioGamePad::B) && mPage != PAGE_ROOT) {
            if (mPage == PAGE_ACHIEVEMENT_DETAIL) {
                mPage = PAGE_ACHIEVEMENTS;
            } else if (mPage == PAGE_ACHIEVEMENTS) {
                mPage = PAGE_ACHIEVEMENT_CATEGORIES;
            } else if (mPage == PAGE_WORLD_DETAIL) {
                mPage = PAGE_WORLDS;
            } else {
                mPage = PAGE_ROOT;
            }
            return;
        }

        switch (mPage) {
        case PAGE_ROOT:
            moveSelection(rapid, 5);
            if (mSel == 3 &&
                (rapid & (TMarioGamePad::CSTICK_LEFT |
                          TMarioGamePad::CSTICK_RIGHT | TMarioGamePad::A))) {
                const int direction =
                    (rapid & TMarioGamePad::CSTICK_LEFT) ? -1 : 1;
                mScope = (u8)wrap(mScope + direction,
                                  RecordsPersistence::SCOPE_COUNT);
            } else if (mSel == 4 &&
                       (rapid & (TMarioGamePad::CSTICK_LEFT |
                                 TMarioGamePad::CSTICK_RIGHT |
                                 TMarioGamePad::A))) {
                gSettings.cycle(SETTING_ACHIEVEMENT_NOTIFICATIONS, +1);
            } else if (rapid & TMarioGamePad::A) {
                mPage = mSel == 0 ? PAGE_ACHIEVEMENT_CATEGORIES
                                  : mSel == 1 ? PAGE_STATS_OVERVIEW
                                              : PAGE_WORLDS;
                mSel = 0;
            }
            break;
        case PAGE_ACHIEVEMENT_CATEGORIES:
            if (rapid & TMarioGamePad::CSTICK_UP)
                mCategory = wrap(mCategory - 1, Records::CATEGORY_COUNT);
            else if (rapid & TMarioGamePad::CSTICK_DOWN)
                mCategory = wrap(mCategory + 1, Records::CATEGORY_COUNT);
            if (rapid & TMarioGamePad::A) {
                mAchievement = 0;
                mPage = PAGE_ACHIEVEMENTS;
            }
            break;
        case PAGE_ACHIEVEMENTS:
            {
            const int count = Records::categoryAchievementCount(
                (Records::Category)mCategory);
            if (count <= 0) {
                mAchievement = 0;
                break;
            }
            if (rapid & TMarioGamePad::CSTICK_UP)
                mAchievement = wrap(mAchievement - 1, count);
            else if (rapid & TMarioGamePad::CSTICK_DOWN)
                mAchievement = wrap(mAchievement + 1, count);
            else if (rapid & TMarioGamePad::CSTICK_LEFT)
                jumpAchievementTier(-1);
            else if (rapid & TMarioGamePad::CSTICK_RIGHT)
                jumpAchievementTier(+1);
            if (rapid & TMarioGamePad::A)
                mPage = PAGE_ACHIEVEMENT_DETAIL;
            break;
            }
        case PAGE_ACHIEVEMENT_DETAIL:
            break;
        case PAGE_STATS_OVERVIEW:
            break;
        case PAGE_WORLDS:
            if (rapid & TMarioGamePad::CSTICK_UP)
                mWorld = wrap(mWorld - 1, Records::WORLD_COUNT);
            else if (rapid & TMarioGamePad::CSTICK_DOWN)
                mWorld = wrap(mWorld + 1, Records::WORLD_COUNT);
            if (rapid & TMarioGamePad::A)
                mPage = PAGE_WORLD_DETAIL;
            break;
        case PAGE_WORLD_DETAIL:
            break;
        }
    }

    void draw(Menu *menu, int x, int y, int w, int h) override {
        switch (mPage) {
        case PAGE_ROOT: drawRoot(menu, x, y, w, h); break;
        case PAGE_ACHIEVEMENT_CATEGORIES:
            drawAchievementCategories(menu, x, y, w, h);
            break;
        case PAGE_ACHIEVEMENTS: drawAchievements(menu, x, y, w, h); break;
        case PAGE_ACHIEVEMENT_DETAIL:
            drawAchievementDetail(menu, x, y, w, h);
            break;
        case PAGE_STATS_OVERVIEW: drawOverview(menu, x, y, w, h); break;
        case PAGE_WORLDS: drawWorlds(menu, x, y, w, h); break;
        case PAGE_WORLD_DETAIL: drawWorldDetail(menu, x, y, w, h); break;
        }
    }

private:
    enum Page : u8 {
        PAGE_ROOT,
        PAGE_ACHIEVEMENT_CATEGORIES,
        PAGE_ACHIEVEMENTS,
        PAGE_ACHIEVEMENT_DETAIL,
        PAGE_STATS_OVERVIEW,
        PAGE_WORLDS,
        PAGE_WORLD_DETAIL,
    };

    Records::AchievementId selectedAchievement() const {
        int selection = mAchievement;
        const Records::Category category = (Records::Category)mCategory;
        for (int tier = 0; tier < Records::TIER_COUNT; tier++) {
            const int count = Records::categoryTierAchievementCount(
                category, (Records::Tier)tier);
            if (selection < count) {
                return Records::categoryTierAchievement(
                    category, (Records::Tier)tier, selection);
            }
            selection -= count;
        }
        return Records::ACHIEVEMENT_INVALID;
    }

    static int categoryVisualRows(Records::Category category) {
        int rows = 0;
        for (int tier = 0; tier < Records::TIER_COUNT; tier++) {
            const int count = Records::categoryTierAchievementCount(
                category, (Records::Tier)tier);
            if (count > 0) rows += count + 1;
        }
        return rows;
    }

    static int achievementVisualRow(Records::Category category,
                                    int selection) {
        int row = 0;
        for (int tier = 0; tier < Records::TIER_COUNT; tier++) {
            const int count = Records::categoryTierAchievementCount(
                category, (Records::Tier)tier);
            if (count <= 0) continue;
            row++;
            if (selection < count) return row + selection;
            selection -= count;
            row += count;
        }
        return 0;
    }

    void jumpAchievementTier(int direction) {
        const Records::Category category = (Records::Category)mCategory;
        int selectedTier = 0;
        int tierFirst = 0;
        for (int tier = 0; tier < Records::TIER_COUNT; tier++) {
            const int count = Records::categoryTierAchievementCount(
                category, (Records::Tier)tier);
            if (count > 0 && mAchievement < tierFirst + count) {
                selectedTier = tier;
                break;
            }
            tierFirst += count;
        }

        for (int step = 1; step < Records::TIER_COUNT; step++) {
            const int tier = wrap(selectedTier + direction * step,
                                  Records::TIER_COUNT);
            if (Records::categoryTierAchievementCount(
                    category, (Records::Tier)tier) <= 0) {
                continue;
            }
            mAchievement = 0;
            for (int previous = 0; previous < tier; previous++) {
                mAchievement += Records::categoryTierAchievementCount(
                    category, (Records::Tier)previous);
            }
            return;
        }
    }

    void moveSelection(u32 rapid, int count) {
        if (rapid & TMarioGamePad::CSTICK_UP)
            mSel = wrap(mSel - 1, count);
        else if (rapid & TMarioGamePad::CSTICK_DOWN)
            mSel = wrap(mSel + 1, count);
    }

    static void formatDuration(u32 seconds, char *out, u32 size) {
        snprintf(out, size, "%lu:%02lu", seconds / 3600,
                 (seconds / 60) % 60);
    }

    static u32 successRate(u32 finishes, u32 attempts) {
        if (!attempts) return 0;
        if (finishes >= attempts) return 100;
        return (finishes * 100u + attempts / 2) / attempts;
    }

    static u32 scopedWorldTime(RecordsPersistence::Scope scope,
                               Records::World world) {
        static const u8 stats[] = {
            Records::STAT_AREA_BIANCO_SECONDS,
            Records::STAT_AREA_RICCO_SECONDS,
            Records::STAT_AREA_GELATO_SECONDS,
            Records::STAT_AREA_PINNA_SECONDS,
            Records::STAT_AREA_SIRENA_SECONDS,
            Records::STAT_AREA_NOKI_SECONDS,
            Records::STAT_AREA_PIANTA_SECONDS,
        };
        if (world == Records::WORLD_DELFINO) {
            return RecordsPersistence::stat(
                       scope, Records::STAT_AREA_AIRSTRIP_SECONDS) +
                   RecordsPersistence::stat(
                       scope, Records::STAT_AREA_DELFINO_SECONDS) +
                   RecordsPersistence::stat(
                       scope, Records::STAT_AREA_CORONA_SECONDS);
        }
        return world < Records::WORLD_DELFINO
                   ? RecordsPersistence::stat(
                         scope, (Records::StatId)stats[world])
                   : 0;
    }

    static const char *storageStatus() {
        if (!RecordsPersistence::persistent()) return "Progress unavailable";
        if (!RecordsPersistence::writable()) return "Progress is read-only";
        if (RecordsPersistence::lastError() != 0) return "Progress save error";
        if (RecordsPersistence::pending()) return "Saving progress...";
        if (RecordsPersistence::dirty()) return "Progress not checkpointed";
        return "Progress saved";
    }

    void drawRoot(Menu *menu, int x, int y, int w, int h) const {
        char unlocked[20];
        snprintf(unlocked, sizeof(unlocked), "%d " SUSAMUNE_GLYPH_SLASH
                 " %d", Records::unlockedCount(), Records::achievementCount());
        int ry = y;
        drawSectionHeader(menu, x, ry, w, "BROWSE");
        ry += ROW_H;
        drawValueRow(menu, x, ry, w, "Achievements", unlocked,
                     mSel == 0, false, true);
        ry += ROW_H;
        drawValueRow(menu, x, ry, w, "Statistics overview", nullptr,
                     mSel == 1, false, true);
        ry += ROW_H;
        drawValueRow(menu, x, ry, w, "Worlds", nullptr,
                     mSel == 2, false, true);
        ry += ROW_H;
        drawSectionHeader(menu, x, ry, w, "OPTIONS");
        ry += ROW_H;
        drawValueRow(menu, x, ry, w, "Region",
                     RecordsPersistence::scopeName(
                         (RecordsPersistence::Scope)mScope),
                     mSel == 3, false, true);
        ry += ROW_H;
        drawValueRow(menu, x, ry, w, "Unlock popup and chime",
                     gSettings.valueLabel(SETTING_ACHIEVEMENT_NOTIFICATIONS),
                     mSel == 4, false, true);
        const char *help = mSel == 0
            ? "Browse every achievement and its unlock requirements."
            : mSel == 1
                ? "View overall play, attempt, PB and ghost statistics."
                : mSel == 2
                    ? "View time and completion statistics for each world."
                    : mSel == 3
                        ? "Switch Records between this region and all regions."
                        : "Shows a popup and chime when an achievement unlocks.";
        drawHelpLine(menu, x, y, w, h - 52, help);
        drawDimFooterText(menu, "Moonshine", x + 4, y + h - 44);
        menu->drawMenuText(storageStatus(), x + 4, y + h - 24,
                       FOOT_SZ, FOOT_SZ,
                       RecordsPersistence::lastError() ?
                           col(255, 130, 100, 255) : cFooter());
    }

    void drawAchievementCategories(Menu *menu, int x, int y, int w,
                                   int h) const {
        int ry = y;
        for (int i = 0; i < Records::CATEGORY_COUNT; i++, ry += ROW_H) {
            const Records::Category category = (Records::Category)i;
            char count[20];
            snprintf(count, sizeof(count), "%d " SUSAMUNE_GLYPH_SLASH " %d",
                     Records::categoryUnlockedCount(category),
                     Records::categoryAchievementCount(category));
            drawValueRow(menu, x, ry, w,
                         recordText(Records::categoryName(category),
                                    "(unnamed)"),
                         count, i == mCategory, false, true);
        }
        drawFooterText(menu, SUSAMUNE_GLYPH_A " Open    "
                       SUSAMUNE_GLYPH_B " Back", x + 4, y + h - FOOT_SZ);
    }

    void drawAchievements(Menu *menu, int x, int y, int w, int h) {
        const Records::Category category = (Records::Category)mCategory;
        const int count = Records::categoryAchievementCount(category);
        drawSectionHeader(menu, x, y, w,
                          recordText(Records::categoryName(category),
                                     "Achievements"));
        if (count <= 0) {
            menu->drawMenuText("(none)", x + 4, y + ROW_H,
                           ROW_SZ, ROW_SZ, cRowDim());
            drawFooterText(menu, SUSAMUNE_GLYPH_B " Back", x + 4, y + h - FOOT_SZ);
            return;
        }
        const int listY = y + ROW_H;
        const int listH = h - ROW_H - FOOT_SZ;
        const int maxRows = listH / ROW_H;
        const int rows = categoryVisualRows(category);
        const int selectedRow = achievementVisualRow(category, mAchievement);
        const int start = listScrollStart(selectedRow, rows, maxRows);
        int end = start + maxRows;
        if (end > rows) end = rows;
        int ry = listY;
        int row = 0;
        int selection = 0;
        for (int tier = 0; tier < Records::TIER_COUNT; tier++) {
            const Records::Tier recordTier = (Records::Tier)tier;
            const int tierCount = Records::categoryTierAchievementCount(
                category, recordTier);
            if (tierCount <= 0) continue;

            if (row >= start && row < end) {
                drawSectionHeader(menu, x, ry, w,
                                  recordTierName(recordTier));
                ry += ROW_H;
            }
            row++;
            for (int i = 0; i < tierCount; i++, row++, selection++) {
                if (row < start || row >= end) continue;
                const Records::AchievementId id =
                    Records::categoryTierAchievement(category, recordTier, i);
                const Records::AchievementDesc *desc =
                    id == Records::ACHIEVEMENT_INVALID
                        ? nullptr : Records::achievement(id);
                const bool isUnlocked = desc && Records::unlocked(id);
                char progress[12];
                const char *value = nullptr;
                const u16 streak = category == Records::CATEGORY_STREAKS
                    ? Records::streakProgress(id)
                    : 0;
                if (streak) {
                    const u32 goal = streak & 0xff;
                    snprintf(progress, sizeof(progress),
                             "%lu " SUSAMUNE_GLYPH_SLASH " %lu",
                             isUnlocked ? goal : (u32)(streak >> 8), goal);
                    value = progress;
                }
                drawValueRow(menu, x, ry, w,
                             desc ? recordText(desc->name, "(unnamed)")
                                  : "(unavailable)",
                             value, selection == mAchievement,
                             isUnlocked, true);
                ry += ROW_H;
            }
        }
        drawScrollHints(menu, x, listY, w, listH, start, end, rows);
        drawFooterText(menu, SUSAMUNE_GLYPH_C " L/R Tier   "
                       SUSAMUNE_GLYPH_A " Details   "
                       SUSAMUNE_GLYPH_B " Back", x + 4, y + h - FOOT_SZ);
    }

    void drawAchievementDetail(Menu *menu, int x, int y, int w, int h) const {
        const Records::AchievementId id = selectedAchievement();
        const Records::AchievementDesc *desc =
            id == Records::ACHIEVEMENT_INVALID ? nullptr
                                               : Records::achievement(id);
        if (!desc) return;
        const Color color = recordTierColor(desc->tier);
        const char *name = recordText(desc->name, "Unnamed achievement");
        const bool isUnlocked = Records::unlocked(id);
        menu->fillMenuBox(x, y + 4, w, 3, color);
        const int nameSize = fittedRecordTextSize(name, w - 8, 22, 13);
        menu->drawMenuText(name, x + 4, y + 20, nameSize, nameSize, cRowSel());
        menu->drawMenuText(recordTierName(desc->tier), x + 4, y + 56,
                       ROW_SZ, ROW_SZ, color);
        const char *state = isUnlocked ? "UNLOCKED" : "LOCKED";
        menu->drawMenuText(state,
                       x + w - Menu::textWidth(state, ROW_SZ) - 8,
                       y + 56, ROW_SZ, ROW_SZ,
                       isUnlocked ? cValue() : cRowDim());

        const char *description = recordText(desc->description,
                                             "Description unavailable.");
        const int descriptionSize = fittedRecordTextSize(
            description, w - 8, 14, 10);
        menu->drawMenuText(description, x + 4, y + 88,
                       descriptionSize, descriptionSize, cRow());

        drawFooterText(menu, SUSAMUNE_GLYPH_B " Back", x + 4, y + h - FOOT_SZ);
    }

    void drawOverview(Menu *menu, int x, int y, int w, int h) const {
        static const char names[] =
            "Time played\0Attempts\0ILs finished\0PBs earned\0Deaths\0"
            "Creation time\0Ghosts saved\0Ghost time saved";
        static const u8 offsets[] = {0, 12, 21, 34, 45, 52, 66, 79};
        static const u8 stats[] = {
            Records::STAT_PLAY_SECONDS, Records::STAT_ATTEMPTS,
            Records::STAT_IL_FINISHES, Records::STAT_PBS_EARNED,
            Records::STAT_DEATHS, Records::STAT_CREATION_SECONDS,
            Records::STAT_GHOSTS_SAVED, Records::STAT_GHOST_TIME_SAVED_QF,
        };
        char value[24];
        const RecordsPersistence::Scope scope =
            (RecordsPersistence::Scope)mScope;
        drawSectionHeader(menu, x, y, w,
                          recordText(RecordsPersistence::scopeName(scope),
                                     "Statistics"));
        int ry = y + ROW_H;
        for (u32 i = 0; i < sizeof(stats); i++, ry += ROW_H) {
            const u32 amount = RecordsPersistence::stat(
                scope, (Records::StatId)stats[i]);
            if (stats[i] == Records::STAT_PLAY_SECONDS ||
                stats[i] == Records::STAT_CREATION_SECONDS) {
                formatDuration(amount, value, sizeof(value));
            } else if (stats[i] == Records::STAT_GHOST_TIME_SAVED_QF) {
                const u32 seconds = static_cast<u32>(
                    static_cast<u64>(amount) * 1001u / 120000u);
                formatDuration(seconds, value, sizeof(value));
            } else if (stats[i] == Records::STAT_IL_FINISHES) {
                const u32 attempts = RecordsPersistence::stat(
                    scope, Records::STAT_ATTEMPTS);
                snprintf(value, sizeof(value),
                         "%lu (%lu pct)", amount,
                         successRate(amount, attempts));
            } else {
                snprintf(value, sizeof(value), "%lu", amount);
            }
            drawValueRow(menu, x, ry, w, names + offsets[i], value,
                         false, false, false);
        }

        char achievements[20];
        snprintf(achievements, sizeof(achievements),
                 "%d " SUSAMUNE_GLYPH_SLASH " %d", Records::unlockedCount(),
                 Records::achievementCount());
        drawValueRow(menu, x, ry, w, "Achievements", achievements,
                     false, false, false);
        drawFooterText(menu, SUSAMUNE_GLYPH_B " Back", x + 4, y + h - FOOT_SZ);
    }

    void drawWorlds(Menu *menu, int x, int y, int w, int h) {
        const int maxRows = (h - ROW_H - FOOT_SZ) / ROW_H;
        const int start = listScrollStart(mWorld, Records::WORLD_COUNT,
                                          maxRows);
        int end = start + maxRows;
        if (end > Records::WORLD_COUNT) end = Records::WORLD_COUNT;
        const RecordsPersistence::Scope scope =
            (RecordsPersistence::Scope)mScope;
        drawSectionHeader(menu, x, y, w,
                          recordText(RecordsPersistence::scopeName(scope),
                                     "Worlds"));
        int ry = y + ROW_H;
        for (int i = start; i < end; i++, ry += ROW_H) {
            char duration[24];
            formatDuration(scopedWorldTime(scope, (Records::World)i),
                           duration, sizeof(duration));
            drawValueRow(menu, x, ry, w,
                         recordText(Records::worldName((Records::World)i),
                                    "(unknown)"),
                         duration, i == mWorld, false, true);
        }
        drawScrollHints(menu, x, y + ROW_H, w, h - ROW_H - FOOT_SZ,
                        start, end, Records::WORLD_COUNT);
        drawFooterText(menu, SUSAMUNE_GLYPH_A " Open    "
                       SUSAMUNE_GLYPH_B " Back", x + 4, y + h - FOOT_SZ);
    }

    void formatPBSummary(Records::World world, bool anyPercent,
                         char *out, u32 size) const {
        u8 coverage = 0;
        u8 goal = 0;
        s32 qf = 0;
        const bool complete = Records::worldPBSummary(
            world, !anyPercent, &coverage, &goal, &qf);
        if (!goal) {
            snprintf(out, size, "Unavailable");
            return;
        }

        if (!complete) {
            snprintf(out, size,
                     "Incomplete %lu " SUSAMUNE_GLYPH_SLASH " %lu",
                     (u32)coverage, (u32)goal);
            return;
        }

        char time[24];
        ILing::formatTime(qf, time, sizeof(time));
        snprintf(out, size, "%s (%lu " SUSAMUNE_GLYPH_SLASH " %lu)",
                 time, (u32)coverage, (u32)goal);
    }

    void drawWorldDetail(Menu *menu, int x, int y, int w, int h) const {
        const Records::World world = (Records::World)mWorld;
        const RecordsPersistence::Scope scope =
            (RecordsPersistence::Scope)mScope;
        char header[48];
        snprintf(header, sizeof(header), "%s - %s",
                 recordText(Records::worldName(world), "World"),
                 recordText(RecordsPersistence::scopeName(scope), "Region"));
        drawSectionHeader(menu, x, y, w, header);

        const u32 attempts = RecordsPersistence::stat(
            scope, Records::worldAttemptStat(world));
        const u32 finishes = RecordsPersistence::stat(
            scope, Records::worldFinishStat(world));
        char value[48];
        int ry = y + ROW_H;
        formatDuration(scopedWorldTime(scope, world), value, sizeof(value));
        drawValueRow(menu, x, ry, w, "Time", value, false, false, false);
        ry += ROW_H;
        snprintf(value, sizeof(value), "%lu", attempts);
        drawValueRow(menu, x, ry, w, "Attempts", value,
                     false, false, false);
        ry += ROW_H;
        snprintf(value, sizeof(value), "%lu", finishes);
        drawValueRow(menu, x, ry, w, "Finishes", value,
                     false, false, false);
        ry += ROW_H;
        snprintf(value, sizeof(value), "%lu pct",
                 successRate(finishes, attempts));
        drawValueRow(menu, x, ry, w, "Success rate", value,
                     false, false, false);
        ry += ROW_H;

        char pbHeader[64];
        snprintf(pbHeader, sizeof(pbHeader), "PBs: %s - %s",
                 recordText(Records::currentRegionScope(), "Region"),
                 recordText(ILing::pbProfileName(ILing::pbProfile()),
                            "Profile"));
        drawSectionHeader(menu, x, ry, w, pbHeader);
        ry += ROW_H;

        formatPBSummary(world, true, value, sizeof(value));
        drawValueRow(menu, x, ry, w, "Any percent PBs", value,
                     false, false, false);
        ry += ROW_H;
        formatPBSummary(world, false, value, sizeof(value));
        drawValueRow(menu, x, ry, w, "All-IL PBs", value,
                     false, false, false);

        drawFooterText(menu, SUSAMUNE_GLYPH_B " Back", x + 4, y + h - FOOT_SZ);
    }

    u8 mPage;
    int mSel;
    int mCategory;
    int mAchievement;
    int mWorld;
    u8 mScope;
};

#if ENABLE_DEBUG_WARPS
class WarpPresetsTab : public MenuTab {
public:
    WarpPresetsTab() : mSel(0) {}
    const char *title() const override { return "Warps"; }
    bool suppressesBinds() const override {
        return (JUTGamePad::mPadStatus[0].mButton & JUTGamePad::A) != 0;
    }

    void update(Menu *menu, TMarioGamePad *pad) override {
        const u32 rapid = menu->navigationInput(pad);
        if (rapid & TMarioGamePad::CSTICK_UP)
            mSel = wrap(mSel - 1, Warp::kNumPresets);
        else if (rapid & TMarioGamePad::CSTICK_DOWN)
            mSel = wrap(mSel + 1, Warp::kNumPresets);
        if (rapid & TMarioGamePad::A) {
            const WarpDescriptor &d = Warp::kPresets[mSel];
            StageLoader::cancel();
            Warp::request(d.area, d.episode, d.overrideArea, d.extraFlag);
            menu->hide();
        }
    }

    void draw(Menu *menu, int x, int y, int w, int h) override {
        const int maxRows = h / ROW_H;
        const int start = listScrollStart(mSel, Warp::kNumPresets, maxRows);
        int end = start + maxRows;
        if (end > Warp::kNumPresets) end = Warp::kNumPresets;
        int ry = y;
        for (int i = start; i < end; i++, ry += ROW_H) {
            const bool selected = i == mSel;
            MenuTheme::listRow(menu, x, ry - 4, w, selected);
            if (selected) {
                drawRowHighlight(menu, x, ry, w, ROW_H);
                menu->drawMenuText(">", x - 2, ry, ROW_SZ, ROW_SZ, cAccent());
            }
            menu->drawMenuText(Warp::kPresets[i].name, x + 22, ry, ROW_SZ, ROW_SZ,
                           selected ? cRowSel() : cRow());
        }
        drawScrollHints(menu, x, y, w, h, start, end, Warp::kNumPresets);
    }

private:
    int mSel;
};

class WarpStagesTab : public MenuTab {
public:
    WarpStagesTab() : mArea(0), mEpisode(0) {}
    const char *title() const override { return "Stages"; }
    bool suppressesBinds() const override {
        return (JUTGamePad::mPadStatus[0].mButton & JUTGamePad::A) != 0;
    }

    void update(Menu *menu, TMarioGamePad *pad) override {
        const u32 rapid = menu->navigationInput(pad);
        if (rapid & TMarioGamePad::CSTICK_UP)
            mArea = wrap(mArea - 1, WARP_NUM_STAGES);
        else if (rapid & TMarioGamePad::CSTICK_DOWN)
            mArea = wrap(mArea + 1, WARP_NUM_STAGES);
        if (rapid & TMarioGamePad::CSTICK_LEFT)
            mEpisode = wrap(mEpisode - 1, WARP_NUM_EPISODES);
        else if (rapid & TMarioGamePad::CSTICK_RIGHT)
            mEpisode = wrap(mEpisode + 1, WARP_NUM_EPISODES);
        if (rapid & TMarioGamePad::A) {
            StageLoader::cancel();
            Warp::request(mArea, mEpisode, -1, -1);
            menu->hide();
        }
    }

    void draw(Menu *menu, int x, int y, int w, int h) override {
        const int maxRows = h / ROW_H;
        const int start = listScrollStart(mArea, WARP_NUM_STAGES, maxRows);
        int end = start + maxRows;
        if (end > WARP_NUM_STAGES) end = WARP_NUM_STAGES;
        const int epX = x + 230;
        char digit[2] = {'1', '\0'};
        int ry = y;
        for (int i = start; i < end; i++, ry += ROW_H) {
            const bool selected = i == mArea;
            MenuTheme::listRow(menu, x, ry - 4, w, selected);
            if (selected) drawRowHighlight(menu, x, ry, w, ROW_H);
            menu->drawMenuText(Warp::kStageNames[i], x + 4, ry, ROW_SZ, ROW_SZ,
                           selected ? cRowSel() : cRow());
            for (int e = 0; e < WARP_NUM_EPISODES; e++) {
                digit[0] = (char)('1' + e);
                menu->drawMenuText(digit, epX + e * 26, ry, ROW_SZ, ROW_SZ,
                               selected && e == mEpisode ? cAccent()
                               : selected ? cRow() : cRowDim());
            }
        }
    }

private:
    int mArea;
    int mEpisode;
};
#endif

// ---------------------------------------------------------------------
// PB Safety
// ---------------------------------------------------------------------
class PBSafetyTab final : public MenuTab {
    friend class Menu;
public:
    PBSafetyTab() : mSel(0) {}

    const char *title() const override { return "PB Safety"; }
    const char *summary() const override {
        return "Find and fix every setting that can stop an IL PB.";
    }
    int rootAlertCount() const override {
        return gSettings.ilPbBlockerCount();
    }
    bool suppressesBinds() const override {
        const u16 held = JUTGamePad::mPadStatus[0].mButton;
        return (held & (JUTGamePad::A | JUTGamePad::X)) != 0;
    }

    void update(Menu *menu, TMarioGamePad *pad) override {
        const int count = Settings::ilPbSettingCount();
        const u32 rapid = menu->navigationInput(pad);
        if (rapid & TMarioGamePad::CSTICK_UP)
            mSel = (u8)wrap(mSel - 1, count);
        else if (rapid & TMarioGamePad::CSTICK_DOWN)
            mSel = (u8)wrap(mSel + 1, count);

        if (rapid & TMarioGamePad::X) {
            int fixed = 0;
            bool restart = false;
            for (int i = 0; i < count; i++) {
                const SettingId id = Settings::ilPbSettingAt(i);
                if (!gSettings.blocksIlPb(id)) continue;
                restart |= Settings::invalidatesIlAttempt(id);
                gSettings.set(id, Settings::ilPbSafeValue(id));
                fixed++;
            }
            menu->toast(!fixed ? "PB settings already safe"
                        : restart ? "PB settings fixed - restart the IL"
                                  : "PB settings fixed");
        } else if (rapid & TMarioGamePad::A) {
            const SettingId id = Settings::ilPbSettingAt(mSel);
            if (gSettings.blocksIlPb(id)) {
                gSettings.set(id, Settings::ilPbSafeValue(id));
                menu->toast(Settings::invalidatesIlAttempt(id)
                                ? "PB setting fixed - restart the IL"
                                : "PB setting fixed");
            } else {
                menu->toast("Setting is already PB-safe");
            }
        }
    }

    void draw(Menu *menu, int x, int y, int w, int h) override {
        const int count = Settings::ilPbSettingCount();
        const int footerH = ROW_H;
        const int listH = h - HELP_H - footerH;
        const int maxRows = listH / ROW_H;
        const int start = listScrollStart(mSel, count, maxRows);
        int end = start + maxRows;
        if (end > count) end = count;
        int ry = y;
        for (int i = start; i < end; i++, ry += ROW_H) {
            const SettingId id = Settings::ilPbSettingAt(i);
            const bool blocked = gSettings.blocksIlPb(id);
            char value[32];
            snprintf(value, sizeof(value), "%s - %s",
                     gSettings.valueLabel(id), blocked ? "PB OFF" : "Safe");
            drawValueRowColored(menu, x, ry, w, Settings::name(id), value,
                                i == mSel, false, false,
                                blocked ? col(255, 72, 72, 255) : cValue());
        }
        drawScrollHints(menu, x, y, w, listH, start, end, count);
        const SettingId selected = Settings::ilPbSettingAt(mSel);
        const char *help = !gSettings.blocksIlPb(selected)
            ? "This setting is PB-safe."
            : selected == SETTING_ILING_RECORDING
                  ? "PB recording is off; other Records remain eligible."
                  : "This setting invalidates an active IL attempt.";
        drawHelpLine(menu, x, y, w, h - footerH, help);
        drawFooterText(menu, SUSAMUNE_GLYPH_A " Fix   " SUSAMUNE_GLYPH_X
                       " Fix all", x + 4, y + h - FOOT_SZ);
    }

private:
    u8 mSel;
};

static_assert(sizeof(PBSafetyTab) <= 8, "PB Safety tab grew unexpectedly");

// ---------------------------------------------------------------------
// Category settings tab (generic settings renderer)
//
// Renders every setting tagged with `mCat` -- one tab per SettingCategory.
// The setting/value store lives in settings.*; this only navigates and
// draws. The filtered id list is rebuilt each frame from Settings metadata
// (SETTING_COUNT is tiny), so adding a setting needs no change here.
// ---------------------------------------------------------------------
namespace {

const char kCategoryTitles[] =
    "Gameplay and QoL\0Savestates\0Practice tools\0Appearance\0"
    "HUD and displays\0Timer and splits\0RNG controls\0Shined";

enum CategoryTitleOffset {
    TITLE_QOL       = 0,
    TITLE_SAVESTATE = TITLE_QOL + sizeof("Gameplay and QoL"),
    TITLE_MISC      = TITLE_SAVESTATE + sizeof("Savestates"),
    TITLE_COSMETIC  = TITLE_MISC + sizeof("Practice tools"),
    TITLE_UI        = TITLE_COSMETIC + sizeof("Appearance"),
    TITLE_TIMER     = TITLE_UI + sizeof("HUD and displays"),
    TITLE_RNG       = TITLE_TIMER + sizeof("Timer and splits"),
    TITLE_STARRED   = TITLE_RNG + sizeof("RNG controls"),
};

static_assert(TITLE_STARRED + sizeof("Shined") == sizeof(kCategoryTitles),
              "category title offsets changed");
static_assert(SETTING_COUNT <= 0x100, "setting ids no longer fit in a byte");
static_assert(SETTING_CAT_COUNT <= 0x100, "setting categories no longer fit in a byte");
const u8 kStarredCategory = SETTING_CAT_COUNT;
const u8 kRngCategory = SETTING_CAT_COUNT + 1;

struct SettingPage {
    const char *name;
    const char *help;
    const u8 *ids;
    u8 count;
};

const u8 kGameplayCoreSettings[] = {
    SETTING_FAST_TEXT,
    SETTING_INFINITE_LIVES,
    SETTING_INFINITE_JUICE,
    SETTING_FREE_PAUSE,
    SETTING_EXIT_AREA_EVERYWHERE,
};
const u8 kGameplaySkipSettings[] = {
    SETTING_FMV_SKIPS,
    SETTING_INTRO_SKIP,
    SETTING_UNLOCK_YOSHI,
    SETTING_UNLOCK_NOZZLES,
    SETTING_RESPAWN_SHINES,
};
const u8 kGameplayWorldSettings[] = {
    SETTING_SIRENA_PINEAPPLE,
    SETTING_FLUDD_SECRETS,
    SETTING_AREA_LOCK,
    SETTING_DISABLE_BLUE_COIN,
    SETTING_FAST_PIANTISSIMO,
    SETTING_DISABLE_THIRD_CHOMPLET_AGGRO,
    SETTING_YOSHI_NOZZLE_SAVE_PROMPT,
    SETTING_DISABLE_RETAIL_PAUSE,
};
const SettingPage kGameplayPages[] = {
    {"General gameplay", "Everyday speed and convenience options.",
     kGameplayCoreSettings, sizeof(kGameplayCoreSettings)},
    {"Skips and unlocks", "Skip downtime or unlock route requirements.",
     kGameplaySkipSettings, sizeof(kGameplaySkipSettings)},
    {"World rules", "Change how stages and their objects behave.",
     kGameplayWorldSettings, sizeof(kGameplayWorldSettings)},
};

const u8 kTimerDisplaySettings[] = {
    SETTING_TIMER_SUNSHINE_VISIBILITY,
    SETTING_TIMER_QFT_VISIBILITY,
    SETTING_TIMER_DECIMALS,
    SETTING_LEVEL_SPLITS,
    SETTING_SPLIT_COMPARISON,
    SETTING_STAGE_DELTA,
    SETTING_FINISH_BREAKDOWN,
    SETTING_TIMER_SECTIONS,
};
const u8 kTimerFreezeSettings[] = {
    SETTING_TIMER_FREEZE_DURATION,
    SETTING_TIMER_FREEZE_YELLOW_COIN,
    SETTING_TIMER_FREEZE_RED_COIN,
    SETTING_TIMER_FREEZE_BLUE_COIN,
    SETTING_TIMER_FREEZE_ITEM,
    SETTING_TIMER_FREEZE_TAKE,
    SETTING_TIMER_FREEZE_DROP,
    SETTING_TIMER_FREEZE_PUT,
    SETTING_TIMER_FREEZE_JUMP,
    SETTING_TIMER_FREEZE_DOUBLE_JUMP,
    SETTING_TIMER_FREEZE_TRIPLE_JUMP,
    SETTING_TIMER_FREEZE_SPIN_JUMP,
    SETTING_TIMER_FREEZE_DIVE,
    SETTING_TIMER_FREEZE_DIVE_ROLLOUT,
    SETTING_TIMER_FREEZE_DIVE_GETUP,
    SETTING_TIMER_FREEZE_LEDGE_GRAB,
    SETTING_TIMER_FREEZE_WALL_KICK,
    SETTING_TIMER_FREEZE_ROPE_JUMP,
    SETTING_TIMER_FREEZE_BOUNCE,
    SETTING_TIMER_FREEZE_MOVING_PLATFORM,
    SETTING_TIMER_FREEZE_AIRGRAB,
    SETTING_TIMER_FREEZE_TALK,
    SETTING_TIMER_FREEZE_DEMO,
    SETTING_TIMER_FREEZE_CLEANED,
    SETTING_TIMER_FREEZE_BOWSER,
    SETTING_TIMER_FREEZE_PETEY_WAKEUP,
    SETTING_TIMER_FREEZE_EEL_ACTIVATE,
    SETTING_TIMER_FREEZE_EEL_TOOTH,
    SETTING_TIMER_FREEZE_YOSHI,
};
const SettingPage kTimerPages[] = {
    {"Cosmetics", "Edit the Sunshine timer and QFT appearance.", nullptr, 0},
    {"Timer and splits", "Choose the timers, history and split overlays shown.",
     kTimerDisplaySettings, sizeof(kTimerDisplaySettings)},
    {"QFT freezes", "Choose which actions briefly freeze the QFT display.",
     kTimerFreezeSettings, sizeof(kTimerFreezeSettings)},
};

const u8 kRngGeneralSettings[] = {
    SETTING_PATTERN_SELECTOR,
    SETTING_ANY_FRUIT_YOSHI,
};
const u8 kRngBossSettings[] = {
    SETTING_KING_BOO_ALWAYS_FRUIT,
    SETTING_PETEY_NO_TORNADO,
    SETTING_PETEY_ROUTE,
};
const u8 kRngRiccoSettings[] = {
    SETTING_RICCO_CRANE_SPEED,
    SETTING_RICCO_FRUIT_MACHINE,
};
const u8 kRngCourseSettings[] = {
    SETTING_GELATO_RED_COIN_FISH_PATTERN,
    SETTING_GELATO_BLUE_BIRD_PATTERN,
};
const SettingPage kRngPages[] = {
    {"General patterns", "General-purpose deterministic practice helpers.",
     kRngGeneralSettings, sizeof(kRngGeneralSettings)},
    {"Boss fights", "Force the supported Petey and King Boo outcomes.",
     kRngBossSettings, sizeof(kRngBossSettings)},
    {"Ricco Harbor", "Control Ricco's crane and casino fruit machine.",
     kRngRiccoSettings, sizeof(kRngRiccoSettings)},
    {"Birds and fish", "Choose repeatable bird and fish patterns.",
     kRngCourseSettings, sizeof(kRngCourseSettings)},
};

const u8 kDisplayMovementSettings[] = {
    SETTING_WALLKICK_DISPLAY,
    SETTING_GB_SKIP_DISPLAY,
    SETTING_JUMP_DISPLAY,
    SETTING_BUTTSLIDE_DISPLAY,
    SETTING_ROLLOUT_DISPLAY,
    SETTING_DUST_DISPLAY,
    SETTING_SWIM_DISPLAY,
};
const u8 kDisplayPracticeSettings[] = {
    SETTING_PINNA_HIDDEN_ITEMS,
    SETTING_HIDDEN_ITEM_LABELS,
    SETTING_ENEMY_HURTBOXES,
    SETTING_HURTBOX_TARGET,
    SETTING_RICCO_RACE_CHECKPOINTS,
    SETTING_COLLISION_VIEWER,
    SETTING_COLLISION_LEGEND,
    SETTING_LOAD_ZONE_VIEWER,
};
const u8 kDisplayNativeSettings[] = {
    SETTING_TIMER_SUNSHINE_VISIBILITY,
};
const u8 kDisplayOtherSettings[] = {
    SETTING_TAS_BANNER,
    SETTING_GHOST_INPUTS,
    SETTING_SHOW_BGM_SLOTS,
    SETTING_RESTART_QUEUED_FEEDBACK,
    SETTING_FINISH_BREAKDOWN,
};
const SettingPage kDisplayPages[] = {
    {"Sunshine timer", "Visibility and the full native timer layout editor.",
     kDisplayNativeSettings, sizeof(kDisplayNativeSettings)},
    {"Movement displays", "Frame feedback for movement practice.",
     kDisplayMovementSettings,
     sizeof(kDisplayMovementSettings)},
    {"Practice visuals", "Reveal practice-only objects, volumes and routes.",
     kDisplayPracticeSettings, sizeof(kDisplayPracticeSettings)},
    {"Other HUD", "Small status messages and diagnostic counters.",
     kDisplayOtherSettings, sizeof(kDisplayOtherSettings)},
};

const u8 kAppearanceMarioSettings[] = {
    SETTING_SHINE_OUTFIT,
    SETTING_HELMET_APPEARANCE,
    SETTING_CAP_APPEARANCE,
    SETTING_SHADES_APPEARANCE,
    SETTING_SHINE_SHIRT_APPEARANCE,
};
const u8 kAppearanceWorldSettings[] = {
    SETTING_MUTE_BGM,
    SETTING_REPLACE_EPISODE_NAMES,
    SETTING_SHINY_SHINES,
    SETTING_VISIBLE_GOOP,
};
const SettingPage kAppearancePages[] = {
    {"Mario appearance", "Choose Mario's optional costume pieces.",
     kAppearanceMarioSettings,
     sizeof(kAppearanceMarioSettings)},
    {"World and audio", "Cosmetic stage, Shine and music changes.",
     kAppearanceWorldSettings,
     sizeof(kAppearanceWorldSettings)},
};

const u8 kSettingSectionStarts[] = {
    SETTING_NOZZLE_LOCK,
    SETTING_DISABLE_Z_MENU,
    SETTING_ATTEMPT_COUNTER,
    SETTING_FORCE_BOX_GAME,
    SETTING_SAVE_RNG_STATE,
    SETTING_SAVESTATE_FEEDBACK,
};
const char kSettingSectionNames[] =
    "LEVEL RULES\0MENU CONTROLS\0COUNTERS\0BOX GAME\0STATE\0FEEDBACK";

const char kGameplaySpeedHelp[] = "Practice at 1-100 pct speed. Slowed attempts cannot set records or win races.";
const char kSlowdownPresetHelp[] = "Speed used by Slowdown: toggle preset in Binds. Press it again for 100 pct.";
const char kCollisionViewerHelp[] = "Floor or coloured World collision; Wireframe adds game mesh edges underneath. Marks the attempt assisted.";
const char kCollisionLegendHelp[] = "Show the collision colours and surface types.";
// The UI alias moves as settings append; keep the pinned help table's ordinal stable.
const SettingId kLegacyButtslideHelpId = static_cast<SettingId>(SETTING_FAVORITES_EXTRA_9 + 1);

__attribute__((noinline, section(".text.additional_setting_help"))) const char *additionalSettingHelp(SettingId id) {
    if (id == SETTING_SIRENA_PINEAPPLE) return "Show or remove Plaza's pipe pineapple. Changes the current game flag; marks this attempt assisted.";
    if (id == SETTING_GAMEPLAY_SPEED) return kGameplaySpeedHelp;
    if (id == SETTING_SLOWDOWN_PRESET) return kSlowdownPresetHelp;
    if (id == SETTING_FINISH_BREAKDOWN) return "End-only stage segments and actual load times. Edit rows and appearance below.";
    if (id == SETTING_COLLISION_VIEWER) return kCollisionViewerHelp;
    if (id == SETTING_COLLISION_LEGEND) return kCollisionLegendHelp;
    if (id == SETTING_LOAD_ZONE_VIEWER) return "Show stage and cutscene trigger boundaries.";
    return nullptr;
}

const char *settingHelp(SettingId id) {
    if ((id >= SETTING_TIMER_FREEZE_YELLOW_COIN &&
         id <= SETTING_TIMER_FREEZE_BOUNCE) ||
        (id >= SETTING_TIMER_FREEZE_JUMP &&
         id <= SETTING_TIMER_FREEZE_EEL_TOOTH) ||
        id == SETTING_TIMER_FREEZE_DIVE_ROLLOUT ||
        id == SETTING_TIMER_FREEZE_DIVE_GETUP ||
        id == SETTING_TIMER_FREEZE_MOVING_PLATFORM ||
        id == SETTING_TIMER_FREEZE_AIRGRAB) {
        return "Freezes the QFT display when this event occurs.";
    }

    switch (id) {
    case SETTING_FAST_TEXT: return "Speeds up dialogue and message boxes.";
    case SETTING_INFINITE_LIVES: return "Prevents Mario's life count from dropping.";
    case SETTING_INFINITE_JUICE: return "Prevents Yoshi's juice meter from draining.";
    case SETTING_FREE_PAUSE: return "Allows pausing during normally locked moments.";
    case SETTING_EXIT_AREA_EVERYWHERE: return "Allows Exit Area wherever pausing is available.";
    case SETTING_FMV_SKIPS: return "The last option also skips the one-time FLUDD theft movie. Secret FLUDD is separate.";
    case SETTING_INTRO_SKIP: return "Skips the boot logos on the next launch.";
    case SETTING_UNLOCK_YOSHI: return "Makes Yoshi available without story progression.";
    case SETTING_UNLOCK_NOZZLES: return "Makes Rocket and Turbo boxes available.";
    case SETTING_RESPAWN_SHINES: return "Respawns one-time Shines for repeat practice.";
    case SETTING_FLUDD_SECRETS: return "Controls when FLUDD is removed in secret stages.";
    case SETTING_AREA_LOCK: return "Turns any stage exit into a restart of that area.";
    case SETTING_DISABLE_BLUE_COIN: return "Stops blue coins setting their collected flag.";
    case SETTING_FAST_PIANTISSIMO: return "Forces a Piantissimo race speed preset.";
    case SETTING_DISABLE_THIRD_CHOMPLET_AGGRO: return "Stops the third Chomplet targeting Mario early.";
    case SETTING_YOSHI_NOZZLE_SAVE_PROMPT: return "Shows a warning before Yoshi or nozzle progress saves.";
    case SETTING_DISABLE_RETAIL_PAUSE: return "Uses only Moonshine's pause handling.";
    case SETTING_SAVE_RNG_STATE: return "Includes the game RNG seed in practice savestates.";
    case SETTING_SAVESTATE_FEEDBACK: return "Shows a status popup after saving or loading a state.";
    case SETTING_NOZZLE_LOCK: return "Forces Mario to keep the selected FLUDD nozzle.";
    case SETTING_FORCE_PLAZA_EVENTS: return "Keeps Delfino Plaza story events available.";
    case SETTING_NEVER_PAUSE_IGT: return "Keeps in-game time running while paused.";
    case SETTING_SHADOW_MARIO_HP: return "Shows Shadow Mario's remaining health.";
    case SETTING_STAGE_INTRO_SKIP: return "Skips the stage-opening camera sequence.";
    case SETTING_DEATHLESS_BLOOPER: return "Prevents Blooper surfing crashes from killing Mario.";
    case SETTING_NO_SHINE_ANIM: return "Skips the Shine-get animation.";
    case SETTING_FRUIT_NEVER_TIMEOUT: return "Stops loose fruit disappearing over time.";
    case SETTING_DISABLE_Z_MENU: return "Stops Z opening the retail debug-style menu.";
    case SETTING_DISABLE_WARPS: return "Disables Moonshine's quick stage warps.";
    case SETTING_ATTEMPT_COUNTER: return "Tracks and displays attempts for the current practice.";
    case SETTING_ATTEMPT_IN_STAGE_CONTROLS: return "Allows attempt-count binds while inside a stage.";
    case SETTING_FORCE_BOX_GAME: return "Forces a selected Delfino crate-game layout.";
    case SETTING_MUTE_BGM: return "Mutes background music without muting sound effects.";
    case SETTING_REPLACE_EPISODE_NAMES: return "Shows internal IDs instead of episode names.";
    case SETTING_SHINE_OUTFIT: return "Uses Mario's Shine celebration outfit.";
    case SETTING_SHINY_SHINES: return "Adds a stronger gleam to Shine Sprites.";
    case SETTING_VISIBLE_GOOP: return "Makes normally hidden goop easier to see.";
    case SETTING_HELMET_APPEARANCE: return "Controls when Mario's helmet is visible.";
    case SETTING_CAP_APPEARANCE: return "Controls when Mario's cap is visible.";
    case SETTING_SHADES_APPEARANCE: return "Controls when Mario's sunglasses are visible.";
    case SETTING_SHINE_SHIRT_APPEARANCE: return "Controls when Mario's Shine shirt is visible.";
    case SETTING_TIMER_SUNSHINE_VISIBILITY: return "Chooses when the main Sunshine timer is shown.";
    case SETTING_TIMER_QFT_VISIBILITY: return "Chooses when the bottom-left QFT is shown.";
    case SETTING_TIMER_DECIMALS: return "Both timers drop the last digit in two-decimal mode.";
    case SETTING_TIMER_FREEZE_DURATION: return "Sets how long event-triggered QFT freezes remain.";
    case SETTING_TIMER_SECTIONS: return "Shows the recent QFT section history.";
    case SETTING_GHOST_INPUTS: return "Shows the selected ghost input, or two controllers for comparison.";
    case SETTING_SPLIT_COMPARISON: return "Compare existing splits with PB, sum of best, or the selected ghost.";
    case SETTING_NATIVE_TIMER_X: return "Horizontal offset from the original timer position.";
    case SETTING_NATIVE_TIMER_Y: return "Vertical offset from the original timer position.";
    case SETTING_NATIVE_TIMER_SCALE: return "Scales the original timer artwork without changing its timing.";
    case SETTING_STAGE_DELTA: return "Compare cumulative shine times with the playlist PB.";
    case SETTING_LEVEL_SPLITS: return "Shows route splits during supported ILs.";
    case SETTING_PATTERN_SELECTOR: return "Enables repeatable patterns for supported practice.";
    case SETTING_ILING_FANFARE: return "Plays a fanfare when an IL personal best is accepted.";
    case SETTING_ILING_RECENT: return "Shows a short history of recently completed ILs.";
    case SETTING_ILING_RECORDING: return "Allows completed ILs to update their saved PB.";
    case SETTING_ILING_POPUP: return "Shows a popup when an IL PB is accepted.";
    case SETTING_ILING_SHORT_NAMES: return "Uses compact route names in the recent-IL display.";
    case SETTING_ANY_FRUIT_YOSHI: return "Lets any fruit colour open a Yoshi egg.";
    case SETTING_KING_BOO_ALWAYS_FRUIT: return "Forces King Boo's valid fruit and no-fruit cycle.";
    case SETTING_PETEY_NO_TORNADO: return "Prevents Petey using his tornado attack.";
    case SETTING_PETEY_ROUTE: return "Forces Petey's N1, S1, S2, S3 flight route.";
    case SETTING_RICCO_CRANE_SPEED: return "Randomises the crane within the selected speed band.";
    case SETTING_RICCO_FRUIT_MACHINE: return "Forces the Ricco fruit machine to give durians.";
    case SETTING_GELATO_RED_COIN_FISH_PATTERN: return "Selects a repeatable Gelato 6 fish pattern.";
    case SETTING_GELATO_BLUE_BIRD_PATTERN: return "Selects a repeatable blue-bird pattern.";
    case SETTING_WALLKICK_DISPLAY: return "Shows the timing of Mario's last wall kick.";
    case SETTING_GB_SKIP_DISPLAY: return "B timing after a full A jump: target 9f, Y404, V6. Edit its style below.";
    case SETTING_JUMP_DISPLAY: return "Jump timing after landing.";
    case kLegacyButtslideHelpId: return "When a buttslide jump is ready.";
    case SETTING_ROLLOUT_DISPLAY: return "Shows the effective A-hold frames of a rollout.";
    case SETTING_DUST_DISPLAY: return "Shows frames from landing until the rollout input.";
    case SETTING_SHOW_BGM_SLOTS: return "Shows free music slots for audio diagnostics.";
    case SETTING_TAS_BANNER: return "Shows TAS progress below gameplay. Desync warnings stay visible.";
    case SETTING_RESTART_QUEUED_FEEDBACK: return "Shows when a restart has been queued.";
    case SETTING_PINNA_HIDDEN_ITEMS: return "Reveals spray-hidden fruit and coin locations globally.";
    case SETTING_HIDDEN_ITEM_LABELS: return "Adds Fruit and Coin names to hidden-item markers.";
    case SETTING_ENEMY_HURTBOXES: return "Chooses how enemy damage volumes are drawn.";
    case SETTING_HURTBOX_TARGET: return "Shows all enemies or only Eely's teeth.";
    case SETTING_RICCO_RACE_CHECKPOINTS: return "Reveals the ordered checkpoints used by the Ricco race.";
    default: return "Changes this option for practice or presentation.";
    }
}

}  // namespace

// New helpers stay outside the section containing pinned drawing primitives.
#pragma clang section text=""
namespace DisplayFavorites {
// These bit identities are independent of SettingId and stay append-only.
enum Item {
    INPUT_VISIBLE, INPUT_VALUES, INPUT_SOURCE, INPUT_PLACEMENT,
    METADATA_VISIBLE, METADATA_LABELS, METADATA_X, METADATA_Y, METADATA_Z,
    METADATA_ANGLE, METADATA_HSPD, METADATA_VSPD, METADATA_QF, METADATA_CANGLE,
    METADATA_INVINC, METADATA_GOOP, METADATA_SPIN, METADATA_LAYOUT,
    METADATA_FIELD_GAP, METADATA_ROW_GAP, METADATA_COLUMNS, METADATA_COMPACT,
    WORD_1, WORD_2, WORD_3, QFT_LEADING_ZERO, TIMER_LABEL,
    METADATA_VALUE_GAP, COUNT
};
static_assert(COUNT <= 4 * 7, "display favourites need another dedicated bank");
static_assert(SETTING_DISPLAY_FAVORITES_3 == SETTING_DISPLAY_FAVORITES_0 + 3 &&
              MetadataDisplay::FIELD_SPIN == 10,
              "display favourite wire mapping changed");
static SettingId bank(unsigned item) { return (SettingId)(SETTING_DISPLAY_FAVORITES_0 + item / 7); }
bool favorite(unsigned item) {
    return item < COUNT && (gSettings.get(bank(item)) & (1u << (item % 7))) != 0;
}
void toggle(unsigned item) {
    if (item < COUNT) gSettings.set(bank(item), gSettings.get(bank(item)) ^ (1u << (item % 7)));
}
int metadataRow(unsigned item) {
    if (item == METADATA_VALUE_GAP) return 20;
    const int local = item - METADATA_VISIBLE;
    return local < 14 ? local : local + 2;
}
const char *name(unsigned item) {
    if (item < METADATA_VISIBLE) return InputDisplay::menuRowName(item);
    if (item < WORD_1 || item == METADATA_VALUE_GAP)
        return MetadataDisplay::menuRowName(metadataRow(item));
    if (item < QFT_LEADING_ZERO) return CreationExtras::menuRowName(11 + 3 * (item - WORD_1));
    return item == QFT_LEADING_ZERO ? "QFT leading zero" : "Show TIME label";
}
const char *value(unsigned item) {
    if (item < METADATA_VISIBLE) return gInputDisplay.menuRowValue(item);
    if (item < WORD_1 || item == METADATA_VALUE_GAP)
        return gMetadataDisplay.menuRowValue(metadataRow(item));
    if (item < QFT_LEADING_ZERO) return gCreationExtras.menuRowValue(11 + 3 * (item - WORD_1));
    return (item == QFT_LEADING_ZERO ? gQftDisplay.leadingZero() : gCreationExtras.timerLabelVisible()) ? "On" : "Off";
}
void adjust(unsigned item, int direction) {
    if (item < METADATA_VISIBLE) gInputDisplay.adjustMenuRow(item, direction);
    else if (item < WORD_1 || item == METADATA_VALUE_GAP)
        gMetadataDisplay.adjustMenuRow(metadataRow(item), direction);
    else if (item < QFT_LEADING_ZERO) gCreationExtras.adjustMenuRow(11 + 3 * (item - WORD_1), direction);
    else if (item == QFT_LEADING_ZERO) gQftDisplay.toggleLeadingZero();
    else if (item == TIMER_LABEL) gCreationExtras.toggleTimerLabel();
}
}

namespace {
const int kDisplayFavoriteFirst = SETTING_COUNT + 1;
const int kMenuSettingCount = kDisplayFavoriteFirst + DisplayFavorites::COUNT;
static_assert(kMenuSettingCount <= 256, "menu setting ids no longer fit in a byte");
static_assert(kMenuSettingCount <= SETTING_STAGE_DELTA, "manual settings overlap display favourites");
bool displayFavoriteId(int id) { return id >= kDisplayFavoriteFirst && id < kMenuSettingCount; }
bool menuFavoriteable(int id) { return displayFavoriteId(id) || Settings::favoriteable((SettingId)id); }
bool menuFavorite(int id) {
    return displayFavoriteId(id) ? DisplayFavorites::favorite(id - kDisplayFavoriteFirst) : gSettings.favorite((SettingId)id);
}
void toggleMenuFavorite(Menu *menu, int id) {
    if (displayFavoriteId(id)) DisplayFavorites::toggle(id - kDisplayFavoriteFirst);
    else gSettings.toggleFavorite((SettingId)id);
    menu->toast(menuFavorite(id) ? "Added to Shined" : "Removed from Shined");
}
}
#pragma clang section text=".foxtrot.text"

class CategorySettingsTab : public MenuTab {
    friend class Menu;
public:
    CategorySettingsTab(u8 titleOffset, u8 cat)
        : mSel(0), mCat(cat), mTitleOffset(titleOffset), mMode(0) {}

    __attribute__((section(".text.speed_editor_focus")))
    void focus() override { GameplaySpeedEditor::cancel(this); }

    const char *title() const override { return kCategoryTitles + mTitleOffset; }
    const char *summary() const override {
        if (isStarred()) return "Your favourite settings in one quick list.";
        if (isGameplay()) return "Core gameplay rules, skips and unlocks.";
        if (isTimer()) return "Timer visibility, splits and QFT freezes.";
        if (isRng()) return "Repeatable boss, object and course outcomes.";
        if (isDisplay()) return "Movement feedback and practice overlays.";
        if (isAppearance()) return "Mario, world and audio cosmetics.";
        if (mCat == SETTING_CAT_SAVESTATE)
            return "Savestate behaviour and feedback.";
        return "Practice helpers, counters and menu rules.";
    }
    bool favoriteHint() const override {
        if (pageRoot() || (isTimer() && mMode == 4)) return false;
        u8 ids[kMenuSettingCount];
        const int settings = buildList(ids);
        return mSel < settings &&
               menuFavoriteable(ids[mSel]);
    }
    bool suppressesBinds() const override {
        if (grabsInput()) return true;
        const u16 held = JUTGamePad::mPadStatus[0].mButton;
        return (held & (JUTGamePad::A | JUTGamePad::X)) != 0;
    }
    bool back() override {
        if (isTimer() && mMode == 4) { mMode = 2; mSel = sizeof(kTimerDisplaySettings); return true; }
        if (!hasPages() || !mMode) return false;
        mSel = mMode - 1;
        mMode = 0;
        return true;
    }
    bool grabsInput() const override {
        return FinishBreakdown::editing() || GameplaySpeedEditor::active(this) || resetConfirm() ||
               (hasVisualEditor() && (gCreationExtras.editing() || gQftDisplay.editing())) ||
               (hasMarioColorsEditor() && (MarioColors::editing() || FluddColors::editing()));
    }
    bool fullScreen() const override { return grabsInput(); }

    void update(Menu *menu, TMarioGamePad *pad) override {
        if (isTimer() && mMode == 4) {
            const u32 input = menu->navigationInput(pad);
            if (input & TMarioGamePad::CSTICK_UP) mSel = wrap(mSel - 1, 8);
            if (input & TMarioGamePad::CSTICK_DOWN) mSel = wrap(mSel + 1, 8);
            if (input & TMarioGamePad::A) {
                if (mSel == 7) { mMode = 3; mSel = 0; }
                else SectionHistoryDisplay::toggle(mSel);
            }
            return;
        }
        if (FinishBreakdown::editing()) { FinishBreakdown::updateEditor(menu, pad); return; }
        if (GameplaySpeedEditor::active(this)) {
            GameplaySpeedEditor::update(menu);
            return;
        }
        if (resetConfirm()) {
            const u32 rapid = pad->mButtons.mRapidInput;
            if (rapid & TMarioGamePad::B) {
                mMode = 0;
            } else if (rapid & TMarioGamePad::A) {
                if (mMode & 1) mMode++;
                else {
                    const bool records = mMode == 4;
                    mMode = 0;
                    if (records) {
                        RecordsPersistence::resetAll();
                        menu->toast("Records reset");
                    } else {
                        menu->factoryReset();
                    }
                }
            }
            return;
        }
        if (hasTimerEditors() && gQftDisplay.editing()) { gQftDisplay.updateEditor(pad); return; }
        if (hasMarioColorsEditor() && MarioColors::editing()) {
            MarioColors::updateEditor(pad);
            return;
        }
        if (hasMarioColorsEditor() && FluddColors::editing()) {
            FluddColors::updateEditor(pad);
            return;
        }
        if (hasVisualEditor() && gCreationExtras.editing()) {
            gCreationExtras.updateEditor(pad);
            return;
        }
        if (pageRoot()) {
            updatePageRoot(menu, pad);
            return;
        }
        u8  ids[kMenuSettingCount];
        const int settings = buildList(ids);
        const int n = settings + extraRows();
        if (n == 0) {
            mSel = 0;
            return;
        }
        u32 rapid = menu->navigationInput(pad);
        if (rapid & TMarioGamePad::CSTICK_UP) {
            mSel = wrap(mSel - 1, n);
        } else if (rapid & TMarioGamePad::CSTICK_DOWN) {
            mSel = wrap(mSel + 1, n);
        }
        if (mSel >= n) {
            mSel = n - 1;
        }
        if (rapid & TMarioGamePad::CSTICK_LEFT) {
            jumpSection(ids, settings, n, -1);
        } else if (rapid & TMarioGamePad::CSTICK_RIGHT) {
            jumpSection(ids, settings, n, +1);
        }
        if (mSel >= settings) {
            if (rapid & TMarioGamePad::A) {
                if (isTimer() && mMode == 2 && mSel == settings) { mMode = 4; mSel = 0; }
                else if (hasBreakdownEditor()) FinishBreakdown::beginEditor();
                else if (hasTimerEditors()) {
                    if (mSel == settings) gCreationExtras.beginNativeTimerEditor();
                    else gQftDisplay.beginEditor();
                } else if (hasFeedbackEditor())
                    gCreationExtras.beginSavestateFeedbackEditor();
                else if (hasNativeTimerEditor())
                    gCreationExtras.beginNativeTimerEditor();
                else if (hasMarioColorsEditor()) {
                    if (mSel == settings) MarioColors::beginEditor();
                    else FluddColors::beginEditor();
                }
                else if (hasMovementEditors()) {
                    const int editor = mSel - settings;
                    if (editor == 0) gCreationExtras.beginWallkickEditor();
                    else if (editor == 1) gCreationExtras.beginRolloutEditor();
                    else if (editor == 2) gCreationExtras.beginDustEditor();
                    else gCreationExtras.beginPracticeDisplayEditor(editor - 3);
                }
                else if (hasFactoryReset())
                    mMode = mSel == settings ? 1 : 3;
            }
            return;
        }
        SettingId id = (SettingId)ids[mSel];
        if ((rapid & TMarioGamePad::X) && menuFavoriteable(id)) {
            toggleMenuFavorite(menu, id);
            if (isStarred() && mSel >= settings - 1 && mSel > 0) mSel--;
        } else if (rapid & TMarioGamePad::A) {
            if (displayFavoriteId(id)) DisplayFavorites::adjust(id - kDisplayFavoriteFirst, 1);
            else if (id == SETTING_GAMEPLAY_SPEED || id == SETTING_SLOWDOWN_PRESET)
                GameplaySpeedEditor::begin(this, id == SETTING_SLOWDOWN_PRESET);
            else gSettings.cycle(id, +1);
        }
    }

    void draw(Menu *menu, int x, int y, int w, int h) override {
        if (isTimer() && mMode == 4) {
            for (unsigned i = 0; i < 8; ++i)
                drawValueRow(menu, x, y + i * ROW_H, w, SectionHistoryDisplay::name(i),
                             SectionHistoryDisplay::value(i), mSel == i, false, true);
            drawHelpLine(menu, x, y, w, h, "Events share the QFT freeze toggles. Visual options only change this history.");
            return;
        }
        if (FinishBreakdown::editing()) { FinishBreakdown::drawEditor(menu); return; }
        if (GameplaySpeedEditor::active(this)) {
            GameplaySpeedEditor::draw(menu);
            return;
        }
        if (resetConfirm()) {
            const bool records = mMode >= 3;
            const bool first = mMode & 1;
            const char *title = records
                ? (first ? "Reset all Records progress?"
                         : "Reset Records now?")
                : (first ? "Reset settings, binds and layouts?"
                         : "Reset settings now?");
            const char *detail = records
                ? (first ? "PBs and settings stay."
                         : "PB achievements can return.")
                : (first ? "This requires one more confirmation."
                         : "PBs and Records stay.");
            const char *hint = first
                ? SUSAMUNE_GLYPH_A " Continue    " SUSAMUNE_GLYPH_B " Cancel"
                : SUSAMUNE_GLYPH_A " Reset    " SUSAMUNE_GLYPH_B " Cancel";
            menu->fillMenuBox(88, 176, 464, 128, Color(8, 11, 20, 245));
            menu->fillMenuBox(88, 176, 464, 3, cAccent());
            menu->drawMenuText(title, 320 - Menu::textWidth(title, 15) / 2,
                           200, 15, 15, cRowSel());
            drawSmallRowText(menu, detail, 320 - Menu::textWidth(detail, 12) / 2, 232);
            drawSmallFooterText(menu, hint, 320 - Menu::textWidth(hint, 12) / 2, 270);
            return;
        }
        if (hasTimerEditors() && gQftDisplay.editing()) { gQftDisplay.drawEditor(menu); return; }
        if (hasMarioColorsEditor() && MarioColors::editing()) {
            MarioColors::drawEditor(menu);
            return;
        }
        if (hasMarioColorsEditor() && FluddColors::editing()) {
            FluddColors::drawEditor(menu);
            return;
        }
        if (hasVisualEditor() && gCreationExtras.editing()) {
            gCreationExtras.drawEditor(menu);
            return;
        }
        if (pageRoot()) {
            drawPageRoot(menu, x, y, w, h);
            return;
        }
        u8  ids[kMenuSettingCount];
        const int settings = buildList(ids);
        const int n = settings + extraRows();
        if (n == 0) {
            menu->drawMenuText(isStarred() ? "Nothing Shined yet" : "(none)",
                           x + 4, y, ROW_SZ, ROW_SZ, cRowDim());
            if (isStarred())
                drawFooterText(menu, "Press X on a setting to add it here.", x + 4, y + ROW_H);
            return;
        }
        const char *help = selectionHelp(ids, settings);
        const int listH = help ? h - HELP_H : h;
        const u32 metrics = displayMetrics(ids, settings, n);
        const int rows = metrics >> 16;
        const int maxRows = listH / ROW_H;
        const int start = listScrollStart(
            (u16)metrics, rows, maxRows);
        int end = start + maxRows;
        if (end > rows) end = rows;
        int ry = y;
        int row = 0;
        for (int i = 0; i < n && row < end; i++) {
            const char *section = sectionName(ids, settings, i);
            if (section) {
                if (row >= start) {
                    drawSectionHeader(menu, x, ry, w, section);
                    ry += ROW_H;
                }
                row++;
                if (row >= end) break;
            }
            if (row < start) {
                row++;
                continue;
            }
            const bool selected = i == mSel;
            const char *name;
            const char *val;
            if (i < settings) {
                const SettingId id = (SettingId)ids[i];
                name = displayFavoriteId(id) ? DisplayFavorites::name(id - kDisplayFavoriteFirst) : Settings::name(id);
                if (isTimer() && id == SETTING_TIMER_SECTIONS) name = "Show QFT section history";
                val = displayFavoriteId(id) ? DisplayFavorites::value(id - kDisplayFavoriteFirst) : gSettings.valueLabel(id);
            } else {
                name = extraRowName(i - settings);
                val = hasVisualEditor() ? "Edit" : "Reset";
            }
            const bool starred = i < settings &&
                menuFavorite(ids[i]);
            const bool pbSetting = i < settings && !displayFavoriteId(ids[i]) &&
                Settings::affectsIlPb((SettingId)ids[i]);
            const bool pbBlocked = pbSetting &&
                gSettings.blocksIlPb((SettingId)ids[i]);
            drawValueRowColored(
                menu, x, ry, w, name, val, selected, starred, false,
                pbBlocked ? col(255, 72, 72, 255) : cValue());
            if (pbSetting) {
                const char *tag = pbBlocked ? "PB OFF" : "PB";
                const int valueX = x + w - Menu::textWidth(val, ROW_SZ) - 8;
                const int tagSize = 10;
                menu->drawMenuText(tag,
                    valueX - Menu::textWidth(tag, tagSize) - 10,
                    ry + 2, tagSize, tagSize,
                    pbBlocked ? col(255, 72, 72, 255) : cRowDim());
            }
            ry += ROW_H;
            row++;
        }

        drawScrollHints(menu, x, y, w, listH, start, end, rows);
        drawHelpLine(menu, x, y, w, h, help);
    }

private:
    bool isStarred() const { return mCat == kStarredCategory; }
    bool isGameplay() const { return mCat == SETTING_CAT_QOL; }
    bool isTimer() const { return mCat == SETTING_CAT_TIMER; }
    bool isRng() const { return mCat == kRngCategory; }
    bool isDisplay() const { return mCat == SETTING_CAT_UI; }
    bool isAppearance() const { return mCat == SETTING_CAT_COSMETIC; }
    bool hasPages() const {
        return isGameplay() || isTimer() || isRng() || isDisplay() ||
               isAppearance();
    }
    bool pageRoot() const { return hasPages() && !mMode; }
    bool resetConfirm() const { return hasFactoryReset() && mMode; }
    bool hasFeedbackEditor() const {
        return mCat == SETTING_CAT_SAVESTATE;
    }
    bool hasMovementEditors() const {
        return isDisplay() && mMode &&
               currentPage().ids == kDisplayMovementSettings;
    }
    bool hasNativeTimerEditor() const {
        return isDisplay() && mMode &&
               currentPage().ids == kDisplayNativeSettings;
    }
    bool hasTimerEditors() const { return isTimer() && mMode == 1; }
    bool hasBreakdownEditor() const {
        return (isTimer() && mMode == 2) ||
               (isDisplay() && mMode && currentPage().ids == kDisplayOtherSettings);
    }
    bool hasVisualEditor() const {
        return hasBreakdownEditor() || hasTimerEditors() || hasFeedbackEditor() || hasMovementEditors() || hasNativeTimerEditor() ||
               hasMarioColorsEditor();
    }
    bool hasMarioColorsEditor() const {
        return isAppearance() && mMode &&
               currentPage().ids == kAppearanceMarioSettings;
    }
    bool hasFactoryReset() const { return mCat == SETTING_CAT_MISC; }
    int extraRows() const {
        if (isTimer() && mMode == 2) return 2;
        return (hasFactoryReset() || hasMarioColorsEditor() || hasTimerEditors()) ? 2 : hasMovementEditors() ? 7
             : (hasBreakdownEditor() || hasFeedbackEditor() || hasNativeTimerEditor()) ? 1 : 0;
    }

    const SettingPage *pages() const {
        if (isGameplay()) return kGameplayPages;
        if (isTimer()) return kTimerPages;
        if (isRng()) return kRngPages;
        return isDisplay() ? kDisplayPages : kAppearancePages;
    }
    int pageCount() const {
        if (isGameplay())
            return sizeof(kGameplayPages) / sizeof(kGameplayPages[0]);
        if (isTimer()) return sizeof(kTimerPages) / sizeof(kTimerPages[0]);
        if (isRng()) return sizeof(kRngPages) / sizeof(kRngPages[0]);
        if (isDisplay())
            return sizeof(kDisplayPages) / sizeof(kDisplayPages[0]);
        return sizeof(kAppearancePages) / sizeof(kAppearancePages[0]);
    }
    const SettingPage &currentPage() const { return pages()[mMode - 1]; }

    const char *extraRowName(int extra) const {
        if (isTimer() && mMode == 2 && extra == 0) return "QFT section history";
        return hasBreakdownEditor() ? "Finish breakdown editor"
             : hasTimerEditors() ? (extra == 0 ? "Sunshine timer" : "QFT")
             : hasFeedbackEditor() ? "Feedback display"
             : hasNativeTimerEditor() ? "Sunshine timer editor"
             : hasMarioColorsEditor() ? (extra == 0 ? "Mario colours" : "FLUDD colours")
             : hasMovementEditors() ? movementEditorName(extra)
             : extra == 0 ? "Factory reset" : "Reset Records";
    }

    const char *movementEditorName(int editor) const {
        return editor == 0 ? "Wallkick display style"
             : editor == 1 ? "Rollout display style"
             : editor == 2 ? "Dust display style"
                           : practiceDisplayName(editor - 3);
    }

    const char *pageRootSection(int page) const {
        if (isTimer()) return page == 0 ? "APPEARANCE" : page == 1 ? "TIMING AND SPLITS" : "QFT";
        if (isRng()) {
            if (page == 0) return "PRACTICE CODES";
            if (page == 1) return "ASSISTED RNG";
            return "COURSE RNG";
        }
        if (isGameplay()) {
            if (page == 0) return "CORE";
            return page == 1 ? "ROUTE SETUP" : "WORLD";
        }
        if (isDisplay()) {
            if (page == 0) return "NATIVE TIMER";
            if (page == 1) return "MOVEMENT";
            return page == 2 ? "PRACTICE VISUALS" : "GENERAL HUD";
        }
        return page == 0 ? "MARIO" : "WORLD AND AUDIO";
    }

    void updatePageRoot(Menu *menu, TMarioGamePad *pad) {
        const int count = pageCount();
        const u32 rapid = menu->navigationInput(pad);
        if (rapid & TMarioGamePad::CSTICK_UP)
            mSel = wrap(mSel - 1, count);
        else if (rapid & TMarioGamePad::CSTICK_DOWN)
            mSel = wrap(mSel + 1, count);
        if (rapid & TMarioGamePad::A) {
            mMode = mSel + 1;
            mSel = 0;
        }
    }

    void drawPageRoot(Menu *menu, int x, int y, int w, int h) const {
        int ry = y;
        for (int page = 0; page < pageCount(); page++) {
            const char *section = pageRootSection(page);
            if (section) {
                drawSectionHeader(menu, x, ry, w, section);
                ry += ROW_H;
            }
            drawValueRow(menu, x, ry, w, pages()[page].name, nullptr,
                         page == mSel, false, true);
            ry += ROW_H;
        }
        drawHelpLine(menu, x, y, w, h, pages()[mSel].help);
    }

    const char *selectionHelp(const u8 *ids, int settings) const {
        if (mSel < settings) {
            const SettingId id = (SettingId)ids[mSel];
            if (displayFavoriteId(id)) return "Changes this display option. X removes it from Shined.";
            const char *extra = additionalSettingHelp(id);
            const SettingId legacyId = id == SETTING_BUTTSLIDE_DISPLAY ? kLegacyButtslideHelpId : id;
            return extra ? extra : settingHelp(legacyId);
        }
        if (hasBreakdownEditor()) return "Choose rows, duration, position, size and colours.";
        if (hasTimerEditors()) return "Move, resize and recolour this timer.";
        if (hasFeedbackEditor()) return "Changes the savestate status popup layout.";
        if (hasNativeTimerEditor()) return "Move, resize and style the original Sunshine timer.";
        if (hasMarioColorsEditor()) return mSel == settings
            ? "Choose Original or custom colours for each outfit part."
            : "Colour each FLUDD part and the water it sprays.";
        if (hasMovementEditors()) return "Changes this display's position, size and colours.";
        return mSel == settings
                   ? "Restores settings, binds and layouts to defaults."
                   : "Clears Records progress without deleting IL PBs.";
    }

    int buildList(u8 *out) const {
        if (hasPages()) {
            if (!mMode) return 0;
            const SettingPage &page = currentPage();
            for (u8 i = 0; i < page.count; i++) out[i] = page.ids[i];
            return page.count;
        }
        int n = 0;
        const int count = isStarred() ? kMenuSettingCount : SETTING_COUNT + 1;
        for (int i = 0; i < count; i++) {
            const SettingId id = (SettingId)i;
            const bool include = isStarred()
                    ? menuFavorite(i)
                    : Settings::category(id) == (SettingCategory)mCat;
            if (include) {
                out[n++] = (u8)i;
            }
        }
        if (isStarred()) {
            for (unsigned i = SETTING_LOAD_ZONE_VIEWER; i <= SETTING_SIRENA_PINEAPPLE; ++i)
                if (menuFavorite(i)) out[n++] = (u8)i;
        }
        return n;
    }

    const char *sectionName(const u8 *ids, int settings, int logical) const {
        if (logical < settings) {
            if (isStarred()) return nullptr;
            if (hasPages()) {
                if (!isTimer())
                    return logical == 0 ? currentPage().name : nullptr;
                if (mMode == 2) {
                    if (logical == 0) return "TIMER DISPLAY";
                    return logical == 2 ? "HISTORY AND SPLITS" : nullptr;
                }
                if (logical == 0) return "DURATION";
                if (logical == 1) return "COINS AND OBJECTS";
                if (logical == 8) return "MOVEMENT";
                return logical == 21 ? "EVENTS AND BOSSES" : nullptr;
            }
            const SettingId id = (SettingId)ids[logical];
            for (u32 i = 0; i < sizeof(kSettingSectionStarts); i++) {
                if (kSettingSectionStarts[i] == id)
                    return PackedText::at(kSettingSectionNames, i);
            }
            return nullptr;
        }
        if (hasBreakdownEditor()) return "BREAKDOWN STYLE";
        if (hasFeedbackEditor()) return "FEEDBACK STYLE";
        if (hasNativeTimerEditor()) return "LAYOUT AND STYLE";
        if (hasMovementEditors())
            return logical == settings ? "DISPLAY STYLE" : nullptr;
        if (hasFactoryReset()) return logical == settings ? "RESET" : nullptr;
        return nullptr;
    }

    __attribute__((always_inline))
    u32 displayMetrics(const u8 *ids, int settings, int logicalCount) const {
        int rows = logicalCount;
        int selectedRow = mSel;
        for (int i = 0; i < logicalCount; i++) {
            if (!sectionName(ids, settings, i)) continue;
            rows++;
            if (i <= mSel) selectedRow++;
        }
        return ((u32)rows << 16) | (u16)selectedRow;
    }

    void jumpSection(const u8 *ids, int settings, int n, int direction) {
        int row = mSel;
        for (int left = n; left; left--) {
            row = wrap(row + direction, n);
            if (sectionName(ids, settings, row)) {
                mSel = row;
                return;
            }
        }
    }

    u8 mSel;
    u8 mCat;
    u8 mTitleOffset;
    u8 mMode;
};

static_assert(sizeof(CategorySettingsTab) == 8, "category tab must stay one slot");

// ---------------------------------------------------------------------
// Creation -- shared visual editor for compact QFT, Input and Metadata.
// ---------------------------------------------------------------------
#pragma clang section text="" rodata="" data="" bss=""
class LayoutProfilesTab final : public MenuTab {
    friend class Menu;
public:
    LayoutProfilesTab() : mSel(0), mMode(0), mLength(0), mPage(0), mCursor(0),
        mUpper(false), mGeneration(0) { mName[0] = 0; mInput.begin(JUTGamePad::A | JUTGamePad::Y); }
    const char *title() const override { return "Layout profiles"; }
    const char *summary() const override { return "Save and switch between five named layouts."; }

    bool grabsInput() const override {
        return mMode != 0;
    }
    bool suppressesBinds() const override { return true; }
    bool fullScreen() const override { return mMode != 0; }
    void focus() override {
        mInput.begin(JUTGamePad::A | JUTGamePad::Y);
        if (!mMode) LayoutProfiles::refresh();
    }
    bool back() override {
        if (!mMode) return false;
        mMode = 0;
        mInput.begin(JUTGamePad::A | JUTGamePad::B | JUTGamePad::Y);
        return true;
    }
    void update(Menu *menu, TMarioGamePad *pad) override {
        const u16 pressed = mInput.update();
        if (mMode == 1) {
            if (pressed & JUTGamePad::B) back();
            else if (pressed & JUTGamePad::A) beginName();
            return;
        }
        if (mMode == 2) {
            if (pressed & JUTGamePad::START) {
                if (pad->mButtons.mInput & TMarioGamePad::X) mMode = 0;
                else if (!mLength) menu->toast("Enter a profile name first");
                else if (LayoutProfiles::save(mSel, mName, mGeneration)) mMode = 0;
                else menu->toast("Layout storage is busy or unavailable");
                mInput.begin(JUTGamePad::A | JUTGamePad::Y | JUTGamePad::START | JUTGamePad::Z);
                return;
            }
            if (pressed & JUTGamePad::Z) { mLength = 0; mName[0] = 0; return; }
            updateCreationKeyboardText(pad, mName, mLength, sizeof(mName) - 1,
                                       mPage, mUpper, mCursor);
            return;
        }
        if (LayoutProfiles::busy()) return;
        const u32 rapid = menu->navigationInput(pad);
        if (rapid & TMarioGamePad::CSTICK_UP) mSel = wrap(mSel - 1, MOONSHINE_LAYOUT_COUNT);
        else if (rapid & TMarioGamePad::CSTICK_DOWN) mSel = wrap(mSel + 1, MOONSHINE_LAYOUT_COUNT);
        if (pressed & JUTGamePad::A) {
            if (!LayoutProfiles::load(mSel)) menu->toast("Choose a saved layout profile");
        } else if ((pressed & JUTGamePad::Y) && LayoutProfiles::available()) {
            mGeneration = LayoutProfiles::generation(mSel);
            if (LayoutProfiles::present(mSel)) {
                mMode = 1;
                mInput.begin(JUTGamePad::A | JUTGamePad::B | JUTGamePad::Y);
            } else beginName();
        }
    }
    void draw(Menu *menu, int x, int y, int w, int h) override {
        if (mMode == 2) {
            drawCreationKeyboard(menu, "Name layout profile", mName, mPage, mUpper, mCursor);
            return;
        }
        if (mMode == 1) {
            menu->fillMenuBox(70, 170, 500, 128, cPanel());
            menu->drawMenuText("Replace this layout profile?", 100, 194, 16, 16, cRowSel());
            menu->drawMenuText(LayoutProfiles::name(mSel), 100, 222, 14, 14, cRow());
            drawFooterText(menu, SUSAMUNE_GLYPH_A " Replace    " SUSAMUNE_GLYPH_B " Cancel", 100, 260);
            return;
        }
        for (u32 slot = 0; slot < MOONSHINE_LAYOUT_COUNT; ++slot) {
            char label[40];
            const char *name = LayoutProfiles::name(slot);
            snprintf(label, sizeof(label), "%lu. %s", slot + 1, name[0] ? name : "Layout profile");
            const char *value = LayoutProfiles::damaged(slot) ? "Unavailable" :
                LayoutProfiles::present(slot) ? "Saved" : "Empty";
            drawValueRow(menu, x, y + slot * ROW_H, w, label, value, slot == mSel, false, false);
        }
        drawHelpLine(menu, x, y, w, h - ROW_H,
            !LayoutProfiles::available() ? "Profile storage is unavailable." :
            LayoutProfiles::busy() ? "Reading or saving layout profiles..." :
            "Five layouts per game version. Binds and practice rules stay unchanged.");
        drawFooterText(menu, SUSAMUNE_GLYPH_A " Apply    " SUSAMUNE_GLYPH_Y " Save current layout", x + 4, y + h - FOOT_SZ);
    }
private:
    void beginName() {
        const char *name = LayoutProfiles::name(mSel);
        if (name[0]) snprintf(mName, sizeof(mName), "%s", name);
        else snprintf(mName, sizeof(mName), "Layout %u", mSel + 1);
        mLength = strlen(mName);
        mPage = mCursor = 0;
        mUpper = false;
        mMode = 2;
        mInput.begin(JUTGamePad::A | JUTGamePad::Y | JUTGamePad::START | JUTGamePad::Z);
    }
    u8 mSel, mMode, mLength, mPage, mCursor;
    bool mUpper;
    u32 mGeneration;
    char mName[MOONSHINE_LAYOUT_NAME_SIZE];
    RawPromptInput mInput;
};

class CreationTab final : public MenuTab {
    friend class Menu;
public:
    CreationTab() : mSel(0), mPage(0) { mInput.begin(JUTGamePad::A | JUTGamePad::X); }

    const char *title() const override { return "Displays and styles"; }
    const char *summary() const override {
        return "Visibility and appearance together for each display.";
    }

    bool grabsInput() const override {
        return mPage == ORDER_PAGE || FinishBreakdown::editing() || gQftDisplay.editing() || gInputDisplay.editing() ||
               gMetadataDisplay.editing() || gCreationExtras.editing();
    }
    bool suppressesBinds() const override {
        if (grabsInput()) return true;
        return (JUTGamePad::mPadStatus[0].mButton & (JUTGamePad::A | JUTGamePad::X)) != 0;
    }
    bool favoriteHint() const override { return mPage && mPage <= PAGE_COUNT && rowFavorite(mSel) >= 0; }
    bool fullScreen() const override { return mPage != ORDER_PAGE && grabsInput(); }

    void focus() override { mInput.begin(JUTGamePad::A | JUTGamePad::X); }
    bool back() override {
        if (!mPage) return false;
        if (mPage >= 19 && mPage <= 24) {
            mSel=ROW_METADATA_FIRST+2+mPage-19; mPage=4;
        } else if (mPage > PAGE_COUNT) {
            mSel = mPage - PAGE_COUNT - 1;
            mPage = 0;
        } else {
            const int page = mPage - 1, group = pageGroup(page);
            mSel = 0;
            while (groupPage(group, mSel) != page) ++mSel;
            mPage = PAGE_COUNT + group + 1;
        }
        mInput.begin(JUTGamePad::A | JUTGamePad::B | JUTGamePad::X);
        return true;
    }

    void update(Menu *menu, TMarioGamePad *pad) override {
        if (mPage == ORDER_PAGE) {
            const u32 input = menu->navigationInput(pad);
            if (mInput.update() & JUTGamePad::B) {
                mPage = 24;
                mSel = ROW_METADATA_ORDER;
                focus();
                return;
            }
            const int count = MetadataDisplay::FIELD_COUNT;
            if (input & TMarioGamePad::CSTICK_UP) mSel = wrap(mSel - 1, count);
            else if (input & TMarioGamePad::CSTICK_DOWN) mSel = wrap(mSel + 1, count);
            const int next = mSel + ((input & TMarioGamePad::CSTICK_RIGHT) != 0)
                                  - ((input & TMarioGamePad::CSTICK_LEFT) != 0);
            if (next != mSel && next >= 0 && next < count) {
                gMetadataDisplay.moveField(mSel, next);
                mSel = next;
            }
            return;
        }
        if (FinishBreakdown::editing()) { FinishBreakdown::updateEditor(menu, pad); return; }
        if (gQftDisplay.editing()) {
            gQftDisplay.updateEditor(pad);
            return;
        }
        if (gInputDisplay.editing()) {
            gInputDisplay.updateEditor(pad);
            return;
        }
        if (gMetadataDisplay.editing()) {
            gMetadataDisplay.updateEditor(pad);
            return;
        }
        if (gCreationExtras.editing()) {
            gCreationExtras.updateEditor(pad);
            return;
        }
        const u32 rapid = menu->navigationInput(pad);
        const u16 pressed = mInput.update();
        if (!mPage || mPage > PAGE_COUNT) {
            const int group = mPage - PAGE_COUNT - 1;
            const int count = mPage ? groupCount(group) : GROUP_COUNT;
            if (rapid & TMarioGamePad::CSTICK_UP) mSel = wrap(mSel - 1, count);
            else if (rapid & TMarioGamePad::CSTICK_DOWN) mSel = wrap(mSel + 1, count);
            if (pressed & JUTGamePad::A) {
                if (!mPage) { mPage = PAGE_COUNT + mSel + 1; mSel = 0; }
                else { mPage = groupPage(group, mSel) + 1; mSel = pageFirst(); }
                mInput.begin(JUTGamePad::A | JUTGamePad::X);
            }
            return;
        }
        if (rapid & TMarioGamePad::CSTICK_UP) moveSelection(-1);
        else if (rapid & TMarioGamePad::CSTICK_DOWN) moveSelection(+1);
        if (mSel >= ROW_METADATA_FIRST && mSel < ROW_METADATA_END &&
            metadataRow(mSel) >= 16 && metadataRow(mSel) <= 20) {
            if (rapid & TMarioGamePad::CSTICK_LEFT) activate(-1);
            else if (rapid & TMarioGamePad::CSTICK_RIGHT) activate(+1);
        }
        if ((pressed & JUTGamePad::X) && rowFavorite(mSel) >= 0)
            toggleMenuFavorite(menu, rowFavorite(mSel));
        else if (pressed & JUTGamePad::A) activate(+1);
    }

    void draw(Menu *menu, int x, int y, int w, int h) override {
        if (mPage == ORDER_PAGE) {
            drawSectionHeader(menu, x, y, w, MetadataDisplay::menuRowName(29));
            const int count = MetadataDisplay::FIELD_COUNT;
            const int visible = (h - HELP_H) / ROW_H - 1;
            const int first = listScrollStart(mSel, count, visible);
            const int end = clampi(first + visible, 0, count);
            for (int row = first; row < end; ++row)
                drawValueRow(menu, x, y + (row - first + 1) * ROW_H, w,
                    gMetadataDisplay.orderedFieldName(row), nullptr, row == mSel, false, true);
            drawScrollHints(menu, x, y, w, h - HELP_H, first, end, count);
            drawHelpLine(menu, x, y, w, h, "C-stick left or right moves the selected field.");
            return;
        }
        if (FinishBreakdown::editing()) { FinishBreakdown::drawEditor(menu); return; }
        if (gQftDisplay.editing()) {
            gQftDisplay.drawEditor(menu);
            return;
        }
        if (gInputDisplay.editing()) {
            gInputDisplay.drawEditor(menu);
            return;
        }
        if (gMetadataDisplay.editing()) {
            gMetadataDisplay.drawEditor(menu);
            return;
        }
        if (gCreationExtras.editing()) {
            gCreationExtras.drawEditor(menu);
            return;
        }

        if (!mPage || mPage > PAGE_COUNT) {
            const int group = mPage - PAGE_COUNT - 1;
            if (mPage) {
                drawSectionHeader(menu, x, y, w, groupName(group));
                y += ROW_H; h -= ROW_H;
            }
            const int count = mPage ? groupCount(group) : GROUP_COUNT;
            const int rows = (h - HELP_H) / ROW_H;
            const int first = listScrollStart(mSel, count, rows);
            for (int item = first; item < count && item < first + rows; ++item)
                drawValueRow(menu, x, y + (item - first) * ROW_H, w,
                             mPage ? pageName(groupPage(group, item)) : groupName(item),
                             nullptr, item == mSel, false, true);
            drawScrollHints(menu, x, y, w, h - HELP_H, first,
                            clampi(first + rows, 0, count), count);
            drawHelpLine(menu, x, y, w, h, mPage
                ? "Choose an item. Its toggle and appearance are on the same page."
                : groupHelp(mSel));
            return;
        }
        drawSectionHeader(menu, x, y, w, pageName(mPage - 1));
        y += ROW_H;
        h -= ROW_H;
        const int hintY = y + h - FOOT_SZ;
        const int listH = h - ROW_H - HELP_H;
        const int count = pageEnd() - pageFirst();
        const int maxRows = listH / ROW_H;
        const int start = listScrollStart(mSel - pageFirst(), count, maxRows);
        int end = start + maxRows;
        if (end > count) end = count;

        int ry = y;
        for (int local = start; local < end; local++) {
            const int row = pageFirst() + local;
            drawValueRow(menu, x, ry, w, rowName(row), rowValue(row),
                         row == mSel, rowFavorite(row) >= 0 && menuFavorite(rowFavorite(row)), false);
            ry += ROW_H;
        }
        drawScrollHints(menu, x, y, w, listH, start, end, count);
        drawHelpLine(menu, x, y, w, h - ROW_H, rowHelp(mSel));
        drawFooterText(menu, SUSAMUNE_GLYPH_A " Open" SUSAMUNE_GLYPH_SLASH
                       "Change   Saved on close", x + 4, hintY);
    }

private:
    enum Row {
        ROW_QFT_HEADER,
        ROW_QFT_VISIBLE,
        ROW_QFT_EDITOR,
        ROW_QFT_LEADING_ZERO,
        ROW_FINISH_BREAKDOWN,
        ROW_FINISH_BREAKDOWN_EDITOR,
        ROW_SUNSHINE_TIMER_VISIBLE,
        ROW_SUNSHINE_TIMER_EDITOR,
        ROW_SUNSHINE_TIMER_CHARACTERS,
        ROW_SUNSHINE_TIMER_SEPARATOR,
        ROW_SUNSHINE_TIMER_STREAK,
        ROW_SUNSHINE_TIMER_LABEL,
        ROW_SUNSHINE_TIMER_LABEL_VISIBLE,
        ROW_INPUT_HEADER,
        ROW_INPUT_FIRST,
        ROW_INPUT_END = ROW_INPUT_FIRST + InputDisplay::MENU_ROW_COUNT,
        ROW_GHOST_INPUTS = ROW_INPUT_END,
        ROW_METADATA_HEADER,
        ROW_METADATA_FIRST,
        ROW_METADATA_ORDER = ROW_METADATA_FIRST + 35,
        ROW_METADATA_PRECISION,
        ROW_METADATA_END,
        ROW_EXTRAS_FIRST = ROW_METADATA_END,
        ROW_HEALTH_EDITOR = ROW_EXTRAS_FIRST + 8,
        ROW_AIR_EDITOR,
        ROW_EXTRAS_END = ROW_EXTRAS_FIRST + CreationExtras::MENU_ROW_COUNT + 2,
        ROW_SYSTEM_VISIBLE = ROW_EXTRAS_END,
        ROW_PB_VISIBLE,
        ROW_SESSION_VISIBLE,
        ROW_FAILURE_VISIBLE,
        ROW_NOTIFICATIONS_END,
        ROW_WALLKICK_VISIBLE = ROW_NOTIFICATIONS_END,
        ROW_WALLKICK_EDITOR,
        ROW_GB_TIMING_VISIBLE,
        ROW_GB_TIMING_EDITOR,
        ROW_JUMP_TIMING_VISIBLE,
        ROW_JUMP_TIMING_EDITOR,
        ROW_BUTTSLIDE_VISIBLE,
        ROW_BUTTSLIDE_EDITOR,
        ROW_ROLLOUT_VISIBLE,
        ROW_ROLLOUT_EDITOR,
        ROW_DUST_VISIBLE,
        ROW_DUST_EDITOR,
        ROW_SAVESTATE_VISIBLE,
        ROW_SAVESTATE_EDITOR,
        ROW_RECENT_IL_VISIBLE,
        ROW_RECENT_IL_EDITOR,
        ROW_SWIM_VISIBLE, ROW_SWIM_EDITOR,
        ROW_STAGE_DELTA_VISIBLE, ROW_STAGE_DELTA_EDITOR,
        ROW_COUNT,
        PAGE_COUNT = 26,
        ORDER_PAGE = 255,
        GROUP_COUNT = 4,
    };

    static const char *groupName(int group) {
        static const char names[] = "Timers\0Inputs / movement\0HUD / messages\0Custom text";
        return PackedText::at(names, group);
    }
    static const char *groupHelp(int group) {
        static const char help[] = "QFT, Sunshine timer and the finish breakdown.\0"
            "Controller inputs, movement values and technique displays.\0"
            "Game HUD colours, savestate messages, results and notifications.\0"
            "Write and style your three custom text displays.";
        return PackedText::at(help, group);
    }
    static int groupCount(int group) { return group == 1 ? 9 : group == 3 ? 3 : 4; }
    static int groupPage(int group, int item) {
        static const u8 first[] = {0, 4, 13, 17};
        static const u8 pages[] = {0, 1, 17, 25, 2, 3, 8, 9, 10, 11, 12, 13, 24, 4, 14, 15, 16, 5, 6, 7};
        return pages[first[group] + item];
    }
    static int pageGroup(int page) {
        if (page == 25) return 0;
        if(page>=18)return 1;
        if (page < 2 || page == 17) return 0;
        if (page == 2 || page == 3 || (page >= 8 && page <= 13)) return 1;
        return page == 4 || (page >= 14 && page <= 16) ? 2 : 3;
    }
    static const char *pageName(int page) {
        static const char names[] = "QFT timer\0Sunshine timer\0Input display\0Movement metadata\0"
            "Health and HUD colours\0Custom text 1\0Custom text 2\0Custom text 3\0"
            "Wallkick display\0GB timing\0Jump display\0Buttslide display\0Rollout display\0"
            "Dust display\0Savestate messages\0Recent ILs\0Menu and notifications\0Finish breakdown\0Movement\0Position / camera\0Ground\0FLUDD\0Other metadata\0Layout / colours\0Swim jump display\0Stageloader delta";
        return PackedText::at(names, page);
    }
    int pageFirst() const {
        if (mPage >= 25) return ROW_SWIM_VISIBLE + (mPage - 25) * 2;
        if(mPage>=19 && mPage<=24) {
            static const u8 first[]={8,14,19,22,24,27};
            return ROW_METADATA_FIRST+first[mPage-19];
        }
        // The pinned layout reserves seven bytes for each page table.
        if (mPage >= 8) {
            if (mPage == 8) return ROW_EXTRAS_FIRST + 17;
            if (mPage <= 16) return ROW_WALLKICK_VISIBLE + (mPage - 9) * 2;
            return mPage == 17 ? ROW_EXTRAS_FIRST + 21 : ROW_FINISH_BREAKDOWN;
        }
        const u8 first[] = {ROW_QFT_VISIBLE, ROW_SUNSHINE_TIMER_VISIBLE, ROW_INPUT_FIRST, ROW_METADATA_FIRST,
            ROW_EXTRAS_FIRST + 1, ROW_EXTRAS_FIRST + 11, ROW_EXTRAS_FIRST + 14};
        return first[mPage - 1];
    }
    int pageEnd() const {
        if (mPage >= 25) return pageFirst() + 2;
        if(mPage==4)return ROW_METADATA_FIRST+8;
        if(mPage>=19 && mPage<=24) {
            static const u8 counts[]={6,5,3,2,3,10};
            return pageFirst()+counts[mPage-19];
        }
        if (mPage >= 8) {
            if (mPage == 8) return ROW_EXTRAS_FIRST + 20;
            if (mPage <= 16) return pageFirst() + 2;
            return mPage == 17 ? ROW_NOTIFICATIONS_END : ROW_SUNSHINE_TIMER_VISIBLE;
        }
        const u8 end[] = {ROW_FINISH_BREAKDOWN, ROW_INPUT_HEADER, ROW_METADATA_HEADER, ROW_METADATA_END,
            ROW_EXTRAS_FIRST + 10, ROW_EXTRAS_FIRST + 14, ROW_EXTRAS_FIRST + 17};
        return end[mPage - 1];
    }
    void moveSelection(int dir) {
        mSel = pageFirst() + wrap(mSel - pageFirst() + dir, pageEnd() - pageFirst());
    }

    void activate(int dir) {
        if (mSel == ROW_METADATA_ORDER) {
            mPage = ORDER_PAGE;
            mSel = 0;
            mInput.begin(JUTGamePad::B);
            return;
        }
        if(mPage==4 && mSel>=ROW_METADATA_FIRST+2 && mSel<ROW_METADATA_FIRST+8) {
            mPage=19+mSel-ROW_METADATA_FIRST-2;mSel=pageFirst();return;
        }
        const int setting = rowSetting(mSel);
        if (setting >= 0) { gSettings.cycle((SettingId)setting, dir); return; }
        if (mSel == ROW_FINISH_BREAKDOWN_EDITOR) {
            FinishBreakdown::beginEditor();
        } else if (mSel == ROW_QFT_EDITOR) {
            gQftDisplay.beginEditor();
        } else if (mSel == ROW_QFT_LEADING_ZERO) {
            gQftDisplay.toggleLeadingZero();
        } else if (mSel == ROW_SUNSHINE_TIMER_EDITOR) {
            gCreationExtras.beginNativeTimerEditor();
        } else if (mSel == ROW_SUNSHINE_TIMER_CHARACTERS) {
            gCreationExtras.beginTimerCharacterEditor();
        } else if (mSel == ROW_SUNSHINE_TIMER_STREAK) {
            gCreationExtras.beginColorEditor(SUSAMUNE_CREATION_TIMER_BG, 1,
                                             "Sunshine timer streak");
        } else if (mSel == ROW_SUNSHINE_TIMER_LABEL) {
            gCreationExtras.beginColorEditor(
                SUSAMUNE_CREATION_TIMER_LABEL, 1,
                "TIME" SUSAMUNE_GLYPH_SLASH "TEMPO label colour");
        } else if (mSel == ROW_SUNSHINE_TIMER_LABEL_VISIBLE) {
            gCreationExtras.toggleTimerLabel();
        } else if (mSel >= ROW_INPUT_FIRST && mSel < ROW_INPUT_END) {
            gInputDisplay.adjustMenuRow(inputRow(mSel), dir);
        } else if (mSel >= ROW_METADATA_FIRST && mSel < ROW_METADATA_END) {
            gMetadataDisplay.adjustMenuRow(metadataRow(mSel), dir);
        } else if (mSel == ROW_GHOST_INPUTS) {
            gSettings.cycle(SETTING_GHOST_INPUTS, dir);
        } else if (mSel == ROW_HEALTH_EDITOR || mSel == ROW_AIR_EDITOR) {
            gCreationExtras.beginHealthEditor(mSel == ROW_AIR_EDITOR);
        } else if (mSel == ROW_WALLKICK_EDITOR) {
            gCreationExtras.beginWallkickEditor();
        } else if (mSel >= ROW_GB_TIMING_EDITOR && mSel <= ROW_BUTTSLIDE_EDITOR) {
            gCreationExtras.beginPracticeDisplayEditor((mSel - ROW_GB_TIMING_EDITOR) / 2);
        } else if (mSel == ROW_SWIM_EDITOR || mSel == ROW_STAGE_DELTA_EDITOR) {
            gCreationExtras.beginPracticeDisplayEditor(SUSAMUNE_PRACTICE_DISPLAY_COUNT +
                (mSel == ROW_STAGE_DELTA_EDITOR ? 1 : 0));
        } else if (mSel == ROW_ROLLOUT_EDITOR) {
            gCreationExtras.beginRolloutEditor();
        } else if (mSel == ROW_DUST_EDITOR) {
            gCreationExtras.beginDustEditor();
        } else if (mSel == ROW_SAVESTATE_EDITOR) {
            gCreationExtras.beginSavestateFeedbackEditor();
        } else if (mSel == ROW_RECENT_IL_EDITOR) {
            gCreationExtras.beginRecentIlEditor();
        } else if (mSel >= ROW_EXTRAS_FIRST && mSel < ROW_EXTRAS_END) {
            gCreationExtras.adjustMenuRow(extraRow(mSel), dir);
        }
    }

    const char *rowName(int row) const {
        if(row>=ROW_METADATA_FIRST+2 && row<ROW_METADATA_FIRST+8)return pageName(18+row-ROW_METADATA_FIRST-2);
        const int setting = rowSetting(row);
        if (setting >= 0) return Settings::name((SettingId)setting);
        if (row == ROW_FINISH_BREAKDOWN_EDITOR) return "Finish breakdown editor";
        if (row == ROW_QFT_EDITOR) return "Edit appearance";
        if (row == ROW_SUNSHINE_TIMER_EDITOR) return "Edit appearance";
        if (row == ROW_HEALTH_EDITOR) return "Health counter colour";
        if (row == ROW_AIR_EDITOR) return "Underwater air colour";
        if (row == ROW_GHOST_INPUTS) return Settings::name(SETTING_GHOST_INPUTS);
        if (row == ROW_WALLKICK_EDITOR) return "Wallkick display";
        if (row >= ROW_GB_TIMING_EDITOR && row <= ROW_BUTTSLIDE_EDITOR)
            return practiceDisplayName((row - ROW_GB_TIMING_EDITOR) / 2);
        if (row == ROW_SWIM_EDITOR || row == ROW_STAGE_DELTA_EDITOR) return "Edit appearance";
        if (row == ROW_ROLLOUT_EDITOR) return "Rollout display";
        if (row == ROW_DUST_EDITOR) return "Dust display";
        if (row == ROW_SAVESTATE_EDITOR) return "Savestate feedback";
        if (row == ROW_RECENT_IL_EDITOR) return "Recent IL results";
        if (row == ROW_QFT_LEADING_ZERO) return "QFT leading zero";
        if (row == ROW_SUNSHINE_TIMER_CHARACTERS)
            return "Sunshine timer characters";
        if (row == ROW_SUNSHINE_TIMER_STREAK)
            return "Sunshine timer streak";
        if (row == ROW_SUNSHINE_TIMER_LABEL)
            return "TIME" SUSAMUNE_GLYPH_SLASH "TEMPO label colour";
        if (row == ROW_SUNSHINE_TIMER_LABEL_VISIBLE)
            return "Show TIME" SUSAMUNE_GLYPH_SLASH "TEMPO label";
        if (row >= ROW_INPUT_FIRST && row < ROW_INPUT_END)
            return InputDisplay::menuRowName(inputRow(row));
        if (row >= ROW_METADATA_FIRST && row < ROW_METADATA_END)
            return gMetadataDisplay.menuRowName(metadataRow(row));
        return gCreationExtras.menuRowName(extraRow(row));
    }

    const char *rowValue(int row) const {
        if(row>=ROW_METADATA_FIRST+2 && row<ROW_METADATA_FIRST+8)return "Open";
        const int setting = rowSetting(row);
        if (setting >= 0) return gSettings.valueLabel((SettingId)setting);
        if (row == ROW_FINISH_BREAKDOWN_EDITOR || row == ROW_QFT_EDITOR || row == ROW_SUNSHINE_TIMER_EDITOR ||
            row == ROW_HEALTH_EDITOR || row == ROW_AIR_EDITOR ||
            row >= ROW_WALLKICK_EDITOR) return "Edit";
        if (row == ROW_GHOST_INPUTS) return gSettings.valueLabel(SETTING_GHOST_INPUTS);
        if (row == ROW_QFT_LEADING_ZERO)
            return gQftDisplay.leadingZero() ? "On" : "Off";
        if (row >= ROW_SUNSHINE_TIMER_CHARACTERS &&
            row <= ROW_SUNSHINE_TIMER_LABEL)
            return "Edit";
        if (row == ROW_SUNSHINE_TIMER_LABEL_VISIBLE)
            return gCreationExtras.timerLabelVisible() ? "On" : "Off";
        if (row >= ROW_INPUT_FIRST && row < ROW_INPUT_END)
            return gInputDisplay.menuRowValue(inputRow(row));
        if (row >= ROW_METADATA_FIRST && row < ROW_METADATA_END)
            return gMetadataDisplay.menuRowValue(metadataRow(row));
        return gCreationExtras.menuRowValue(extraRow(row));
    }

    const char *rowHelp(int row) const {
        if(row>=ROW_METADATA_FIRST+2 && row<ROW_METADATA_FIRST+8)return "Choose the values to show, or adjust the shared layout.";
        if (row == ROW_SUNSHINE_TIMER_SEPARATOR)
            return "Colon or dot before fractions. Minutes stay colon; native race timers keep their format.";
        if (row == ROW_STAGE_DELTA_VISIBLE) return "Compare cumulative shine times with the playlist PB.";
        if (row == ROW_METADATA_PRECISION)
            return "Choose decimal places for numeric metadata. Default uses each field's original precision.";
        if (rowSetting(row) >= 0) return "Change visibility here; edit this display on the same page. X adds it to Shined.";
        if (row == ROW_FINISH_BREAKDOWN_EDITOR) return "Choose rows, duration, position, size and colours.";
        if (row == ROW_QFT_EDITOR)
            return "Moves, resizes and recolours the compact QFT display.";
        if (row == ROW_SUNSHINE_TIMER_EDITOR)
            return "Full position, size, opacity and colour controls for the native timer.";
        if (row == ROW_HEALTH_EDITOR || row == ROW_AIR_EDITOR)
            return "Recolours this meter independently; reset restores its retail colours.";
        if (row == ROW_GHOST_INPUTS)
            return "Show recorded controller inputs while watching.";
        if (row >= ROW_WALLKICK_EDITOR)
            return "Moves, resizes and recolours this practice overlay.";
        if (row == ROW_QFT_LEADING_ZERO)
            return "Shows a leading zero before single-digit QFT values.";
        if (row == ROW_SUNSHINE_TIMER_CHARACTERS)
            return "Sets colours for the timer digits and separators.";
        if (row == ROW_SUNSHINE_TIMER_STREAK)
            return "Changes the colour streak behind the Sunshine timer.";
        if (row == ROW_SUNSHINE_TIMER_LABEL)
            return "Changes the TIME or TEMPO label colour.";
        if (row == ROW_SUNSHINE_TIMER_LABEL_VISIBLE)
            return "Shows or hides the TIME or TEMPO label.";
        if (row >= ROW_INPUT_FIRST && row < ROW_INPUT_END) {
            switch (inputRow(row)) {
            case 0: return "Shows the controller overlay when Moonshine starts.";
            case 1: return "Adds stick-only or full numeric input values.";
            case 2: return "Chooses raw controller data or Mario-processed input.";
            case 3: return "Places numeric values above, below or inside the pad.";
            case 4: return "Moves, resizes and recolours the controller overlay.";
            default: return "Restores the controller overlay's default layout.";
            }
        }
        if (row >= ROW_METADATA_FIRST && row < ROW_METADATA_END) {
            const int local = metadataRow(row);
            if(local==21)return "Direction of horizontal velocity, in degrees. Stationary shows --.";
            if(local==22)return "Change in horizontal speed over one normal game frame. Holds and loads reset it.";
            if(local==23)return "Vertical distance to the floor directly below Mario, in game units.";
            if(local==24)return "Mario's action name, or its exact ID for an unlisted action.";
            if(local==25)return "Floor tilt in degrees: flat ground is zero.";
            if(local==26)return "Floor category and exact collision type ID.";
            if(local==27)return "Water remaining as a percentage of the nozzle's full tank.";
            if(local==28)return "Hover budget remaining in quarter-frames (QF), from the nozzle itself.";
            if (local == 0) return "Shows the metadata overlay when Moonshine starts.";
            if (local == 1) return "Chooses short, long or custom field labels.";
            if (local >= 2 && local < 2 + 11)
                return "Shows or hides this value in the metadata overlay.";
            if (local == 2 + 11)
                return "Stacks metadata vertically or arranges fields across rows.";
            if (local == 3 + 11)
                return "Moves, resizes and recolours the metadata overlay.";
            if (local == 5 + 11)
                return "Space between horizontal fields.";
            if (local == 6 + 11)
                return "C-stick left/right adjusts the space between metadata rows.";
            if (local == 7 + 11)
                return "C-stick left/right sets fields per row; Auto wraps at the screen edge.";
            if (local == 8 + 11)
                return "Compact follows the value width; Stable keeps space after it for larger values.";
            if (local == 9 + 11)
                return "Space between each label and its value.";
            return "Restores the metadata overlay's default layout.";
        }
        const int local = extraRow(row);
        if (local >= 1 && local <= 7)
            return "Changes this part of the retail HUD's colour theme.";
        if (local == 9 || local == 12 || local == 15)
            return "Edits the custom word shown on the game HUD.";
        if (local == 10 || local == 13 || local == 16)
            return "Moves, resizes and recolours this custom HUD word.";
        if (local == 11 || local == 14 || local == 17)
            return "Shows or hides this custom HUD word.";
        if (local == 19) return "Changes the mod menu's panel colour.";
        if (local == 20) return "Moves and styles the achievement popup.";
        if (local == 21) return "Moves and styles Moonshine status messages.";
        if (local == 22) return "Moves and styles the IL PB popup.";
        if (local == 23) return "Moves and styles the Stage Loader counter.";
        return "Changes this HUD element's layout or appearance.";
    }

    static int rowSetting(int row) {
        switch (row) {
        case ROW_QFT_VISIBLE: return SETTING_TIMER_QFT_VISIBILITY;
        case ROW_FINISH_BREAKDOWN: return SETTING_FINISH_BREAKDOWN;
        case ROW_SUNSHINE_TIMER_VISIBLE: return SETTING_TIMER_SUNSHINE_VISIBILITY;
        case ROW_SUNSHINE_TIMER_SEPARATOR: return SETTING_NATIVE_TIMER_DECIMAL_SEPARATOR;
        case ROW_GHOST_INPUTS: return SETTING_GHOST_INPUTS;
        case ROW_WALLKICK_VISIBLE: return SETTING_WALLKICK_DISPLAY;
        case ROW_GB_TIMING_VISIBLE: return SETTING_GB_SKIP_DISPLAY;
        case ROW_JUMP_TIMING_VISIBLE: return SETTING_JUMP_DISPLAY;
        case ROW_BUTTSLIDE_VISIBLE: return SETTING_BUTTSLIDE_DISPLAY;
        case ROW_ROLLOUT_VISIBLE: return SETTING_ROLLOUT_DISPLAY;
        case ROW_DUST_VISIBLE: return SETTING_DUST_DISPLAY;
        case ROW_SWIM_VISIBLE: return SETTING_SWIM_DISPLAY;
        case ROW_STAGE_DELTA_VISIBLE: return SETTING_STAGE_DELTA;
        case ROW_SAVESTATE_VISIBLE: return SETTING_SAVESTATE_FEEDBACK;
        case ROW_RECENT_IL_VISIBLE: return SETTING_ILING_RECENT;
        case ROW_SYSTEM_VISIBLE: return SETTING_SYSTEM_MESSAGES;
        case ROW_PB_VISIBLE: return SETTING_ILING_POPUP;
        case ROW_SESSION_VISIBLE: return SETTING_STAGE_SESSION_DISPLAY;
        case ROW_FAILURE_VISIBLE: return SETTING_STREAK_FAILURE_BANNER;
        default: return -1;
        }
    }
    static int rowFavorite(int row) {
        const int setting = rowSetting(row);
        if (setting >= 0) return Settings::favoriteable((SettingId)setting) ? setting : -1;
        int item = -1;
        if (row == ROW_QFT_LEADING_ZERO) item = DisplayFavorites::QFT_LEADING_ZERO;
        else if (row == ROW_SUNSHINE_TIMER_LABEL_VISIBLE) item = DisplayFavorites::TIMER_LABEL;
        else if (row >= ROW_INPUT_FIRST && row < ROW_INPUT_END) {
            const int local = inputRow(row);
            if (local < 4) item = DisplayFavorites::INPUT_VISIBLE + local;
        } else if (row >= ROW_METADATA_FIRST && row < ROW_METADATA_END) {
            const int local = metadataRow(row);
            if (local < 14) item = DisplayFavorites::METADATA_VISIBLE + local;
            else if (local >= 16 && local < 20) item = DisplayFavorites::METADATA_FIELD_GAP + local - 16;
            else if (local == 20) item = DisplayFavorites::METADATA_VALUE_GAP;
        } else if (row >= ROW_EXTRAS_FIRST && row < ROW_EXTRAS_END) {
            const int local = extraRow(row);
            if (local >= 11 && local <= 17 && (local - 11) % 3 == 0)
                item = DisplayFavorites::WORD_1 + (local - 11) / 3;
        }
        return item < 0 ? -1 : kDisplayFavoriteFirst + item;
    }

    static int inputRow(int row) {
        const int local = row - ROW_INPUT_FIRST;
        if (local == 0) return 0;
        if (local == 1) return 4;
        if (local >= 2 && local <= 4) return local - 1;
        return 5;
    }

    static int metadataRow(int row) {
        const int local = row - ROW_METADATA_FIRST;
        static const u8 order[] = {
            0,14,255,255,255,255,255,255,
            6,7,21,22,24,12,
            2,3,4,5,9,
            23,25,26,
            27,28,
            8,10,11,
            13,20,16,19,17,18,1,15,29,30
        };
        return order[local];
    }

    static int extraRow(int row) {
        return row - ROW_EXTRAS_FIRST - (row >= ROW_AIR_EDITOR ? 2 : 0);
    }

    u8 mSel;
    u8 mPage;
    RawPromptInput mInput;
};

// ---------------------------------------------------------------------
#pragma clang section text=".foxtrot.text" rodata=".foxtrot.rodata" data=".foxtrot.data" bss=".foxtrot.bss"
// Binds tab
//
// One row per BindId. A on a row arms gBinds' recorder, which watches the
// raw pad and commits a combo when a held button comes back up (or when
// four are down). All of the recorder's logic is in binds.cpp; this tab
// only starts it, reports it, and takes the pad away from the rest of the
// menu while it runs -- otherwise pressing L to record would switch tabs
// and Y+Start would close the menu.
// ---------------------------------------------------------------------
namespace {

struct BindPage { const char *name; u8 first, count; };
#pragma clang section rodata=""
// Outside .foxtrot.rodata: that pinned input cannot grow.
const char kSearchBindHelp[] = "Opens search on the top Settings, ILs and System pages.";
constexpr u8 kBindPageIds[] = {
    BIND_MENU_TOGGLE, BIND_MENU_SEARCH, BIND_TOGGLE_INPUT_DISPLAY,
    BIND_SAVESTATE_SAVE, BIND_SAVESTATE_LOAD,
    BIND_SAVESTATE_SAVE_2, BIND_SAVESTATE_LOAD_2,
    BIND_SAVESTATE_SAVE_3, BIND_SAVESTATE_LOAD_3,
    BIND_SAVESTATE_CYCLE_SAVE, BIND_SAVESTATE_CYCLE_LOAD, BIND_SAVESTATE_CYCLE,
    BIND_WARP_WHEEL, BIND_FULL_RESTART, BIND_INSTANT_RESTART, BIND_WARP_LAST,
    BIND_PRACTICE_PAUSE, BIND_PRACTICE_STEP, BIND_FREE_CAMERA,
    BIND_SLOWDOWN_TOGGLE, BIND_FAST_FORWARD_4X, BIND_FAST_FORWARD_8X,
    BIND_POSITION_SAVE, BIND_POSITION_LOAD,
    BIND_TAS_BEGINNING, BIND_TAS_SAVE_CHECKPOINT1, BIND_TAS_LOAD_CHECKPOINT1,
    BIND_TAS_SAVE_CHECKPOINT2, BIND_TAS_LOAD_CHECKPOINT2, BIND_TAS_CONTINUE,
    BIND_TAS_REPLAY, BIND_PRACTICE_RECORD, BIND_PRACTICE_REPLAY, BIND_PRACTICE_STOP,
    BIND_REGRAB_OBJECT, BIND_SPAWN_YOSHI_GREEN, BIND_SPAWN_YOSHI_ORANGE,
    BIND_SPAWN_YOSHI_PURPLE, BIND_SPAWN_YOSHI_PINK,
    BIND_ATTEMPT_SHOW, BIND_ATTEMPT_ADD, BIND_ATTEMPT_DEC,
    BIND_ATTEMPT_INC, BIND_SUCCESS_DEC, BIND_SUCCESS_INC,
    BIND_FEATURE_FAST_TEXT,
    BIND_FEATURE_FLUDD_SECRETS,
    BIND_FEATURE_AREA_LOCK,
    BIND_FEATURE_INFINITE_JUICE,
    BIND_FEATURE_NOZZLE_LOCK,
    BIND_FEATURE_STAGE_INTRO,
    BIND_FEATURE_SHINE_ANIMATION,
    BIND_FEATURE_FRUIT_TIMEOUT,
    BIND_FEATURE_MUTE_BGM,
    BIND_FEATURE_SHADOW_HP,
    BIND_FEATURE_UNLOCK_YOSHI,
    BIND_FEATURE_UNLOCK_NOZZLES,
};
constexpr BindPage kBindPages[] = {
    {"Menu and displays", 0, 3},
    {"Savestates", 3, 9},
    {"Warps and restarts", 12, 4},
    {"Practice tools", 16, 8},
    {"TAS projects", 24, 10},
    {"Objects and Yoshi", 34, 5},
    {"Attempt counter", 39, 6},
    {"Feature toggles", 45, 12},
};
#pragma clang section rodata=".foxtrot.rodata"
constexpr bool bindPagesValid() {
    unsigned next = 0;
    for (const BindPage &page : kBindPages) {
        if (page.first != next || !page.count) return false;
        next += page.count;
    }
    if (next != sizeof(kBindPageIds) || next != BIND_COUNT - 2) return false;
    for (unsigned i = 0; i < next; ++i) {
        if (kBindPageIds[i] >= BIND_COUNT || kBindPageIds[i] == BIND_PRACTICE_SPIN_CW ||
            kBindPageIds[i] == BIND_PRACTICE_SPIN_CCW) return false;
        for (unsigned j = 0; j < i; ++j)
            if (kBindPageIds[i] == kBindPageIds[j]) return false;
    }
    return true;
}
static_assert(bindPagesValid(), "every visible bind needs exactly one submenu");

}  // namespace

class SavestatesTab : public MenuTab {
    friend class Menu;
public:
    SavestatesTab() : mSel(0), mSDsel(0), mSD(false), mConfirmClear(false),
        mConfirmLoad(false), mConfirmDelete(false), mNameMode(NAME_NONE),
        mNameLength(0), mNamePage(0), mNameCursor(0), mNameUpper(false), mMetadataPending(false),
        mClearSlot(0), mClearGeneration(0), mArchiveId(0),
        mArchiveCrc(0), mArchiveSize(0) { mArchiveName[0] = 0; focus(); }
    const char *title() const override { return "Savestates"; }
    const char *summary() const override { return STORAGE_TEXT("Choose a memory state, or save and browse SD states.", "Choose a memory state, or save and browse files."); }
    void focus() override { mInput.begin(SUSAMUNE_BIND_BUTTON_MASK); }
    bool grabsInput() const override { return mSD || mConfirmClear || gCreationExtras.editing(); }
    bool fullScreen() const override { return grabsInput(); }
    bool suppressesBinds() const override {
        return grabsInput() || (JUTGamePad::mPadStatus[0].mButton &
            (JUTGamePad::A | JUTGamePad::X)) != 0;
    }
    bool favoriteHint() const override { return !mSD && (mSel == ROW_RNG || mSel == ROW_FEEDBACK || mSel == ROW_ERRORS); }
    void update(Menu *menu, TMarioGamePad *pad) override {
        if (gCreationExtras.editing()) {
            gCreationExtras.updateEditor(pad);
            if (!gCreationExtras.editing()) focus();
            return;
        }
        const u16 pressed = mInput.update();
        if (mSD) { updateSD(menu, pad, pressed); return; }
        if (mConfirmClear) {
            if (pressed & JUTGamePad::B) {
                mConfirmClear = false;
                focus();
            } else if (pressed & JUTGamePad::A) {
                const bool cleared = gSavestateMgr &&
                    gSavestateMgr->clearSlot(mClearSlot, mClearGeneration);
                menu->toast(cleared ? "State cleared" : "State changed or busy; try again");
                mConfirmClear = false;
                focus();
            }
            return;
        }
        const u32 nav = menu->navigationInput(pad);
        if (nav & TMarioGamePad::CSTICK_UP) mSel = (u8)wrap(mSel - 1, ROW_COUNT);
        else if (nav & TMarioGamePad::CSTICK_DOWN) mSel = (u8)wrap(mSel + 1, ROW_COUNT);
        if ((mSel == ROW_SAVE || mSel == ROW_LOAD) &&
            (nav & (TMarioGamePad::CSTICK_LEFT | TMarioGamePad::CSTICK_RIGHT))) {
            changeState(menu, (nav & TMarioGamePad::CSTICK_LEFT) ? -1 : 1, mSel == ROW_LOAD);
            return;
        }
        if ((pressed & JUTGamePad::X) && favoriteHint()) {
            const SettingId setting = mSel == ROW_RNG ? SETTING_SAVE_RNG_STATE : mSel == ROW_ERRORS ? SETTING_SAVESTATE_ERRORS : SETTING_SAVESTATE_FEEDBACK;
            gSettings.toggleFavorite(setting);
            menu->toast(gSettings.favorite(setting) ? "Added to Shined" : "Removed from Shined");
            return;
        }
        if (!(pressed & JUTGamePad::A)) return;
#if SUSAMUNE_SAVE_PROBE
        if (mSel==ROW_PROBE) {
            if (!StateSaveProbe::select(static_cast<StateSaveProbe::Mode>((StateSaveProbe::mode()+1)%3)))
                menu->toast("Stop trace/replay and wait for state I/O");
            return;
        }
#endif
        if (mSel == ROW_SAVE || mSel == ROW_LOAD) {
            changeState(menu, 1, mSel == ROW_LOAD);
        } else if (mSel == ROW_CLEAR) {
            if (!gSavestateMgr) { menu->toast("Savestates unavailable"); return; }
            mClearSlot = gSavestateMgr->saveSlot();
            const SavestateManager::SlotInfo info = gSavestateMgr->slotInfo(mClearSlot);
            if (!info.valid) { menu->toast("This state is empty"); return; }
            mClearGeneration = info.generation;
            mConfirmClear = true;
            mInput.begin(JUTGamePad::A | JUTGamePad::B);
        } else if (mSel == ROW_EDITOR) {
            gCreationExtras.beginSavestateFeedbackEditor();
        } else if (mSel == ROW_SD) {
            mSD = true;
            mSDsel = 0;
            focus();
            if (gSavestateMgr && gSavestateMgr->sdAvailable() &&
                !gSavestateMgr->sdCatalogReady() && !SavestateManager::diskBusy())
                gSavestateMgr->refreshSD();
        } else {
            gSettings.cycle(mSel == ROW_RNG ? SETTING_SAVE_RNG_STATE : mSel == ROW_ERRORS ? SETTING_SAVESTATE_ERRORS : SETTING_SAVESTATE_FEEDBACK, 1);
        }
    }
    void draw(Menu *menu, int x, int y, int w, int h) override {
        if (gCreationExtras.editing()) { gCreationExtras.drawEditor(menu); return; }
        if (mSD) { drawSD(menu); return; }
        if (mConfirmClear) {
            char question[48];
            snprintf(question, sizeof(question), "Clear state %lu?", mClearSlot + 1);
            menu->fillMenuBox(88, 176, 464, 128, Color(8, 11, 20, 245));
            menu->drawMenuText(question, 320 - Menu::textWidth(question, 16) / 2, 198, 16, 16, cRowSel());
            const char *detail = "Other states stay saved.";
            drawSmallRowText(menu, detail, 320 - Menu::textWidth(detail, 12) / 2, 230);
            const char *buttons = SUSAMUNE_GLYPH_A " Clear    " SUSAMUNE_GLYPH_B " Cancel";
            drawSmallFooterText(menu, buttons, 320 - Menu::textWidth(buttons, 12) / 2, 272);
            return;
        }
        char save[24], load[32];
        formatSources(save, sizeof(save), load, sizeof(load));
        const char *labels[] = {"Save to", "Load from", "Clear save slot", "Save RNG state", "Savestate feedback", "Error messages", "Feedback display", STORAGE_TEXT("SD states", "Files")};
        const char *values[] = {save, load, "Clear", gSettings.valueLabel(SETTING_SAVE_RNG_STATE),
            gSettings.valueLabel(SETTING_SAVESTATE_FEEDBACK), gSettings.valueLabel(SETTING_SAVESTATE_ERRORS), "Edit", "Open"};
        const int listH = h - HELP_H - ROW_H;
        const int start = listScrollStart(mSel, ROW_COUNT, listH / ROW_H);
        const int end = clampi(start + listH / ROW_H, 0, ROW_COUNT);
        for (int row = start; row < end; ++row) {
            const bool starred = (row == ROW_RNG || row == ROW_FEEDBACK || row == ROW_ERRORS) &&
                gSettings.favorite(row == ROW_RNG ? SETTING_SAVE_RNG_STATE : row == ROW_ERRORS ? SETTING_SAVESTATE_ERRORS : SETTING_SAVESTATE_FEEDBACK);
#if SUSAMUNE_SAVE_PROBE
            if(row==ROW_PROBE){drawValueRow(menu,x,y+(row-start)*ROW_H,w,"Save timing probe",StateSaveProbe::label(),row==mSel,false,false);continue;}
#endif
            drawValueRow(menu, x, y + (row - start) * ROW_H, w,
                labels[row],
                values[row], row == mSel, starred, false);
        }
        drawScrollHints(menu, x, y, w, listH, start, end, ROW_COUNT);
        const int statusY = y + listH + 4;
        for (u32 slot = 0; slot < SavestateManager::kSlotCount; ++slot) {
            const SavestateManager::SlotInfo info = gSavestateMgr ? gSavestateMgr->slotInfo(slot) : SavestateManager::SlotInfo{};
            char status[48];
            snprintf(status, sizeof(status), "State %lu: %s", slot + 1, info.valid ? "Saved" : "Empty");
            menu->drawMenuText(status, x + 4 + slot * (w / SavestateManager::kSlotCount), statusY, FOOT_SZ, FOOT_SZ,
                gSavestateMgr && gSavestateMgr->saveSlot() == slot ? cAccent() : cRow());
        }
        const char *help = mSel == ROW_SAVE ? "Save writes to this slot. Load keeps its own selection."
            : mSel == ROW_LOAD ? STORAGE_TEXT("Choose a memory slot with A or C-stick; choose SD files on the SD page.", "A or C-stick: choose a memory slot. Files: browse saved states.")
            : mSel == ROW_CLEAR ? "Remove the memory state in the Save to slot, after confirmation."
            : mSel == ROW_RNG ? "Keep the game RNG with each state."
            : mSel == ROW_FEEDBACK ? "Show a message when saving or loading a state."
            : mSel == ROW_ERRORS ? "Show errors when a state cannot be saved or loaded."
            : mSel == ROW_SD ? STORAGE_TEXT("Save states to SD and bring them back after restarting.", "Save states to files and reopen them after restarting.")
            : "Change the savestate message's position and appearance.";
#if SUSAMUNE_SAVE_PROBE
        char probeText[128];
        if(mSel==ROW_PROBE){StateSaveProbe::summary(probeText,sizeof(probeText));help=probeText;}
#endif
        drawHelpLine(menu, x, y, w, h, help);
    }
private:
    enum { ROW_SAVE, ROW_LOAD, ROW_CLEAR, ROW_RNG, ROW_FEEDBACK, ROW_ERRORS, ROW_EDITOR, ROW_SD,
#if SUSAMUNE_SAVE_PROBE
        ROW_PROBE,
#endif
        ROW_COUNT };
    enum { SD_SAVE_SLOT, SD_LOAD_SLOT, SD_SAVE, SD_REFRESH, SD_NEXT, SD_FILES };
    enum { NAME_NONE, NAME_SAVE, NAME_RENAME };
    void formatSources(char *save, u32 saveSize, char *load, u32 loadSize) const {
        if (!gSavestateMgr) { strcpy(save, "Unavailable"); strcpy(load, "Unavailable"); return; }
        snprintf(save, saveSize, "State %lu", gSavestateMgr->saveSlot() + 1);
        if (gSavestateMgr->loadSourceIsSD())
            snprintf(load, loadSize, STORAGE_TEXT("SD: %.23s", "File: %.21s"), gSavestateMgr->selectedSDName());
        else snprintf(load, loadSize, "State %lu", gSavestateMgr->loadSlot() + 1);
    }
    static const char *rowName(int row, bool sd = false) {
        static const char *const main[] MENU_OWNED_RODATA("savestates_rows") = {"Save to", "Load from", "Clear save slot", "Save RNG state", "Savestate feedback", "Error messages", "Feedback display", STORAGE_TEXT("SD states", "Files")};
        static const char disk[] MENU_OWNED_RODATA("savestates_sd_rows") = STORAGE_TEXT("Save to\0Load from\0Save memory state to SD\0Refresh / first page\0Next page", "Save to\0Load from\0Save memory state to file\0Refresh / first page\0Next page");
#if SUSAMUNE_SAVE_PROBE
        if(!sd && row==ROW_PROBE)return "Save timing probe";
#endif
        return sd ? PackedText::at(disk, row) : main[row];
    }
    u32 sdCount() const {
        if (!gSavestateMgr || !gSavestateMgr->sdCatalogReady()) return 0;
        const u32 count = gSavestateMgr->sdCatalog().count;
        return count < SUSAMUNE_STATE_CATALOG_COUNT ? count : SUSAMUNE_STATE_CATALOG_COUNT;
    }
    void updateSD(Menu *menu, TMarioGamePad *pad, u16 pressed) {
        if (SavestateManager::diskBusy()) {
            if (mMetadataPending) return;
            if ((pressed & (JUTGamePad::A | JUTGamePad::B)) && gSavestateMgr) {
                if (!gSavestateMgr->cancelSD()) menu->toast(STORAGE_TEXT("Finishing the SD transfer; please wait", "Finishing the file transfer; please wait"));
                focus();
            }
            return;
        }
        mMetadataPending = false;
        if (mNameMode != NAME_NONE) { updateNameEditor(menu, pad, pressed); return; }
        if (mConfirmLoad || mConfirmDelete) {
            if (pressed & JUTGamePad::B) { mConfirmLoad = mConfirmDelete = false; focus(); }
            else if (pressed & JUTGamePad::A) {
                if (mConfirmDelete) {
                    mMetadataPending = gSavestateMgr && gSavestateMgr->deleteSD(mArchiveId, mArchiveCrc);
                    if (!mMetadataPending)
                        menu->toast(gSavestateMgr ? gSavestateMgr->sdStatus() : "Savestates unavailable");
                } else if (!sameSaveSlot()) menu->toast("Save slot changed; choose the file again");
                else if (!gSavestateMgr->loadFromSD(mArchiveId, mArchiveCrc, mArchiveSize))
                    menu->toast(gSavestateMgr->sdStatus());
                mConfirmLoad = mConfirmDelete = false;
                focus();
            }
            return;
        }
        if (pressed & JUTGamePad::B) { mSD = false; focus(); return; }
        const u32 count = sdCount();
        if (mSDsel >= SD_FILES + count) mSDsel = SD_FILES + count - 1;
        const u32 nav = menu->navigationInput(pad);
        if (nav & TMarioGamePad::CSTICK_UP) mSDsel = (u8)wrap(mSDsel - 1, SD_FILES + count);
        else if (nav & TMarioGamePad::CSTICK_DOWN) mSDsel = (u8)wrap(mSDsel + 1, SD_FILES + count);
        if ((mSDsel == SD_SAVE_SLOT || mSDsel == SD_LOAD_SLOT) &&
            (nav & (TMarioGamePad::CSTICK_LEFT | TMarioGamePad::CSTICK_RIGHT))) {
            changeState(menu, (nav & TMarioGamePad::CSTICK_LEFT) ? -1 : 1, mSDsel == SD_LOAD_SLOT);
            return;
        }
        const u16 action = pressed & (JUTGamePad::A | JUTGamePad::Y | JUTGamePad::X | JUTGamePad::START);
        if (!action || (action & (action - 1))) return;
        if (mSDsel < SD_FILES && action != JUTGamePad::A) return;
        if (mSDsel == SD_SAVE_SLOT || mSDsel == SD_LOAD_SLOT) {
            changeState(menu, 1, mSDsel == SD_LOAD_SLOT); return;
        }
        if (!gSavestateMgr || !gSavestateMgr->sdAvailable()) {
            menu->toast(STORAGE_TEXT("SD states need Moonshine Launcher", "Set Slot B to GCI Folder in Dolphin")); return;
        }
        if (mSDsel == SD_SAVE) {
            mClearSlot = gSavestateMgr->saveSlot();
            const SavestateManager::SlotInfo info = gSavestateMgr->slotInfo(mClearSlot);
            if (!info.valid) {
                menu->toast("Save a memory state first"); return;
            }
            mClearGeneration = info.generation;
            snprintf(mArchiveName, sizeof(mArchiveName), "State %lu - area %u episode %u",
                mClearSlot + 1, info.area, info.episode);
            beginNameEditor(NAME_SAVE);
        } else if (mSDsel == SD_REFRESH || mSDsel == SD_NEXT) {
            const bool next = mSDsel == SD_NEXT;
            if (next && (!gSavestateMgr->sdCatalogReady() || !gSavestateMgr->sdCatalog().more)) {
                menu->toast(STORAGE_TEXT("No more SD states", "No more saved states")); return;
            }
            const u32 after = next ? gSavestateMgr->sdCatalog().nextId : 0;
            if (!gSavestateMgr->refreshSD(after)) menu->toast(gSavestateMgr->sdStatus());
        } else {
            const SusamuneStateCatalogEntry &entry = gSavestateMgr->sdCatalog().entries[mSDsel - SD_FILES];
            mArchiveId = entry.id;
            mArchiveCrc = entry.headerCrc;
            mArchiveSize = entry.packedSize;
            memcpy(mArchiveName, entry.name, sizeof(mArchiveName));
            mArchiveName[sizeof(mArchiveName) - 1] = 0;
            if (action == JUTGamePad::Y) {
                if (!gSavestateMgr->selectSDForLoad(mArchiveId, mArchiveCrc, mArchiveSize, mArchiveName))
                    menu->toast(gSavestateMgr->sdStatus());
            } else if (action == JUTGamePad::START) beginNameEditor(NAME_RENAME);
            else if (action == JUTGamePad::X) mConfirmDelete = true;
            else {
                mClearSlot = gSavestateMgr->saveSlot();
                mClearGeneration = gSavestateMgr->slotInfo(mClearSlot).generation;
                mConfirmLoad = true;
            }
        }
        focus();
    }
    bool sameSaveSlot() const {
        return gSavestateMgr && gSavestateMgr->saveSlot() == mClearSlot &&
            gSavestateMgr->slotInfo(mClearSlot).generation == mClearGeneration;
    }
    void beginNameEditor(u8 mode) {
        mNameMode = mode;
        mNameLength = (u8)strlen(mArchiveName);
        mNamePage = mNameCursor = 0;
        mNameUpper = false;
        focus();
    }
    void updateNameEditor(Menu *menu, TMarioGamePad *pad, u16 pressed) {
        if (pressed & JUTGamePad::START) {
            if (JUTGamePad::mPadStatus[0].mButton & JUTGamePad::X) {
                mNameMode = NAME_NONE; focus(); return;
            }
            u8 first = 0;
            while (mArchiveName[first] == ' ') ++first;
            while (mNameLength && mArchiveName[mNameLength - 1] == ' ') --mNameLength;
            if (first >= mNameLength) { menu->toast("Enter a name first"); return; }
            mNameLength -= first;
            for (u8 i = 0; i < mNameLength; ++i) mArchiveName[i] = mArchiveName[first + i];
            mArchiveName[mNameLength] = 0;
            if (mNameMode == NAME_SAVE && !sameSaveSlot())
                menu->toast("Save slot changed; start again");
            else {
                const bool accepted = gSavestateMgr && (mNameMode == NAME_SAVE
                    ? gSavestateMgr->saveToSD(mArchiveName)
                    : gSavestateMgr->renameSD(mArchiveId, mArchiveCrc, mArchiveName));
                mMetadataPending = accepted && mNameMode == NAME_RENAME;
                if (!accepted) menu->toast(gSavestateMgr ? gSavestateMgr->sdStatus() : "Savestates unavailable");
            }
            mNameMode = NAME_NONE;
            focus();
            return;
        }
        if (pressed & JUTGamePad::Z) { mNameLength = 0; mArchiveName[0] = 0; return; }
        const u32 original = pad->mButtons.mRapidInput;
        pad->mButtons.mRapidInput = pressed;
        updateCreationKeyboardText(pad, mArchiveName, mNameLength,
            sizeof(mArchiveName) - 1, mNamePage, mNameUpper, mNameCursor);
        pad->mButtons.mRapidInput = original;
    }
    void drawSD(Menu *menu) {
        const int x = 80, y = 72, w = 480, h = 336;
        menu->fillMenuBox(0, 0, 640, 480, cBackdrop());
        MenuTheme::panel(menu, x, y, w, h, STORAGE_TEXT("SD savestates", "Saved states"), MenuThemeAssets::TabPad);
        if (SavestateManager::diskBusy()) {
            menu->drawMenuText(gSavestateMgr ? gSavestateMgr->sdStatus() : "Working...",
                x + 16, y + 76, 14, 14, cRowSel());
            drawSmallRowText(menu, STORAGE_TEXT("Keep the SD card connected until this finishes.", "Keep Dolphin open until this finishes."), x + 16, y + 106);
            drawSmallFooterText(menu, mMetadataPending ? STORAGE_TEXT("Finishing the SD update...", "Finishing the file update...")
                : SUSAMUNE_GLYPH_A " / " SUSAMUNE_GLYPH_B " Cancel transfer", x + 16, y + h - 26);
            return;
        }
        if (mNameMode != NAME_NONE) {
            drawCreationKeyboard(menu, mNameMode == NAME_SAVE ? STORAGE_TEXT("Name SD state", "Name saved state") : STORAGE_TEXT("Rename SD state", "Rename saved state"),
                mArchiveName[0] ? mArchiveName : "(enter a name)", mNamePage, mNameUpper, mNameCursor);
            return;
        }
        if (mConfirmLoad || mConfirmDelete) {
            char question[48];
            if (mConfirmDelete) strcpy(question, STORAGE_TEXT("Delete this SD state?", "Delete this saved state?"));
            else snprintf(question, sizeof(question), "Import into state %lu?", mClearSlot + 1);
            menu->drawMenuText(question, x + 16, y + 66, 16, 16, cRowSel());
            menu->drawMenuText(mArchiveName, x + 16, y + 100, 12, 12, cAccent());
            drawSmallRowText(menu, mConfirmDelete ? STORAGE_TEXT("Removes this file from SD. Memory states stay saved.", "Deletes the file. Memory states stay saved.")
                : STORAGE_TEXT("Replaces the Save to memory slot. The SD file stays saved.", "Replaces the Save to slot. The file stays saved."), x + 16, y + 138);
            if (!mConfirmDelete) drawSmallRowText(menu, "Select that slot under Load from to use it.", x + 16, y + 164);
            drawSmallFooterText(menu, mConfirmDelete ? SUSAMUNE_GLYPH_A " Delete    " SUSAMUNE_GLYPH_B " Cancel"
                : SUSAMUNE_GLYPH_A " Import    " SUSAMUNE_GLYPH_B " Cancel", x + 16, y + h - 26);
            return;
        }
        char save[24], load[32], sources[72];
        formatSources(save, sizeof(save), load, sizeof(load));
        snprintf(sources, sizeof(sources), "Save: %s   Load: %s", save, load);
        menu->drawMenuText(sources, x + 16, y + 42, 11, 11, cAccent());
        const int rows = SD_FILES + sdCount();
        if (mSDsel >= rows) mSDsel = rows - 1;
        const int listY = y + 68, listH = 7 * ROW_H;
        const int start = listScrollStart(mSDsel, rows, 7);
        const int end = clampi(start + 7, 0, rows);
        for (int row = start; row < end; ++row) {
            char name[48], value[32];
            if (row == SD_SAVE_SLOT) { strcpy(name, rowName(row, true)); strcpy(value, save); }
            else if (row == SD_LOAD_SLOT) { strcpy(name, rowName(row, true)); strcpy(value, load); }
            else if (row == SD_SAVE) { strcpy(name, rowName(row, true)); strcpy(value, "Name..."); }
            else if (row == SD_REFRESH) { strcpy(name, rowName(row, true)); strcpy(value, "Open"); }
            else if (row == SD_NEXT) { strcpy(name, rowName(row, true)); strcpy(value,
                gSavestateMgr && gSavestateMgr->sdCatalogReady() && gSavestateMgr->sdCatalog().more ? "Open" : "--"); }
            else {
                const SusamuneStateCatalogEntry &entry = gSavestateMgr->sdCatalog().entries[row - SD_FILES];
                snprintf(name, sizeof(name), "%.31s", entry.name);
                strcpy(value, gSavestateMgr->loadSourceIsSD() && gSavestateMgr->selectedSDId() == entry.id
                    ? "Load source" : STORAGE_TEXT("SD file", "File"));
            }
            drawValueRow(menu, x + 12, listY + (row - start) * ROW_H, w - 24,
                name, value, row == mSDsel, false, false);
        }
        drawScrollHints(menu, x + 12, listY, w - 24, listH, start, end, rows);
        drawSmallFooterText(menu, gSavestateMgr ? gSavestateMgr->sdStatus() : "Savestates unavailable", x + 16, y + h - 72);
        const char *help = mSDsel == SD_SAVE_SLOT ? "Save and Import write to this memory slot."
            : mSDsel == SD_LOAD_SLOT ? STORAGE_TEXT("Choose a memory slot here, or press Y on an SD file.", "Choose a memory slot here, or press Y on a file.")
            : mSDsel == SD_SAVE ? STORAGE_TEXT("Name a new SD file from the Save to memory slot.", "Name a new file from the Save to memory slot.")
            : mSDsel >= SD_FILES ? "Y chooses this file for your Load bind; A copies it to memory."
            : STORAGE_TEXT("SD files stay saved after the console restarts.", "Files stay saved after Dolphin restarts.");
        drawSmallRowText(menu, help, x + 16, y + h - 50);
        menu->drawMenuText(mSDsel >= SD_FILES
            ? SUSAMUNE_GLYPH_A " Import  " SUSAMUNE_GLYPH_Y " Load from  " SUSAMUNE_GLYPH_X " Delete  Start Rename  " SUSAMUNE_GLYPH_B " Back"
            : SUSAMUNE_GLYPH_A " Select    " SUSAMUNE_GLYPH_B " Back",
            x + 16, y + h - 26, 11, 11, cFooter());
    }
    void changeState(Menu *menu, int direction, bool load) {
        if (!gSavestateMgr) { menu->toast("Savestates unavailable"); return; }
        const u32 current = load ? gSavestateMgr->loadSlot() : gSavestateMgr->saveSlot();
        const u32 next = (u32)wrap((int)current + direction, SavestateManager::kSlotCount);
        if (!(load ? gSavestateMgr->selectLoadSlot(next) : gSavestateMgr->selectSaveSlot(next)))
            menu->toast("State is busy; try again");
    }
    u8 mSel;
    u8 mSDsel;
    bool mSD;
    bool mConfirmClear;
    bool mConfirmLoad;
    bool mConfirmDelete;
    u8 mNameMode, mNameLength, mNamePage, mNameCursor;
    bool mNameUpper;
    bool mMetadataPending;
    u32 mClearSlot;
    u32 mClearGeneration;
    u32 mArchiveId, mArchiveCrc, mArchiveSize;
    char mArchiveName[32];
    RawPromptInput mInput;
};

class BindsTab : public MenuTab {
    friend class Menu;
public:
    BindsTab() : mSel(0), mPage(0) {}
    const char *title() const override { return "Button binds"; }
    const char *summary() const override { return "Controller shortcuts grouped by action."; }
    bool grabsInput() const override { return gBinds.recording(); }
    bool suppressesBinds() const override {
        return grabsInput() || (JUTGamePad::mPadStatus[0].mButton &
            (JUTGamePad::A | JUTGamePad::X)) != 0;
    }
    bool back() override {
        if (!mPage) return false;
        mSel = mPage - 1;
        mPage = 0;
        return true;
    }
    void update(Menu *menu, TMarioGamePad *pad) override {
        if (gBinds.recording()) {
            // All real buttons belong to the recorder until its commit frame.
            if (pad->mButtons.mRapidInput & (TMarioGamePad::CSTICK_LEFT |
                TMarioGamePad::CSTICK_RIGHT | TMarioGamePad::CSTICK_UP | TMarioGamePad::CSTICK_DOWN))
                gBinds.cancelRecord();
            return;
        }
        const u32 rapid = menu->navigationInput(pad);
        const int count = mPage ? kBindPages[mPage - 1].count : pageCount();
        if (rapid & TMarioGamePad::CSTICK_UP) mSel = wrap(mSel - 1, count);
        else if (rapid & TMarioGamePad::CSTICK_DOWN) mSel = wrap(mSel + 1, count);
        if (!mPage) {
            if (rapid & TMarioGamePad::A) { mPage = mSel + 1; mSel = 0; }
            return;
        }
        if (rapid & TMarioGamePad::CSTICK_LEFT) jumpSection(-1);
        else if (rapid & TMarioGamePad::CSTICK_RIGHT) jumpSection(+1);
        if (rapid & TMarioGamePad::A) gBinds.beginRecord(selectedBind());
        else if (rapid & TMarioGamePad::X) gBinds.set(selectedBind(), 0);
    }
    void draw(Menu *menu, int x, int y, int w, int h) override {
        if (!mPage) {
            for (int i = 0; i < pageCount(); ++i)
                drawValueRow(menu, x, y + i * ROW_H, w, kBindPages[i].name,
                             nullptr, i == mSel, false, true);
            drawHelpLine(menu, x, y, w, h, "Choose an action group to set or clear its shortcuts.");
            return;
        }
        const BindPage &page = kBindPages[mPage - 1];
        drawSectionHeader(menu, x, y, w, sectionName(selectedBind()));
        y += ROW_H; h -= ROW_H;
        const int hintY = y + h - FOOT_SZ;
        const int listH = h - ROW_H - HELP_H;
        const int start = listScrollStart(mSel, page.count, listH / ROW_H);
        int end = start + listH / ROW_H;
        if (end > page.count) end = page.count;
        for (int row = start; row < end; ++row) {
            const BindId id = bindAt(page.first + row);
            char text[kBindTextMax];
            const bool recording = gBinds.recording() && gBinds.recordTarget() == id;
            Binds::format(recording ? gBinds.recordPreview() : gBinds.get(id), text);
            const char *value = recording && !gBinds.recordPreview() ? "press buttons..." : text;
            drawValueRowColored(menu, x, y + (row - start) * ROW_H, w,
                Binds::name(id), value, row == mSel, false, false,
                recording ? cAccent() : cValue());
        }
        drawScrollHints(menu, x, y, w, listH, start, end, page.count);
        const BindId id = selectedBind();
        const char *help = id >= BIND_SAVESTATE_SAVE_2 && id <= BIND_SAVESTATE_LOAD_3
            ? "Always uses this RAM state; selected save/load slots stay unchanged."
            : id == BIND_MENU_SEARCH ? kSearchBindHelp
            : id >= BIND_FEATURE_FAST_TEXT
                ? "Toggle on/off; multi-choice features cycle through their options."
                : "C-stick left/right changes groups. Shortcuts accept up to four buttons.";
        drawHelpLine(menu, x, y, w, h - ROW_H, help);
        drawFooterText(menu, gBinds.recording()
            ? "Release a button to set, or " SUSAMUNE_GLYPH_C " to cancel"
            : SUSAMUNE_GLYPH_A " Set bind    " SUSAMUNE_GLYPH_X " Clear    " SUSAMUNE_GLYPH_B " Back",
            x + 4, hintY);
    }
private:
    static int pageCount() { return sizeof(kBindPages) / sizeof(kBindPages[0]); }
    __attribute__((noinline)) static BindId bindAt(int row) {
        return (BindId)kBindPageIds[row];
    }
    __attribute__((noinline)) static int displayIndex(int id) {
        for (unsigned row = 0; row < sizeof(kBindPageIds); ++row)
            if (kBindPageIds[row] == id) return row;
        return -1;
    }
    __attribute__((noinline)) const char *sectionName(int bind) const {
        const int row = displayIndex(bind);
        for (const BindPage &page : kBindPages)
            if (row >= page.first && row < page.first + page.count) return page.name;
        return "Button binds";
    }
    __attribute__((noinline)) void jumpSection(int direction) {
        mPage = wrap(mPage - 1 + direction, pageCount()) + 1;
        mSel = 0;
    }
    BindId selectedBind() const { return bindAt(kBindPages[mPage - 1].first + mSel); }
    u8 mSel, mPage;
};

// ---------------------------------------------------------------------
// Stage Loader -- the IL catalogue with an optional repeated-finish session.
// ---------------------------------------------------------------------
class StageLoaderTab final : public MenuTab {
    friend class Menu;
public:
    explicit StageLoaderTab(bool streaking = false)
        : mSel(0), mGoal(5), mTargetQf(-1), mStreakEntry(0),
          mStreaking(streaking), mFailurePage(false), mBuiltinPlaylist(0), mCustomSlot(0),
          mEditor(EDIT_NONE), mTextCursor(0), mTextPage(1), mTextLength(0),
          mTextUpper(false) {
        mText[0] = '\0';
        StageTargets::init();
        mTargetQf = StageTargets::get(mStreakEntry);
    }

    const char *title() const override { return mStreaking ? "Streaking" : "Stageloader"; }
    bool back() override {
        if (!mFailurePage) return false;
        mFailurePage = false; mSel = 5; return true;
    }
    bool favoriteHint() const override { return optionSetting(selectedOption()) != SETTING_COUNT; }
    bool grabsInput() const override { return mEditor != EDIT_NONE || gCreationExtras.editing(); }
    bool suppressesBinds() const override {
        if (mEditor != EDIT_NONE || gCreationExtras.editing()) return true;
        const u16 held = JUTGamePad::mPadStatus[0].mButton;
        return (held & (JUTGamePad::A | JUTGamePad::X)) != 0;
    }
    bool fullScreen() const override { return mEditor != EDIT_NONE || gCreationExtras.editing(); }

    void update(Menu *menu, TMarioGamePad *pad) override {
        if (gCreationExtras.editing()) {
            gCreationExtras.updateEditor(pad);
            return;
        }
        if (mEditor != EDIT_NONE) {
            updateTextEditor(menu);
            return;
        }

        if (mFailurePage) {
            const u32 input = menu->navigationInput(pad);
            if (input & TMarioGamePad::CSTICK_UP) mSel = wrap(mSel - 1, 3);
            if (input & TMarioGamePad::CSTICK_DOWN) mSel = wrap(mSel + 1, 3);
            if (input & TMarioGamePad::A) activateOption(menu);
            else if ((input & TMarioGamePad::X) && optionSetting(selectedOption()) != SETTING_COUNT)
                gSettings.toggleFavorite(optionSetting(selectedOption()));
            return;
        }
        const int count = selectionCount();
        const u32 rapid = menu->navigationInput(pad);
        if (rapid & TMarioGamePad::CSTICK_UP) {
            mSel = wrap(mSel - 1, count);
        } else if (rapid & TMarioGamePad::CSTICK_DOWN) {
            mSel = wrap(mSel + 1, count);
        } else if (rapid & TMarioGamePad::CSTICK_LEFT) {
            moveHorizontal(-1);
        } else if (rapid & TMarioGamePad::CSTICK_RIGHT) {
            moveHorizontal(+1);
        }

        if ((rapid & TMarioGamePad::X) &&
            selectedOption() == OPTION_TARGET &&
            mStreaking) {
            mTargetQf = -1;
            StageTargets::set(mStreakEntry, mTargetQf);
            menu->toast("Any finish counts");
            return;
        }
        const SettingId setting = optionSetting(selectedOption());
        if ((rapid & TMarioGamePad::X) && setting != SETTING_COUNT)
            gSettings.toggleFavorite(setting);
        if ((rapid & TMarioGamePad::X) &&
            (selectedOption() == OPTION_LOAD || selectedOption() == OPTION_SAVE) &&
            StageLoader::customPlaylistEntryCount(mCustomSlot) > 0) {
            beginTextEditor(EDIT_PLAYLIST_NAME);
            return;
        }
        if (!(rapid & TMarioGamePad::A)) return;

        if (isOption()) {
            activateOption(menu);
            return;
        }

        if (isQueueRow()) {
            const int position = queuePosition();
            if (StageLoader::removeQueue(position)) {
                if (mSel >= selectionCount()) mSel = selectionCount() - 1;
                menu->toast("Removed from playlist");
            }
            return;
        }

        const int entry = catalogueEntry();
        if (mStreaking) {
            mStreakEntry = entry;
            mTargetQf = StageTargets::get(mStreakEntry);
            menu->toast("Streak level selected");
        } else {
            if (StageLoader::appendQueue(entry)) {
                // The inserted queue row shifts the catalogue selection down.
                mSel++;
                menu->toast("Added to playlist");
            } else {
                menu->toast("Playlist is full");
            }
        }
    }

    void draw(Menu *menu, int x, int y, int w, int h) override {
        if (gCreationExtras.editing()) {
            gCreationExtras.drawEditor(menu);
            return;
        }
        if (mFailurePage) {
            drawSectionHeader(menu, x, y, w, "FAILURE BANNER");
            for (int i = 0; i < 3; ++i) {
                const Option option = (Option)(OPTION_FAILURE + i);
                const SettingId setting = optionSetting(option);
                drawValueRow(menu, x, y + (i + 1) * ROW_H, w, optionName(option),
                    setting == SETTING_COUNT ? "Edit" : gSettings.valueLabel(setting), mSel == i,
                    setting != SETTING_COUNT && gSettings.favorite(setting), true);
            }
            drawFooterText(menu, SUSAMUNE_GLYPH_A " Toggle / Edit   " SUSAMUNE_GLYPH_B " Back", x + 4, y + h - FOOT_SZ);
            return;
        }
        if (mEditor == EDIT_FINISHES) { NumberEditor::draw(menu); return; }
        if (mEditor != EDIT_NONE) {
            drawCreationKeyboard(
                menu,
                mEditor == EDIT_PLAYLIST_NAME ? "Rename playlist" : "Set streak target time",
                mText[0] ? mText : mEditor == EDIT_PLAYLIST_NAME ? "" : "(blank = any finish)",
                mTextPage, mTextUpper, mTextCursor);
            return;
        }

        const int entries = ILing::count();
        const int listH = h - ROW_H;
        const int maxRows = listH / ROW_H;
        const int rows = menuRowCount();
        const int start = listScrollStart(menuRowForSelection(mSel), rows,
                                          maxRows);
        int end = start + maxRows;
        if (end > rows) end = rows;

        char goal[8];
        char target[24];
        char queued[16];
        char custom[32];
        snprintf(goal, sizeof(goal), "%u", (unsigned)mGoal);
        snprintf(queued, sizeof(queued), "%d / %d",
                 StageLoader::queueCount(), StageLoader::QUEUE_CAPACITY);
        if (mTargetQf < 0) {
            strcpy(target, "Any finish");
        } else {
            ILing::formatTime(mTargetQf, target, sizeof(target));
        }

        int ry = y;
        int row = 0;
        for (int optionRow = 0; optionRow < optionCount();
             optionRow++, row++) {
            if (row < start || row >= end) continue;
            const Option option = optionAt(optionRow);
            const SettingId setting = optionSetting(option);
            const char *name = optionName(option);
            const char *value;
            if (option == OPTION_FAILURE) value = "Open";
            else if (setting != SETTING_COUNT) {
                value = gSettings.valueLabel(setting);
            } else if (option == OPTION_RUN) {
                value = mStreaking ? ILing::shortLabel(mStreakEntry) : "Start";
            } else if (option == OPTION_FINISHES) {
                value = mStreaking ? goal : queued;
            } else if (option == OPTION_TARGET) {
                value = mStreaking ? target : "Clear";
            } else if (option == OPTION_BUILTIN) {
                value = StageLoader::builtinPlaylistName(mBuiltinPlaylist);
            } else if (option == OPTION_FAILURE_STYLE) {
                value = "Edit";
            } else {
                const int saved =
                    StageLoader::customPlaylistEntryCount(mCustomSlot);
                if (!StageLoader::customPlaylistsAvailable()) {
                    strcpy(custom, "Unavailable");
                } else if (saved > 0) {
                    StageLoader::customPlaylistName(mCustomSlot, custom, sizeof(custom));
                    const u32 used = strlen(custom);
                    snprintf(custom + used, sizeof(custom) - used, " (%d)", saved);
                } else {
                    snprintf(custom, sizeof(custom), "Custom %u (empty)",
                             (unsigned)mCustomSlot + 1);
                }
                value = custom;
            }
            drawValueRow(menu, x, ry, w, name, value, mSel == optionRow,
                         setting != SETTING_COUNT && gSettings.favorite(setting), true);
            ry += ROW_H;
        }

        if (!mStreaking) {
            if (row >= start && row < end) {
                drawSectionHeader(menu, x, ry, w, "PLAYLIST");
                ry += ROW_H;
            }
            row++;

            const int count = StageLoader::queueCount();
            if (!count) {
                if (row >= start && row < end) {
                    menu->drawMenuText("(empty - add levels below)", x + 4, ry + 3,
                                   13, 13, cRowDim());
                    ry += ROW_H;
                }
                row++;
            } else {
                for (int position = 0; position < count; position++, row++) {
                    if (row < start || row >= end) continue;
                    char label[80];
                    snprintf(label, sizeof(label), "%02d. %s", position + 1,
                             ILing::label(StageLoader::queueEntry(position)));
                    drawValueRow(menu, x, ry, w, label, nullptr,
                                 mSel == optionCount() + position,
                                 false, true);
                    ry += ROW_H;
                }
            }
        }

        if (row >= start && row < end) {
            drawSectionHeader(menu, x, ry, w,
                              mStreaking ? "SELECT LEVEL" : "ADD LEVELS");
            ry += ROW_H;
        }
        row++;

        for (int position = 0; position < entries && row < end;
             position++) {
            const int entry = ILing::menuEntryAt(position);
            if (!catalogueIncludesEntry(entry)) continue;
            if (ILing::beginsMenuGroup(position)) {
                if (row >= start) {
                    drawSectionHeader(menu, x, ry, w,
                                      ILing::menuGroupName(position));
                    ry += ROW_H;
                }
                row++;
                if (row >= end) break;
            }
            if (row < start) {
                row++;
                continue;
            }
            const char *value = mStreaking && entry == mStreakEntry
                                    ? "Selected"
                                    : !mStreaking ? "Add" : nullptr;
            drawValueRow(menu, x, ry, w, ILing::label(entry), value,
                         isCatalogueRow() && catalogueEntry() == entry,
                         false, true);
            ry += ROW_H;
            row++;
        }

        drawScrollHints(menu, x, y, w, listH, start, end, rows);
        const Option selected = selectedOption();
        const bool customOption = !mStreaking && isOption() &&
            (selected == OPTION_LOAD || selected == OPTION_SAVE);
        const bool builtinOption = !mStreaking && isOption() &&
            selected == OPTION_BUILTIN;
        const bool displayOption = optionSetting(selected) != SETTING_COUNT;
        const char *hint = customOption
            ? SUSAMUNE_GLYPH_A " Select   " SUSAMUNE_GLYPH_C
              " L" SUSAMUNE_GLYPH_SLASH "R Slot   " SUSAMUNE_GLYPH_X " Rename"
            : builtinOption
            ? SUSAMUNE_GLYPH_A " Load   " SUSAMUNE_GLYPH_C
              " L" SUSAMUNE_GLYPH_SLASH "R Preset"
            : displayOption
            ? SUSAMUNE_GLYPH_A " Change   " SUSAMUNE_GLYPH_C
              " L" SUSAMUNE_GLYPH_SLASH "R Option"
            : isQueueRow()
            ? SUSAMUNE_GLYPH_A " Remove   " SUSAMUNE_GLYPH_C
              " L" SUSAMUNE_GLYPH_SLASH "R Reorder"
            : isCatalogueRow()
                  ? mStreaking
                        ? SUSAMUNE_GLYPH_A " Select   " SUSAMUNE_GLYPH_C
                          " L" SUSAMUNE_GLYPH_SLASH "R World"
                        : SUSAMUNE_GLYPH_A " Add   " SUSAMUNE_GLYPH_C
                          " L" SUSAMUNE_GLYPH_SLASH "R World"
                  : SUSAMUNE_GLYPH_A " Select   " SUSAMUNE_GLYPH_C
                    " L" SUSAMUNE_GLYPH_SLASH "R Levels";
        drawFooterText(menu, hint, x + 4, y + h - FOOT_SZ);
    }

private:
    enum Option {
        OPTION_RUN,
        OPTION_FINISHES,
        OPTION_TARGET,
        OPTION_DISPLAY,
        OPTION_BUILTIN,
        OPTION_LOAD,
        OPTION_SAVE,
        OPTION_STAGE_DELTA,
        OPTION_AUTO_RESET,
        OPTION_FAILURE, OPTION_FAILURE_STYLE, OPTION_FAILURE_DURATION,
        OPTION_COUNT_MAX,
    };

    enum Editor {
        EDIT_NONE,
        EDIT_FINISHES,
        EDIT_TARGET,
        EDIT_PLAYLIST_NAME,
    };

    static SettingId optionSetting(Option option) {
        if (option == OPTION_STAGE_DELTA) return SETTING_STAGE_DELTA;
        if (option == OPTION_DISPLAY) return SETTING_STAGE_SESSION_DISPLAY;
        if (option == OPTION_AUTO_RESET) return SETTING_STREAK_AUTO_RESET;
        return option == OPTION_FAILURE ? SETTING_STREAK_FAILURE_BANNER :
            option == OPTION_FAILURE_DURATION ? SETTING_STREAK_FAILURE_DURATION : SETTING_COUNT;
    }

    const char *optionName(Option option) const {
        const SettingId setting = optionSetting(option);
        if (setting != SETTING_COUNT) return Settings::name(setting);
        switch (option) {
        case OPTION_RUN: return mStreaking ? "Start streak" : "Run playlist";
        case OPTION_FINISHES: return mStreaking ? "Finishes" : "Playlist entries";
        case OPTION_TARGET: return mStreaking ? "Target time" : "Clear playlist";
        case OPTION_BUILTIN: return "Built-in preset";
        case OPTION_FAILURE_STYLE: return "Failure banner appearance";
        default: return option == OPTION_LOAD ? "Load playlist" : "Save playlist";
        }
    }
    int optionCount() const {
        return mStreaking ? 6 : OPTION_AUTO_RESET;
    }
    Option optionAt(int row) const {
        return mStreaking && row >= OPTION_BUILTIN
                   ? (Option)(OPTION_AUTO_RESET + row - OPTION_BUILTIN)
                   : (Option)row;
    }
    Option selectedOption() const {
        if (mFailurePage) return (Option)(OPTION_FAILURE + mSel);
        return isOption() ? optionAt(mSel) : OPTION_COUNT_MAX;
    }
    bool isOption() const { return mSel < optionCount(); }
    int catalogueFirst() const {
        return optionCount() + (mStreaking ? 0 : StageLoader::queueCount());
    }
    bool isQueueRow() const {
        return !mStreaking && mSel >= optionCount() &&
               mSel < catalogueFirst();
    }
    bool isCatalogueRow() const { return mSel >= catalogueFirst(); }
    int queuePosition() const { return mSel - optionCount(); }
    bool catalogueIncludesEntry(int entry) const {
        return !mStreaking || ILing::streakEntrySelectable(entry);
    }
    int catalogueCount() const {
        if (!mStreaking) return ILing::count();
        int count = 0;
        for (int entry = 0; entry < ILing::count(); entry++) {
            if (catalogueIncludesEntry(entry)) count++;
        }
        return count;
    }
    int catalogueEntryAt(int index) const {
        for (int position = 0; position < ILing::count(); position++) {
            const int entry = ILing::menuEntryAt(position);
            if (!catalogueIncludesEntry(entry)) continue;
            if (index-- == 0) return entry;
        }
        return -1;
    }
    int catalogueIndexForEntry(int selected) const {
        int index = 0;
        for (int position = 0; position < ILing::count(); position++) {
            const int entry = ILing::menuEntryAt(position);
            if (!catalogueIncludesEntry(entry)) continue;
            if (entry == selected) return index;
            index++;
        }
        return -1;
    }
    int catalogueEntry() const {
        return catalogueEntryAt(mSel - catalogueFirst());
    }
    int selectionCount() const {
        return catalogueFirst() + catalogueCount();
    }

    void activateOption(Menu *menu) {
        const Option option = selectedOption();
        if (option == OPTION_FAILURE && !mFailurePage) { mFailurePage = true; mSel = 0; return; }
        if (option == OPTION_FAILURE_STYLE) {
            gCreationExtras.beginFailureBannerEditor();
            return;
        }
        const SettingId setting = optionSetting(option);
        if (setting != SETTING_COUNT) {
            gSettings.cycle(setting, 1);
            return;
        }
        if (option == OPTION_RUN) {
            if (!mStreaking && StageLoader::queueCount() == 0) {
                menu->toast("Playlist is empty");
                return;
            }
            const bool started = mStreaking
                                     ? StageLoader::startStreak(
                                           mStreakEntry, mGoal, mTargetQf)
                                     : StageLoader::startLoader();
            if (started) {
                menu->hide();
            } else {
                menu->toast("Session could not start");
            }
            return;
        }
        if (option == OPTION_FINISHES) {
            if (mStreaking) beginTextEditor(EDIT_FINISHES);
            return;
        }
        if (option == OPTION_TARGET) {
            if (mStreaking) {
                beginTextEditor(EDIT_TARGET);
            } else if (StageLoader::queueCount()) {
                StageLoader::clearQueue();
                menu->toast("Playlist cleared");
            } else {
                menu->toast("Playlist is already empty");
            }
            return;
        }
        if (option == OPTION_BUILTIN) {
            if (StageLoader::loadBuiltinPlaylist(mBuiltinPlaylist)) {
                mSel = OPTION_FINISHES;
                menu->toast("Preset loaded");
            } else {
                menu->toast("Preset could not load");
            }
        } else if (option == OPTION_LOAD) {
            if (StageLoader::loadCustomPlaylist(mCustomSlot)) {
                mSel = OPTION_FINISHES;
                menu->toast("Playlist loaded");
            } else {
                menu->toast("Playlist storage unavailable");
            }
        } else if (option == OPTION_SAVE) {
            if (StageLoader::customPlaylistSavePending()) {
                menu->toast("Playlist save already pending");
            } else if (StageLoader::saveCustomPlaylist(mCustomSlot)) {
                menu->toast(StageLoader::customPlaylistSavePending()
                                ? "Playlist save queued" : "Playlist saved");
            } else {
                menu->toast("Playlist storage unavailable");
            }
        }
    }

    void moveHorizontal(int direction) {
        if (isOption()) {
            const Option option = selectedOption();
            const SettingId setting = optionSetting(option);
            if (setting != SETTING_COUNT) {
                gSettings.cycle(setting, direction);
            } else if (!mStreaking && option == OPTION_BUILTIN) {
                mBuiltinPlaylist = (u8)wrap(
                    mBuiltinPlaylist + (direction < 0 ? -1 : 1),
                    StageLoader::BUILTIN_PLAYLIST_COUNT);
            } else if (!mStreaking &&
                (option == OPTION_LOAD || option == OPTION_SAVE)) {
                mCustomSlot = (u8)wrap(
                    mCustomSlot + (direction < 0 ? -1 : 1),
                    StageLoader::CUSTOM_PLAYLIST_COUNT);
            } else {
                jumpFromOptions(direction);
            }
        } else if (isQueueRow()) {
            const int position = queuePosition();
            if (StageLoader::moveQueue(position, direction)) {
                mSel += direction < 0 ? -1 : 1;
            }
        } else {
            jumpCatalogue(direction);
        }
    }

    void jumpCatalogue(int direction) {
        const int entry = catalogueEntry();
        const int position = ILing::menuPositionOf(entry);
        int groupFirst = position;
        while (groupFirst > 0 && !ILing::beginsMenuGroup(groupFirst)) {
            groupFirst--;
        }
        const int destination = ILing::jumpMenuGroup(position, direction);
        if ((direction < 0 && groupFirst == 0) ||
            (direction > 0 && destination == 0)) {
            mSel = OPTION_RUN;
            return;
        }
        mSel = catalogueFirst() + catalogueIndexForEntry(
            ILing::menuEntryAt(destination));
    }

    void jumpFromOptions(int direction) {
        const int entry = direction > 0 ? 0 : ILing::jumpGroup(0, -1);
        mSel = catalogueFirst() + catalogueIndexForEntry(entry);
    }

    void beginTextEditor(Editor editor) {
        if (editor == EDIT_FINISHES) {
            NumberEditor::begin(this, "Set streak finishes", mGoal, 1, 999, "");
            mEditor = editor;
            return;
        }
        mText[0] = '\0';
        if (editor == EDIT_PLAYLIST_NAME)
            StageLoader::customPlaylistName(mCustomSlot, mText, sizeof(mText));
        else if (mTargetQf >= 0)
            ILing::formatTime(mTargetQf, mText, sizeof(mText));
        mTextLength = (u8)strlen(mText);
        mTextCursor = 0;
        mTextPage = editor == EDIT_PLAYLIST_NAME ? 0 : 0x81;
        mTextUpper = false;
        mTextInput.begin(keyboardMask());
        mEditor = editor;
    }

    void updateTextEditor(Menu *menu) {
        if (mEditor == EDIT_FINISHES) {
            unsigned value;
            const int result = NumberEditor::update(menu, &value, mText);
            if (result == 1)
                menu->toast(parseFinishes(mText, &mGoal) ? "Finish count set"
                                                        : "Enter a number from 1 to 999");
            if (result) mEditor = EDIT_NONE;
            return;
        }
        const u16 pressed = mTextInput.update();
        if (pressed & JUTGamePad::START) {
            if (JUTGamePad::mPadStatus[0].mButton & JUTGamePad::X) {
                mEditor = EDIT_NONE;
                return;
            }
            if (mEditor == EDIT_PLAYLIST_NAME) {
                const bool queued = StageLoader::renameCustomPlaylist(mCustomSlot, mText);
                menu->toast(queued ? "Playlist save queued" : "Playlist storage unavailable");
                if (queued) mEditor = EDIT_NONE;
                return;
            }
            s32 parsed;
            if (!parseTarget(mText, &parsed)) {
                menu->toast("Use M:SS.mmm or blank (max 99:59.994)");
                return;
            }
            mTargetQf = parsed;
            StageTargets::set(mStreakEntry, mTargetQf);
            mEditor = EDIT_NONE;
            menu->toast(parsed < 0 ? "Any finish counts"
                                   : "Target time set");
            return;
        }
        if (pressed & JUTGamePad::Z) {
            mTextLength = 0;
            mText[0] = '\0';
            return;
        }
        updateTimeKeyboard(pressed);
    }

    static u16 keyboardMask() {
        return JUTGamePad::A | JUTGamePad::B | JUTGamePad::X |
               JUTGamePad::Y | JUTGamePad::Z | JUTGamePad::START |
               JUTGamePad::L | JUTGamePad::R |
               JUTGamePad::DPAD_LEFT | JUTGamePad::DPAD_RIGHT |
               JUTGamePad::DPAD_UP | JUTGamePad::DPAD_DOWN;
    }

    void updateTimeKeyboard(u16 pressed) {
        updateCreationKeyboardButtons(pressed, mText, mTextLength, sizeof(mText) - 1,
                                      mTextPage, mTextUpper, mTextCursor);
    }

    static bool parseFinishes(const char *text, u16 *out) {
        if (!text[0]) return false;
        u32 value = 0;
        for (const char *p = text; *p; p++) {
            if (*p < '0' || *p > '9') return false;
            value = value * 10 + (u32)(*p - '0');
            if (value > 999) return false;
        }
        if (value == 0) return false;
        *out = (u16)value;
        return true;
    }

    static bool parseTarget(const char *text, s32 *out) {
        if (!text[0]) {
            *out = -1;
            return true;
        }

        const char *p = text;
        u32 first = 0;
        int digits = 0;
        while (*p >= '0' && *p <= '9') {
            first = first * 10 + (u32)(*p++ - '0');
            if (first > 59999) return false;
            digits++;
        }
        if (!digits) return false;

        u32 minutes = 0;
        u32 seconds = first;
        bool hasColon = false;
        if (*p == ':') {
            hasColon = true;
            minutes = first;
            seconds = 0;
            digits = 0;
            p++;
            while (*p >= '0' && *p <= '9') {
                seconds = seconds * 10 + (u32)(*p++ - '0');
                if (seconds >= 60) return false;
                digits++;
            }
            if (!digits || seconds >= 60) return false;
        }

        u32 fraction = 0;
        int fractionDigits = 0;
        if (*p == '.') {
            p++;
            while (*p >= '0' && *p <= '9' && fractionDigits < 3) {
                fraction = fraction * 10 + (u32)(*p++ - '0');
                fractionDigits++;
            }
            if (!fractionDigits || (*p >= '0' && *p <= '9')) return false;
            if (fractionDigits == 1) fraction *= 100;
            if (fractionDigits == 2) fraction *= 10;
        }
        if (*p) return false;
        if (minutes > 999 || (!hasColon && seconds > 59999)) return false;

        const u32 millis = (minutes * 60 + seconds) * 1000 + fraction;
        if (millis > SUSAMUNE_ILING_PB_MAX_QF * 1001u / 120u) return false;
        *out = (s32)(((millis + 1) * 120 - 1) / 1001);
        return true;
    }

    int catalogueRowForEntry(int selected) const {
        int row = 0;
        for (int position = 0; position < ILing::count(); position++) {
            const int entry = ILing::menuEntryAt(position);
            if (!catalogueIncludesEntry(entry)) continue;
            if (ILing::beginsMenuGroup(position)) row++;
            if (entry == selected) return row;
            row++;
        }
        return row;
    }

    int catalogueRowCount() const { return catalogueRowForEntry(-1); }

    int catalogueBaseRow() const {
        int row = optionCount();
        if (!mStreaking) {
            row += 1 + (StageLoader::queueCount()
                            ? StageLoader::queueCount()
                            : 1);
        }
        return row + 1;
    }

    int menuRowCount() const {
        return catalogueBaseRow() + catalogueRowCount();
    }

    int menuRowForSelection(int selection) const {
        if (selection < optionCount()) return selection;
        if (!mStreaking && selection < catalogueFirst()) {
            return optionCount() + 1 + selection - optionCount();
        }
        return catalogueBaseRow() + catalogueRowForEntry(
            catalogueEntryAt(selection - catalogueFirst()));
    }

    int mSel;
    u16 mGoal;
    s32 mTargetQf;
    int mStreakEntry;
    bool mStreaking;
    bool mFailurePage;
    u8 mBuiltinPlaylist;
    u8 mCustomSlot;
    u8 mEditor;
    u8 mTextCursor;
    u8 mTextPage;
    u8 mTextLength;
    bool mTextUpper;
    char mText[16];
    RawPromptInput mTextInput;
};

// The top level stays small while existing stateful pages remain persistent.
class NestedMenuTab final : public MenuTab {
    friend class Menu;
    friend class MenuSoundsDisplayTab;
public:
    enum SectionStyle {
        SECTIONS_NONE,
        SECTIONS_SETTINGS,
        SECTIONS_ILS,
    };

    NestedMenuTab(const char *name, MenuTab *const *children, int count,
                  SectionStyle sectionStyle = SECTIONS_NONE)
        : mName(name), mCount((u8)count), mSel(0), mPage(-1),
          mSectionStyle((u8)sectionStyle), mChildEntryWait(false) {
        for (int i = 0; i < MAX_CHILDREN; i++) {
            mChildren[i] = i < count ? children[i] : nullptr;
        }
        mNavInput.begin(JUTGamePad::A);
    }

    const char *title() const override { return mName; }
    bool grabsInput() const override {
        return current() && current()->grabsInput();
    }
    bool suppressesBinds() const override {
        MenuTab *child = current();
        const u16 held = JUTGamePad::mPadStatus[0].mButton;
        if (!child) return (held & JUTGamePad::A) != 0;
        if (mChildEntryWait && (held & (JUTGamePad::A | JUTGamePad::B))) return true;
        if (!child->grabsInput() && (held & JUTGamePad::B)) return true;
        return child->suppressesBinds();
    }
    bool fullScreen() const override {
        return current() && current()->fullScreen();
    }
    bool favoriteHint() const override {
        return current() && current()->favoriteHint();
    }
    void focus() override {
        MenuTab *child = current();
        mNavInput.begin(child ? JUTGamePad::B : JUTGamePad::A);
        mChildEntryWait = child != nullptr;
    }

    bool beginProtectedPBSave(Menu *menu, u32 token) override {
        for (int i = 0; i < mCount; i++) {
            if (!mChildren[i]->beginProtectedPBSave(menu, token)) continue;
            mSel = (u8)i;
            mPage = (s8)i;
            focus();
            return true;
        }
        return false;
    }

    void appendChild(MenuTab *target) {if(mCount<MAX_CHILDREN)mChildren[mCount++]=target;}

    void openChild(MenuTab *target) {
        for (u32 i = 0; i < mCount; ++i) if (mChildren[i] == target) {
            mPage = mSel = i; focus(); return;
        }
    }

    void update(Menu *menu, TMarioGamePad *pad) override {
        MenuTab *child = current();
        if (child) {
            // Decoded-input pages must not inherit the parent's selecting press.
            if (mChildEntryWait) {
                if (JUTGamePad::mPadStatus[0].mButton & (JUTGamePad::A | JUTGamePad::B))
                    return;
                mChildEntryWait = false;
                child->focus();
                return;
            }
            if (child->grabsInput()) {
                // A raw modal may close on B. Require a fresh release before
                // the same button can also leave its nested page.
                mNavInput.begin(JUTGamePad::B);
                child->update(menu, pad);
                return;
            }
            if (mNavInput.update() & JUTGamePad::B) {
                if (child->back()) {
                    mNavInput.begin(JUTGamePad::B);
                    return;
                }
                mPage = -1;
                mNavInput.begin(JUTGamePad::A);
                return;
            }
            child->update(menu, pad);
            return;
        }

        const u32 rapid = menu->navigationInput(pad);
        if (rapid & TMarioGamePad::CSTICK_UP) {
            mSel = (u8)wrap(mSel - 1, mCount);
        } else if (rapid & TMarioGamePad::CSTICK_DOWN) {
            mSel = (u8)wrap(mSel + 1, mCount);
        } else if (rapid & TMarioGamePad::CSTICK_LEFT) {
            jumpRootSection(-1);
        } else if (rapid & TMarioGamePad::CSTICK_RIGHT) {
            jumpRootSection(+1);
        }
        if (mNavInput.update() & JUTGamePad::A) {
            mPage = (s8)mSel;
            focus();
        }
    }

    void draw(Menu *menu, int x, int y, int w, int h) override {
        MenuTab *child = current();
        if (!child) {
            const char *help = mChildren[mSel]->summary();
            const bool chapter = mSectionStyle == SECTIONS_NONE;
            if (chapter) { drawSectionHeader(menu, x, y, w, title()); y += ROW_H; h -= ROW_H; }
            const int listH = help ? h - HELP_H : h;
            int rows = mCount;
            int selectedRow = mSel;
            for (int i = 0; i < mCount; i++) {
                if (!sectionName(i)) continue;
                rows++;
                if (i <= mSel) selectedRow++;
            }
            const int maxRows = listH / ROW_H;
            const int start = listScrollStart(selectedRow, rows, maxRows);
            int end = start + maxRows;
            if (end > rows) end = rows;
            int ry = y;
            int row = 0;
            for (int i = 0; i < mCount && row < end; i++) {
                const char *section = sectionName(i);
                if (section) {
                    if (row >= start) {
                        drawSectionHeader(menu, x, ry, w, section);
                        ry += ROW_H;
                    }
                    row++;
                    if (row >= end) break;
                }
                if (row < start) {
                    row++;
                    continue;
                }

                const int alertCount = mChildren[i]->rootAlertCount();
                char alert[20];
                const char *value = nullptr;
                Color valueColor = cValue();
                if (alertCount >= 0) {
                    if (alertCount == 0) {
                        value = "Ready";
                    } else {
                        snprintf(alert, sizeof(alert), "%d blocked", alertCount);
                        value = alert;
                        valueColor = col(255, 72, 72, 255);
                    }
                }
                drawValueRowColored(menu, x, ry, w,
                                    mChildren[i]->title(), value,
                                    i == mSel, false, true, valueColor);
                ry += ROW_H;
                row++;
            }
            drawScrollHints(menu, x, y, w, listH, start, end, rows);
            drawHelpLine(menu, x, y, w, h, help);
            return;
        }

        if (child->fullScreen()) {
            child->draw(menu, x, y, w, h);
            return;
        }

        child->draw(menu, x, y, w, h - ROW_H);
        drawFooterText(menu, SUSAMUNE_GLYPH_B " Back", x + 4, y + h - FOOT_SZ);
    }

private:
    enum { MAX_CHILDREN = 10 };

    MenuTab *current() const {
        MenuTab *child = mPage >= 0 && mPage < mCount
                             ? mChildren[mPage] : nullptr;
        return child;
    }

    const char *sectionName(int child) const {
        if (mSectionStyle == SECTIONS_SETTINGS) {
            if (child == 0) return "PB STATUS";
            if (child == 1) return "GAMEPLAY AND PRACTICE";
            if (child == 5) return "TIMING AND HUD";
            if (child == 8) return "LAYOUT AND CONTROLS";
        } else if (mSectionStyle == SECTIONS_ILS) {
            if (child == 0) return "PRACTICE";
            if (child == 2) return "SESSIONS";
        }
        return nullptr;
    }

    void jumpRootSection(int direction) {
        if (mSectionStyle == SECTIONS_NONE) return;
        if (direction > 0) {
            for (int child = mSel + 1; child < mCount; child++) {
                if (sectionName(child)) {
                    mSel = (u8)child;
                    return;
                }
            }
            for (int child = 0; child <= mSel; child++) {
                if (sectionName(child)) {
                    mSel = (u8)child;
                    return;
                }
            }
        } else {
            for (int child = mSel - 1; child >= 0; child--) {
                if (sectionName(child)) {
                    mSel = (u8)child;
                    return;
                }
            }
            for (int child = mCount - 1; child >= mSel; child--) {
                if (sectionName(child)) {
                    mSel = (u8)child;
                    return;
                }
            }
        }
    }

    const char *mName;
    MenuTab *mChildren[MAX_CHILDREN];
    u8 mCount;
    u8 mSel;
    s8 mPage;
    u8 mSectionStyle;
    bool mChildEntryWait;
    RawPromptInput mNavInput;
};

static_assert(sizeof(NestedMenuTab) <= 64,
              "nested menu router grew unexpectedly");

class PracticeControlsTab final : public MenuTab {
    friend class Menu;
public:
    PracticeControlsTab() : mSel(0), mBinding(false), mPath(false) { focus(); }
    const char *title() const override {
        return "Free camera";
    }
    const char *summary() const override {
        return "Move the camera with gameplay paused or running.";
    }
    void focus() override { mInput.begin(JUTGamePad::A | JUTGamePad::X); }
    bool grabsInput() const override { return mBinding || gBinds.recording(); }
    bool suppressesBinds() const override { return true; }
    bool favoriteHint() const override { return !mPath && mSel >= 2 && mSel <= 6; }
    bool back() override { if (!mPath) return false; mPath = false; mSel = 8; focus(); return true; }
    void update(Menu *menu, TMarioGamePad *pad) override {
        const u32 nav = menu->navigationInput(pad);
        if (mPath) {
            if (nav & TMarioGamePad::CSTICK_UP) mSel = wrap(mSel - 1, 9);
            if (nav & TMarioGamePad::CSTICK_DOWN) mSel = wrap(mSel + 1, 9);
            const u16 pressed = mInput.update();
            const bool valueRow = mSel == 2 || mSel == 5 || mSel == 6 || mSel == 7;
            const int direction = nav & TMarioGamePad::CSTICK_LEFT ? -1 : 1;
            if ((pressed & JUTGamePad::A) || (valueRow && (nav & (TMarioGamePad::CSTICK_LEFT | TMarioGamePad::CSTICK_RIGHT)))) {
                if (PracticeSession::cameraPathAction(mSel, direction)) menu->hide();
                if (!valueRow) menu->toast(PracticeSession::status());
            }
            return;
        }
        if (mBinding || gBinds.recording()) {
            if (nav & (TMarioGamePad::CSTICK_LEFT | TMarioGamePad::CSTICK_RIGHT |
                       TMarioGamePad::CSTICK_UP | TMarioGamePad::CSTICK_DOWN))
                gBinds.cancelRecord();
            // The recorder may commit before this page sees the fourth button.
            mBinding = gBinds.recording();
            focus();
            return;
        }
        if (nav & TMarioGamePad::CSTICK_UP) mSel = (u8)wrap(mSel - 1, rowCount());
        if (nav & TMarioGamePad::CSTICK_DOWN) mSel = (u8)wrap(mSel + 1, rowCount());
        if (favoriteHint() &&
            (nav & (TMarioGamePad::CSTICK_LEFT | TMarioGamePad::CSTICK_RIGHT)))
            gSettings.cycle(cameraSetting(mSel),
                (nav & TMarioGamePad::CSTICK_LEFT) ? -1 : 1);
        const u16 pressed = mInput.update();
        const BindId bind = selectedBind();
        if ((pressed & JUTGamePad::X) && favoriteHint()) {
            const SettingId id = cameraSetting(mSel);
            gSettings.toggleFavorite(id);
            menu->toast(gSettings.favorite(id) ? "Added to Shined" : "Removed from Shined");
            return;
        }
        if ((pressed & JUTGamePad::X) && bind != BIND_COUNT) {
            mBinding = true;
            gBinds.beginRecord(bind);
            focus();
            return;
        }
        if (!(pressed & JUTGamePad::A)) return;
        if (favoriteHint()) {
            gSettings.cycle(cameraSetting(mSel), 1);
            return;
        }
        if (mSel == 9) {
            if (Noclip::enter()) menu->hide();
            return;
        }
        const bool replayCamera = mSel == 0 &&
            (GhostWorldRuntime::active() || GhostComparisonNative::displaying());
        bool close = false;
        switch (mSel) {
        case 0: close = ReplayCamera::toggle(); break;
        case 1: close = PracticeSession::requestPauseToggle(true); break;
        case 7: PracticeSession::cameraPathAction(9); PracticeSession::recenterCamera(); break;
        case 8: mPath = true; mSel = 0; focus(); return;
        }
        if (close) {
            // Watch skipped the world draw while this page owned the pad.
            if (replayCamera) menu->hideReplayCameraAfterDraw();
            else menu->hide();
        }
        if (!replayCamera) menu->toast(PracticeSession::status());
    }
    void draw(Menu *menu, int x, int y, int w, int h) override {
        const char *cameraValues[] = {(PracticeSession::freeCamera() || ReplayCamera::active()) ? "On" : "Off", "",
            gSettings.valueLabel(SETTING_FREE_CAMERA_SPEED),
            gSettings.valueLabel(SETTING_FREE_CAMERA_STRAFE_REVERSE),
            gSettings.valueLabel(SETTING_FREE_CAMERA_SENSITIVITY),
            gSettings.valueLabel(SETTING_FREE_CAMERA_HIDE_HUD),
            gSettings.valueLabel(SETTING_FREE_CAMERA_SMOOTHING), "Reset view", "Edit"};
        const char *const *values = cameraValues;
        char status[80];
            snprintf(status, sizeof(status), "Game: %s   Camera: %s",
                PracticeSession::holdingLoad() ? "Held" : PracticeSession::pausePending() ? "Armed" :
                (PracticeSession::manualPaused() || PracticeSession::nativePaused()) ? "Paused" : "Live",
                (PracticeSession::freeCamera() || ReplayCamera::active()) ? "On" : "Off");
        menu->drawMenuText(mPath ? "CAMERA PATH" : status, x + 4, y, 14, 14, cValue());
        const int listY = y + ROW_H;
        const int listH = h - HELP_H - 2 * ROW_H;
        const int count = mPath ? 9 : rowCount();
        const int start = listScrollStart(mSel, count, listH / ROW_H);
        const int end = clampi(start + listH / ROW_H, 0, count);
        for (int i = start; i < end; ++i) {
            char pathValue[24];
            if (mPath) PracticeSession::cameraPathValue(i, pathValue, sizeof(pathValue));
            drawValueRow(menu, x, listY + (i - start) * ROW_H, w, mPath ? pathRowName(i) : rowName(i), mPath ? pathValue : i == 9 ? "Start" : values[i], i == mSel,
                !mPath && i >= 2 && i <= 6 && gSettings.favorite(cameraSetting(i)), true);
        }
        drawScrollHints(menu, x, listY, w, listH, start, end, count);
        const BindId bind = selectedBind();
        if (bind != BIND_COUNT) {
            char combo[kBindTextMax], line[kBindTextMax + 48];
            Binds::format(gBinds.recording() ? gBinds.recordPreview() : gBinds.get(bind), combo);
            snprintf(line, sizeof(line), gBinds.recording() ? "New bind: %s" : "Shortcut: %s   X: change bind", combo);
            menu->drawMenuText(line, x + 4, listY + listH, 13, 13, cValue());
        }
        drawHelpLine(menu, x, y, w, h, gBinds.recording() ?
            "Hold your new buttons, then release to save. C-stick cancels." : mPath ? pathHelp(mSel) :
            mSel == 8 ? "Save camera views and play a timed path between them." :
            mSel == 9 ? "Move Mario while paused. L/R changes height, X boosts. A resumes, B cancels." : help());
    }
private:
    static const char *pathRowName(int row) {
        static const char labels[] MENU_OWNED_RODATA("camera_path_rows") = "Add keyframe\0Play path\0Selected keyframe\0Go to keyframe\0Replace keyframe\0Travel time\0Easing\0Loop\0Delete keyframe";
        return PackedText::at(labels, row);
    }
    static const char *rowName(int row) {
        if (row == 9) return "Noclip";
        if (row == 8) return "Camera path";
        if (row == 1) return PracticeSession::pausePending() ? "Cancel armed pause" :
            (PracticeSession::manualPaused() || (PracticeSession::freeCamera() && PracticeSession::nativePaused())) ? "Resume gameplay" : "Pause gameplay";
        static const char names[] MENU_OWNED_RODATA("practice_controls_rows") = "Free camera\0\0Movement speed\0Reverse sideways\0Look sensitivity\0Hide all HUD\0Camera smoothing\0Recenter camera";
        return PackedText::at(names, row);
    }
    static SettingId cameraSetting(int row) {
        static const SettingId ids[] = {SETTING_FREE_CAMERA_SPEED,
            SETTING_FREE_CAMERA_STRAFE_REVERSE, SETTING_FREE_CAMERA_SENSITIVITY,
            SETTING_FREE_CAMERA_HIDE_HUD, SETTING_FREE_CAMERA_SMOOTHING};
        return ids[row - 2];
    }
    int rowCount() const { return 10; }
    BindId selectedBind() const {
        if (mPath || mSel >= 8) return BIND_COUNT;
        static const BindId camera[] = {BIND_FREE_CAMERA, BIND_PRACTICE_PAUSE, BIND_COUNT,
            BIND_COUNT, BIND_COUNT, BIND_COUNT, BIND_COUNT, BIND_COUNT};
        return camera[mSel];
    }
    static const char *pathHelp(int row) {
        static const char texts[] MENU_OWNED_RODATA("camera_path_help") =
            "Save a view, move, then add another. Cleared on leaving the area.\0"
            "Play from the first view. Opening the menu holds playback.\0"
            "C-stick left/right: choose a keyframe.\0"
            "Visit the selected view.\0"
            "Replace with the current view.\0"
            "Arrival time. First applies only when looping.\0"
            "Smooth: ease in/out. Linear: steady pace.\0"
            "Return to the first view and repeat.\0"
            "Remove the selected view.";
        return PackedText::at(texts, row);
    }
    const char *help() const {
        if (mSel == 0) return "On pauses gameplay. Off restores the game camera without changing pause.";
        if (mSel == 1) return "Resume runs the game at normal speed and keeps free camera on.";
        if (mSel == 2) return "C-stick left/right changes speed. Hold X while moving for a boost.";
        if (mSel == 3) return "Reverse only main-stick sideways movement. C-stick looking stays unchanged.";
        if (mSel == 4) return "Change how quickly the C-stick turns the camera, from 0.25x to 4x.";
        if (mSel == 5) return "Hide game and Moonshine overlays while filming. You can still open this menu.";
        if (mSel == 6) return "Ease moving and turning starts/stops. Off responds immediately.";
        return "Restore the game's viewpoint. Main stick: move; C-stick: look; L/R: height.";
    }
    u8 mSel;
    bool mBinding;
    bool mPath;
    RawPromptInput mInput;
};
static_assert(sizeof(PracticeControlsTab) <= 64, "practice menu storage");

#pragma clang section text=".foxtrot.text" rodata=".foxtrot.rodata" data=".foxtrot.data" bss=".foxtrot.bss"
#include "tas_menu.inc"
#pragma clang section text=".foxtrot.text" rodata=".foxtrot.rodata" data=".foxtrot.data" bss=".foxtrot.bss"

#if MOONSHINE_GHOST_TRACE && MOONSHINE_GHOST_TRACE_CONTROL
class ReplayTestTab final : public MenuTab {
public:
    ReplayTestTab():mSel(0){}
    const char *title() const override {return "MSGT replay test";}
    const char *summary() const override {return "Record an IL and watch the whole world play it back.";}
    void focus() override {mInput.begin(JUTGamePad::A);}
    void update(Menu *menu,TMarioGamePad *pad) override {
        const unsigned nav=menu->navigationInput(pad);
        if(nav&TMarioGamePad::CSTICK_UP)mSel=wrap(mSel-1,kRows);
        if(nav&TMarioGamePad::CSTICK_DOWN)mSel=wrap(mSel+1,kRows);
        if((mInput.update()&JUTGamePad::A)&&GhostReplayTest::action(mSel))menu->hide();
    }
    void draw(Menu *menu,int x,int y,int w,int h) override {
        static const char rows[] MENU_OWNED_RODATA("replay_test_rows")=
#if defined(SUSAMUNE_VERSION_PAL)
            "Record this IL\0Stop and save capture\0Watch latest capture\0Watch Bianco 3 Secret sample\0Watch Manta sample\0Watch Pianta 6 sample\0Stop replay";
#else
            "Record this IL\0Stop and save capture\0Watch latest capture\0Watch Sirena 4 sample (JP)\0Watch Noki 4 sample (JP)\0Stop replay";
#endif
        const int listH=h-HELP_H-ROW_H;
        const int first=listScrollStart(mSel,kRows,listH/ROW_H),last=clampi(first+listH/ROW_H,0,kRows);
        for(int row=first;row<last;++row)
            drawValueRow(menu,x,y+(row-first)*ROW_H,w,PackedText::at(rows,row),"",row==mSel,false,true);
        drawScrollHints(menu,x,y,w,listH,first,last,kRows);
        menu->drawMenuText(GhostReplayTest::recordLabel(),x+4,y+listH,12,12,cValue());
        drawHelpLine(menu,x,y,w,h,GhostReplayTest::status());
    }
private:
#if defined(SUSAMUNE_VERSION_PAL)
    static constexpr int kRows=7;
#else
    static constexpr int kRows=6;
#endif
    int mSel;RawPromptInput mInput;
};
#endif

class GuideTab final : public MenuTab {
    friend class Menu;
public:
    GuideTab() : mPage(0) {}
    const char *title() const override { return "Moonshine guide"; }
    const char *summary() const override { return "Controls, recording limits and release information."; }
    void update(Menu *menu, TMarioGamePad *pad) override {
        u32 nav = menu->navigationInput(pad);
        if (nav & (TMarioGamePad::CSTICK_RIGHT | TMarioGamePad::CSTICK_DOWN)) mPage = (u8)wrap(mPage + 1, 6);
        if (nav & (TMarioGamePad::CSTICK_LEFT | TMarioGamePad::CSTICK_UP)) mPage = (u8)wrap(mPage - 1, 6);
    }
    void draw(Menu *menu, int x, int y, int w, int h) override {
        const char *heading = mPage == 5 ? BuildBranding::codename(pageLine(mPage, 0)) : pageLine(mPage, 0);
        drawSectionHeader(menu, x, y, w, heading);
        for (int i = 1; i < 8; ++i) {
            const char *line = mPage == 5 && i == 1 ? BuildBranding::title(pageLine(mPage, i)) : pageLine(mPage, i);
            int size = 16;
            while (size > 13 && Menu::textWidth(line, size) > w - 8) --size;
            menu->drawMenuText(line, x + 4, y + 28 + (i - 1) * 24, size, size, cRow());
        }
        drawHelpLine(menu, x, y, w, h, "C-stick: previous or next page");
    }
private:
    static const char *pageLine(int page, int line) {
        static const char *const pages[][8] MENU_OWNED_RODATA("guide_pages") = {
            {"FRAME CONTROLS", "Practice: TAS projects pauses or steps.",
             "Your shortcut appears below the list.", "Press X on an action to change its shortcut.",
             "Hold Mario's buttons, then tap Step.", "Press early to pause when Mario can move.",
             "Also works while watching ghosts.", "Camera On turns Mario input off."},
            {"FREE CAMERA", "Practice: Free camera pauses and explores.",
             "Main stick moves; C-stick turns the camera.", "L and R change height. Hold X for a boost.",
             "Movement speed changes how fast you travel.", "Look sensitivity changes how fast you turn.",
             "Hide all HUD removes overlays for filming.", "Resume keeps the free camera running."},
            {"TAS PROJECTS", "Practice: TAS projects, then New TAS.", "The beginning is captured automatically.",
             "Continue edits while paused; Step or Resume.", "Checkpoints save places to return to.",
             STORAGE_TEXT("Save TAS keeps everything together on SD.", "Save TAS keeps everything together in files."), "Open TAS keeps the full saved recording.", "Replay warns if game state differs, and continues."},
            {"TAS PRACTICE", "The timer stops while frame advance is paused.",
             "Each Step advances the game and timer together.", "Move the stick yourself for each frame of a spin.",
             "Release and press A again for a fresh jump.", "Assisted ghosts are marked TAS; pauses are cut.",
             "TAS ghosts cannot earn ordinary PB credit.", "Use Pause and Step during Watch."},
            {"DISPLAYS AND STYLES", "Display: Displays and styles, then choose a group.",
             "Timers includes the full Sunshine timer editor.", "Native HUD colours includes health and air.",
             "Metadata: field gap, row gap, columns, width.", "Practice feedback: wallkick, rollout and dust.",
             "Hold Y while adjusting HSL for steps of 1.", "A: keep. B: discard. Z: reset selected option."},
            {"FRAME BY FRAME", "Moonshine 3.0.0 Timewarp", "Find Timer and splits in Runs or Display.",
             "Split comparison: Off, PB, SOB or Ghost.", "Report any missing or incorrect checkpoints.",
             "Full English and Japanese guides are in the ZIP.", "Keep crash reports when reporting a problem.", "Settings and records survive updates."},
        };
        return pages[page][line];
    }
    static const char *pageName(int page) { return pageLine(page, 0); }
    u8 mPage;
};
static_assert(sizeof(GuideTab) <= 16, "guide menu storage");

// =====================================================================
// Menu
// =====================================================================

namespace {

Records::AchievementId sAchievementBannerId = Records::ACHIEVEMENT_INVALID;
int sAchievementBannerFrames = 0;
bool sAchievementChimePending = false;
bool sAchievementBatchActive = false;

void discardAchievementNotifications() {
    sAchievementBannerId = Records::ACHIEVEMENT_INVALID;
    sAchievementBannerFrames = 0;
    sAchievementChimePending = false;
    sAchievementBatchActive = false;
    Records::AchievementId ignored;
    while (Records::popUnlock(&ignored)) {}
}

void updateAchievementChime() {
    if (!sAchievementChimePending) return;
    if (ILing::achievementChimeBlocked()) {
        // A PB already owns this celebration batch.
        sAchievementChimePending = false;
        return;
    }
    if (!gpMSound || gpApplication.mContext !=
                            TApplication::CONTEXT_DIRECT_STAGE ||
        !gpMarDirector || gpMarDirector->_260 == 0 ||
        gpMarDirector->mCurState < TMarDirector::STATE_GAME_STARTING ||
        gpMarDirector->mCurState == TMarDirector::STATE_STAGE_EXIT ||
        gpMarDirector->mCurState == TMarDirector::STATE_STAGE_EXIT_2) {
        return;
    }
    gpMSound->startSoundSystemSE(MSD_SE_SY_MENU_SHINE_LIGHT, 0, nullptr, 0);
    sAchievementChimePending = false;
}

void updateAchievementBanner() {
    if (!gSettings.getBool(SETTING_ACHIEVEMENT_NOTIFICATIONS)) {
        discardAchievementNotifications();
        return;
    }
    if (sAchievementBannerFrames > 0) sAchievementBannerFrames--;
    if (sAchievementBannerFrames != 0) {
        updateAchievementChime();
        return;
    }

    Records::AchievementId id;
    if (Records::popUnlock(&id)) {
        sAchievementBannerId = id;
        sAchievementBannerFrames = 120;  // four seconds at Susamune's 30 fps
        if (!sAchievementBatchActive) {
            sAchievementBatchActive = true;
            sAchievementChimePending = true;
        }
        updateAchievementChime();
    } else {
        sAchievementBatchActive = false;
        sAchievementChimePending = false;
    }
}

void drawAchievementBanner(Menu *menu) {
    const bool preview = gCreationExtras.editingAchievementBanner();
    if (!menu || (!preview &&
        (!gSettings.getBool(SETTING_ACHIEVEMENT_NOTIFICATIONS) ||
         sAchievementBannerFrames == 0))) return;

    Records::Tier tier = Records::TIER_GOLD;
    Records::Category category = Records::CATEGORY_TIMES;
    const char *name = "Achievement preview";
    if (!preview) {
        const Records::AchievementDesc *desc =
            Records::achievement(sAchievementBannerId);
        if (!desc) return;
        tier = desc->tier;
        category = desc->category;
        name = recordText(desc->name, "Unnamed achievement");
    }

    const CreationStyle &style = gCreationExtras.achievementBannerStyle();
    const int scale = clampi(style.scale, 50, 156);
    const int w = 410 * scale / 100;
    const int h = 58 * scale / 100;
    const int x = w < 640 ? clampi(style.x, 0, 640 - w) : 0;
    const int y = h < 480 ? clampi(style.y, 0, 480 - h) : 0;
    const int border = 4 * scale / 100;
    const int pad = 14 * scale / 100;
    const int labelSize = 12 * scale / 100;
    const char *tierName = recordTierName(tier);
    const char *categoryName = recordText(Records::categoryName(category));
    const Color outline = recordTierColor(tier);

    menu->fillBox(x, y, w, h, outline);
    menu->fillBox(x + border, y + border, w - border * 2, h - border * 2,
                  col(4, 6, 12, 225));
    menu->drawText("ACHIEVEMENT UNLOCKED", x + pad, y + 10 * scale / 100,
                   labelSize, labelSize, cRowDim());
    const int tierX = x + w - Menu::textWidth(tierName, labelSize) - pad;
    menu->drawText(tierName, tierX, y + 10 * scale / 100,
                   labelSize, labelSize, outline);
    const int slashX = tierX - Menu::textWidth(" / ", labelSize);
    menu->drawText(" / ", slashX, y + 10 * scale / 100,
                   labelSize, labelSize, cRowDim());
    menu->drawText(categoryName,
                   slashX - Menu::textWidth(categoryName, labelSize),
                   y + 10 * scale / 100,
                   labelSize, labelSize, cRowSel());
    const int nameSize = fittedRecordTextSize(
        name, w - pad * 2, 18 * scale / 100, labelSize);
    menu->drawText(name, x + pad, y + 31 * scale / 100,
                   nameSize, nameSize, cRowSel());
}

}  // namespace

#if TIMEWARP_LIVE_RACING
#include "live_race_menu.inc"
#endif

// Static tab instances (constructed via placement new in Menu::Menu so their
// vtables are set without relying on C++ static-init, which the injected mod
// does not run).
namespace {
struct __attribute__((aligned(8))) MenuRuntime {
    u8 pbSafety[sizeof(PBSafetyTab)] __attribute__((aligned(8)));
    u8 starred[sizeof(CategorySettingsTab)] __attribute__((aligned(8)));
    u8 qol[sizeof(CategorySettingsTab)] __attribute__((aligned(8)));
    u8 cosmetic[sizeof(CategorySettingsTab)] __attribute__((aligned(8)));
    u8 misc[sizeof(CategorySettingsTab)] __attribute__((aligned(8)));
    u8 savestate[sizeof(SavestatesTab)] __attribute__((aligned(8)));
    u8 ui[sizeof(CategorySettingsTab)] __attribute__((aligned(8)));
    u8 timer[sizeof(CategorySettingsTab)] __attribute__((aligned(8)));
    u8 rng[sizeof(CategorySettingsTab)] __attribute__((aligned(8)));
    u8 creation[sizeof(CreationTab)] __attribute__((aligned(8)));
    u8 layoutProfiles[sizeof(LayoutProfilesTab)] __attribute__((aligned(8)));
    u8 iling[sizeof(ILingTab)] __attribute__((aligned(8)));
    u8 ghosts[sizeof(GhostsTab)] __attribute__((aligned(8)));
    u8 records[sizeof(RecordsTab)] __attribute__((aligned(8)));
    u8 binds[sizeof(BindsTab)] __attribute__((aligned(8)));
    u8 stageLoader[sizeof(StageLoaderTab)] __attribute__((aligned(8)));
    u8 streaking[sizeof(StageLoaderTab)] __attribute__((aligned(8)));
    u8 settingsHub[sizeof(NestedMenuTab)] __attribute__((aligned(8)));
    u8 ilsHub[sizeof(NestedMenuTab)] __attribute__((aligned(8)));
    u8 practiceControls[sizeof(PracticeControlsTab)] __attribute__((aligned(8)));
    u8 tasProject[sizeof(TasProjectTab)] __attribute__((aligned(8)));
    u8 guide[16] __attribute__((aligned(8)));
    u8 displayHub[sizeof(NestedMenuTab)] __attribute__((aligned(8)));
    u8 systemHub[sizeof(NestedMenuTab)] __attribute__((aligned(8)));
    u8 menu[sizeof(Menu)] __attribute__((aligned(8)));
#if TIMEWARP_LIVE_RACING
    u8 online[sizeof(OnlineTab)] __attribute__((aligned(8)));
#endif
    u8 soundDisplay[16] __attribute__((aligned(8)));
    MenuSearch::State search;
#if MOONSHINE_GHOST_TRACE && MOONSHINE_GHOST_TRACE_CONTROL
    u8 replayTest[sizeof(ReplayTestTab)] __attribute__((aligned(8)));
#endif
};

MenuRuntime &sMenuRuntime = *reinterpret_cast<MenuRuntime *>(
    SUSAMUNE_MEM2_MENU_RUNTIME_PPC_BASE);
static_assert(sizeof(MenuRuntime) <= SUSAMUNE_FOXTROT_MENU_RUNTIME_SIZE,
              "menu state exceeds its MEM2 runtime window");

#if ENABLE_DEBUG_WARPS
// Keep debug tabs inside the former menu reservation.
struct DebugWarpTabs {
    alignas(8) u8 presets[sizeof(WarpPresetsTab)];
    alignas(8) u8 stages[sizeof(WarpStagesTab)];
};
static_assert(sizeof(DebugWarpTabs) <= SUSAMUNE_HUD_PREVIEW_MENU_OFFSET, "debug warp tabs overlap HUD preview geometry");
#if IS_EMULATOR
constexpr u32 kDebugWarpTabs = SUSAMUNE_DOLPHIN_MENU_PPC_BASE;
#else
constexpr u32 kDebugWarpTabs = SUSAMUNE_CONSOLE_MENU_PPC_BASE;
#endif
DebugWarpTabs &sDebugWarpTabs = *reinterpret_cast<DebugWarpTabs *>(kDebugWarpTabs);
#define sPresetsBuf sDebugWarpTabs.presets
#define sStagesBuf sDebugWarpTabs.stages
#endif
#define sPbSafetyBuf sMenuRuntime.pbSafety
#define sStarredBuf sMenuRuntime.starred
#define sQolBuf sMenuRuntime.qol
#define sCosmeticBuf sMenuRuntime.cosmetic
#define sMiscBuf sMenuRuntime.misc
#define sSavestateBuf sMenuRuntime.savestate
#define sUiBuf sMenuRuntime.ui
#define sTimerBuf sMenuRuntime.timer
#define sRngBuf sMenuRuntime.rng
#define sCreationBuf sMenuRuntime.creation
#define sILingBuf sMenuRuntime.iling
#define sGhostsBuf sMenuRuntime.ghosts
#define sRecordsBuf sMenuRuntime.records
#define sBindsBuf sMenuRuntime.binds
#define sStageLoaderBuf sMenuRuntime.stageLoader
#define sSettingsHubBuf sMenuRuntime.settingsHub
#define sILsHubBuf sMenuRuntime.ilsHub
#if IS_EMULATOR
// Retail paired-single matrix loads cannot read Dolphin's fake MEM2 safely.
alignas(8) u8 sMenuBuf[sizeof(Menu)];
#else
#define sMenuBuf sMenuRuntime.menu
#endif
}  // namespace

Menu::Menu() : mText(gpSystemFont->mFont, " ") {
    mOrtho       = nullptr;
    mShown       = false;
    mCurTab      = 0;
    mNumTabs     = 0;
    mTabFirst    = 0;
    mToastBuf[0] = '\0';
    mToastFrames = 0;
    mSaveWatch   = false;
    mCRepeatFrames = 0;
    mSaveDeferred = false;

    // Cache font metrics. J2DTextBox::draw(x, y) places the text *baseline* at
    // y (glyphs render upward from it: top = y - ascent*size/height). drawText
    // converts a top-anchored y into that baseline so text lines up with the
    // fills drawn behind it.
    mFontAscent = mText.mFont->getAscent();
    mFontHeight = mText.mFont->getHeight();
    if (mFontHeight <= 0) {
        mFontHeight = 1;
    }

    // Advance metrics for the static textWidth(). mFont->_4/_8 are JUTFont's
    // fixed-advance override: when set, every glyph advances by _8 regardless
    // of its width entry.
    sFont        = mText.mFont;
    sFontWidth   = sFont->getWidth();
    if (sFontWidth <= 0) {
        sFontWidth = 1;
    }
    sCharSpacing = (int)mText.mCharSpacing;
    sFontFixed   = (sFont->_4 != 0);
    sFontFixedW  = (int)sFont->_8;

    // The ctor above allocated a small string buffer on the current heap via
    // setString(); free it and never let mText reallocate again. From here on
    // drawText() only assigns mStrPtr to borrowed const strings.
    if (mText.mStrPtr) {
        delete[] mText.mStrPtr;
        mText.mStrPtr = nullptr;
    }

#if ENABLE_DEBUG_WARPS
    mTabs[mNumTabs++] = new (sPresetsBuf) WarpPresetsTab();
    mTabs[mNumTabs++] = new (sStagesBuf) WarpStagesTab();
#endif
    MenuTab *starred =
        new (sStarredBuf) CategorySettingsTab(TITLE_STARRED,
                                              kStarredCategory);
    MenuTab *pbSafety = new (sPbSafetyBuf) PBSafetyTab();
    MenuTab *practice =
        new (sMiscBuf) CategorySettingsTab(TITLE_MISC, SETTING_CAT_MISC);
    MenuTab *savestate = new (sSavestateBuf) SavestatesTab();
    MenuTab *timer =
        new (sTimerBuf) CategorySettingsTab(TITLE_TIMER, SETTING_CAT_TIMER);
    MenuTab *gameplay =
        new (sQolBuf) CategorySettingsTab(TITLE_QOL, SETTING_CAT_QOL);
    MenuTab *rng =
        new (sRngBuf) CategorySettingsTab(TITLE_RNG, kRngCategory);
    MenuTab *display =
        new (sUiBuf) CategorySettingsTab(TITLE_UI, SETTING_CAT_UI);
    MenuTab *cosmetics =
        new (sCosmeticBuf) CategorySettingsTab(TITLE_COSMETIC,
                                               SETTING_CAT_COSMETIC);
    MenuTab *creation = new (sCreationBuf) CreationTab();
    MenuTab *layoutProfiles = new (sMenuRuntime.layoutProfiles) LayoutProfilesTab();
    MenuTab *binds = new (sBindsBuf) BindsTab();
    MenuTab *iling = new (sILingBuf) ILingTab();
    MenuTab *ghosts = new (sGhostsBuf) GhostsTab();
    MenuTab *stageLoader = new (sStageLoaderBuf) StageLoaderTab();
    MenuTab *streaking = new (sMenuRuntime.streaking) StageLoaderTab(true);
    MenuTab *records = new (sRecordsBuf) RecordsTab();

    MenuTab *camera = new (sMenuRuntime.practiceControls) PracticeControlsTab();
    MenuTab *inputReplay = new (sMenuRuntime.tasProject) TasProjectTab();
    MenuTab *guide = new (sMenuRuntime.guide) GuideTab();
    MenuTab *practiceChildren[] = { inputReplay, camera, savestate, practice, rng, gameplay };
    MenuTab *runChildren[] = { iling, stageLoader, streaking, pbSafety, timer };
    MenuTab *displayChildren[] = { creation, layoutProfiles, display, timer, cosmetics };
    MenuTab *systemChildren[] = { binds, guide };
    mTabs[mNumTabs++] = starred;
    mTabs[mNumTabs++] = new (sSettingsHubBuf) NestedMenuTab(
        "Practice", practiceChildren, 6);
    mTabs[mNumTabs++] = new (sILsHubBuf) NestedMenuTab(
        "Runs", runChildren, 5);
    mTabs[mNumTabs++] = ghosts;
    mTabs[mNumTabs++] = records;
    mTabs[mNumTabs++] = new (sMenuRuntime.displayHub) NestedMenuTab(
        "Display", displayChildren, 5);
    mTabs[mNumTabs++] = new (sMenuRuntime.systemHub) NestedMenuTab(
        "System", systemChildren, 2);
}

void Menu::openTasProject() {
    auto *tab = reinterpret_cast<TasProjectTab *>(sMenuRuntime.tasProject);
    tab->showCheckpointPrompt();
    reinterpret_cast<NestedMenuTab *>(sSettingsHubBuf)->openChild(tab);
    mCurTab = 1 + (ENABLE_DEBUG_WARPS ? 2 : 0);
    mTabFirst = mCRepeatFrames = 0;
    mShown = true;
}

bool Menu::openGhostPBSave(u32 token) {
    for (int i = 0; i < mNumTabs; i++) {
        if (!mTabs[i]->beginProtectedPBSave(this, token)) continue;
        mCurTab = i;
        mTabFirst = 0;
        mCRepeatFrames = 0;
        mTabs[i]->focus();
        mShown = true;
        return true;
    }
    return false;
}

int Menu::textWidth(const char *s, int sizeX) {
#if defined(SUSAMUNE_VERSION_JP)
    s = JapaneseUi::text(s);
    const int japaneseWidth = JapaneseUi::width(s, sizeX);
    if (japaneseWidth >= 0) return japaneseWidth;
#endif
    if (!sFont) {
        return 0;
    }

    // Mirror J2DPrint::parse, which is what J2DTextBox::draw runs through. Per
    // glyph the pen advances by TWidth::mWidth (both width bytes are read
    // unsigned there), and only the first glyph of the line also pays its
    // mMargin left bearing -- later glyphs are drawn back-shifted by their own
    // margin instead. The font is proportional, so anything that assumes a
    // fixed advance drifts and right-aligned text stops lining up.
    int units = 0;  // total advance in font design units
    int count = 0;
    for (const unsigned char *p = reinterpret_cast<const unsigned char *>(s); *p;) {
        int code = *p;
        if (sFont->isLeadByte(code) && p[1]) {
            code = (code << 8) | p[1];
            p += 2;
        } else {
            p += 1;
        }
#if defined(SUSAMUNE_VERSION_JP)
        if (code == '/') code = 0x815e;
#endif
        if (sFontFixed) {
            units += sFontFixedW;
        } else {
            JUTFont::TWidth tw;
            sFont->getWidthEntry(code, &tw);
            units += (u8)tw.mWidth;
            if (count == 0) {
                units += (u8)tw.mMargin;
            }
        }
        count++;
    }

    int w = units * sizeX / sFontWidth;
    if (count > 1) {
        w += sCharSpacing * (count - 1);
    }
    return w;
}

void Menu::drawText(const char *s, int x, int y, int sizeX, int sizeY, Color color) {

#if defined(SUSAMUNE_VERSION_JP)
    s = JapaneseUi::text(s);
    if (JapaneseUi::draw(s, x, y, sizeX, sizeY, color, mOrtho)) return;
#endif
    mText.mCharSizeX      = sizeX;
    mText.mCharSizeY      = sizeY;
    mText.mGradientTop    = color;
    mText.mGradientBottom = color;
#if defined(SUSAMUNE_VERSION_JP)
    s = fontSafeText(s);
#endif
    mText.mStrPtr         = const_cast<char *>(s);
    // `y` is the cell top; convert to the baseline J2DTextBox::draw expects.
    int baseline = y + mFontAscent * sizeY / mFontHeight;
    mText.draw(x, baseline);
}

#pragma clang section text=""
void Menu::drawTextVertical(const char *text, int x, int y, int size,
                            Color top, Color bottom) {
    mText.mCharSizeX = mText.mCharSizeY = size;
    mText.mGradientTop = top;
    mText.mGradientBottom = bottom;
    mText.mStrPtr = const_cast<char *>(text);
    mText.draw(x, y + mFontAscent * size / mFontHeight);
}
#pragma clang section text=".foxtrot.text"

#if ENABLE_SAVESTATE_DBG
void Menu::drawTextBaseline(const char *s, int x, int y, int sizeX, int sizeY,
                            Color color) {

#if defined(SUSAMUNE_VERSION_JP)
    JapaneseUi::TextBuffer translation;
    s = JapaneseUi::text(s, translation);
    if (JapaneseUi::draw(s, x, y - mFontAscent * sizeY / mFontHeight,
                         sizeX, sizeY, color, mOrtho)) return;
#endif
    mText.mCharSizeX      = sizeX;
    mText.mCharSizeY      = sizeY;
    mText.mGradientTop    = color;
    mText.mGradientBottom = color;
#if defined(SUSAMUNE_VERSION_JP)
    s = fontSafeText(s);
#endif
    mText.mStrPtr = const_cast<char *>(s);
    mText.draw(x, y);
}
#endif

void Menu::fillBox(int x, int y, int w, int h, Color color) {

    // Restore the flat pos+color vertex state before filling. J2DFillBox draws
    // with whatever GX vertex descriptor is current, and J2DTextBox/JUTResFont
    // switch it to a textured layout; without this, any fill after a text draw
    // renders as skewed garbage. setup2D() leaves the projection alone.
    if (mOrtho) {
        mOrtho->setup2D();
    }
    J2DFillBox(x, y, w, h, color);
}

namespace {

__attribute__((noinline)) void drawPolygon(J2DOrthoGraph *ortho,
                                           const s16 *xy, int n, bool closed,
                                           const Color &color) {
    // setup2D() reasserts the flat vertex state and the position matrix, the
    // same preconditions J2DGrafContext::fillBox relies on.
    if (!ortho || (closed && n < 2)) {
        return;
    }
    // Vertices go to the write-gather pipe by address: GX.h reaches it through
    // a `wgPipe` object that none of the game maps export.
    volatile u16 *const wgU16 = (volatile u16 *)0xCC008000;
    volatile u32 *const wgU32 = (volatile u32 *)0xCC008000;

    ortho->setup2D();
    GXSetBlendMode(GX_BM_BLEND, GX_BL_SRCALPHA, GX_BL_INVSRCALPHA, GX_LO_SET);
    if (closed) {
        GXSetLineWidth(20, GX_TO_ZERO);
    }
    GXBegin(closed ? GX_LINESTRIP : GX_TRIANGLEFAN, GX_VTXFMT0,
            (u16)(n + closed));
    const u32 packed = ((u32)color.r << 24) | ((u32)color.g << 16) |
                       ((u32)color.b << 8) | (u32)color.a;
    for (int i = 0; i < n + closed; i++) {
        const int j = (i == n) ? 0 : i;
        *wgU16 = (u16)xy[j * 2];
        *wgU16 = (u16)xy[j * 2 + 1];
        *wgU16 = 0;
        *wgU32 = packed;
    }
}

}  // namespace

void Menu::fillPoly(const s16 *xy, int n, Color color) {
    drawPolygon(mOrtho, xy, n, false, color);
}

void Menu::strokePoly(const s16 *xy, int n, Color color) {
    drawPolygon(mOrtho, xy, n, true, color);
}

void Menu::switchTab(int dir) {
    mCurTab = wrap(mCurTab + dir, mNumTabs);
    mCRepeatFrames = 0;
    mTabs[mCurTab]->focus();
}

u32 Menu::navigationInput(TMarioGamePad *pad) {
    u32 rapid = pad->mButtons.mRapidInput;
    const u32 vertical = pad->mButtons.mInput &
        (TMarioGamePad::CSTICK_UP | TMarioGamePad::CSTICK_DOWN);
    if (!vertical || (rapid & vertical)) {
        mCRepeatFrames = 0;
    } else if (++mCRepeatFrames >= 18) {
        rapid |= vertical;
        mCRepeatFrames = 14;
    }
    return rapid;
}

// =====================================================================
// Toast + settings auto-save
// =====================================================================

void Menu::toast(const char *msg) {
    if (!gSettings.getBool(SETTING_SYSTEM_MESSAGES)) { mToastFrames = 0; return; }
    strncpy(mToastBuf, msg, sizeof(mToastBuf) - 1);
    mToastBuf[sizeof(mToastBuf) - 1] = '\0';
    mToastFrames = kToastFrames;
}

void Menu::drawToast() {
    if (!gSettings.getBool(SETTING_SYSTEM_MESSAGES) || mToastFrames <= 0 || mToastBuf[0] == '\0') {
        return;
    }
    gCreationExtras.drawToast(this, mToastBuf);
}

void Menu::requestSettingsSave() {
    if (GhostWorldRuntime::temporarySettings()) {
        mSaveDeferred = true;
        return;
    }
    mSaveDeferred = false;
    // The console kernel reads this mailbox asynchronously. Keep its staged
    // payload immutable; dirty edits are queued after the current ack.
    if (gSettings.saveState() == SETTINGS_SAVE_PENDING) {
        mSaveWatch = true;
        toast("Saving settings...");
        return;
    }
    gSettings.save();
    if (gSettings.saveState() == SETTINGS_SAVE_UNSUPPORTED) {
        const char *error = settingsStorageError(gSettings.lastError());
        if (error) {
            snprintf(mToastBuf, sizeof(mToastBuf), "Settings unavailable: %s", error);
        } else {
            snprintf(mToastBuf, sizeof(mToastBuf), "Settings unavailable (error %lu)",
                     gSettings.lastError());
        }
        mToastFrames = kToastFrames;
        return;
    }
    mSaveWatch = true;
    toast("Saving settings...");
}

__attribute__((noinline)) static void drawValueRow(
    Menu *menu, int x, int y, int w, const char *name, const char *value,
    bool selected, bool starred, bool arrow) {
    drawValueRowColored(menu, x, y, w, name, value, selected, starred, arrow,
                        cValue());
}

__attribute__((noinline)) static void drawValueRowColored(
    Menu *menu, int x, int y, int w, const char *name, const char *value,
    bool selected, bool starred, bool arrow, Color valueColor) {
    MenuTheme::listRow(menu, x, y - (ROW_H - ROW_SZ) / 2, w, selected);
    if (selected) drawRowHighlight(menu, x, y, w, ROW_H);
    if (selected && arrow)
        menu->drawMenuText(">", x - 2, y, ROW_SZ, ROW_SZ, cAccent());
    if (starred) {
#if !defined(SUSAMUNE_VERSION_JP)
        if (const ResTIMG *shine = MenuThemeAssets::get(MenuThemeAssets::Shine))
            MenuTheme::image(shine, x + (arrow ? 8 : 4), y + 1, 14, 16);
        else
#endif
        menu->drawMenuText(SUSAMUNE_GLYPH_SHINED, x + (arrow ? 8 : 4), y,
                       ROW_SZ, ROW_SZ, cAccent());
    }
    const int nameX = x + (arrow ? 12 : 4) + (starred ? (arrow ? 12 : 16) : 0);
    int nameSize = ROW_SZ;
#if defined(SUSAMUNE_VERSION_JP)
    const int available = x + w - nameX - 16 -
        (value ? Menu::textWidth(value, ROW_SZ) + 12 : 0);
    while (nameSize > 10 && Menu::textWidth(name, nameSize) > available) --nameSize;
#endif
    menu->drawMenuText(name, nameX, y + (ROW_SZ - nameSize) / 2, nameSize, nameSize,
                   selected ? cRowSel() : cRow());
    if (value)
        menu->drawMenuText(value, x + w - Menu::textWidth(value, ROW_SZ) - 8,
                       y, ROW_SZ, ROW_SZ, valueColor);
}

static const char *fitHelpLine(const char *text, char *out, int width, int size) {
    int bytes = 0, space = 0;
    while (text[bytes] && bytes < 252) {
        const int glyph = sFont && sFont->isLeadByte((u8)text[bytes]) && text[bytes + 1] ? 2 : 1;
        if (text[bytes] == ' ') space = bytes;
        for (int i = 0; i < glyph; ++i) out[bytes + i] = text[bytes + i];
        out[bytes + glyph] = 0;
        if (Menu::textWidth(out, size) > width) {
            if (space) bytes = space;
            break;
        }
        bytes += glyph;
    }
    out[bytes] = 0;
    text += bytes;
    while (*text == ' ') ++text;
    return text;
}

__attribute__((noinline)) static void drawHelpLine(
    Menu *menu, int x, int y, int w, int h, const char *text) {
    if (!text || !text[0]) return;
    const int top = y + h - HELP_H;
    menu->fillMenuBox(x + 4, top, w - 8, 1, cRowDim());
    char first[256], second[256];
#if defined(SUSAMUNE_VERSION_JP)
    JapaneseUi::TextBuffer translation;
    const char *translated = JapaneseUi::text(text, translation);
    if (JapaneseUi::width(translated, 14) >= 0) {
        const char *tail = JapaneseUi::fitLine(translated, first, sizeof(first), w - 12, 14);
        const char *end = JapaneseUi::fitLine(tail, second, sizeof(second), w - 12, 14);
        if (!*end) {
            menu->drawMenuText(first, x + 6, top + (*tail ? 2 : 8), 14, 14, cRow());
            if (*tail) menu->drawMenuText(second, x + 6, top + 17, 14, 14, cRow());
            return;
        }
    }
#endif
    int size = 14;
    const char *tail, *end;
    do {
        tail = fitHelpLine(text, first, w - 12, size);
        end = fitHelpLine(tail, second, w - 12, size);
        if (!*end || size == 11) break;
        --size;
    } while (true);
    if (*end) {
        int n = strlen(second);
        if (n >= 3) { second[n - 3] = '.'; second[n - 2] = '.'; second[n - 1] = '.'; }
    }
    menu->drawMenuText(first, x + 6, top + (*tail ? 2 : 8), size, size, cFooter());
    if (*tail) menu->drawMenuText(second, x + 6, top + 17, size, size, cFooter());
}

void Menu::factoryReset() {
    if (GhostWorldRuntime::temporarySettings()) {
        toast("Stop watching");
        return;
    }
    if (gSettings.saveState() == SETTINGS_SAVE_PENDING) {
        mSaveWatch = true;
        toast("Wait for settings save");
        return;
    }
    gCreationExtras.restoreHudDefaults();
    gSettings.resetDefaults();
    requestSettingsSave();
}

void Menu::scheduleSettingsSave() { requestSettingsSave(); }

void Menu::hide() {
    mShown = false;
    mHideAfterDraw = false;
    if (gSettings.hasPendingChanges()) {
        requestSettingsSave();
    }
}

void Menu::pollSettingsSave() {
    // Polling can restage an acknowledged save or retry. Keep editor previews
    // out of that snapshot until Keep or Cancel releases input.
    if (mShown && mTabs[mCurTab]->grabsInput()) return;
    if (mSaveDeferred && !GhostWorldRuntime::temporarySettings()) requestSettingsSave();

    SettingsSaveState st = gSettings.pollSave();
    if (!mSaveWatch) {
        return;
    }

    if (st == SETTINGS_SAVE_PENDING) {
        // Hold the "saving" message up rather than letting it time out.
        mToastFrames = kToastFrames;
        return;
    }

    mSaveWatch = false;
    switch (st) {
    case SETTINGS_SAVE_OK:
        // A guarded IL start can be cancelled while its first settings write
        // is in flight. Persist the restored value instead of acknowledging a
        // stale snapshot and leaving the dirty correction only in RAM.
        if (gSettings.hasPendingChanges()) {
            requestSettingsSave();
        } else {
            toast("Settings saved");
        }
        break;
    case SETTINGS_SAVE_ERROR: {
        const char *error = settingsStorageError(gSettings.lastError());
        if (error) {
            snprintf(mToastBuf, sizeof(mToastBuf), "Settings save failed: %s", error);
        } else {
            snprintf(mToastBuf, sizeof(mToastBuf), "Settings save failed (error %lu)",
                     gSettings.lastError());
        }
        mToastFrames = kToastFrames;
        break;
    }
    case SETTINGS_SAVE_TIMEOUT:
        toast("Settings save timed out");
        break;
    default:
        break;
    }
}

bool Menu::suppressesBinds() const {
    if (WarpWheel::promptPending()) return true;
    if (gBinds.wasPressedRaw(BIND_MENU_TOGGLE)) return true;
    if (!mShown) return false;
    if (searchActive()) return true;
    const u16 held = JUTGamePad::mPadStatus[0].mButton;
    if (searchAvailable() && (held & gBinds.get(BIND_MENU_SEARCH))) return true;
    return (held & (JUTGamePad::L | JUTGamePad::R)) != 0 ||
           mTabs[mCurTab]->suppressesBinds();
}

void Menu::update(TMarioGamePad *pad) {
    updateAchievementBanner();

    // Toast bookkeeping runs whether or not the menu is open -- the save it
    // reports is normally started by the menu closing.
    if (mToastFrames > 0) {
        mToastFrames--;
    }
    pollSettingsSave();
    if (const char *message = LayoutProfiles::poll()) toast(message);
    StageTargets::service(this);

    if (WarpWheel::promptShown()) {
        mCRepeatFrames = 0;
        return;
    }

    if (mShown && searchActive()) {
        updateSearch(pad);
        return;
    }

    // A tab recording a button combo owns the pad outright: the close combo and
    // the tab-switch buttons are all bindable, so nothing else may look at them.
    if (mShown && mTabs[mCurTab]->grabsInput()) {
        mCRepeatFrames = 0;
        mTabs[mCurTab]->update(this, pad);
        return;
    }

    if (gBinds.wasPressedRaw(BIND_MENU_TOGGLE)) {
#if TIMEWARP_LIVE_RACING
        if (!mShown && LiveRace::status().active && WarpWheel::requestOnlineMenu()) return;
#endif
        mShown = !mShown;
        if (mShown) mTabs[mCurTab]->focus();
        // Closing with edits pending writes them back to the SD card. Gated on
        // dirty() so merely opening and closing the menu never touches storage.
        if (!mShown && (gSettings.hasPendingChanges())) {
            requestSettingsSave();
        }
        return;
    }
    if (!mShown) {
        mCRepeatFrames = 0;
        return;
    }
    if (searchShortcut(pad)) return;  // also L/R tab switching

    mTabs[mCurTab]->update(this, pad);
}

void Menu::draw(J2DOrthoGraph *ortho) {
    mOrtho = ortho;  // used by fillBox() to re-enter 2D state
    if (!mShown) {
        if (PracticeSession::hideHud()) return;
        Ghost::draw(this);
        gInputDisplay.draw(this);
        gMetadataDisplay.draw(this);
        gQftDisplay.beginOverlayFrame();
        const bool showAttempt = PracticeSession::attemptLabelVisible();
        if (showAttempt || (!PracticeSession::assisted() && !gQFTTimer.practiceAssisted()))
            SectionHistoryDisplay::draw(this, !SplitStats::draw(this));
        if (showAttempt) gQftDisplay.drawTasFallback(this);
        gAttemptCounter.draw(this);
        gCreationExtras.draw(this);
        MovementTimingDisplay::draw(this);
        WallkickDisplay::draw(this);
        MovementDisplay::draw(this);
        drawToast();  // still visible with the menu closed
        drawAchievementBanner(this);
        bgmStatsDraw(this);
        return;
    }

    if (mTabs[mCurTab]->fullScreen()) {
        mTabs[mCurTab]->draw(this, 0, 0, 640, 480);
        drawToast();
        drawAchievementBanner(this);
        return;
    }

    drawGuidebook(ortho);
}


// =====================================================================
// Global instance
// =====================================================================

Menu *gMenu = nullptr;

#if TIMEWARP_LIVE_RACING
// Keep the original constructor and timer-facing render helpers fixed.
#pragma clang section text=""
#endif
void menuInit() {
    gMenu = new (sMenuBuf) Menu();
    gMenu->mHideAfterDraw = false;
    // Not in the constructor: its frozen input precedes timer-facing helpers.
    sMenuRuntime.search = {};
#if MOONSHINE_GHOST_TRACE && MOONSHINE_GHOST_TRACE_CONTROL
    reinterpret_cast<NestedMenuTab*>(sMenuRuntime.systemHub)->appendChild(new (sMenuRuntime.replayTest) ReplayTestTab());
#endif
#if TIMEWARP_LIVE_RACING
    static_assert(Menu::kMaxTabs >= 10, "online tab exceeds debug menu capacity");
    gMenu->mTabs[gMenu->mNumTabs++] = new (sMenuRuntime.online) OnlineTab();
#endif
}

// Emit new callers after the fixed timer-facing menu helpers.
#include "ghost_visual_menu.inc"

#pragma clang section text="" rodata="" data="" bss=""
#include "menu_sounds.inc"
#include "menu_search.inc"
#include "menu_theme.inc"

void Menu::drawMovieToast() {
    J2DOrthoGraph ortho(0, 0, 640, 480);
    ortho.setup2D();
    J2DOrthoGraph *previous = mOrtho;
    mOrtho = &ortho;
    drawToast();
    mOrtho = previous;
    --mToastFrames;
}

void Menu::drawReplayMarker(J2DOrthoGraph *ortho,bool sourceTas) {
    J2DOrthoGraph *previous=mOrtho;mOrtho=ortho;
    const char *label=sourceTas?"REPLAY - TAS":"REPLAY";
    const int text=Menu::textWidth(label,13),width=text+16,x=(640-width)/2;
    fillBox(x,414,width,23,JUtility::TColor(241,199,81,255));
    fillBox(x+1,415,width-2,21,JUtility::TColor(24,67,54,255));
    drawText(label,(640-text)/2,419,13,13,JUtility::TColor(255,247,213,255));
    mOrtho=previous;
}
