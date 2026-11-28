#include "susamune/replay_session.hxx"
#include "susamune/ghost_replay_test.hxx"
#include "susamune/hoverless.hxx"
#include "susamune/ghost_fludd.hxx"
#include "susamune/practice_session.hxx"
#include "susamune/iling.hxx"
#include "susamune/features.hxx"
#include "susamune/stage_transition.hxx"
#include "susamune/finish_breakdown.hxx"
#if TIMEWARP_LIVE_RACING
#include "susamune/live_race.hxx"
#endif

#include "Dolphin/OS.h"
#include "Dolphin/mem.h"
#include "Dolphin/printf.h"
#include "Dolphin/string.h"
#include "SMS/MSound/MSBGM.hxx"
#include "SMS/Manager/FlagManager.hxx"
#include "SMS/Manager/ItemManager.hxx"
#include "SMS/MapObj/MapObjBase.hxx"
#include "SMS/Player/Mario.hxx"
#include "SMS/Player/Watergun.hxx"
#include "SMS/System/Application.hxx"
#include "susamune/actions.hxx"
#include "susamune/addresses.hxx"
#include "susamune/creation_extras.hxx"
#include "susamune/ghost.hxx"
#include "susamune/ghost_format.h"
#include "susamune/menu.hxx"
#include "susamune/mem2_map.h"
#include "susamune/packed_text.hxx"
#include "susamune/qft_timer.hxx"
#include "susamune/records.hxx"
#include "susamune/settings.hxx"
#include "susamune/split_stats.hxx"
#include "susamune/stage_loader.hxx"
#include "susamune/susamune_cfg.h"
#if IS_EMULATOR
#include "susamune/emulator_persistence.hxx"
#endif
#include "susamune/warp_wheel.hxx"

extern "C" void susamuneILCardSave(TFlagManager *, JSUMemoryOutputStream *);

namespace {
#if TIMEWARP_LIVE_RACING
LevelWarp::Dest sOnlineStart;
int sOnlineEntry;
bool sOnlineStartValid;
#endif

typedef JUtility::TColor Color;

enum FinishKind {
    FINISH_SHINE,
    FINISH_TRANSITION,
    FINISH_PLANT,
    FINISH_DEATH,
    FINISH_BOWSER,
};

enum EntryGroup {
    GROUP_BIANCO,
    GROUP_RICCO,
    GROUP_GELATO,
    GROUP_PINNA,
    GROUP_SIRENA,
    GROUP_NOKI,
    GROUP_PIANTA,
    GROUP_AIRSTRIP,
    GROUP_CORONA,
    GROUP_DELFINO,
    GROUP_ANY_PERCENT,
    GROUP_COUNT,
};

enum EntryFlags {
    ENTRY_NONE         = 0,
    ENTRY_CLEAR_RESULT = 1 << 0,
    ENTRY_CLEAR_NEXT   = 1 << 1,
    ENTRY_PB_OVERRIDE  = 1 << 2,
    ENTRY_CARRY_OVERLAY = 1 << 3,
    ENTRY_ACCEPT_PREREQ = 1 << 4,
    ENTRY_PLAZA         = 1 << 5,
    ENTRY_FLAG_MASK     = 0x3F,
};

enum RejectionCause {
    REJECT_PRACTICE,
    REJECT_INTRO_SKIP,
    REJECT_FAST_FORWARD,
    REJECT_TAS,
    REJECT_SECRET_FLUDD,
    REJECT_POSITION_LOAD,
    REJECT_GHOST_WATCH,
    REJECT_CHILD_RETRY,
    REJECT_DIFFERENT_START,
    REJECT_HOVER,
    REJECT_PROFILE_CHANGED,
};

struct Entry {
    LevelWarp::Dest start;
    u8 result;
    u8 flags;
    u8 prerequisite;
};

struct OverlayFlag {
    u32 id;
    u8 original;
    u8 temporary;
    u8 useBool;
    u8 pad;
};

const u8 kNoShine = 0xFF;
#define ENTRY_STATE(finish, flags) (((finish) << 6) | (flags))

#define RAW(label, area, episode, parent, finish, result, group, flags, prerequisite) \
    {{area, episode, parent}, result, ENTRY_STATE(finish, flags), prerequisite},
#define SHINE(label, area, episode, parent, id, group) \
    RAW(label, area, episode, parent, FINISH_SHINE, id, group, ENTRY_NONE, kNoShine)
#define SHINE_SET(label, area, episode, parent, id, group, required) \
    RAW(label, area, episode, parent, FINISH_SHINE, id, group, \
        ENTRY_CARRY_OVERLAY, required)
#define SHINE_SET_ALIAS(label, area, episode, parent, id, group, required) \
    RAW(label, area, episode, parent, FINISH_SHINE, id, group, \
        ENTRY_CARRY_OVERLAY | ENTRY_ACCEPT_PREREQ, required)
#define SHINE_CLEAR(label, area, episode, parent, id, group) \
    RAW(label, area, episode, parent, FINISH_SHINE, id, group, \
        ENTRY_CLEAR_RESULT, kNoShine)
#define SHINE_CLEAR_SET(label, area, episode, parent, id, group, required) \
    RAW(label, area, episode, parent, FINISH_SHINE, id, group, \
        ENTRY_CLEAR_RESULT, required)
#define SHINE_FULL(label, area, episode, parent, id, group) \
    RAW(label, area, episode, parent, FINISH_SHINE, id, group, \
        ENTRY_CLEAR_RESULT | ENTRY_CARRY_OVERLAY, kNoShine)
#define PINNA_EYG(label, slot) \
    RAW(label, 5, 2, 2, FINISH_SHINE, 35, GROUP_PINNA, \
        ENTRY_CLEAR_RESULT | ENTRY_PB_OVERRIDE | ENTRY_CARRY_OVERLAY, slot)
#define SHINE_INSIDE(label, area, episode, parent, id, group, slot) \
    RAW(label, area, episode, parent, FINISH_SHINE, id, group, \
        ENTRY_CLEAR_RESULT | ENTRY_PB_OVERRIDE, slot)
#define SHINE_ROUTE(label, area, episode, parent, id, group, slot) \
    RAW(label, area, episode, parent, FINISH_SHINE, id, group, \
        ENTRY_CLEAR_RESULT | ENTRY_PB_OVERRIDE, slot)
#define SHINE_SECRET(label, area, episode, parent, id, group, slot) \
    RAW(label, area, episode, parent, FINISH_SHINE, id, group, \
        ENTRY_CLEAR_RESULT | ENTRY_PB_OVERRIDE | ENTRY_CARRY_OVERLAY, slot)
#define SHINE_FULL_REDS(label, area, episode, parent, id, group, slot, required) \
    RAW(label, area, episode, parent, FINISH_SHINE, id, group, \
        ENTRY_CLEAR_RESULT | ENTRY_PB_OVERRIDE | ENTRY_CARRY_OVERLAY, slot)
#define PLAZA(label, source, scenario, finish, result, slot) \
    RAW(label, TGameSequence::AREA_DOLPIC, scenario, source, finish, result, \
        GROUP_ANY_PERCENT, ENTRY_PLAZA | ENTRY_PB_OVERRIDE, slot)

// The display order is also the menu's group order. Shine ids are retail
// TShine event ids; unlike scene ids they distinguish episode, bonus and
// 100-coin Shines that can all be collected in the same stage.
constexpr Entry kEntries[] = {
#include "iling_entries.inc"
};

#undef SHINE
#undef SHINE_SET
#undef SHINE_SET_ALIAS
#undef SHINE_CLEAR
#undef SHINE_CLEAR_SET
#undef SHINE_FULL
#undef PINNA_EYG
#undef SHINE_INSIDE
#undef SHINE_ROUTE
#undef SHINE_SECRET
#undef SHINE_FULL_REDS
#undef PLAZA
#undef RAW
#undef ENTRY_STATE

const int kEntryCount = sizeof(kEntries) / sizeof(kEntries[0]);
const int kSecretOnlyPbSlotFirst = 70;
const int kSecretOnlyPbSlotLast = 79;
constexpr bool isSecretOnlyPbSlot(int slot) {
    return slot >= kSecretOnlyPbSlotFirst &&
           slot <= kSecretOnlyPbSlotLast;
}
constexpr u8 kGroupFirst[GROUP_COUNT] = {
    0, 13, 25, 38, 52, 65, 78, 90, 92, 94, 110
};
// Appended catalogue entries are projected beside their course without
// changing the byte ids already stored in playlists.
constexpr u8 kMenuGroupFirst[GROUP_COUNT] = {
    0, 15, 28, 43, 59, 74, 88, 101, 103, 105, 121
};
const int kGeneratedLabelCount = 90;
const int kRegularLabelSize = 18;
// Fixed-width names and computed suffix offsets cost less than lookup tables.
constexpr char kRegularGroupNames[] =
    "Bianco\0Ricco\0\0Gelato\0Pinna\0\0Sirena\0Noki\0\0\0Pianta";
constexpr char kRegularShortGroupNames[] =
    "BH\0RH\0GB\0PP\0SB\0NB\0PV";
constexpr char kHundredGroupLetters[] = "BRGPSNV";
constexpr char kMenuGroupNames[] =
    "BIANCO\0RICCO\0GELATO\0PINNA\0SIRENA\0NOKI\0PIANTA\0"
    "AIRSTRIP\0CORONA\0DELFINO\0PLAZA MOVEMENT";
constexpr u8 kMenuGroupOffsets[] = {0, 7, 13, 20, 26, 33, 38, 45, 54, 61, 69};
static_assert(sizeof(kMenuGroupOffsets) == GROUP_COUNT,
              "IL menu group labels changed");
static_assert(sizeof(kMenuGroupFirst) == GROUP_COUNT,
              "IL menu group starts changed");
constexpr char kRegularSuffixes[] =
    "\0\0\0\0 Reds\0 (Full)\0 (Secret)\0 (Race)";
constexpr char kRegularLabelFormats[] =
    "%s %d%s\0%s 100 (E%d)\0%s Hidden";
enum LabelFormatOffset {
    LABEL_FORMAT_NORMAL = 0,
    LABEL_FORMAT_HUNDRED = 8,
    LABEL_FORMAT_HIDDEN = 21,
};
constexpr char *appendLabel(char *out, const char *text) {
    while (*text) {
        *out++ = *text++;
    }
    return out;
}

constexpr const char *regularGroupName(int group) {
    return kRegularGroupNames + group * 7;
}

constexpr int regularSuffixType(int flags) {
    // A replay-only clear does not change the visible route name.
    if (flags == ENTRY_CLEAR_RESULT) return 0;
    return ((flags >> 3) & 1) + (flags & 1) + ((flags >> 2) & 1) +
           3 * ((flags >> 4) & 1);
}

constexpr const char *regularSuffix(int flags) {
    const int type = regularSuffixType(flags);
    return kRegularSuffixes + type * (type + 3);
}

constexpr void makeRegularLabel(int group, int episode, int result, int flags,
                                char *label) {
    char *out = appendLabel(label, regularGroupName(group));
    *out++ = ' ';
    if (result >= 100) {
        out = appendLabel(out, "100 (E");
        *out++ = '1' + episode;
        *out++ = ')';
    } else if (flags == ENTRY_NONE && result % 10 == 9) {
        out = appendLabel(out, "Hidden");
    } else {
        *out++ = '1' + episode;
        out = appendLabel(out, regularSuffix(flags));
    }
    *out = '\0';
}

constexpr bool sameLabel(const char *a, const char *b) {
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

constexpr int regularDisplayEpisode(int parent, int result, int group,
                                    int flags) {
    // Bianco 2 deliberately practices in physical Bianco 1.
    return group == GROUP_BIANCO && result == 1 && parent == 0 &&
                   flags == ENTRY_NONE
               ? 1
               : parent;
}

constexpr bool verifyRegularLabel(const char *expected, int parent, int result,
                                  int group, int flags) {
    if (group >= GROUP_AIRSTRIP) {
        return true;
    }
    const int derivedGroup = result >= 100 ? result - 100 : result / 10;
    if (derivedGroup != group) {
        return false;
    }
    char generated[kRegularLabelSize] = {};
    makeRegularLabel(derivedGroup,
                     regularDisplayEpisode(parent, result, group, flags),
                     result, flags, generated);
    return sameLabel(expected, generated);
}

#define RAW(label, area, episode, parent, finish, result, group, flags, prerequisite) \
    static_assert(verifyRegularLabel(label, parent, result, group, flags), \
                  "IL label does not match its generated form");
#define SHINE(label, area, episode, parent, id, group) \
    RAW(label, area, episode, parent, FINISH_SHINE, id, group, ENTRY_NONE, kNoShine)
#define SHINE_SET(label, area, episode, parent, id, group, required) \
    RAW(label, area, episode, parent, FINISH_SHINE, id, group, \
        ENTRY_CARRY_OVERLAY, required)
#define SHINE_SET_ALIAS(label, area, episode, parent, id, group, required) \
    RAW(label, area, episode, parent, FINISH_SHINE, id, group, \
        ENTRY_CARRY_OVERLAY | ENTRY_ACCEPT_PREREQ, required)
#define SHINE_CLEAR(label, area, episode, parent, id, group) \
    RAW(label, area, episode, parent, FINISH_SHINE, id, group, \
        ENTRY_CLEAR_RESULT, kNoShine)
#define SHINE_CLEAR_SET(label, area, episode, parent, id, group, required) \
    RAW(label, area, episode, parent, FINISH_SHINE, id, group, \
        ENTRY_CLEAR_RESULT, required)
#define SHINE_FULL(label, area, episode, parent, id, group) \
    RAW(label, area, episode, parent, FINISH_SHINE, id, group, \
        ENTRY_CLEAR_RESULT | ENTRY_CARRY_OVERLAY, kNoShine)
#define PINNA_EYG(label, slot) \
    static_assert(sameLabel(label, "Pinna Park EYG"), \
                  "Pinna EYG label changed");
#define SHINE_INSIDE(label, area, episode, parent, id, group, slot) \
    static_assert((slot) == 52 || (slot) == 122 || (slot) == 123, \
                  "inside IL slot changed");
#define SHINE_ROUTE(label, area, episode, parent, id, group, slot) \
    RAW(label, area, episode, parent, FINISH_SHINE, id, group, \
        ENTRY_CLEAR_RESULT | ENTRY_PB_OVERRIDE, slot)
#define SHINE_SECRET(label, area, episode, parent, id, group, slot) \
    RAW(label, area, episode, parent, FINISH_SHINE, id, group, \
        ENTRY_CLEAR_RESULT | ENTRY_PB_OVERRIDE | ENTRY_CARRY_OVERLAY, slot)
#define SHINE_FULL_REDS(label, area, episode, parent, id, group, slot, required) \
    static_assert((slot) >= 126 && (slot) <= 135 && (required) < 70, \
                  "Full Reds identity changed");
#define PLAZA(label, source, scenario, finish, result, slot) \
    RAW(label, TGameSequence::AREA_DOLPIC, scenario, source, finish, result, \
        GROUP_ANY_PERCENT, ENTRY_PLAZA | ENTRY_PB_OVERRIDE, slot)

#include "iling_entries.inc"

#undef SHINE
#undef SHINE_SET
#undef SHINE_SET_ALIAS
#undef SHINE_CLEAR
#undef SHINE_CLEAR_SET
#undef SHINE_FULL
#undef PINNA_EYG
#undef SHINE_INSIDE
#undef SHINE_ROUTE
#undef SHINE_SECRET
#undef SHINE_FULL_REDS
#undef PLAZA
#undef RAW

#define ENTRY_LABEL(group, label) ENTRY_LABEL_I(group, label)
#define ENTRY_LABEL_I(group, label) ENTRY_LABEL_##group(label)
#define ENTRY_LABEL_GROUP_BIANCO(label)
#define ENTRY_LABEL_GROUP_RICCO(label)
#define ENTRY_LABEL_GROUP_GELATO(label)
#define ENTRY_LABEL_GROUP_PINNA(label)
#define ENTRY_LABEL_GROUP_SIRENA(label)
#define ENTRY_LABEL_GROUP_NOKI(label)
#define ENTRY_LABEL_GROUP_PIANTA(label)
#define ENTRY_LABEL_GROUP_AIRSTRIP(label) label "\0"
#define ENTRY_LABEL_GROUP_CORONA(label) label "\0"
#define ENTRY_LABEL_GROUP_DELFINO(label) label "\0"
#define ENTRY_LABEL_GROUP_ANY_PERCENT(label) label "\0"
#define SHINE(label, area, episode, parent, id, group) ENTRY_LABEL(group, label)
#define SHINE_SET(label, area, episode, parent, id, group, required) ENTRY_LABEL(group, label)
#define SHINE_SET_ALIAS(label, area, episode, parent, id, group, required) ENTRY_LABEL(group, label)
#define SHINE_CLEAR(label, area, episode, parent, id, group) ENTRY_LABEL(group, label)
#define SHINE_CLEAR_SET(label, area, episode, parent, id, group, required) ENTRY_LABEL(group, label)
#define SHINE_FULL(label, area, episode, parent, id, group) ENTRY_LABEL(group, label)
#define PINNA_EYG(label, slot) ENTRY_LABEL(GROUP_PINNA, label)
#define SHINE_INSIDE(label, area, episode, parent, id, group, slot) \
    ENTRY_LABEL(group, label)
#define SHINE_ROUTE(label, area, episode, parent, id, group, slot) \
    ENTRY_LABEL(group, label)
#define SHINE_SECRET(label, area, episode, parent, id, group, slot) ENTRY_LABEL(group, label)
#define SHINE_FULL_REDS(label, area, episode, parent, id, group, slot, required)
#define PLAZA(label, source, scenario, finish, result, slot) label "\0"
#define RAW(label, area, episode, parent, finish, result, group, flags, prerequisite) \
    ENTRY_LABEL(group, label)

const char kLiteralEntryLabels[] =
#include "iling_entries.inc"
    ;

constexpr char kLiteralShortLabels[] =
    "AS1\0ASR\0CM\0BOW\0DCS\0PAC\0DSL\0LIL\0GRS\0LHS\0BG1\0BG2\0LB\0RB\0"
    "CHK\0SG\0D100\0UB\0BS\0GB\0BP\0DSM\0TS\0GP\0PE\0HS\0RE\0B2E\0"
    "SE\0NE\0CE\0GGBS\0GE\0PPE";

constexpr int packedLabelCount(const char *pool, u32 bytes) {
    int count = 1;
    for (u32 i = 0; i + 1 < bytes; i++) {
        if (!pool[i]) count++;
    }
    return count;
}

#undef SHINE
#undef SHINE_SET
#undef SHINE_SET_ALIAS
#undef SHINE_CLEAR
#undef SHINE_CLEAR_SET
#undef SHINE_FULL
#undef PINNA_EYG
#undef SHINE_INSIDE
#undef SHINE_ROUTE
#undef SHINE_SECRET
#undef SHINE_FULL_REDS
#undef PLAZA
#undef RAW
#undef ENTRY_LABEL_GROUP_BIANCO
#undef ENTRY_LABEL_GROUP_RICCO
#undef ENTRY_LABEL_GROUP_GELATO
#undef ENTRY_LABEL_GROUP_PINNA
#undef ENTRY_LABEL_GROUP_SIRENA
#undef ENTRY_LABEL_GROUP_NOKI
#undef ENTRY_LABEL_GROUP_PIANTA
#undef ENTRY_LABEL_GROUP_AIRSTRIP
#undef ENTRY_LABEL_GROUP_CORONA
#undef ENTRY_LABEL_GROUP_DELFINO
#undef ENTRY_LABEL_GROUP_ANY_PERCENT
#undef ENTRY_LABEL_I
#undef ENTRY_LABEL

// Secret and Reds entries share child scenes. Keep PB identity, rather than
// scene identity, as the discriminator for no-FLUDD eligibility.
#define RAW(label, area, episode, parent, finish, result, group, flags, prerequisite) \
    static_assert(!isSecretOnlyPbSlot(                                          \
                      ((flags) & ENTRY_PB_OVERRIDE) ? (prerequisite) : (result)), \
                  "non-Secret IL entered the Secret-only PB slot range");
#define SHINE(label, area, episode, parent, id, group) \
    RAW(label, area, episode, parent, FINISH_SHINE, id, group, ENTRY_NONE, kNoShine)
#define SHINE_SET(label, area, episode, parent, id, group, required) \
    RAW(label, area, episode, parent, FINISH_SHINE, id, group, \
        ENTRY_CARRY_OVERLAY, required)
#define SHINE_SET_ALIAS(label, area, episode, parent, id, group, required) \
    RAW(label, area, episode, parent, FINISH_SHINE, id, group, \
        ENTRY_CARRY_OVERLAY | ENTRY_ACCEPT_PREREQ, required)
#define SHINE_CLEAR(label, area, episode, parent, id, group) \
    RAW(label, area, episode, parent, FINISH_SHINE, id, group, \
        ENTRY_CLEAR_RESULT, kNoShine)
#define SHINE_CLEAR_SET(label, area, episode, parent, id, group, required) \
    RAW(label, area, episode, parent, FINISH_SHINE, id, group, \
        ENTRY_CLEAR_RESULT, required)
#define SHINE_FULL(label, area, episode, parent, id, group) \
    RAW(label, area, episode, parent, FINISH_SHINE, id, group, \
        ENTRY_CLEAR_RESULT | ENTRY_CARRY_OVERLAY, kNoShine)
#define PINNA_EYG(label, slot) \
    RAW(label, 5, 2, 2, FINISH_SHINE, 35, GROUP_PINNA, \
        ENTRY_CLEAR_RESULT | ENTRY_PB_OVERRIDE | ENTRY_CARRY_OVERLAY, slot)
#define SHINE_INSIDE(label, area, episode, parent, id, group, slot) \
    RAW(label, area, episode, parent, FINISH_SHINE, id, group, \
        ENTRY_CLEAR_RESULT | ENTRY_PB_OVERRIDE, slot)
#define SHINE_ROUTE(label, area, episode, parent, id, group, slot) \
    RAW(label, area, episode, parent, FINISH_SHINE, id, group, \
        ENTRY_CLEAR_RESULT | ENTRY_PB_OVERRIDE, slot)
#define SHINE_SECRET(label, area, episode, parent, id, group, slot) \
    static_assert(isSecretOnlyPbSlot(slot), \
                  "Secret-only IL left its reserved PB slot range");
#define SHINE_FULL_REDS(label, area, episode, parent, id, group, slot, required) \
    static_assert(!isSecretOnlyPbSlot(slot), \
                  "Full Reds entered the Secret-only PB slot range");
#define PLAZA(label, source, scenario, finish, result, slot) \
    RAW(label, TGameSequence::AREA_DOLPIC, scenario, source, finish, result, \
        GROUP_ANY_PERCENT, ENTRY_PLAZA | ENTRY_PB_OVERRIDE, slot)

#include "iling_entries.inc"

#undef SHINE
#undef SHINE_SET
#undef SHINE_SET_ALIAS
#undef SHINE_CLEAR
#undef SHINE_CLEAR_SET
#undef SHINE_FULL
#undef PINNA_EYG
#undef SHINE_INSIDE
#undef SHINE_ROUTE
#undef SHINE_SECRET
#undef SHINE_FULL_REDS
#undef PLAZA
#undef RAW

const u8 kPlazaStoryHigh[10] = {0x00, 0x10, 0xF0, 0xF0, 0xF0,
                                0x30, 0xF0, 0xF0, 0xF0, 0xF0};
const int kPbSlotCount = SUSAMUNE_ILING_PB_SLOT_COUNT;
const char kHoverlessProfileName[] = "Hoverless";
const int kEntryGelato4Inside = 31;
const int kEntryGelatoGbs = 121;
const int kEntryFullRedsFirst = 122;
const int kEntryFullRedsLast = 131;
const int kEntryPinnaEyg = 46;
const int kEntryPinna8 = 50;
const u8 kPinnaEygParentEpisode = 2;
const int kEntrySirena8 = 63;
const int kEntryNoki3Inside = 67;
const int kEntryNoki4Eel = 69;
const int kEntryCorona = 92;
const int kEntryBowser = 93;
static_assert(kEntries[kEntryGelato4Inside].prerequisite == 123,
              "Gelato 4 Inside entry moved");
static_assert(kEntries[kEntryPinnaEyg].start.area ==
                      TGameSequence::AREA_PINNABEACH &&
                  kEntries[kEntryPinnaEyg].start.gameInt3 ==
                      kPinnaEygParentEpisode &&
                  kEntries[kEntryPinnaEyg].prerequisite == 121,
              "Pinna EYG entry moved");
static_assert(kEntries[kEntryPinna8].start.area ==
                      TGameSequence::AREA_PINNAPARCO &&
                  kEntries[kEntryPinna8].start.episode == 5 &&
                  kEntries[kEntryPinna8].start.gameInt3 == 7 &&
                  kEntries[kEntryPinna8].result == 37 &&
                  (kEntries[kEntryPinna8].flags & ENTRY_CLEAR_RESULT),
              "Pinna 8 entry moved");
static_assert(kEntries[kEntrySirena8].start.area == 7 &&
                  kEntries[kEntrySirena8].start.episode == 4 &&
                  kEntries[kEntrySirena8].start.gameInt3 == 7 &&
                  kEntries[kEntrySirena8].result == 47 &&
                  !(kEntries[kEntrySirena8].flags & ENTRY_PB_OVERRIDE),
              "Sirena 8 hotel start moved");
static_assert(kEntries[kEntryNoki3Inside].start.area == 0x2C &&
              kEntries[kEntryNoki3Inside].result == 52,
              "Noki 3 Inside entry moved");
static_assert(kEntries[kEntryNoki4Eel].prerequisite == 122,
              "Noki 4 Eel entry moved");
static_assert(kEntries[kEntryGelatoGbs].start.area == 4 &&
                  kEntries[kEntryGelatoGbs].start.episode == 0 &&
                  kEntries[kEntryGelatoGbs].start.gameInt3 == 0 &&
                  kEntries[kEntryGelatoGbs].result == 27 &&
                  (kEntries[kEntryGelatoGbs].flags & ENTRY_FLAG_MASK) ==
                      (ENTRY_CLEAR_RESULT | ENTRY_PB_OVERRIDE) &&
                  kEntries[kEntryGelatoGbs].prerequisite == 125,
              "Gelato GBS entry moved");
static_assert(kEntries[kEntryCorona].result == 119 &&
              kEntries[kEntryBowser].result == 124,
              "Corona entries moved");
const u8 kAnyPercentTheorySlots[] = {
    1, 2, 3, 4, 5, 6,                  // Bianco 2-7
    125, 26,                           // Gelato GBS, 7
    10, 11, 12, 13, 14, 15, 16,       // Ricco 1-7
    60, 65, 62, 61, 64, 63, 66,       // Pianta 1-7
    30, 31, 32, 33, 121, 36,           // Pinna 1-4, EYG, 7
    40, 41, 42, 43, 44, 45, 46,       // Sirena 1-7
    50, 51, 52, 53, 54, 55, 56,       // Noki 1-7
    119,                               // Corona
    80, 81, 82, 83, 84, 85, 108, 109, 120, 110, 111,
    86,                                // Airstrip 1
};
const u32 kPinnaUnlockFlag = 0x10389;
const u32 kYoshiUnlockedFlag = 0x1038F;
const u32 kPostCoronaFlag = 0x103AE;
const u32 kPinna4ShineFlag = 0x10021;
const int kOverlayFlagCount = 2;
const int kBannerFrames = 180;
const int kRecentCount = 5;
const int kShineFanfareDelay = 1;
const u32 kPbSaveTimeoutFrames = 300;
const u32 kPbRetryDelayFrames = 300;

static_assert(sizeof(Entry) == 6, "ILing entry layout changed");
static_assert(kEntryCount == 134, "ILing entry count changed");
static_assert(kEntryCount <= 0x100, "recent IL entry index exceeds u8");
static_assert(sizeof(kAnyPercentTheorySlots) == 55,
              "Any% theory route changed");
static_assert(sizeof(kAnyPercentTheorySlots) * SUSAMUNE_ILING_PB_MAX_QF <=
                  (0x7fffffffu / 1001u - 1u) * 120u,
              "Any% theory time exceeds its display range");
static_assert(kGroupFirst[GROUP_AIRSTRIP] == kGeneratedLabelCount,
              "generated IL label range changed");
static_assert(packedLabelCount(kLiteralShortLabels,
                              sizeof(kLiteralShortLabels)) ==
                  kEntryCount - kGeneratedLabelCount -
                      (kEntryFullRedsLast - kEntryFullRedsFirst + 1),
              "short IL label table changed");

struct AttemptState {
    bool running;
    bool ready;
    bool carryRestorePending;
    bool transitionPending;
    bool recordsEligible;
    bool childRetryContinuation;
    bool nativeIgt;
    bool havePlazaStoryFlags;
    u8 plazaStoryFlags;
    u8 overlayCount;
    u8 assistReasons;
    bool awaitingStageSetup;
    OverlayFlag overlayFlags[kOverlayFlagCount];
    LevelWarp::Dest start;
    u8 finish;
    bool secretOnly;
    u8 rejectionCause;
    u8 alternateStart;
    int selectedEntry; // Disarmed secrets retain only their retry mode.
    u32 serial;
};

static_assert(sizeof(AttemptState) == 44, "IL attempt sidecar layout changed");

struct SavedAttemptData {
    AttemptState attempt;
    s32 secondNozzleFlag;
    s32 bowserNozzleFlag;
    u8 secondNozzle;
    bool pinnaEygRestart;
    bool temporaryRocket;
    bool bowserShieldPending;
    bool bowserShieldActive;
    u8 reserved[7];
};
static_assert(sizeof(SavedAttemptData) == sizeof(ILing::SavestateData),
              "IL savestate sidecar layout changed");

#if IS_EMULATOR
#define sPbProfiles (*reinterpret_cast<s32 (*)[SUSAMUNE_ILING_PROFILE_COUNT] \
                                            [SUSAMUNE_ILING_PB_MAX_SLOTS]>( \
    SUSAMUNE_DOLPHIN_PB_LIVE_PPC_BASE))
static_assert(SUSAMUNE_ILING_PROFILE_COUNT * SUSAMUNE_ILING_PB_MAX_SLOTS *
                  sizeof(s32) <= SUSAMUNE_DOLPHIN_PB_LIVE_SIZE,
              "Dolphin live PB mirror exceeds its MEM2 window");
static_assert((SUSAMUNE_DOLPHIN_PB_LIVE_PPC_BASE & 31u) == 0,
              "Dolphin live PB mirror is not cache-line aligned");
#else
#define sPbProfiles (*reinterpret_cast<s32 (*)[SUSAMUNE_ILING_PROFILE_COUNT] \
                                            [SUSAMUNE_ILING_PB_MAX_SLOTS]>( \
    SUSAMUNE_MEM2_PB_LIVE_PPC_BASE))
static_assert(SUSAMUNE_ILING_PROFILE_COUNT * SUSAMUNE_ILING_PB_MAX_SLOTS *
                  sizeof(s32) <= SUSAMUNE_MEM2_PB_LIVE_SIZE,
              "live PB mirror exceeds its MEM2 window");
#endif

struct RuntimeState {
    char customProfileNames[SUSAMUNE_ILING_CUSTOM_NAME_COUNT]
                           [SUSAMUNE_ILING_PROFILE_NAME_SIZE];
    char bannerText[32];
    s32 recentQf[kRecentCount];
    u32 pbSaveSeq;
    u32 pbSaveWaitFrames;
    u32 pbRetryFrames;
    int bannerFrames;
    int fanfareDelay;
    u8 achievementChimeBlockFrames;
    u8 recentEntry[kRecentCount];
    u8 activePbProfile;
    u8 recentCount;
    u8 recentNext;
    bool haveSetupShineCount;
    u8 setupShineCount;
    bool haveSetupMovieFlag;
    bool setupMovieFlag;
    bool rocketEquipPending;
    bool temporaryRocketActive;
    bool bowserNozzleShieldPending;
    bool bowserNozzleShieldActive;
    u8 savedSecondNozzle;
    s32 savedSecondNozzleFlag;
    s32 savedBowserNozzleFlag;
    bool pbBackend;
    bool pbDirty;
    bool pbPending;
    bool pbTimeoutNotified;
    bool haveSavedAttempt;
    bool pinnaEygRestart;
    bool savedPinnaEygRestart;
    bool warpRollbackValid;
    bool warpRollbackPinnaEygRestart;
    u8 warpRollbackFluddSecrets;
    u8 warpRollbackAppliedFluddSecrets;
};

struct ILingRuntime {
    AttemptState attempt;
    AttemptState savedAttempt;
    RuntimeState state;
    char generatedLabel[kRegularLabelSize];
    char generatedShortLabel[6];
};

#define sILingRuntime (*reinterpret_cast<ILingRuntime *>( \
    SUSAMUNE_MEM2_ILING_RUNTIME_PPC_BASE))
static_assert(sizeof(ILingRuntime) <= SUSAMUNE_ILING_RUNTIME_SIZE,
              "IL runtime exceeds its MEM2 window");

#define sAttemptState sILingRuntime.attempt
#define sSavedAttemptState sILingRuntime.savedAttempt
#define sRuntime sILingRuntime.state
#define sGeneratedLabel sILingRuntime.generatedLabel
#define sGeneratedShortLabel sILingRuntime.generatedShortLabel
#define sRunning sAttemptState.running
#define sAttemptReady sAttemptState.ready
#define sCarryRestorePending sAttemptState.carryRestorePending
#define sTransitionPending sAttemptState.transitionPending
#define sRecordsEligible sAttemptState.recordsEligible
#define sChildRetryContinuation sAttemptState.childRetryContinuation
#define sNativeIgt sAttemptState.nativeIgt
#define sHavePlazaStoryFlags sAttemptState.havePlazaStoryFlags
#define sPlazaStoryFlags sAttemptState.plazaStoryFlags
#define sOverlayCount sAttemptState.overlayCount
#define sAssistReasons sAttemptState.assistReasons
#define sAwaitingStageSetup sAttemptState.awaitingStageSetup
#define sOverlayFlags sAttemptState.overlayFlags
#define sAttemptStart sAttemptState.start
#define sFinishKind sAttemptState.finish
#define sSecretOnly sAttemptState.secretOnly
#define sRejectionCause sAttemptState.rejectionCause
#define sAlternateStart sAttemptState.alternateStart
#define sSelectedEntry sAttemptState.selectedEntry
#define sAttemptSerial sAttemptState.serial
#define sCustomPbProfileNames sRuntime.customProfileNames
#define sBannerText sRuntime.bannerText
#define sRecentQf sRuntime.recentQf
#define sPbSaveSeq sRuntime.pbSaveSeq
#define sPbSaveWaitFrames sRuntime.pbSaveWaitFrames
#define sPbRetryFrames sRuntime.pbRetryFrames
#define sBannerFrames sRuntime.bannerFrames
#define sFanfareDelay sRuntime.fanfareDelay
#define sAchievementChimeBlockFrames sRuntime.achievementChimeBlockFrames
#define sRecentEntry sRuntime.recentEntry
#define sActivePbProfile sRuntime.activePbProfile
#define sRecentCount sRuntime.recentCount
#define sRecentNext sRuntime.recentNext
#define sHaveSetupShineCount sRuntime.haveSetupShineCount
#define sSetupShineCount sRuntime.setupShineCount
#define sHaveSetupMovieFlag sRuntime.haveSetupMovieFlag
#define sSetupMovieFlag sRuntime.setupMovieFlag
#define sRocketEquipPending sRuntime.rocketEquipPending
#define sTemporaryRocketActive sRuntime.temporaryRocketActive
#define sBowserNozzleShieldPending sRuntime.bowserNozzleShieldPending
#define sBowserNozzleShieldActive sRuntime.bowserNozzleShieldActive
#define sSavedSecondNozzle sRuntime.savedSecondNozzle
#define sSavedSecondNozzleFlag sRuntime.savedSecondNozzleFlag
#define sSavedBowserNozzleFlag sRuntime.savedBowserNozzleFlag
#define sPbBackend sRuntime.pbBackend
#define sPbDirty sRuntime.pbDirty
#define sPbPending sRuntime.pbPending
#define sPbTimeoutNotified sRuntime.pbTimeoutNotified
#define sHaveSavedAttempt sRuntime.haveSavedAttempt
#define sPinnaEygRestart sRuntime.pinnaEygRestart
#define sSavedPinnaEygRestart sRuntime.savedPinnaEygRestart
#define sWarpRollbackValid sRuntime.warpRollbackValid
#define sWarpRollbackPinnaEygRestart sRuntime.warpRollbackPinnaEygRestart
#define sWarpRollbackFluddSecrets sRuntime.warpRollbackFluddSecrets
#define sWarpRollbackAppliedFluddSecrets \
    sRuntime.warpRollbackAppliedFluddSecrets

const char *defaultCustomProfileName(int index) {
    return index == 0 ? "Custom 1" : "Custom 2";
}

void copyProfileName(char *out, const char *name, const char *fallback) {
    int n = 0;
    if (name) {
        while (n + 1 < SUSAMUNE_ILING_PROFILE_NAME_SIZE && name[n] >= ' ' &&
               name[n] <= '~') {
            out[n] = name[n];
            n++;
        }
    }
    if (n == 0) {
        while (n + 1 < SUSAMUNE_ILING_PROFILE_NAME_SIZE && fallback[n]) {
            out[n] = fallback[n];
            n++;
        }
    }
    out[n] = '\0';
    for (n++; n < SUSAMUNE_ILING_PROFILE_NAME_SIZE; n++) out[n] = '\0';
}

s32 *activePBs() { return sActivePbProfile == SUSAMUNE_HOVERLESS_PROFILE ? Hoverless::values() : sPbProfiles[sActivePbProfile]; }

void reconcileRecordsPBs() {
    if (sActivePbProfile == SUSAMUNE_HOVERLESS_PROFILE) {
        Records::reconcilePBProfiles(Hoverless::values(), SUSAMUNE_ILING_PB_MAX_SLOTS, 1, 0);
        return;
    }
    Records::reconcilePBProfiles(
        &sPbProfiles[0][0], SUSAMUNE_ILING_PB_MAX_SLOTS,
        SUSAMUNE_ILING_PROFILE_COUNT, sActivePbProfile);
}

void resetPBProfiles() {
    sActivePbProfile = 0;
    memset(sPbProfiles, 0xff, sizeof(sPbProfiles));
    for (int i = 0; i < SUSAMUNE_ILING_CUSTOM_NAME_COUNT; i++) {
        copyProfileName(sCustomPbProfileNames[i], nullptr,
                        defaultCustomProfileName(i));
    }
}

void resetPBBackend() {
    sPbBackend = false;
    sPbDirty = false;
    sPbPending = false;
    sPbTimeoutNotified = false;
    sPbSaveSeq = 0;
    sPbSaveWaitFrames = 0;
    sPbRetryFrames = 0;
}

void adoptPBs(const volatile SusamuneCfg *cfg) {
    if (cfg->magic != SUSAMUNE_CFG_MAGIC ||
        cfg->version != SUSAMUNE_CFG_VERSION) {
        return;
    }

    volatile const SusamuneILingProfilesCfg *profiles = &cfg->ilingProfiles;
    if ((cfg->flags & SUSAMUNE_CFG_FLAG_ILING_PROFILES) &&
        profiles->magic == SUSAMUNE_ILING_PROFILE_MAGIC &&
        profiles->version == SUSAMUNE_ILING_PROFILE_VERSION &&
        profiles->profileCount == SUSAMUNE_ILING_PROFILE_COUNT &&
        profiles->slotCount <= SUSAMUNE_ILING_PB_MAX_SLOTS &&
        profiles->nameSize == SUSAMUNE_ILING_PROFILE_NAME_SIZE &&
        profiles->activeProfile < SUSAMUNE_ILING_PROFILE_COUNT) {
        for (int profile = 0; profile < SUSAMUNE_ILING_PROFILE_COUNT;
             profile++) {
            for (u16 slot = 0; slot < profiles->slotCount; slot++) {
                const s32 value = profiles->values[profile][slot];
                if (value >= 0 && value <= SUSAMUNE_ILING_PB_MAX_QF) {
                    sPbProfiles[profile][slot] = value;
                }
            }
        }
        for (int i = 0; i < SUSAMUNE_ILING_CUSTOM_NAME_COUNT; i++) {
            const volatile char *name = profiles->customNames[i];
            copyProfileName(sCustomPbProfileNames[i],
                            const_cast<const char *>(name),
                            defaultCustomProfileName(i));
        }
        sActivePbProfile = profiles->activeProfile;
        sPbSaveSeq = profiles->saveSeq;
        sPbBackend = true;
        return;
    }

    volatile const SusamuneILingPbCfg *pbs = &cfg->ilingPbs;
    if ((cfg->flags & SUSAMUNE_CFG_FLAG_ILING_PBS) &&
        pbs->magic == SUSAMUNE_ILING_PB_MAGIC &&
        pbs->version == SUSAMUNE_ILING_PB_VERSION &&
        pbs->count <= SUSAMUNE_ILING_PB_LEGACY_MAX_SLOTS) {
        for (u16 slot = 0; slot < pbs->count; slot++) {
            const s32 value = pbs->values[slot];
            if (value >= 0 && value <= SUSAMUNE_ILING_PB_MAX_QF) {
                sPbProfiles[0][slot] = value;
            }
        }
        sPbSaveSeq = pbs->saveSeq;
        sPbBackend = true;
        sPbDirty = true;
    }
}

void loadPBs() {
    resetPBBackend();

#if IS_EMULATOR
    SusamuneCfg *cfg = EmulatorPersistence::lock();
    if (cfg) {
        adoptPBs(cfg);
        EmulatorPersistence::unlock();
    }
#else
    volatile SusamuneCfg *cfg = SUSAMUNE_CFG_PPC_PTR;
    DCInvalidateRange((void *)cfg, 32);
    DCInvalidateRange((void *)&cfg->ilingPbs, sizeof(SusamuneILingPbCfg));
    DCInvalidateRange((void *)&cfg->ilingProfiles,
                      sizeof(SusamuneILingProfilesCfg));
    adoptPBs(cfg);
#endif
    Hoverless::adopt(
#if IS_EMULATOR
        cfg
#else
        SUSAMUNE_CFG_PPC_PTR
#endif
    );
    sActivePbProfile = Hoverless::selectedProfile(sActivePbProfile);
    reconcileRecordsPBs();
}

void markPBsDirty() {
    if (sActivePbProfile == SUSAMUNE_HOVERLESS_PROFILE) { Hoverless::dirty(); return; }
    if (sPbBackend) {
        sPbDirty = true;
    }
}

void stagePBSave() {
    if (!sPbBackend || !sPbDirty || sPbPending || sPbRetryFrames != 0) {
        return;
    }

#if IS_EMULATOR
    SusamuneCfg *cfg = EmulatorPersistence::lock();
    if (!cfg) {
        sPbBackend = false;
        return;
    }
    volatile SusamuneILingProfilesCfg *profiles = &cfg->ilingProfiles;
#else
    volatile SusamuneILingProfilesCfg *profiles =
        &SUSAMUNE_CFG_PPC_PTR->ilingProfiles;
#endif
    memcpy((void *)profiles->values, sPbProfiles, sizeof(profiles->values));
    memcpy((void *)profiles->customNames, sCustomPbProfileNames,
           sizeof(profiles->customNames));
    profiles->magic = SUSAMUNE_ILING_PROFILE_MAGIC;
    profiles->version = SUSAMUNE_ILING_PROFILE_VERSION;
    profiles->profileCount = SUSAMUNE_ILING_PROFILE_COUNT;
    profiles->activeProfile = sActivePbProfile < SUSAMUNE_ILING_PROFILE_COUNT ? sActivePbProfile : 0;
    profiles->slotCount = SUSAMUNE_ILING_PB_MAX_SLOTS;
    profiles->nameSize = SUSAMUNE_ILING_PROFILE_NAME_SIZE;
#if IS_EMULATOR
    sPbSaveSeq = EmulatorPersistence::commit();
#else
    DCStoreRange((void *)profiles->values,
                 sizeof(profiles->values) + sizeof(profiles->customNames));

    sPbSaveSeq++;
    profiles->saveSeq = sPbSaveSeq;
    DCStoreRange((void *)profiles, 32);
#endif

    sPbDirty = false;
    sPbPending = true;
    sPbTimeoutNotified = false;
    sPbSaveWaitFrames = 0;
}

void servicePBSave() {
    if (!sPbPending && sPbRetryFrames != 0) {
        sPbRetryFrames--;
    }
    if (sPbPending) {
#if IS_EMULATOR
        u32 error = 0;
        const EmulatorPersistence::SaveResult result =
            EmulatorPersistence::poll(sPbSaveSeq, &error);
        if (result != EmulatorPersistence::SAVE_PENDING) {
            sPbPending = false;
            sPbTimeoutNotified = false;
            sPbSaveWaitFrames = 0;
            if (result == EmulatorPersistence::SAVE_ERROR && gMenu) {
                char message[40];
                snprintf(message, sizeof(message), "PB card save failed: %lu", error);
                gMenu->toast(message);
            }
            if (result == EmulatorPersistence::SAVE_ERROR) {
                sPbDirty = true;
                sPbRetryFrames = kPbRetryDelayFrames;
            }
        } else if (!sPbTimeoutNotified &&
                   ++sPbSaveWaitFrames > kPbSaveTimeoutFrames) {
            sPbTimeoutNotified = true;
            if (gMenu) gMenu->toast("PB card save timed out");
        }
#else
        volatile SusamuneILingProfilesCfg *profiles =
            &SUSAMUNE_CFG_PPC_PTR->ilingProfiles;
        DCInvalidateRange((void *)&profiles->ackSeq, 32);
        if (profiles->ackSeq == sPbSaveSeq) {
            sPbPending = false;
            sPbTimeoutNotified = false;
            sPbSaveWaitFrames = 0;
            if (profiles->status != 0 && gMenu) {
                char error[40];
                snprintf(error, sizeof(error), "PB save failed: %u",
                         profiles->status);
                gMenu->toast(error);
            }
            if (profiles->status != 0) {
                sPbDirty = true;
                sPbRetryFrames = kPbRetryDelayFrames;
            }
        } else if (!sPbTimeoutNotified &&
                   ++sPbSaveWaitFrames > kPbSaveTimeoutFrames) {
            sPbTimeoutNotified = true;
            if (gMenu) {
                gMenu->toast("PB save timed out");
            }
        }
#endif
    }
    stagePBSave();
}

bool validEntry(int entry) {
    // Internal entry ids are either table indexes or the -1 disarmed sentinel.
    return entry >= 0 && entry < kEntryCount;
}

bool isPlazaEntry(int entry) {
    return validEntry(entry) && (kEntries[entry].flags & ENTRY_PLAZA);
}

u8 entryFinish(const Entry &entry) {
    return entry.result == 119 || entry.result == 124
               ? FINISH_BOWSER
               : entry.flags >> 6;
}

int pbSlot(int entry) {
    const Entry &item = kEntries[entry];
    return item.flags & ENTRY_PB_OVERRIDE ? item.prerequisite : item.result;
}

bool acceptsAnySelectedOrigin(const Entry &item) {
    return item.result == 30 || item.result == 86;
}

bool sameDest(const LevelWarp::Dest &a, const LevelWarp::Dest &b) {
    return a.area == b.area && a.episode == b.episode &&
           a.gameInt3 == b.gameInt3;
}

bool isBonusShine(const Entry &item) {
    const bool hidden = item.result == 29 || item.result == 59 ||
                        item.result == 69;
    const bool hundred = item.result >= 100 && item.result <= 107;
    return hidden || hundred;
}

u8 sEpisodeChoices[SUSAMUNE_IL_EPISODE_COUNT];
u8 sStartChoices[SUSAMUNE_IL_START_BYTES];

int episodeChoiceIndex(int entry) {
    if (!validEntry(entry)) return -1;
#define EPISODE_SLOT(slot, key) slot,
    static const u8 kSlots[] = { SUSAMUNE_IL_EPISODE_LIST(EPISODE_SLOT) };
#undef EPISODE_SLOT
    static_assert(sizeof(kSlots) == SUSAMUNE_IL_EPISODE_COUNT,
                  "episode choices must match their persisted slots");
    const int slot = pbSlot(entry);
    for (u32 i = 0; i < sizeof(kSlots); ++i)
        if (kSlots[i] == slot) return i;
    return -1;
}

u8 parentOrSelf(u8 area) {
    const u8 parent = LevelWarp::parentArea(area);
    return parent == 0xFF ? area : parent;
}

bool sameCourse(const LevelWarp::Dest &a, const LevelWarp::Dest &b) {
    return parentOrSelf(a.area) == parentOrSelf(b.area);
}

bool sameCourseEpisode(const LevelWarp::Dest &a,
                       const LevelWarp::Dest &b) {
    return sameCourse(a, b) && a.gameInt3 == b.gameInt3;
}

const u8 kPlazaScenarios[] = {0, 1, 5, 2, 7, 8, 9, 2};
const u8 kPlazaSources[] = {1, 0, 2, 3, 4, 5, 6, 9, 8, 0x34};
const u8 kPinnaParkScenarios[] = {0, 255, 1, 255, 2, 3, 4, 5};
const u8 kSirenaHotelScenarios[] = {255, 0, 1, 2, 2, 255, 3, 4};

bool plazaEnter(int entry) {
    return isPlazaEntry(entry) && episodeChoiceIndex(entry) >= 0;
}

LevelWarp::Dest defaultStart(int entry) {
    LevelWarp::Dest start = kEntries[entry].start;
    if (isPlazaEntry(entry) && start.episode == 2 && pbSlot(entry) != 112)
        start.gameInt3 |= LevelWarp::Dest::POST_CORONA;
    return start;
}

LevelWarp::Dest episodeStart(int entry, bool usePreset) {
    LevelWarp::Dest start = defaultStart(entry);
    if (usePreset && StageLoader::fastAnyStart(entry)) {
        const u8 course = parentOrSelf(start.area);
        if (course == TGameSequence::AREA_PINNABEACH ||
            entry == kEntryNoki3Inside)
            start = {course, start.gameInt3, start.gameInt3};
    }
    const int index = episodeChoiceIndex(entry);
    if (index < 0 || !sEpisodeChoices[index]) return start;
    const u8 choice = sEpisodeChoices[index] - 1;
    if (plazaEnter(entry)) {
        start.episode = kPlazaScenarios[choice];
        start.gameInt3 &= ~LevelWarp::Dest::POST_CORONA;
        if (choice == 7) start.gameInt3 |= LevelWarp::Dest::POST_CORONA;
    } else if (choice != start.gameInt3) {
        start = {parentOrSelf(start.area), choice, choice};
    }
    return start;
}

int locationCount(const LevelWarp::Dest &start) {
    if (start.area == TGameSequence::AREA_DOLPIC)
        return sizeof(kPlazaSources) + 1;
    if (start.gameInt3 >= 8) return 0;
    const u8 course = parentOrSelf(start.area);
    if (course == TGameSequence::AREA_PINNABEACH)
        return kPinnaParkScenarios[start.gameInt3] == 255 ? 0 : 3;
    if (course != TGameSequence::AREA_SIRENA) return 0;
    if (start.gameInt3 == 3 || start.gameInt3 == 4) return 4;
    return kSirenaHotelScenarios[start.gameInt3] == 255 ? 2 : 3;
}

unsigned configuredLocation(int entry) {
    const int index = SusamuneILStartIndex(entry);
    return index < 0 ? 0 : SusamuneILStartValue(sStartChoices, index);
}

LevelWarp::Dest selectedStart(int entry, bool usePreset = true) {
    LevelWarp::Dest start = episodeStart(entry, usePreset);
    const unsigned choice = configuredLocation(entry);
    if (!choice || choice >= static_cast<unsigned>(locationCount(start))) return start;
    if (start.area == TGameSequence::AREA_DOLPIC) {
        start.gameInt3 = kPlazaSources[choice - 1] |
                         (start.gameInt3 & LevelWarp::Dest::POST_CORONA);
        return start;
    }
    const u8 parent = start.gameInt3;
    const u8 course = parentOrSelf(start.area);
    if (choice == 1) return {course, parent, parent};
    if (course == TGameSequence::AREA_PINNABEACH)
        return {TGameSequence::AREA_PINNAPARCO, kPinnaParkScenarios[parent], parent};
    if (choice == 2) return {TGameSequence::AREA_DELFINO, kSirenaHotelScenarios[parent], parent};
    return {TGameSequence::AREA_CASINO, static_cast<u8>(parent - 3), parent};
}

bool customStartChanged(int entry) {
    if (plazaEnter(entry))
        return !sameDest(sAttemptStart, pbSlot(entry) == 112
            ? episodeStart(entry, false) : defaultStart(entry));
    return configuredLocation(entry) && !sameDest(sAttemptStart, episodeStart(entry, false));
}

bool sessionStartChanged() {
    return validEntry(sSelectedEntry) &&
           (sAlternateStart == 1 ||
            (StageLoader::fastAnyStart(sSelectedEntry) &&
             !sameDest(sAttemptStart, kEntries[sSelectedEntry].start)));
}

bool acceptsSkipOrigin(const Entry &item) {
    return isBonusShine(item) && sameCourse(sAttemptStart, item.start);
}

int fullRedsBaseShine(int entry) {
    static const u8 kBaseShines[] = {2, 5, 13, 20, 31,
                                     35, 41, 43, 55, 64};
    return entry >= kEntryFullRedsFirst && entry <= kEntryFullRedsLast
               ? kBaseShines[entry - kEntryFullRedsFirst]
               : -1;
}

bool sceneMatches(const TGameSequence &scene, const LevelWarp::Dest &dest) {
    return scene.mAreaID == dest.area && scene.mEpisodeID == dest.episode;
}

bool isPinnaOneRouteScene(const TGameSequence &scene) {
    return (scene.mAreaID == 0x0D &&
            (scene.mEpisodeID == 0 || scene.mEpisodeID == 6 ||
             scene.mEpisodeID == 7)) ||
           (scene.mAreaID == 0x3A && scene.mEpisodeID == 1);
}

bool isPinnaEightReturn(const TGameSequence &scene) {
    const TGameSequence &previous = gpApplication.mPrevScene;
    return sameDest(sAttemptStart, kEntries[kEntryPinna8].start) &&
           sceneMatches(scene, kEntries[kEntryPinna8].start) &&
           previous.mAreaID == 0x3A && previous.mEpisodeID == 0;
}

bool acceptsSelectedOriginScene(const Entry &item,
                                const TGameSequence &scene) {
    if (!acceptsAnySelectedOrigin(item)) return false;
    return item.result == 30 ? isPinnaOneRouteScene(scene) : true;
}

bool stageObjectsLive() {
    // The next director reuses the stage heap before its pointer fields exist.
    return gpApplication.mContext == TApplication::CONTEXT_DIRECT_STAGE &&
           gpMarDirector && gpMarDirector->_260 != 0 &&
           gpMarDirector->mCurState >= TMarDirector::STATE_GAME_STARTING;
}

bool isInternalScene(const LevelWarp::Dest &start,
                     const TGameSequence &scene) {
    if (start.area == TGameSequence::AREA_PINNAPARCO &&
        start.episode == 3 && start.gameInt3 == 5 &&
        scene.mAreaID == 0x29 && scene.mEpisodeID == 0) {
        return true;
    }
    if (start.area == TGameSequence::AREA_PINNAPARCO &&
        start.episode == 5 && scene.mAreaID == 0x3A &&
        scene.mEpisodeID == 0) {
        return true;
    }
    if ((start.area == TGameSequence::AREA_DELFINO || start.area == TGameSequence::AREA_CASINO) &&
        LevelWarp::parentArea(scene.mAreaID) == TGameSequence::AREA_SIRENA)
        return true;
    if (start.area == 0x34 && scene.mAreaID == TGameSequence::AREA_CORONABOSS) {
        return true;
    }
    return LevelWarp::parentArea(scene.mAreaID) == start.area;
}

int entryForStartScene(const TGameSequence &scene) {
    for (int i = 0; i < kEntryCount; i++) {
        // A beach-to-hotel Sirena 8 run is not comparable to the hotel start.
        if (i != kEntrySirena8 && !(kEntries[i].flags & ENTRY_PLAZA) &&
            sceneMatches(scene, kEntries[i].start)) {
            return i;
        }
    }
    return -1;
}

int entryForChildMode(const TGameSequence &scene, int active) {
    int first = -1;
    int secret = -1;
    int reds = -1;
    for (int i = 0; i < kEntryCount; i++) {
        if (i == kEntryGelatoGbs) continue;
        const Entry &item = kEntries[i];
        if (!sceneMatches(scene, item.start)) {
            continue;
        }
        if (first < 0) {
            first = i;
        }
        if (item.flags & ENTRY_PB_OVERRIDE) {
            secret = i;
        } else if ((item.flags & ENTRY_CARRY_OVERLAY) &&
                   item.prerequisite != kNoShine) {
            reds = i;
        }
    }
    if (secret >= 0) {
        bool replay;
        if (fullRedsBaseShine(active) >= 0) {
            replay = true;
        } else if (active >= 0 && active < kEntryCount &&
            (kEntries[active].flags & ENTRY_CLEAR_RESULT)) {
            replay = false;
        } else if (active >= 0 && active < kEntryCount &&
                   kEntries[active].prerequisite != kNoShine &&
                   !(kEntries[active].flags & ENTRY_PB_OVERRIDE)) {
            replay = true;
        } else if (TFlagManager::smInstance) {
            replay = TFlagManager::smInstance->getFlag(
                0x10000u + kEntries[secret].result) != 0;
        } else {
            replay = false;
        }
        return replay && reds >= 0 ? reds : secret;
    }
    return first;
}

int entryForResult(u8 result) {
    if (validEntry(sSelectedEntry)) {
        const Entry &selected = kEntries[sSelectedEntry];
        if ((acceptsAnySelectedOrigin(selected) ||
             sSelectedEntry == kEntryGelatoGbs ||
             sessionStartChanged() ||
             fullRedsBaseShine(sSelectedEntry) >= 0) &&
            entryFinish(selected) == FINISH_SHINE &&
            selected.result == result) {
            return sSelectedEntry;
        }
    }
    const Entry &gbs = kEntries[kEntryGelatoGbs];
    if (result == gbs.result && sameDest(sAttemptStart, gbs.start)) {
        return kEntryGelatoGbs;
    }
    for (int i = 0; i < kEntryCount; i++) {
        const Entry &item = kEntries[i];
        // A completed file makes Ricco 2's race award the replay Shine even
        // when the attempt began outside; its origin still selects Full.
        const bool riccoFullAlias = item.result == 11 && result == 19;
        if (entryFinish(item) == FINISH_SHINE &&
            (item.result == result || riccoFullAlias ||
             ((item.flags & ENTRY_ACCEPT_PREREQ) &&
              item.prerequisite == result)) &&
            (sameDest(item.start, sAttemptStart) || acceptsSkipOrigin(item))) {
            return i;
        }
    }
    return -1;
}

bool readOverlayFlag(const OverlayFlag &flag) {
    TFlagManager *flags = TFlagManager::smInstance;
    return flag.useBool ? flags->getBool(flag.id) : flags->getFlag(flag.id) != 0;
}

void writeOverlayFlag(const OverlayFlag &flag, bool value) {
    TFlagManager *flags = TFlagManager::smInstance;
    if (flag.useBool) {
        flags->setBool(value, flag.id);
    } else {
        flags->setFlag(flag.id, value ? 1 : 0);
    }
}

void applyOverlayFlag(u32 id, bool value, bool useBool) {
    if (!TFlagManager::smInstance || sOverlayCount >= kOverlayFlagCount) {
        return;
    }
    OverlayFlag &flag = sOverlayFlags[sOverlayCount++];
    flag.id = id;
    flag.useBool = useBool;
    flag.original = readOverlayFlag(flag);
    flag.temporary = value;
    writeOverlayFlag(flag, value);
}

void restoreOverlayFlags(bool force = false) {
    if (!TFlagManager::smInstance) {
        sOverlayCount = 0;
        sCarryRestorePending = false;
        return;
    }
    for (u8 i = 0; i < sOverlayCount; i++) {
        const OverlayFlag &flag = sOverlayFlags[i];
        // Preserve a real gameplay write that replaced our temporary value.
        if (force || readOverlayFlag(flag) == (flag.temporary != 0)) {
            writeOverlayFlag(flag, flag.original != 0);
        }
    }
    sOverlayCount = 0;
    sCarryRestorePending = false;
}

void applyEntryOverlay(int entry) {
    if (!validEntry(entry) || !TFlagManager::smInstance || sOverlayCount != 0) {
        return;
    }
    const Entry &item = kEntries[entry];
    if (item.prerequisite == kNoShine &&
        (item.flags & ENTRY_FLAG_MASK) == ENTRY_NONE) {
        return;
    }

    const int fullRedsBase = fullRedsBaseShine(entry);
    if (fullRedsBase >= 0) {
        applyOverlayFlag(0x10000u + fullRedsBase, true, false);
    } else if (item.prerequisite != kNoShine &&
               !(item.flags & ENTRY_PB_OVERRIDE)) {
        applyOverlayFlag(0x10000u + item.prerequisite, true, false);
    }
    if (item.flags & ENTRY_CLEAR_RESULT) {
        applyOverlayFlag(0x10000u + item.result, false, false);
    }
    if (item.flags & ENTRY_CLEAR_NEXT) {
        applyOverlayFlag(0x10000u + item.result + 1, false, false);
    }
}

void reapplyOverlayFlags() {
    for (u8 i = 0; i < sOverlayCount; i++) {
        writeOverlayFlag(sOverlayFlags[i], sOverlayFlags[i].temporary != 0);
    }
}

u8 plazaStoryProfile(u8 scenario, u8 current) {
    return (current & 0x0F) | kPlazaStoryHigh[scenario];
}

void applyPlazaOverlay(int entry) {
    if (!isPlazaEntry(entry) || !TFlagManager::smInstance) {
        return;
    }

    TFlagManager *flags = TFlagManager::smInstance;
    flags->setBool(false, 0x30001);  // do not inherit a death return

    const u8 scenario = sAttemptStart.episode;
    if (!sHavePlazaStoryFlags) {
        sPlazaStoryFlags = flags->Type1Flag.m1Type[0x70];
        sHavePlazaStoryFlags = true;
    }
    u8 &story = flags->Type1Flag.m1Type[0x70];
    story = plazaStoryProfile(scenario, story);
    if (scenario <= 1 && !sHaveSetupMovieFlag) {
        const u32 movieFlag = 0x3000B + scenario;
        sSetupMovieFlag = flags->getBool(movieFlag);
        sHaveSetupMovieFlag = true;
        flags->setBool(true, movieFlag);
    }
    if (scenario == 5 || scenario == 7 || scenario == 2) {
        const u8 minimum = scenario == 5 ? 5 : scenario == 7 ? 10 : 20;
        const s32 count = flags->getFlag(0x40000);
        if (count < minimum) {
            sSetupShineCount = (u8)count;
            sHaveSetupShineCount = true;
            flags->setFlag(0x40000, minimum);
        }
    }

    if (sOverlayCount != 0) {
        reapplyOverlayFlags();
        return;
    }

    switch (scenario) {
    case 2:
        applyOverlayFlag(kPostCoronaFlag,
            (sAttemptStart.gameInt3 & LevelWarp::Dest::POST_CORONA) != 0, true);
        break;
    case 7:
        applyOverlayFlag(kPinnaUnlockFlag, false, true);
        break;
    case 8:
        applyOverlayFlag(kYoshiUnlockedFlag, false, true);
        applyOverlayFlag(kPinna4ShineFlag, true, false);
        break;
    case 9:
        applyOverlayFlag(kPostCoronaFlag, false, true);
        break;
    }
}

void restorePlazaSetupState() {
    if (sHaveSetupShineCount && TFlagManager::smInstance) {
        TFlagManager::smInstance->setFlag(0x40000, sSetupShineCount);
    }
    if (sHaveSetupMovieFlag && TFlagManager::smInstance) {
        const u8 scenario = sAttemptStart.episode;
        TFlagManager::smInstance->setBool(sSetupMovieFlag,
                                           0x3000B + scenario);
    }
    sHaveSetupShineCount = false;
    sHaveSetupMovieFlag = false;
}

bool plazaOverlayRunsLive(int entry) {
    if (!isPlazaEntry(entry)) {
        return false;
    }
    const u8 scenario = sAttemptStart.episode;
    return scenario == 0 || scenario == 1 || scenario == 5 || scenario == 7 ||
           scenario == 8;
}

void restorePlazaStoryFlags() {
    if (sHavePlazaStoryFlags && TFlagManager::smInstance) {
        u8 &story = TFlagManager::smInstance->Type1Flag.m1Type[0x70];
        story = (story & 0x0F) | (sPlazaStoryFlags & 0xF0);
    }
    sHavePlazaStoryFlags = false;
}

TMapObjBase *findCoverFruit() {
    // TCoverFruit lives in the item-manager list under its map-data name.
    TObjManager *manager = gpItemManager;
    if (!manager || !manager->mObjAry) {
        return nullptr;
    }

    for (size_t i = 0; i < manager->mObjCount; i++) {
        TMapObjBase *obj = reinterpret_cast<TMapObjBase *>(manager->mObjAry[i]);
        if (obj && obj->mRegisterName &&
            strcmp(obj->mRegisterName, "FruitCoverPine") == 0) {
            return obj;
        }
    }
    return nullptr;
}

bool temporaryProgressionActive() {
    return isPlazaEntry(sSelectedEntry) || sOverlayCount != 0 || sHavePlazaStoryFlags;
}

bool sCardSaveGuardInstalled;

void clearAttempt() {
    const bool hadAttempt = sRunning;
    restorePlazaSetupState();
    restorePlazaStoryFlags();
    restoreOverlayFlags(isPlazaEntry(sSelectedEntry));
    if (sTemporaryRocketActive) {
        // moveStage may publish the live nozzle again after this cleanup.
        sSavedBowserNozzleFlag = sSavedSecondNozzleFlag;
        sBowserNozzleShieldActive = true;
        if (TFlagManager::smInstance) {
            TFlagManager::smInstance->setFlag(0x40004,
                                              sSavedSecondNozzleFlag);
        }
        if (stageObjectsLive() && gpMarioOriginal &&
            gpMarioOriginal->mFludd) {
            gpMarioOriginal->mFludd->mSecondNozzle = sSavedSecondNozzle;
        }
        sTemporaryRocketActive = false;
    }
    sRunning = false;
    sAttemptReady = false;
    sAwaitingStageSetup = false;
    sTransitionPending = false;
    sRecordsEligible = false;
    sAssistReasons = 0;
    sRejectionCause = REJECT_PRACTICE;
    sChildRetryContinuation = false;
    sNativeIgt = false;
    sSecretOnly = false;
    sSelectedEntry = -1;
    sRocketEquipPending = false;
    Records::onILAttemptEnded();
    if (hadAttempt) {
        StageLoader::onILAttemptEnded();
        SplitStats::onILAttemptEnded();
    }
}

bool installCardSaveGuard() {
    const u32 sites[] = {
        SUSAMUNE_MEM1_ADDR(0x8021ae74u, 0x801599d0u, 0x8014ea1cu),
        SUSAMUNE_MEM1_ADDR(0x8021af78u, 0x80159ad4u, 0x8014eb20u),
        SUSAMUNE_MEM1_ADDR(0x8021b2d8u, 0x80159e34u, 0x8014ee80u),
        SUSAMUNE_MEM1_ADDR(0x8021be68u, 0x8015a9d0u, 0x8014fa1cu),
        SUSAMUNE_MEM1_ADDR(0x8021bfc8u, 0x8015ab30u, 0x8014fb7cu),
        SUSAMUNE_MEM1_ADDR(0x8021c37cu, 0x8015aee4u, 0x8014ff30u),
    };
    const u32 original = SUSAMUNE_MEM1_ADDR(0x800e6e18u, 0x8029385cu, 0x8028b674u);
    for (u32 site : sites)
        if (*reinterpret_cast<volatile const u32 *>(site) != (branchWord(site, original) | 1u))
            return false;
    for (u32 site : sites)
        writeGameCode(site, branchWord(site, reinterpret_cast<u32>(&susamuneILCardSave)) | 1u);
    return true;
}

void clearAttemptForRetry() {
    int child = sRunning || validEntry(sSelectedEntry)
                    ? entryForChildMode(gpApplication.mCurrentScene, sSelectedEntry)
                    : -1;
    if (child >= 0 && !isSecretOnlyPbSlot(pbSlot(child)) &&
        ((kEntries[child].flags & ENTRY_FLAG_MASK) != ENTRY_CARRY_OVERLAY ||
         kEntries[child].prerequisite == kNoShine))
        child = -1;
    if (validEntry(sSelectedEntry) && isBonusShine(kEntries[sSelectedEntry]) &&
        sceneMatches(gpApplication.mCurrentScene, sAttemptStart)) {
        child = sSelectedEntry;
    }
    clearAttempt();
    // Keep the retry identity while disarming the loaded/finished time.
    sSelectedEntry = child;
}

void captureGhostRace(int entry) {
    if (!validEntry(entry)) return;

    Ghost::RaceContext race;
    if (!Ghost::raceContext(&race) ||
        race.attemptSerial != gQFTTimer.attemptSerial() ||
        race.targetQf > 0x7fffffffu)
        return;
    const LevelWarp::Dest &start = sAttemptStart;
    const u8 parentArea = LevelWarp::parentArea(start.area);
    const u8 routeFlags = parentArea == 0xff
        ? 0 : SUSAMUNE_GHOST_ROUTE_INTERNAL_SCENE;
    if (race.area != start.area || race.episode != start.episode ||
        race.routeVariant != start.gameInt3 ||
        race.routeParentArea != parentArea || race.routeFlags != routeFlags)
        return;
    Ghost::bindRaceContext(static_cast<s16>(entry),
                           activePBs()[pbSlot(entry)]);
}

u8 liveGlobalAssistReasons() {
    return (ReplaySession::blocksResults() || gSettings.getBool(SETTING_STAGE_INTRO_SKIP) ||
            gSettings.getBool(SETTING_GAMEPLAY_SPEED) ||
            actionsFastForwardActive() || PracticeSession::assisted())
               ? Assist::OTHER
               : 0;
}

u8 liveRejectionCause() {
    if(ReplaySession::blocksResults())return REJECT_GHOST_WATCH;
    if (gSettings.getBool(SETTING_STAGE_INTRO_SKIP)) return REJECT_INTRO_SKIP;
    if (actionsFastForwardActive()) return REJECT_FAST_FORWARD;
    if (PracticeSession::assisted()) return REJECT_TAS;
    if (Ghost::observerActive() || ReplaySession::blocksResults()) return REJECT_GHOST_WATCH;
    if (gQFTTimer.practiceAssisted()) return REJECT_POSITION_LOAD;
    return REJECT_PRACTICE;
}

void armAttempt(const Entry &entry, int selected,
                const LevelWarp::Dest *start = nullptr) {
    const int entryIndex = (int)(&entry - kEntries);
    sPinnaEygRestart = entryIndex == kEntryPinnaEyg;
    sRunning = true;
    sAttemptReady = false;
    sAwaitingStageSetup = true;
    sTransitionPending = false;
    sChildRetryContinuation = false;
    sAttemptStart = start ? *start : entry.start;
    sFinishKind = entryFinish(entry);
    sSelectedEntry = selected;
    sAlternateStart = validEntry(selected) && customStartChanged(selected);
    int identity = selected;
    if (!validEntry(identity) &&
        sceneMatches(gpApplication.mCurrentScene, entry.start)) {
        identity = entryForChildMode(gpApplication.mCurrentScene, -1);
    }
    if (identity < 0 || identity >= kEntryCount) identity = entryIndex;
    sSecretOnly = isSecretOnlyPbSlot(pbSlot(identity));
    sAttemptSerial = gQFTTimer.attemptSerial();
    sAssistReasons = 0;
    sRejectionCause = REJECT_PRACTICE;
    sRecordsEligible = true;
    sNativeIgt = false;
}

void beginAttemptScene(int entry) {
    // Selection still runs in the departing scene; its assists belong there.
    sAwaitingStageSetup = false;
    sNativeIgt = false;
    sAssistReasons = liveGlobalAssistReasons();
    sRejectionCause = sAssistReasons ? liveRejectionCause() : REJECT_PRACTICE;
    sRecordsEligible = sAssistReasons == 0 && !sessionStartChanged();
    Records::onILAttemptStarted(entry);
    if (!sRecordsEligible) {
        Records::invalidateAttempt(sAssistReasons ? sAssistReasons : Assist::OTHER);
        if (sAssistReasons) StageLoader::invalidatePlaylistBest();
    }
}

void formatDelta(s32 qf, char *out, u32 size) {
    const s32 millis = (qf * 1001) / 120;
    if (millis < 60000) {
        snprintf(out, size, "-%d.%03d", (int)(millis / 1000),
                 (int)(millis % 1000));
    } else {
        snprintf(out, size, "-%d:%02d.%03d", (int)(millis / 60000),
                 (int)((millis / 1000) % 60), (int)(millis % 1000));
    }
}

void startPbFanfare() {
    JAISound *sound = MSBgm::startBGM(BGM_FANFARE_CASINO);
    if (sound) {
        sound->setVolume(0.85f, 0, 8);
    }
}

bool pbRecordingEnabled() {
    return gSettings.getBool(SETTING_ILING_RECORDING) &&
           !gSettings.getBool(SETTING_STAGE_INTRO_SKIP);
}

bool attemptPBRecordingEnabled() {
    return gSettings.getBool(SETTING_ILING_RECORDING) && sRecordsEligible;
}

bool secretAttemptUsedFludd() {
    // isEmitting() reports nozzle pressure, not an accepted water emit.
    return sRunning && !sAwaitingStageSetup && sSecretOnly &&
           stageObjectsLive() && gpMarioOriginal && gpMarioOriginal->mFludd &&
           gpMarioOriginal->mFludd->mIsEmitWater;
}

bool recordPB(int entry, s32 qf) {
    if(ReplaySession::blocksResults())return false;
    if (!attemptPBRecordingEnabled() || (u32)qf > SUSAMUNE_ILING_PB_MAX_QF) {
        return false;
    }

    const int slot = pbSlot(entry);
    s32 *pbs = activePBs();
    if (pbs[slot] >= 0 && qf >= pbs[slot]) {
        return false;
    }

    const s32 previous = pbs[slot];
    pbs[slot] = qf;
    Ghost::markCurrentRecordingPB(qf);
    Records::onPBAccepted(entry, sActivePbProfile, previous, qf);
    reconcileRecordsPBs();
    markPBsDirty();
    if (gSettings.getBool(SETTING_ILING_POPUP)) {
        char time[20];
        char delta[20];
        ILing::formatTime(qf, time, sizeof(time));
        if (previous < 0) {
            snprintf(sBannerText, sizeof(sBannerText), "NEW PB: %s --", time);
        } else {
            formatDelta(previous - qf, delta, sizeof(delta));
            snprintf(sBannerText, sizeof(sBannerText), "NEW PB: %s %s", time, delta);
        }
        sBannerFrames = kBannerFrames;
    } else {
        sBannerFrames = 0;
    }

    if (!gSettings.getBool(SETTING_ILING_FANFARE)) {
        sFanfareDelay = 0;
    } else if (entryFinish(kEntries[entry]) == FINISH_SHINE) {
        sAchievementChimeBlockFrames = kBannerFrames;
        // The retail Shine Get request is submitted during this frame.
        sFanfareDelay = kShineFanfareDelay;
    } else {
        sAchievementChimeBlockFrames = kBannerFrames;
        startPbFanfare();
    }
    return true;
}

void recordResult(int entry, s32 qf) {
    GhostReplayTest::finished();
    FinishBreakdown::finish(entry, qf);
    if(ReplaySession::blocksResults())return;
#if TIMEWARP_LIVE_RACING
    LiveRace::onILResult(entry, qf, (sRecordsEligible ||
        (sChildRetryContinuation && LiveRace::racingEntry(entry) && sAssistReasons == 0)) &&
        !sessionStartChanged() &&
        sOnlineStartValid && entry == sOnlineEntry && sameDest(sAttemptStart, sOnlineStart));
#endif
    if (sChildRetryContinuation || sessionStartChanged()) {
        // These are valid queue finishes, not comparable standalone IL times.
        StageLoader::onILResult(entry, qf, sAssistReasons == 0 &&
            StageLoader::mode() == StageLoader::MODE_LOADER);
        return;
    }
    sRecentQf[sRecentNext] = qf;
    sRecentEntry[sRecentNext] = (u8)entry;
    if (++sRecentNext == kRecentCount) {
        sRecentNext = 0;
    }
    if (sRecentCount < kRecentCount) {
        sRecentCount++;
    }
    const s32 igtCentis = sNativeIgt && stageObjectsLive() &&
                                  gpMarDirector->mGCConsole
                              ? gpMarDirector->mGCConsole->getFinishedTime()
                              : -1;
    const int resultSlot = pbSlot(entry);
    Ghost::RaceContext race;
    Records::GhostRaceSource raceSource = Records::GHOST_RACE_NONE;
    s32 ghostQf = -1;
    s32 startingPbQf = -1;
    if (Ghost::raceContext(&race) && race.ilEntry == entry &&
        race.attemptSerial == sAttemptSerial) {
        if (race.source == Ghost::RACE_SOURCE_PERSONAL)
            raceSource = Records::GHOST_RACE_PERSONAL;
        else if (race.source == Ghost::RACE_SOURCE_IMPORTED)
            raceSource = Records::GHOST_RACE_IMPORTED;
        if (raceSource != Records::GHOST_RACE_NONE) {
            ghostQf = static_cast<s32>(race.targetQf);
            startingPbQf = race.startingPbQf;
        }
    }
    Records::onILResult(entry, (u8)resultSlot, qf, igtCentis,
                        sRecordsEligible, raceSource, ghostQf, startingPbQf);
    const u8 rngReasons = Assist::KING_BOO_FRUIT | Assist::PETEY_NO_TORNADO |
                          Assist::PETEY_ROUTE;
    const bool streakEligible = !(sAssistReasons & ~rngReasons);
    StageLoader::onILResult(entry, qf, StageLoader::mode() == StageLoader::MODE_STREAKING
                                           ? streakEligible : sRecordsEligible);
    recordPB(entry, qf);
    SplitStats::onILResult(entry, qf);
}

}  // namespace

// CardSave serializes only after the player confirms an actual save.
extern "C" void susamuneILCardSave(TFlagManager *flags, JSUMemoryOutputStream *stream) {
    if (temporaryProgressionActive()) clearAttempt();
    flags->save(*stream);
}

namespace ILing {

void formatTime(s32 qf, char *out, u32 size, const char *format) {
    const s32 millis = (qf * 1001) / 120;
    snprintf(out, size, format, (int)(millis / 60000),
             (int)((millis / 1000) % 60), (int)(millis % 1000));
}

void init() {
    Hoverless::init();
    sCardSaveGuardInstalled = installCardSaveGuard();
    memset(&sILingRuntime, 0, sizeof(sILingRuntime));
    resetPBProfiles();
    sSelectedEntry = -1;
    loadPBs();
}

void onPersistenceReady() {
#if IS_EMULATOR
    loadPBs();
#endif
}

int count() { return kEntryCount; }

u32 ghostBrowseFilter(int entry) {
    if (!validEntry(entry)) return 0;
    const LevelWarp::Dest start = selectedStart(entry);
    return (u32)(start.area + 1) | ((u32)(start.episode + 1) << 8) |
           ((u32)(entry + 1) << 16);
}

bool canChooseEpisode(int entry) {
    const int index = episodeChoiceIndex(entry);
    return index >= 0 && index < SUSAMUNE_IL_ONLINE_EPISODE_COUNT;
}

bool choosesPlazaState(int entry) { return plazaEnter(entry); }
int onlineDefaultEpisode(int entry) {
    if (!validEntry(entry)) return -1;
    if (pbSlot(entry) == 112) return 3;
    return canChooseEpisode(entry) ? kEntries[entry].start.gameInt3 : 0;
}
const char *plazaStateName(int choice) {
    static const char names[] = "Bianco plant\0Shadow Mario\0Ricco / Gelato plants\0Peaceful\0Pinna unlock\0Yoshi unlock\0Flooded\0Post-Corona";
    return PackedText::at(names, choice);
}
int selectedEpisode(int entry) {
    if (choosesPlazaState(entry)) {
        const u8 value = sEpisodeChoices[episodeChoiceIndex(entry)];
        if (value) return value - 1;
        const LevelWarp::Dest start = defaultStart(entry);
        if (start.gameInt3 & LevelWarp::Dest::POST_CORONA) return 7;
        for (unsigned i = 0; i < 7; ++i)
            if (kPlazaScenarios[i] == start.episode) return i;
        return 3;
    }
    return validEntry(entry) ? selectedStart(entry).gameInt3 : -1;
}

void setEpisode(int entry, int episode) {
    const int index = episodeChoiceIndex(entry);
    if (index < 0 || episode < 0 || episode >= 8 || StageLoader::active()) return;
    sEpisodeChoices[index] = episode + 1;
    gSettings.markDirty();
}

int startChoiceCount(int entry) {
    return SusamuneILStartIndex(entry) >= 0 ? locationCount(episodeStart(entry, false)) : 0;
}

int startChoice(int entry) {
    const int choice = configuredLocation(entry);
    return choice && choice < startChoiceCount(entry) ? choice : 0;
}

const char *startChoiceName(int entry, int choice) {
    if (!choice) return "Default";
    if (isPlazaEntry(entry))
        return PackedText::at("Plaza\0Airstrip\0Bianco\0Ricco\0Gelato\0Pinna\0Sirena\0Noki\0Pianta\0Corona", choice - 1);
    if (choice == 1) return "Beach";
    if (parentOrSelf(kEntries[entry].start.area) == TGameSequence::AREA_PINNABEACH)
        return "Park";
    return choice == 2 ? "Hotel" : "Casino";
}

void setStartChoice(int entry, int choice) {
    const int index = SusamuneILStartIndex(entry);
    if (index < 0 || choice < 0 || choice >= startChoiceCount(entry) ||
        StageLoader::active()) return;
    SusamuneSetILStartValue(sStartChoices, index, choice);
    gSettings.markDirty();
}

u32 selectedStartKey(int entry) {
    if (!validEntry(entry)) return 0;
    const LevelWarp::Dest start = selectedStart(entry, false);
    const unsigned choice = configuredLocation(entry);
    if ((!choice || choice >= static_cast<unsigned>(locationCount(start))) &&
        sameDest(start, defaultStart(entry))) return 0;
    return (unsigned(start.area) << 16) | (unsigned(start.episode) << 8) | start.gameInt3 | 0x1000000u;
}

void resetEpisodeChoices() {
    memset(sEpisodeChoices, 0, sizeof(sEpisodeChoices));
    memset(sStartChoices, 0, sizeof(sStartChoices));
}

void adoptEpisodes(const volatile SusamuneILEpisodesCfg *cfg) {
    resetEpisodeChoices();
    if (!cfg || cfg->magic != SUSAMUNE_IL_EPISODE_MAGIC ||
        cfg->version != SUSAMUNE_IL_EPISODE_VERSION ||
        cfg->count > SUSAMUNE_IL_EPISODE_COUNT) return;
    for (u32 i = 0; i < cfg->count; ++i)
        if (cfg->episodes[i] <= 8) sEpisodeChoices[i] = cfg->episodes[i];
    if (cfg->count == SUSAMUNE_IL_EPISODE_COUNT)
        memcpy(sStartChoices, (const void *)cfg->starts, sizeof(sStartChoices));
}

void stageEpisodes(volatile SusamuneILEpisodesCfg *cfg) {
    memset((void *)cfg, 0, sizeof(*cfg));
    cfg->magic = SUSAMUNE_IL_EPISODE_MAGIC;
    cfg->version = SUSAMUNE_IL_EPISODE_VERSION;
    cfg->count = SUSAMUNE_IL_EPISODE_COUNT;
    memcpy((void *)cfg->episodes, sEpisodeChoices, sizeof(sEpisodeChoices));
    memcpy((void *)cfg->starts, sStartChoices, sizeof(sStartChoices));
}

bool streakEntrySelectable(int entry) {
    return entry >= 0 && entry < kEntryCount;
}

bool sameEpisodeShine(int selectedEntry, int completedEntry) {
    if (selectedEntry < 0 || selectedEntry >= kEntryCount ||
        completedEntry < 0 || completedEntry >= kEntryCount) {
        return false;
    }
    const Entry &selected = kEntries[selectedEntry];
    const Entry &completed = kEntries[completedEntry];
    if (selectedEntry >= kEntryFullRedsFirst &&
        selectedEntry <= kEntryFullRedsLast) {
        return completedEntry == selectedEntry;
    }
    const LevelWarp::Dest start = sRunning && sSelectedEntry == selectedEntry
                                      ? sAttemptStart
                                      : selectedStart(selectedEntry);
    return entryFinish(selected) == FINISH_SHINE &&
           entryFinish(completed) == FINISH_SHINE &&
           sameCourse(start, completed.start) &&
           (isBonusShine(completed) ||
            sameCourseEpisode(start, completed.start));
}

const char *label(int entry) {
    static const char kFullRedsLabels[] =
        "Bianco 3 Full Reds\0Bianco 6 Full Reds\0Ricco 4 Full Reds\0"
        "Gelato 1 Full Reds\0Pinna 2 Full Reds\0Pinna 6 Full Reds\0"
        "Sirena 2 Full Reds\0Sirena 4 Full Reds\0Noki 6 Full Reds\0"
        "Pianta 5 Full Reds";
    if (entry >= kEntryFullRedsFirst && entry <= kEntryFullRedsLast) {
        return PackedText::at(kFullRedsLabels,
                              entry - kEntryFullRedsFirst);
    }
    if (entry < kGeneratedLabelCount) {
        const Entry &item = kEntries[entry];
        if (entry == kEntryPinnaEyg) return "Pinna Park EYG";
        if (entry == kEntryNoki3Inside) return "Noki 3";
        if (entry == kEntryNoki4Eel) return "Noki 4 (Eel Only)";
        if (entry == kEntryGelato4Inside) return "Gelato 4 (Inside)";
        const bool hundred = item.result >= 100;
        const int group = hundred ? item.result - 100 : item.result / 10;
        const u8 flags = item.flags & ENTRY_FLAG_MASK;
        const int episode = regularDisplayEpisode(
            selectedEpisode(entry), item.result, group, flags);
        int formatOffset = LABEL_FORMAT_NORMAL;
        const char *suffix = regularSuffix(flags);
        if (hundred) {
            formatOffset = LABEL_FORMAT_HUNDRED;
        } else if (flags == ENTRY_NONE && item.result - group * 10 == 9) {
            formatOffset = LABEL_FORMAT_HIDDEN;
        }
        sprintf(sGeneratedLabel, kRegularLabelFormats + formatOffset,
                regularGroupName(group), episode + 1, suffix);
        return sGeneratedLabel;
    }

    const int skipped = entry > kEntryFullRedsLast
        ? kEntryFullRedsLast - kEntryFullRedsFirst + 1 : 0;
    return PackedText::at(kLiteralEntryLabels,
                          entry - kGeneratedLabelCount - skipped);
}

const char *shortLabel(int entry) {
    static const char kFullRedsShortLabels[] =
        "BH3FR\0BH6FR\0RH4FR\0GB1FR\0PP2FR\0PP6FR\0SB2FR\0SB4FR\0"
        "NB6FR\0PV5FR";
    if (entry >= kEntryFullRedsFirst && entry <= kEntryFullRedsLast) {
        return PackedText::at(kFullRedsShortLabels,
                              entry - kEntryFullRedsFirst);
    }
    if (entry >= kGeneratedLabelCount) {
        const int skipped = entry > kEntryFullRedsLast
            ? kEntryFullRedsLast - kEntryFullRedsFirst + 1 : 0;
        return PackedText::at(kLiteralShortLabels,
                              entry - kGeneratedLabelCount - skipped);
    }

    const Entry &item = kEntries[entry];
    if (entry == kEntryPinnaEyg) return "PEYG";
    if (entry == kEntryNoki3Inside) return "NB3";
    if (entry == kEntryNoki4Eel) return "NB4i";
    if (entry == kEntryGelato4Inside) return "GB4i";
    const bool hundred = item.result >= 100;
    const int group = hundred ? item.result - 100 : item.result / 10;
    const char *prefix = kRegularShortGroupNames + group * 3;
    const u8 flags = item.flags & ENTRY_FLAG_MASK;
    const int episode = regularDisplayEpisode(
        item.start.gameInt3, item.result, group, flags);
    if (hundred) {
        const bool longPrefix = group == GROUP_PINNA || group == GROUP_PIANTA;
        sGeneratedShortLabel[0] =
            longPrefix ? prefix[0] : kHundredGroupLetters[group];
        sGeneratedShortLabel[1] = longPrefix ? prefix[1] : '1';
        sGeneratedShortLabel[2] = longPrefix ? '1' : '0';
        sGeneratedShortLabel[3] = '0';
        sGeneratedShortLabel[4] = longPrefix ? '0' : '\0';
        sGeneratedShortLabel[5] = '\0';
    } else if (flags == ENTRY_NONE && item.result - group * 10 == 9) {
        sGeneratedShortLabel[0] = prefix[0];
        sGeneratedShortLabel[1] = 'H';
        sGeneratedShortLabel[2] = '\0';
    } else {
        sGeneratedShortLabel[0] = prefix[0];
        sGeneratedShortLabel[1] = prefix[1];
        sGeneratedShortLabel[2] = '1' + episode;
        const int suffix = regularSuffixType(flags);
        sGeneratedShortLabel[3] = suffix == 2 ? 'F' : suffix == 3 ? 'S'
                                    : suffix ? 'R' : '\0';
        sGeneratedShortLabel[4] = '\0';
    }
    return sGeneratedShortLabel;
}

s32 pbQf(int entry) {
    return activePBs()[pbSlot(entry)];
}

int persistentSlot(int entry) {
    return validEntry(entry) ? pbSlot(entry) : -1;
}

bool onlinePoolContains(int entry, unsigned pool) {
    if (!validEntry(entry) || pool >= ONLINE_POOL_COUNT) return false;
    const int slot = pbSlot(entry);
    switch (slot) {
    case 24: case 54: case 65:   // Gelato 5, Noki 5, Pianta 2.
    case 109: case 110:         // Bianco II Enter, Noki Enter.
        return false;
    }
    if (pool == ONLINE_POOL_ALL) return true;
    const bool secret = isSecretOnlyPbSlot(slot);
    // EYG supplies the Any% Pinna 6 goal; other same-shine starts stay separate.
    const int goal = kEntries[entry].result == 35 ? 121 : kEntries[entry].result;
    bool any = false;
    for (unsigned i = 0; i < sizeof(kAnyPercentTheorySlots); ++i) {
        if (slot == kAnyPercentTheorySlots[i] ||
            (secret && goal == kAnyPercentTheorySlots[i])) {
            any = true;
            break;
        }
    }
    return pool == ONLINE_POOL_ANY_PERCENT ? any : !any;
}

bool anyPercentTheoryQf(s32 *out) {
    if (!out || sActivePbProfile != 0) return false;
    s32 total = 0;
    for (u32 i = 0; i < sizeof(kAnyPercentTheorySlots); i++) {
        const s32 qf = activePBs()[kAnyPercentTheorySlots[i]];
        if (qf < 0) return false;
        total += qf;
    }
    *out = total;
    return true;
}

int pbProfile() { return sActivePbProfile; }

const char *pbProfileName(int profile) {
    if (profile == 0) return "Any percent";
    if (profile == 1) return "120 Shines";
    if (profile == SUSAMUNE_HOVERLESS_PROFILE) return kHoverlessProfileName;
    if (profile >= 2 && profile < SUSAMUNE_ILING_PROFILE_COUNT) {
        return sCustomPbProfileNames[profile - 2];
    }
    return "";
}

bool pbProfileNameEditable(int profile) {
    return profile >= 2 && profile < SUSAMUNE_ILING_PROFILE_COUNT;
}

void cyclePbProfile(int direction) {
    SplitStats::invalidateAttempt();
    if (sRunning && !sAwaitingStageSetup) {
        sRejectionCause = REJECT_PROFILE_CHANGED;
        invalidateForAssist(Assist::OTHER);
    }
    const int count = SUSAMUNE_ILING_PROFILE_COUNT + (Hoverless::available() ? 1 : 0);
    sActivePbProfile = (u8)((sActivePbProfile + count + direction) % count);
    Hoverless::setProfile(sActivePbProfile);
    sBannerFrames = 0;
    reconcileRecordsPBs();
    markPBsDirty();
}

void setPbProfileName(int profile, const char *name) {
    if (!pbProfileNameEditable(profile)) return;
    copyProfileName(sCustomPbProfileNames[profile - 2], name,
                    defaultCustomProfileName(profile - 2));
    markPBsDirty();
}

int jumpGroup(int entry, int direction) {
    int group = 0;
    while (group + 1 < GROUP_COUNT && entry >= kGroupFirst[group + 1]) {
        group++;
    }
    group += direction > 0 ? 1 : -1;
    if (group < 0) {
        group = GROUP_COUNT - 1;
    } else if (group >= GROUP_COUNT) {
        group = 0;
    }
    return kGroupFirst[group];
}

bool beginsGroup(int entry) {
    for (int group = 0; group < GROUP_COUNT; group++) {
        if (entry == kGroupFirst[group]) {
            return true;
        }
    }
    return false;
}

const char *groupName(int entry) {
    int group = 0;
    while (group + 1 < GROUP_COUNT && entry >= kGroupFirst[group + 1]) group++;
    return kMenuGroupNames + kMenuGroupOffsets[group];
}

int menuEntryAt(int position) {
    if (position < 0 || position >= kEntryCount) return -1;
    static const u8 kInsertAfter[] = {
        4, 9, 19, 27, 37, 41, 48, 55, 59, 73, 84, 120, 120
    };
    static const u8 kInsertedEntry[] = {
        122, 123, 124, 125, 121, 126, 127, 128, 129, 130, 131, 132, 133
    };
    int projected = 0;
    for (int entry = 0; entry < kEntryGelatoGbs; entry++) {
        if (projected++ == position) return entry;
        for (u32 insert = 0; insert < sizeof(kInsertAfter); insert++) {
            if (kInsertAfter[insert] == entry) {
                if (projected++ == position) return kInsertedEntry[insert];
            }
        }
    }
    return -1;
}

int menuPositionOf(int entry) {
    for (int position = 0; position < kEntryCount; position++) {
        if (menuEntryAt(position) == entry) return position;
    }
    return -1;
}

int jumpMenuGroup(int position, int direction) {
    int group = 0;
    while (group + 1 < GROUP_COUNT &&
           position >= kMenuGroupFirst[group + 1]) {
        group++;
    }
    group += direction > 0 ? 1 : -1;
    if (group < 0) {
        group = GROUP_COUNT - 1;
    } else if (group >= GROUP_COUNT) {
        group = 0;
    }
    return kMenuGroupFirst[group];
}

bool beginsMenuGroup(int position) {
    for (int group = 0; group < GROUP_COUNT; group++) {
        if (position == kMenuGroupFirst[group]) return true;
    }
    return false;
}

const char *menuGroupName(int position) {
    int group = 0;
    while (group + 1 < GROUP_COUNT &&
           position >= kMenuGroupFirst[group + 1]) {
        group++;
    }
    return kMenuGroupNames + kMenuGroupOffsets[group];
}

int activeParentEpisode(u8 parentArea) {
    if (sRunning) {
        const u8 startParent = LevelWarp::parentArea(sAttemptStart.area);
        if (sAttemptStart.area == parentArea || startParent == parentArea)
            return sAttemptStart.gameInt3;
    }
    return sPinnaEygRestart &&
                   parentArea == TGameSequence::AREA_PINNABEACH
               ? kPinnaEygParentEpisode
               : -1;
}

bool forceParentFullRestart(u8 parentArea) {
    return sPinnaEygRestart &&
           parentArea == TGameSequence::AREA_PINNABEACH;
}

bool preserveRetailExitArea() {
    if (!sRunning || !validEntry(sSelectedEntry) ||
        kEntries[sSelectedEntry].result != 30) {
        return false;
    }
    const TGameSequence &scene = gpApplication.mCurrentScene;
    return (scene.mAreaID == 0x0D && scene.mEpisodeID == 0) ||
           (scene.mAreaID == 0x3A && scene.mEpisodeID == 1);
}

bool copySessionDeathRetryDest(int entry, LevelWarp::Dest *out) {
    if (!out || entry < 0 || entry >= kEntryCount || !sRunning ||
        !sAttemptReady || sSelectedEntry != entry || isPlazaEntry(entry) ||
        entryFinish(kEntries[entry]) == FINISH_DEATH ||
        !stageObjectsLive() ||
        gpMarDirector->mCurState != TMarDirector::STATE_DEATH ||
        !TFlagManager::smInstance) {
        return false;
    }

    const TGameSequence &scene = gpApplication.mCurrentScene;
    const u8 area = scene.mAreaID;
    // Retail retries internal scenes in place. Only a death in the selected
    // start scene needs a redirect before it can fall back to the Plaza.
    if (!sceneMatches(scene, sAttemptStart)) return false;

    // Direct Secrets and Sunshine's special retries keep their own death
    // semantics.
    const bool specialRetry =
        sSelectedEntry == kEntryNoki4Eel ||
        (area >= 0x14 && area < 0x35) ||
        area == TGameSequence::AREA_AIRPORT ||
        area == TGameSequence::AREA_CORONABOSS;
    if (specialRetry ||
        (u8)TFlagManager::smInstance->getFlag(0x40003) !=
            sAttemptStart.gameInt3) {
        return false;
    }

    *out = sAttemptStart;
    return true;
}

void restoreWarpStartSnapshot() {
    if (!sWarpRollbackValid) return;
    // A reopened menu may have replaced the IL's temporary choice. Preserve
    // that newer intent instead of restoring over it on a late cancellation.
    const u8 currentFludd = gSettings.get(SETTING_FLUDD_SECRETS);
    const bool restoreFludd =
        currentFludd == sWarpRollbackAppliedFluddSecrets &&
        currentFludd != sWarpRollbackFluddSecrets;
    if (restoreFludd) {
        gSettings.set(SETTING_FLUDD_SECRETS, sWarpRollbackFluddSecrets);
        if (gMenu) gMenu->scheduleSettingsSave();
    }
    sPinnaEygRestart = sWarpRollbackPinnaEygRestart;
    sWarpRollbackValid = false;
}

bool start(int entry, u32 approvedDiscardToken) {
    if (!validEntry(entry)) return false;
    restoreWarpStartSnapshot();
    clearAttempt();
    if (gSettings.getBool(SETTING_DISABLE_WARPS)) {
        return false;
    }

    sWarpRollbackValid = true;
    sWarpRollbackPinnaEygRestart = sPinnaEygRestart;
    sWarpRollbackFluddSecrets = gSettings.get(SETTING_FLUDD_SECRETS);
    const Entry &item = kEntries[entry];
    const u8 routeFlags = item.flags & ENTRY_FLAG_MASK;
    if (fullRedsBaseShine(entry) >= 0) {
        gSettings.set(SETTING_FLUDD_SECRETS, 2);
    } else if ((routeFlags & (ENTRY_CLEAR_RESULT | ENTRY_CARRY_OVERLAY)) ==
        (ENTRY_CLEAR_RESULT | ENTRY_CARRY_OVERLAY)) {
        gSettings.set(SETTING_FLUDD_SECRETS, 1);
    } else if (routeFlags == ENTRY_CARRY_OVERLAY) {
        gSettings.set(SETTING_FLUDD_SECRETS, 2);
    }
    sWarpRollbackAppliedFluddSecrets =
        gSettings.get(SETTING_FLUDD_SECRETS);
    const LevelWarp::Dest destination = selectedStart(entry);
    armAttempt(item, entry, &destination);
    if (isPlazaEntry(entry)) {
        if (!TFlagManager::smInstance) {
            cancelWarpStart();
            return false;
        }
        const LevelWarp::Dest source = {
            static_cast<u8>(sAttemptStart.gameInt3 & ~LevelWarp::Dest::POST_CORONA), 0, 0};
        const LevelWarp::Dest destination = {item.start.area, sAttemptStart.episode,
            (u8)(sAttemptStart.gameInt3 & LevelWarp::Dest::POST_CORONA)};
        LevelWarp::warpFromGuarded(source, destination,
                                   approvedDiscardToken, true);
        return true;
    }

    if (entry == kEntryPinna8 && sameDest(destination, item.start)) {
        // Pinna 8 reuses the park scene for its entrance and post-coaster
        // phases. A synthetic self-source resets retail's entrance selector.
        LevelWarp::warpFromGuarded(item.start, item.start,
                                   approvedDiscardToken, true);
        return true;
    }

    LevelWarp::warpToGuarded(destination, approvedDiscardToken, true);
    return true;
}

bool start(int entry) {
    return start(entry, 0);
}

#if TIMEWARP_LIVE_RACING
bool startOnline(int entry, int episode) {
    if (!validEntry(entry) || episode < 0 || episode >= 8) return false;
    const int index = episodeChoiceIndex(entry);
    const u8 previous = index >= 0 ? sEpisodeChoices[index] : 0;
    const int location = SusamuneILStartIndex(entry);
    const unsigned savedLocation = configuredLocation(entry);
    if (location >= 0) SusamuneSetILStartValue(sStartChoices, location, 0);
    if (index >= 0) sEpisodeChoices[index] = index < SUSAMUNE_IL_ONLINE_EPISODE_COUNT ? static_cast<u8>(episode + 1) : 0;
    char name[64]; u32 token;
    const bool blocked = copyWarpDiscardName(entry, name, sizeof(name), &token);
    const bool started = !blocked && start(entry);
    if (index >= 0) sEpisodeChoices[index] = previous;
    if (location >= 0) SusamuneSetILStartValue(sStartChoices, location, savedLocation);
    sOnlineStartValid = started;
    if (started) { sOnlineStart = sAttemptStart; sOnlineEntry = entry; }
    return started;
}
#endif

bool copyWarpDiscardName(int entry, char *out, u32 size, u32 *outToken) {
    if (!validEntry(entry) ||
        gSettings.getBool(SETTING_DISABLE_WARPS)) return false;
    const LevelWarp::Dest start = selectedStart(entry);
    const s32 variant = isPlazaEntry(entry) ? 0 : start.gameInt3;
    return Ghost::copyWarpDiscardName(start.area, start.episode,
                                      variant, true, out, size, outToken);
}

void cancelWarpStart() {
    StageLoader::onILWarpCancelled();
    clearAttempt();
    restoreWarpStartSnapshot();
}

void commitWarpStart() {
    sWarpRollbackValid = false;
}

void cancelPendingWarp() {
    LevelWarp::cancelPending();
}

void clearPB(int entry) {
    const int slot = pbSlot(entry);
    activePBs()[slot] = -1;
    markPBsDirty();
    sBannerFrames = 0;
    reconcileRecordsPBs();
}

void onWarpTail() {
    if (!sRunning || !validEntry(sSelectedEntry)) {
        return;
    }
    if (isPlazaEntry(sSelectedEntry)) {
        applyPlazaOverlay(sSelectedEntry);
    } else {
        applyEntryOverlay(sSelectedEntry);
    }
}

void resetAfterObserver() {
    clearAttempt();
}

void onDeparture() {
    if (gpApplication.mContext != TApplication::CONTEXT_DIRECT_STAGE ||
        !gpMarDirector || !gpMarDirector->_260) return;
    // This is after retail moveStage, but before the next stage creates Mario.
    if (TFlagManager::smInstance) {
        if (sTemporaryRocketActive)
            TFlagManager::smInstance->setFlag(0x40004, sSavedSecondNozzleFlag);
        else if (sBowserNozzleShieldActive)
            TFlagManager::smInstance->setFlag(0x40004, sSavedBowserNozzleFlag);
    }
    sTemporaryRocketActive = sBowserNozzleShieldActive = false;
    sRocketEquipPending = sBowserNozzleShieldPending = false;
}

void beforeStageSetup() {
    const TGameSequence &scene = gpApplication.mCurrentScene;

    if (sPinnaEygRestart &&
        scene.mAreaID != TGameSequence::AREA_PINNABEACH &&
        LevelWarp::parentArea(scene.mAreaID) !=
            TGameSequence::AREA_PINNABEACH)
        sPinnaEygRestart = false;

    if (sBowserNozzleShieldActive) {
        if (TFlagManager::smInstance) {
            TFlagManager::smInstance->setFlag(0x40004,
                                              sSavedBowserNozzleFlag);
        }
        sBowserNozzleShieldActive = false;
    }
    sBowserNozzleShieldPending = false;

    if (sRunning && sTransitionPending && validEntry(sSelectedEntry) &&
        sFinishKind == FINISH_TRANSITION) {
        clearAttempt();
    }

    if (sRunning) {
        if (sceneMatches(scene, sAttemptStart)) {
            // Balloons returns to its exact start scene without restarting
            // QFT. Keep the parent attempt armed for the spawned Shine.
            sAttemptReady = isPinnaEightReturn(scene);
            sAttemptSerial = gQFTTimer.attemptSerial();
            if (!sAttemptReady)
                beginAttemptScene(validEntry(sSelectedEntry) ? sSelectedEntry
                                                            : entryForStartScene(scene));
            if (isPlazaEntry(sSelectedEntry)) {
                applyPlazaOverlay(sSelectedEntry);
            } else if (sSelectedEntry >= 0) {
                applyEntryOverlay(sSelectedEntry);
            }
            return;
        }
        if (validEntry(sSelectedEntry) &&
            acceptsSelectedOriginScene(kEntries[sSelectedEntry], scene)) {
            // Their cutscene hops do not restart QFT, so keep the selected
            // attempt eligible across every intermediate scene.
            if (sAwaitingStageSetup) beginAttemptScene(sSelectedEntry);
            sAttemptReady = true;
            sAttemptSerial = gQFTTimer.attemptSerial();
            return;
        }
        if (!isPlazaEntry(sSelectedEntry) &&
            isInternalScene(sAttemptStart, scene)) {
            if (validEntry(sSelectedEntry) &&
                (kEntries[sSelectedEntry].flags & ENTRY_CARRY_OVERLAY)) {
                applyEntryOverlay(sSelectedEntry);
            }
            return;
        }
        clearAttempt();
    }

    const bool bonusRetry = validEntry(sSelectedEntry) &&
                            isBonusShine(kEntries[sSelectedEntry]);
    const int selected = validEntry(sSelectedEntry) &&
                         sceneMatches(scene, bonusRetry ? sAttemptStart
                                                        : kEntries[sSelectedEntry].start)
                             ? sSelectedEntry : -1;
    const int entry = selected >= 0 ? selected : entryForStartScene(scene);
    sSelectedEntry = -1;
    if (entry >= 0) {
        // Natural entry and ordinary level reset arm every valid result from
        // this start scene; the exact TShine id chooses the PB at the finish.
        armAttempt(kEntries[entry], selected, bonusRetry && selected >= 0
                                                ? &sAttemptStart : nullptr);
        beginAttemptScene(entry);
        if (selected >= 0) applyEntryOverlay(selected);
    }
}

void onStageSetup() {
    if (!sRunning) {
        return;
    }

    const TGameSequence &scene = gpApplication.mCurrentScene;
    const bool atStart = sceneMatches(scene, sAttemptStart);
    const bool plaza = isPlazaEntry(sSelectedEntry);
    const bool internal = !plaza &&
                          isInternalScene(sAttemptStart, scene);
    if (!atStart && !internal) {
        return;
    }

    if (plaza) {
        restorePlazaSetupState();
        u8 &story = TFlagManager::smInstance->Type1Flag.m1Type[0x70];
        story = plazaStoryProfile(sAttemptStart.episode, story);
        reapplyOverlayFlags();
        if (sAttemptStart.episode == 8) {
            TMapObjBase *coverFruit = findCoverFruit();
            if (coverFruit) {
                coverFruit->makeObjAppeared();
            }
        }
        if (!plazaOverlayRunsLive(sSelectedEntry)) {
            restoreOverlayFlags(true);
            restorePlazaStoryFlags();
        }
    } else if (validEntry(sSelectedEntry) &&
               (kEntries[sSelectedEntry].flags & ENTRY_CARRY_OVERLAY)) {
        // Full Reds enters the secret through its parent stage. The completed
        // main-Shine flag must survive until the portal chooses replay mode.
        const bool keepForChild = atStart &&
            fullRedsBaseShine(sSelectedEntry) >= 0;
        sCarryRestorePending = !keepForChild && sOverlayCount != 0;
    } else {
        restoreOverlayFlags();
    }

    sRocketEquipPending = atStart && validEntry(sSelectedEntry) &&
        sSelectedEntry == kEntryGelato4Inside;
    sBowserNozzleShieldPending = atStart && validEntry(sSelectedEntry) &&
        sSelectedEntry == kEntryBowser;
    if (sBowserNozzleShieldPending && TFlagManager::smInstance) {
        // An intro can be left before the first ordinary gameplay update.
        sSavedBowserNozzleFlag = TFlagManager::smInstance->getFlag(0x40004);
        sBowserNozzleShieldActive = true;
        sBowserNozzleShieldPending = false;
    }
}

const char *sirenaPineappleLabel() {
    if (!stageObjectsLive() || gpApplication.mCurrentScene.mAreaID != 1)
        return "Plaza only";
    return TFlagManager::smInstance->getBool(0x1038B) ? "Removed" : "Present";
}

void toggleSirenaPineapple() {
    if (!stageObjectsLive() || gpApplication.mCurrentScene.mAreaID != 1 ||
        !TFlagManager::smInstance) return;
    TMapObjBase *fruit = findCoverFruit();
    if (!fruit) return;
    const bool show = TFlagManager::smInstance->getBool(0x1038B);
    // Detach a held fruit before restoring its original pipe position.
    fruit->makeObjDead();
    if (show) {
        fruit->mTranslation = fruit->mInitialPosition;
        fruit->mRotation = fruit->mInitialRotation;
        fruit->makeObjAppeared();
    }
    TFlagManager::smInstance->setBool(!show, 0x1038B);
    invalidateForAssist();
    Ghost::invalidateForAssist();
}

bool resultPendingForDeparture() {
    if(!sRunning||sAwaitingStageSetup||!sAttemptReady||sFinishKind!=FINISH_SHINE||!stageObjectsLive())return false;
    s32 qf;bool stopped=false;
    if(gQFTTimer.currentQf(&qf,&stopped)&&stopped)return true;
    return gpMarioOriginal&&gpMarioOriginal->mState==TMario::STATE_SHINE_C&&
        gpMarioOriginal->mGrabTarget&&gpMarioOriginal->mGrabTarget->mObjectID==0x20000013u;
}

static bool consumeSelectedTransition(s32 &qf) {
    if (!sRunning || !sAttemptReady || sAwaitingStageSetup || sTransitionPending ||
        !validEntry(sSelectedEntry) || sFinishKind != FINISH_TRANSITION) return false;
    s32 entryQf;
    u16 target;
    if (!gQFTTimer.transitionEntryQf(&entryQf, &target) ||
        StageTransition::area(target) != kEntries[sSelectedEntry].result) return false;
    return gQFTTimer.consumeTransition(&qf, &target);
}

void update() {
    Hoverless::service();
    servicePBSave();

    const u8 globalAssistReasons = liveGlobalAssistReasons();
    if (sRunning && !sAwaitingStageSetup && globalAssistReasons)
        invalidateForAssist(globalAssistReasons);
    if (sActivePbProfile == SUSAMUNE_HOVERLESS_PROFILE && GhostFludd::hoverEmitted()) {
        sRejectionCause = REJECT_HOVER;
        invalidateForAssist(Assist::OTHER);
    }
    if (secretAttemptUsedFludd()) {
        sRejectionCause = REJECT_SECRET_FLUDD;
        invalidateForAssist(Assist::OTHER);
    }
    if (sRunning && stageObjectsLive() && gpMarDirector->mGCConsole &&
        gpMarDirector->mGCConsole->mIsTimerMoving) {
        sNativeIgt = true;
    }

    if (sBowserNozzleShieldPending && stageObjectsLive() &&
        TFlagManager::smInstance) {
        sSavedBowserNozzleFlag =
            TFlagManager::smInstance->getFlag(0x40004);
        sBowserNozzleShieldActive = true;
        sBowserNozzleShieldPending = false;
    }

    if (sRocketEquipPending && stageObjectsLive() && gpMarioOriginal &&
        gpMarioOriginal->mFludd &&
        TFlagManager::smInstance) {
        TWaterGun *fludd = gpMarioOriginal->mFludd;
        sSavedSecondNozzle = fludd->mSecondNozzle;
        sSavedSecondNozzleFlag =
            TFlagManager::smInstance->getFlag(0x40004);
        sTemporaryRocketActive = true;

        fludd->changeNozzle(TWaterGun::Spray, true);
        fludd->mSecondNozzle = TWaterGun::Rocket;
        fludd->mCurrentWater =
            fludd->mNozzleList[TWaterGun::Spray]->mEmitParams.mAmountMax.get();
        sRocketEquipPending = false;
    }

    // Sunshine saves the live backup nozzle into 0x40004 while departing.
    // Keep the IL-only Rocket from escaping into the next stage.
    if (sTemporaryRocketActive && TFlagManager::smInstance) {
        TFlagManager::smInstance->setFlag(0x40004,
                                          sSavedSecondNozzleFlag);
    }
    if (sBowserNozzleShieldActive && TFlagManager::smInstance) {
        TFlagManager::smInstance->setFlag(0x40004,
                                          sSavedBowserNozzleFlag);
    }

    s32 transitionQf;
    if (consumeSelectedTransition(transitionQf)) {
        recordResult(sSelectedEntry, transitionQf);
        // Keep route flags until departure, without accepting another endpoint.
        sTransitionPending = true;
        return;
    }

    if ((sOverlayCount != 0 || sHavePlazaStoryFlags ||
         (!sRunning && validEntry(sSelectedEntry))) &&
        gpApplication.mContext != TApplication::CONTEXT_DIRECT_STAGE &&
        gpApplication.mContext != TApplication::CONTEXT_DIRECT_MOVIE &&
        gpApplication.mContext != TApplication::CONTEXT_DIRECT_SHINE_SELECT) {
        // An aborted intermediate movie must not carry practice flags into
        // file select or another save file.
        clearAttempt();
    }

    if (!pbRecordingEnabled()) {
        sFanfareDelay = 0;
        sBannerFrames = 0;
    } else if (!gSettings.getBool(SETTING_ILING_POPUP)) {
        sBannerFrames = 0;
    }

    if (sFanfareDelay > 0 && --sFanfareDelay == 0 &&
        gSettings.getBool(SETTING_ILING_FANFARE)) {
        MSBgm::stopBGM(BGM_GET_SHINE, 0);
        startPbFanfare();
    }

    if (sBannerFrames > 0) {
        sBannerFrames--;
    }
    if (sAchievementChimeBlockFrames > 0) {
        sAchievementChimeBlockFrames--;
    }
    if (!sRunning || sAwaitingStageSetup) {
        return;
    }

    if (!sCardSaveGuardInstalled && temporaryProgressionActive() && stageObjectsLive() &&
        (gpMarDirector->mCurState == TMarDirector::STATE_PAUSE_MENU ||
         gpMarDirector->mCurState == TMarDirector::STATE_SAVE_CARD)) {
        // Keep the conservative fallback if the native save sites differ.
        clearAttempt();
        return;
    }

    if (sTransitionPending && sFinishKind == FINISH_TRANSITION) {
        return;
    }

    const u32 serial = gQFTTimer.attemptSerial();
    if (sAttemptReady && serial != sAttemptSerial) {
        const TGameSequence &scene = gpApplication.mCurrentScene;
        const bool sessionChildReset =
            validEntry(sSelectedEntry) && (StageLoader::active()
#if TIMEWARP_LIVE_RACING
                || LiveRace::racingEntry(sSelectedEntry)
#endif
            ) &&
            isInternalScene(sAttemptStart, scene);
        if (sceneMatches(scene, sAttemptStart) || sessionChildReset ||
            (validEntry(sSelectedEntry) &&
             acceptsSelectedOriginScene(kEntries[sSelectedEntry], scene))) {
            // A session that reached a child keeps its parent route identity;
            // retail already respawned it at the correct internal checkpoint.
            sAttemptSerial = serial;
            sChildRetryContinuation = sessionChildReset;
            sAssistReasons = liveGlobalAssistReasons();
            sRejectionCause = sAssistReasons ? liveRejectionCause() : REJECT_PRACTICE;
            sRecordsEligible = !sessionChildReset && !sessionStartChanged() &&
                               sAssistReasons == 0;
            sNativeIgt = false;
            const int entry = validEntry(sSelectedEntry)
                                  ? sSelectedEntry
                                  : entryForStartScene(scene);
            captureGhostRace(entry);
            Records::onILAttemptStarted(entry);
            if (entry >= 0) {
                StageLoader::onILAttemptStarted(entry, sessionChildReset);
                // A full-route split attempt cannot restart inside its child:
                // its parent checkpoints are no longer reachable.
                if (sessionChildReset)
                    SplitStats::onILAttemptEnded();
                else
                    SplitStats::onILAttemptStarted(entry, sRecordsEligible);
            }
            if (!sRecordsEligible) {
                Records::invalidateAttempt(sAssistReasons ? sAssistReasons
                                                          : Assist::OTHER);
                if (sessionChildReset || sAssistReasons)
                    StageLoader::invalidatePlaylistBest();
                SplitStats::invalidateAttempt();
            }
        } else {
            // A child reset becomes an independent Secret/Reds attempt. Read
            // the temporary main-Shine mode before clearAttempt restores it.
            const int entry = isInternalScene(sAttemptStart, scene)
                                  ? entryForChildMode(scene, sSelectedEntry)
                                  : -1;
            clearAttempt();
            if (entry >= 0) {
                armAttempt(kEntries[entry], entry);
                beginAttemptScene(entry);
                sAttemptSerial = serial;
                sAttemptReady = true;
                captureGhostRace(entry);
                StageLoader::onILAttemptStarted(entry);
                SplitStats::onILAttemptStarted(entry, sRecordsEligible);
            }
            return;
        }
    }

    if (sCarryRestorePending && stageObjectsLive()) {
        // setMario has consumed the temporary mode; restore before gameplay
        // can write the memory card.
        restoreOverlayFlags();
    }

    if (!sAttemptReady) {
        if (serial == sAttemptSerial) {
            return;
        }
        sAttemptSerial = serial;
        sAttemptReady = true;
        const int entry = validEntry(sSelectedEntry)
                              ? sSelectedEntry
                              : entryForStartScene(gpApplication.mCurrentScene);
        if (entry >= 0) {
            captureGhostRace(entry);
            StageLoader::onILAttemptStarted(entry);
            SplitStats::onILAttemptStarted(entry, sRecordsEligible);
        }
    }

    if (sActivePbProfile == SUSAMUNE_HOVERLESS_PROFILE && GhostFludd::hoverEmitted()) {
        sRejectionCause = REJECT_HOVER;
        invalidateForAssist(Assist::OTHER);
    }
    s32 qf;
    int completedEntry = -1;
    if (sFinishKind == FINISH_TRANSITION) {
        return;
    } else if (sFinishKind == FINISH_BOWSER) {
        if (!gQFTTimer.consumeBowser(&qf)) {
            return;
        }
        completedEntry = validEntry(sSelectedEntry)
                             ? sSelectedEntry
                             : sAttemptStart.area == TGameSequence::AREA_CORONABOSS
                                   ? kEntryBowser
                                   : kEntryCorona;
    } else if (sFinishKind == FINISH_PLANT || sFinishKind == FINISH_DEATH) {
        if (!gQFTTimer.consumeCustom(sFinishKind == FINISH_DEATH, &qf)) {
            return;
        }
        completedEntry = sSelectedEntry;
    } else {
        if (!gQFTTimer.consumeShine(&qf)) {
            return;
        }
        const u32 shineId = *reinterpret_cast<volatile u32 *>(
            SUSAMUNE_ADDR_LAST_SHINE_ID);
        if (shineId <= 0xFF) {
            completedEntry = entryForResult((u8)shineId);
        }
    }

    if (completedEntry >= 0) {
        recordResult(completedEntry, qf);
    }
    if (completedEntry >= 0 && sFinishKind == FINISH_PLANT) {
        // The timed hit precedes the retail death/event sequence. Keep
        // ownership of the Plaza flags until reset, departure or pause.
        sAttemptReady = false;
        return;
    }
    clearAttemptForRetry();
}

void onSavestateSaved() {
    sSavedAttemptState = sAttemptState;
    sSavedPinnaEygRestart = sPinnaEygRestart;
    sHaveSavedAttempt = true;
}

int activeEntry() { return sRunning?sSelectedEntry:-1; }

void captureTraceContext(unsigned words[6]) {
    words[0] = sActivePbProfile;
    words[1] = sRunning && validEntry(sSelectedEntry) ? unsigned(sSelectedEntry + 1) : 0;
    words[2] = gSettings.getBool(SETTING_ILING_RECORDING) ? 128u : 0u;
    words[3] = words[4] = words[5] = 0;
    if (!sRunning) return;
    words[2] |= 1u | (sAttemptReady ? 2u : 0u) |
        (sAwaitingStageSetup ? 4u : 0u) | (sRecordsEligible ? 8u : 0u) |
        (sSecretOnly ? 16u : 0u) | (sChildRetryContinuation ? 32u : 0u) |
        (sessionStartChanged() ? 64u : 0u);
    words[3] = (unsigned(sAttemptStart.area) << 24) |
        (unsigned(sAttemptStart.episode) << 16) | sAttemptStart.gameInt3;
    words[4] = sAssistReasons;
    words[5] = rejectionCause();
}

void captureSavestate(SavestateData &out) {
    SavedAttemptData saved = {};
    saved.attempt = sAttemptState;
    saved.secondNozzleFlag = sSavedSecondNozzleFlag;
    saved.bowserNozzleFlag = sSavedBowserNozzleFlag;
    saved.secondNozzle = sSavedSecondNozzle;
    saved.pinnaEygRestart = sPinnaEygRestart;
    saved.temporaryRocket = sTemporaryRocketActive;
    saved.bowserShieldPending = sBowserNozzleShieldPending;
    saved.bowserShieldActive = sBowserNozzleShieldActive;
    memcpy(&out, &saved, sizeof(saved));
}

void restoreSavestate(const SavestateData &data) {
    SavedAttemptData saved;
    memcpy(&saved, &data, sizeof(saved));
    sSavedAttemptState = saved.attempt;
    sSavedSecondNozzleFlag = saved.secondNozzleFlag;
    sSavedBowserNozzleFlag = saved.bowserNozzleFlag;
    sSavedSecondNozzle = saved.secondNozzle;
    sSavedPinnaEygRestart = saved.pinnaEygRestart;
    sTemporaryRocketActive = saved.temporaryRocket;
    sBowserNozzleShieldPending = saved.bowserShieldPending;
    sBowserNozzleShieldActive = saved.bowserShieldActive;
    sHaveSavedAttempt = true;
    onSavestateLoaded();
}

void onSavestateLoaded() {
    FinishBreakdown::invalidate();
    sFanfareDelay = 0;
    sAchievementChimeBlockFrames = 0;
    sBannerFrames = 0;
    sHaveSetupShineCount = false;
    sHaveSetupMovieFlag = false;
    const bool streakPractice = StageLoader::onSavestateLoaded();
    if (sRunning) StageLoader::invalidatePlaylistBest();
    if (!sHaveSavedAttempt) {
        if (sRunning) StageLoader::onILAttemptEnded();
        sRunning = false;
        sAttemptReady = false;
        sCarryRestorePending = false;
        sTransitionPending = false;
        sHavePlazaStoryFlags = false;
        sOverlayCount = 0;
        sSecretOnly = false;
        sSelectedEntry = -1;
        return;
    }
    // Loaded time stays disarmed; retain Secret/Reds identity separately from
    // the temporary progression flags that must be returned before gameplay.
    sAttemptState = sSavedAttemptState;
    sPinnaEygRestart = sSavedPinnaEygRestart;
    if (streakPractice) {
        sRecordsEligible = false;
        sAssistReasons |= Assist::OTHER;
        sAttemptSerial = gQFTTimer.attemptSerial();
        return;
    }
    clearAttemptForRetry();
}

void invalidateForAssist(u8 reasons) {
    if (!sRunning || sAwaitingStageSetup) return;
    if ((reasons & Assist::OTHER) && sRejectionCause == REJECT_PRACTICE)
        sRejectionCause = liveRejectionCause();
    const u8 added = reasons & ~sAssistReasons;
    if (!added) return;
    sAssistReasons |= reasons;
    Records::invalidateAttempt(added);
    if (!sRecordsEligible) return;
    sRecordsEligible = false;
    StageLoader::invalidatePlaylistBest();
    SplitStats::invalidateAttempt();
}

u8 rejectionCause() {
    if (sChildRetryContinuation) return REJECT_CHILD_RETRY;
    if (sessionStartChanged()) return REJECT_DIFFERENT_START;
    return sRejectionCause;
}

const char *rejectionText(u8 cause) {
    static const char reasons[] = "Practice action used\0Intro skip on\0"
        "Fast-forward used\0Frame advance / TAS used\0FLUDD used in Secret\0"
        "Position / state loaded\0Ghost Watch used\0Restarted in subarea\0"
        "Different route start\0Hover nozzle fired\0PB profile changed";
    return PackedText::at(reasons,
        cause <= REJECT_PROFILE_CHANGED ? cause : REJECT_PRACTICE);
}

u8 savestateGhostEndpoint() {
    if (!sRunning || !sAttemptReady) return SAVED_GHOST_END_NONE;
    switch (sFinishKind) {
    case FINISH_TRANSITION: return SAVED_GHOST_END_TRANSITION;
    case FINISH_PLANT: return SAVED_GHOST_END_PLANT;
    case FINISH_DEATH: return SAVED_GHOST_END_DEATH;
    default: return SAVED_GHOST_END_NONE;
    }
}

void updateSavestateGhostEndpoint(u8 endpoint) {
    if (sRunning) return;
    s32 qf;
    switch (endpoint) {
    case SAVED_GHOST_END_PLANT:
    case SAVED_GHOST_END_DEATH:
        gQFTTimer.consumeCustom(endpoint == SAVED_GHOST_END_DEATH, &qf);
        break;
    case SAVED_GHOST_END_TRANSITION: {
        u16 target;
        gQFTTimer.consumeTransition(&qf, &target);
        break;
    }
    default:
        break;
    }
}

bool achievementChimeBlocked() {
    return sAchievementChimeBlockFrames > 0;
}

static void drawRecent(Menu *menu, bool preview) {
    if (!menu || (!preview && (!gSettings.getBool(SETTING_ILING_RECENT) ||
                              sRecentCount == 0))) {
        return;
    }

    const CreationStyle &style = gCreationExtras.recentIlStyle();
    const int scale = style.scale;
    const int x = style.x;
    const int y = style.y;
    const bool shortNames = gSettings.getBool(SETTING_ILING_SHORT_NAMES);
    const int padding = style.padding == 0xff ? 0 : style.padding;
    const int rows = sRecentCount ? sRecentCount : (preview ? kRecentCount : 0);
    const int contentW = ((shortNames ? 156 : 230) * scale + 50) / 100;
    const int w = contentW + padding * 2;
    const int lineH = (15 * scale + 50) / 100;
    const int headerH = (22 * scale + 50) / 100;
    const int h = headerH + lineH * rows;
    const int textSize = (12 * scale + 50) / 100;
    const int textX = x + padding;
    const u8 *rgb = gCreationExtras.recentIlTextRgb();
    const int brightness = style.textBrightness;
    u8 litRgb[3];
    for (int channel = 0; channel < 3; channel++) {
        const int value = (int)rgb[channel] * brightness / 100;
        litRgb[channel] = (u8)(value > 255 ? 255 : value);
    }
    const Color textColor(litRgb[0], litRgb[1], litRgb[2], style.textA);
    if (rows) {
        if (style.padding != 0xff) {
            menu->fillBox(x, y, w, h,
                          Color(style.bgR, style.bgG, style.bgB, style.bgA));
            menu->fillBox(x, y, (3 * scale + 50) / 100, h,
                          Color(80, 180, 255, style.bgA));
        }
        menu->drawText("Recent ILs", textX,
                       y + (5 * scale + 50) / 100, textSize, textSize,
                       textColor);

        static const char kPreviewShortNames[] =
            "BH3\0RH2R\0GB1S\0PP6F\0B100";
        static const char kPreviewLongNames[] =
            "Bianco 3\0Ricco 2 Reds\0Gelato 1 Secret\0"
            "Pinna 6 (Full)\0Bianco 100 (E2)";
        for (int row = 0; row < rows; row++) {
            char time[20];
            const char *name;
            if (sRecentCount) {
                int index = sRecentNext - 1 - row;
                if (index < 0) index += kRecentCount;
                formatTime(sRecentQf[index], time, sizeof(time));
                name = shortNames ? shortLabel(sRecentEntry[index])
                                  : label(sRecentEntry[index]);
            } else {
                snprintf(time, sizeof(time), "1:%02d.%03d", 12 + row,
                         345 + row * 111);
                name = PackedText::at(shortNames ? kPreviewShortNames
                                                 : kPreviewLongNames,
                                      row);
            }
            char line[32];
            snprintf(line, sizeof(line), "%s  %s", name, time);
            menu->drawText(line, textX, y + headerH + row * lineH,
                           textSize, textSize, textColor);
        }
    }
}

void drawRecentPreview(Menu *menu) {
    drawRecent(menu, true);
}

void draw(Menu *menu) {
    if (!menu || menu->shown()) {
        return;
    }

    drawRecent(menu, false);

    if (sBannerFrames > 0) {
        gCreationExtras.drawPbBanner(menu, sBannerText);
    }
}

}  // namespace ILing
