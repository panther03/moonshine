// Native metadata overlay based on sup39's Customized Display data set.
// Arbitrary labels remain available through one optional ini template.

#include "susamune/metadata_display.hxx"
#include "susamune/metadata_values.hxx"
#include "susamune/metadata_order.hxx"

#include "Dolphin/printf.h"
#include "Dolphin/mem.h"
#include "SMS/Camera/PolarSubCamera.hxx"
#include "SMS/Manager/PollutionManager.hxx"
#include "SMS/Player/Mario.hxx"
#include "SMS/Player/MarioGamePad.hxx"
#include "SMS/System/Application.hxx"
#include "SMS/System/MarDirector.hxx"
#include "susamune/glyphs.hxx"
#include "susamune/menu.hxx"
#include "susamune/settings.hxx"

namespace {

typedef JUtility::TColor Color;

const int kBaseTextSize = 14;
const int kSafeRight    = 624;
const int kSafeBottom   = 456;

constexpr u8 kTextOffsets[] = {
    // Short field labels.
    205, 207, 209, 211, 213, 215, 217, 220, 223, 226, 228,
    // Menu rows. Rows 2..12 are also the long field labels.
    0, 17, 24, 35, 46, 57, 69, 86, 101, 111, 124, 145, 162, 177, 192,
};
constexpr char kMetadataText[] =
    "Metadata display\0Labels\0X Position\0Y Position\0Z Position\0"
    "Mario Angle\0Horizontal Speed\0Vertical Speed\0QF Offset\0Camera Angle\0"
    "Invincibility Frames\0Pollution Degree\0Spin Condition\0Metadata style\0"
    "Reset layout\0"
    "X\0Y\0Z\0A\0H\0V\0QF\0CA\0IF\0G\0SP\0"
    "Off\0On\0Short\0Long\0Custom";

const int kTextOnOff      = 231;
const int kTextLabelModes = 238;

constexpr char kTokenIds[] =
    "x\0y\0z\0angle\0HSpd\0VSpd\0QF\0CAngle\0invinc\0goop\0spin\0direction\0gain\0height\0action\0slope\0floor\0water\0hover";
constexpr u8 kMaximumValueSlots[] = {7, 7, 7, 5, 9, 9, 1, 5, 5, 10, 1, 9, 9, 10, 12, 8, 19, 9, 7};

template <unsigned N>
constexpr int stringCount(const char (&pool)[N]) {
    int count = 0;
    for (unsigned i = 0; i < N; i++) {
        if (pool[i] == '\0') count++;
    }
    return count;
}

static_assert(MetadataDisplay::FIELD_COUNT == MetadataOrder::Count, "metadata field order changed");
static_assert(SUSAMUNE_METADATA_FIELD_X == (1u << MetadataDisplay::FIELD_X) &&
              SUSAMUNE_METADATA_FIELD_SPIN == (1u << MetadataDisplay::FIELD_SPIN) &&
              SUSAMUNE_METADATA_FIELD_ALL == (1u << 11) - 1,
              "metadata wire bits no longer match field order");
static_assert(SUSAMUNE_METADATA_LABEL_SHORT == 0 &&
              SUSAMUNE_METADATA_LABEL_LONG == 1 &&
              SUSAMUNE_METADATA_LABEL_CUSTOM == 2,
              "metadata label mode order changed");
static_assert(sizeof(kTextOffsets) == 11 + 15,
              "metadata text offsets changed");
static_assert(sizeof(kMetadataText) == 256, "metadata text offsets need updating");
static_assert(stringCount(kTokenIds) == MetadataDisplay::FIELD_COUNT,
              "metadata token ids changed");
static_assert(sizeof(kMaximumValueSlots) == MetadataDisplay::FIELD_COUNT,
              "metadata maximum widths changed");

inline u32 fieldBit(int field) { return 1u << field; }

inline const char *onOffText(bool on) {
    return kMetadataText + kTextOnOff + (on ? 4 : 0);
}

inline const char *labelModeText(int mode) {
    return kMetadataText + kTextLabelModes + mode * 6 - (mode >> 1);
}

const char kDefaultFormat[] =
    "X <x|.0>\\nY <y|.0>\\nZ <z|.0>\\nA <angle>\\n"
    "H <HSpd|.2>\\nV <VSpd|.2>\\nQF <QF>\\nCA <CAngle>\\n"
    "IF <invinc>\\nG <goop>\\nSP <spin>";
static_assert(sizeof(kDefaultFormat) <= SUSAMUNE_METADATA_FORMAT_SIZE,
              "default metadata format no longer fits the wire config");

inline int clampi(int v, int lo, int hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

// Old builds ignore the high five bits of the original 11-field mask.
u16 packDisplayFields(u32 fields, u8 decimalMode) {
    return (fields & SUSAMUNE_METADATA_FIELD_ALL) |
           (decimalMode ? 0x4000u | (u16(decimalMode) << 11) : 0u);
}

u8 unpackDecimalMode(u16 fields) {
    const u8 mode = (fields >> 11) & 7u;
    return (fields & 0xc000u) == 0x4000u && mode <= 6 ? mode : 0;
}

struct LayoutOptions {
    int fieldGap;
    int rowGap;
    int columns;
    bool compact;
    int valueGap;
};

LayoutOptions layoutOptions(u8 fieldGap, u8 rowGap, u8 columns, bool compact,
                            u8 valueGap) {
    return LayoutOptions{
        clampi(fieldGap, 0, 32), clampi(rowGap, 0, 16),
        clampi(columns, 0, MetadataDisplay::FIELD_COUNT), compact,
        clampi(valueGap, 0, 32),
    };
}

const char *numberLabel(u8 value) {
    static char label[4];
    snprintf(label, sizeof(label), "%u", value);
    return label;
}

int lineHeight(int size, int gap, int rows) {
    const int base = size + 3;
    const int fitting = rows > 0 ? kSafeBottom / rows : base + gap;
    return clampi(base + gap, base, fitting > base ? fitting : base);
}

int textGlyphBytes(const char *text) {
    const u8 c = (u8)text[0];
    return ((c >= 0x81 && c <= 0x9f) || (c >= 0xe0 && c <= 0xfc)) && text[1]
               ? 2 : 1;
}

int textSize(const CreationStyle &style) {
    return clampi(kBaseTextSize * (int)style.scale / 100, 7, 28);
}

int enabledLineCount(const MetadataDisplayLiveCfg &cfg, const char *format,
                     u32 formatLength) {
    if (cfg.labelMode == SUSAMUNE_METADATA_LABEL_CUSTOM) {
        int lines = 1;
        for (u32 i = 0; i < formatLength; i++) {
            if (format[i] == '\\' && i + 1 < formatLength && format[i + 1] == '\\') {
                i++;
            } else if (format[i] == '\n' ||
                       (format[i] == '\\' && i + 1 < formatLength &&
                        format[i + 1] == 'n')) {
                lines++;
                if (format[i] == '\\') i++;
            }
        }
        return lines;
    }

    int lines = 0;
    for (int i = 0; i < MetadataDisplay::FIELD_COUNT; i++) {
        if (cfg.fieldMask & fieldBit(i)) lines++;
    }
    return lines;
}

struct Values {
    f32 x;
    f32 y;
    f32 z;
    f32 hSpd;
    f32 vSpd;
    u16 angle;
    u16 cameraAngle;
    u8  qf;
    s16 invinc;
    u32 goop;
    bool spin;
    MetadataValues::Extra extra;
    u8 decimalMode;
};

Values readValues(unsigned extraFields) {
    Values v = {};
    TMario *mario = gpMarioOriginal;
    if (!mario) return v;

    v.extra = MetadataValues::read(mario, gpMarDirector ? gpMarDirector->unk58 : 0, extraFields);
    v.x      = mario->mTranslation.x;
    v.y      = mario->mTranslation.y;
    v.z      = mario->mTranslation.z;
    v.angle  = (u16)mario->mAngle.y;
    v.hSpd   = mario->mForwardSpeed;
    v.vSpd   = mario->mSpeed.y;
    v.qf     = gpMarDirector ? (u8)(gpMarDirector->unk58 & 3) : 0;
    v.cameraAngle = gpCamera ? (u16)(gpCamera->mHorizontalAngle - 0x8000) : 0;
    v.invinc = (s16)(mario->mInvincibilityFrames >> 2);
    // EX maps do not have a meaningful pollution count. Some retain a global
    // manager pointer while their scene resources are being exchanged, so do
    // not traverse its stage-owned layer array there.
    const u8 area = gpMarDirector ? gpMarDirector->mAreaID : 0xFF;
    const bool exMap = area > 0x14 && area < 0x35;
    v.goop = (gpPollution && !exMap) ? gpPollution->getPollutionDegree() : 0;

    int spinDirection = 0;
    v.spin = mario->checkStickRotate(&spinDirection);
    return v;
}

Values editorValues() {
    Values v = {};
    v.x = v.y = v.z = 9999999.0f;
    v.hSpd = v.vSpd = 999999.0f;
    v.angle = v.cameraAngle = 0xffff;
    v.qf = 3;
    v.invinc = 0x7fff;
    v.goop = 0xffffffff;
    v.spin = true;
    v.extra = {359.9f,999.99f,99999.99f,89.9f,100.0f,999,0xFFFFFFFF,0xFFFF,true,true,true};
    return v;
}

__attribute__((noinline))
void formatValue(char *out, u32 cap, int field, int precision, const Values &v);

int fieldPrecision(int field, u8 decimalMode) {
    if (decimalMode) return decimalMode - 1;
    if (field >= MetadataDisplay::FIELD_DIRECTION) return -1;
    return (field == MetadataDisplay::FIELD_HSPD ||
            field == MetadataDisplay::FIELD_VSPD) ? 2 : 0;
}

void formatField(char *out, u32 cap, int field, const char *label, const Values &v) {
    char value[48];
    formatValue(value, sizeof(value), field, fieldPrecision(field, v.decimalMode), v);
    snprintf(out, cap, "%s: %s", label, value);
}

const char *fieldLabel(const MetadataDisplayLiveCfg &cfg,int field) {
    if(field>=11)return MetadataValues::label(field-11,cfg.labelMode==SUSAMUNE_METADATA_LABEL_LONG);
    return kMetadataText+kTextOffsets[(cfg.labelMode==SUSAMUNE_METADATA_LABEL_LONG?13:0)+field];
}

char lower(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

bool tokenEquals(const char *s, int len, const char *id) {
    int i = 0;
    for (; i < len && id[i]; i++) {
        if (lower(s[i]) != lower(id[i])) return false;
    }
    return i == len && id[i] == '\0';
}

int tokenField(const char *s, int len) {
    while (len > 0 && (*s == ' ' || *s == '\t')) {
        s++;
        len--;
    }
    while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t')) len--;
    const char *id = kTokenIds;
    for (int i = 0; i < MetadataDisplay::FIELD_COUNT; i++) {
        if (tokenEquals(s, len, id)) return i;
        while (*id++) {}
    }
    return -1;
}

int tokenPrecision(const char *s, int len, int fallback) {
    int i = 0;
    if (i < len && s[i] == '%') i++;
    while (i < len && s[i] >= '0' && s[i] <= '9') i++;
    if (i >= len || s[i] != '.') return fallback;
    i++;
    if (i >= len || s[i] < '0' || s[i] > '9') return fallback;
    return clampi(s[i] - '0', 0, 5);
}

void formatValue(char *out, u32 cap, int field, int precision, const Values &v) {
    if (field >= 11) { MetadataValues::format(out,cap,field-11,v.extra,precision); return; }
    switch (field) {
    case MetadataDisplay::FIELD_X:      snprintf(out, cap, "%.*f", precision, v.x); break;
    case MetadataDisplay::FIELD_Y:      snprintf(out, cap, "%.*f", precision, v.y); break;
    case MetadataDisplay::FIELD_Z:      snprintf(out, cap, "%.*f", precision, v.z); break;
    case MetadataDisplay::FIELD_ANGLE:  snprintf(out, cap, "%u", v.angle); break;
    case MetadataDisplay::FIELD_HSPD:   snprintf(out, cap, "%.*f", precision, v.hSpd); break;
    case MetadataDisplay::FIELD_VSPD:   snprintf(out, cap, "%.*f", precision, v.vSpd); break;
    case MetadataDisplay::FIELD_QF:     snprintf(out, cap, "%u", v.qf); break;
    case MetadataDisplay::FIELD_CANGLE: snprintf(out, cap, "%u", v.cameraAngle); break;
    case MetadataDisplay::FIELD_INVINC: snprintf(out, cap, "%d", (int)v.invinc); break;
    case MetadataDisplay::FIELD_GOOP:   snprintf(out, cap, "%lu", v.goop); break;
    case MetadataDisplay::FIELD_SPIN:
        snprintf(out, cap, "%s", v.spin ? SUSAMUNE_GLYPH_A : "-");
        break;
    default:
        out[0] = '\0';
        break;
    }
}

void append(char *dst, int &len, int cap, const char *src) {
    while (*src && len + 1 < cap) dst[len++] = *src++;
    dst[len] = '\0';
}

void appendRange(char *dst, int &len, int cap, const char *src, int n) {
    for (int i = 0; i < n && len + 1 < cap; i++) dst[len++] = src[i];
    dst[len] = '\0';
}

bool formatCustomLine(const char *format, u32 formatLength, const Values &v,
                      u32 &i, char *line, int cap) {
    int len = 0;
    line[0] = '\0';

    const bool stockPrecision = v.decimalMode && formatLength == sizeof(kDefaultFormat) - 1 &&
        !memcmp(format, kDefaultFormat, formatLength);
    while (i < formatLength) {
        char c = format[i];
        if (c == '\n' ||
            (c == '\\' && i + 1 < formatLength && format[i + 1] == 'n')) {
            i += (c == '\\') ? 2 : 1;
            return true;
        }
        if (c == '\\' && i + 1 < formatLength && format[i + 1] == '\\') {
            appendRange(line, len, cap, "\\", 1);
            i += 2;
            continue;
        }
        if (c == '<') {
            u32 close = i + 1;
            while (close < formatLength && format[close] != '>') {
                close++;
            }
            if (close < formatLength && format[close] == '>') {
                const char *body = &format[i + 1];
                int bodyLen = (int)(close - i - 1);
                int split = 0;
                while (split < bodyLen && body[split] != '|') split++;
                int field = tokenField(body, split);
                if (field >= 0) {
                    const int fallback = fieldPrecision(field, v.decimalMode);
                    int precision = fallback;
                    if (split < bodyLen && !stockPrecision) {
                        int fmtLen = 0;
                        while (split + 1 + fmtLen < bodyLen &&
                               body[split + 1 + fmtLen] != '|') fmtLen++;
                        precision = tokenPrecision(body + split + 1, fmtLen, fallback);
                    }
                    char value[48];
                    formatValue(value, sizeof(value), field, precision, v);
                    append(line, len, cap, value);
                } else {
                    appendRange(line, len, cap, &format[i],
                                (int)(close - i + 1));
                }
                i = close + 1;
                continue;
            }
        }

        appendRange(line, len, cap, &format[i], 1);
        i++;
    }
    return false;
}

bool hasBackground(const CreationStyle &style) {
    return style.padding != 0xff && style.bgA != 0;
}

void drawBackground(Menu *menu, const CreationStyle &style,
                    int width, int height) {
    if (!hasBackground(style) || width <= 0 || height <= 0)
        return;
    const int pad = style.padding;
    menu->fillBox(style.x - pad, style.y - pad,
                  width + pad * 2, height + pad * 2,
                  Color(style.bgR, style.bgG, style.bgB, style.bgA));
}

void drawCustom(Menu *menu, const CreationStyle &style, const u8 (*textRgb)[3],
                const char *format, u32 formatLength, const Values &v,
                const Values &maximum, int size, int lineH, u16 selectedSlot) {
    char line[192], maximumLine[192];
    bool more;
    if (hasBackground(style)) {
        u32 pos = 0;
        int maxWidth = 0;
        int lines = 0;
        do {
            more = formatCustomLine(format, formatLength, v, pos, line, sizeof(line));
            const int width = Menu::textWidth(line, size);
            if (width > maxWidth) maxWidth = width;
            ++lines;
        } while (more);
        drawBackground(menu, style, maxWidth, lines * lineH);
    }

    u32 pos = 0;
    u32 maximumPos = 0;
    int y = style.y;
    u16 slot = 0;
    do {
        more = formatCustomLine(format, formatLength, v, pos, line, sizeof(line));
        formatCustomLine(format, formatLength, maximum, maximumPos,
                         maximumLine, sizeof(maximumLine));
        Creation::drawTextLine(menu, style, textRgb,
                               SUSAMUNE_METADATA_STYLE_TEXT_SLOTS,
                               line, style.x, y, size, slot, true,
                               selectedSlot);
        slot = (u16)(slot + Creation::glyphCount(maximumLine));
        y += lineH;
    } while (more);
}

int labelValueOffset(const char *prefix, int size, int gap) {
    // Keep the legacy space's colour slot while replacing its visible width.
    return Menu::textWidth(prefix, size) - Menu::textWidth(" ", size) + gap;
}

void fieldSlots(const MetadataDisplayLiveCfg &cfg, u16 *slots) {
    u16 next = 0;
    for (int field = 0; field < MetadataDisplay::FIELD_COUNT; ++field) {
        slots[field] = next;
        next += Creation::glyphCount(fieldLabel(cfg, field)) + 2 + kMaximumValueSlots[field];
    }
}

void drawFieldValue(Menu *menu, const CreationStyle &style, const u8 (*textRgb)[3],
                    const char *value, int x, int y, int size, u16 first,
                    u16 reserved, u16 selected) {
    const int length = Creation::glyphCount(value);
    const u16 slot = length < reserved ? first + reserved - length : first;
    // A longer value can reuse its last colour, but must not bleed into the next field.
    const u16 limit = (u16)clampi(first + reserved, 1, SUSAMUNE_METADATA_STYLE_TEXT_SLOTS);
    Creation::drawTextLine(menu, style, textRgb, limit, value, x, y, size,
                           slot, true, selected < limit ? selected : 0xffff);
}

void drawStandard(Menu *menu, const MetadataDisplayLiveCfg &cfg,
                  const CreationStyle &style, const u8 (*textRgb)[3],
                  const Values &values, bool editing, int size, int lineH,
                  u16 selectedSlot, int valueGap) {
    char prefix[48], value[48];

    // Vertical text positions do not depend on the background's measured width.
    if (hasBackground(style)) {
        int maxWidth = 0;
        int lines = 0;
        for (int field = 0; field < MetadataDisplay::FIELD_COUNT; field++) {
            if (!editing && !(cfg.fieldMask & fieldBit(field))) continue;
            snprintf(prefix, sizeof(prefix), "%s: ", fieldLabel(cfg, field));
            formatValue(value, sizeof(value), field, fieldPrecision(field, cfg.decimalMode), values);
            const int width = labelValueOffset(prefix, size, valueGap) +
                              Menu::textWidth(value, size);
            if (width > maxWidth) maxWidth = width;
            lines++;
        }
        drawBackground(menu, style, maxWidth, lines * lineH);
    }

    int y = style.y;
    u16 slots[MetadataDisplay::FIELD_COUNT];
    fieldSlots(cfg, slots);
    for (int pos = 0; pos < MetadataDisplay::FIELD_COUNT; ++pos) {
        const int field = cfg.order[pos];
        if (!editing && !(cfg.fieldMask & fieldBit(field))) continue;
        const u16 slot = slots[field];
        snprintf(prefix, sizeof(prefix), "%s: ", fieldLabel(cfg, field));
        const u16 prefixSlots = (u16)Creation::glyphCount(prefix);
        const u16 valueSlots = kMaximumValueSlots[field];
        formatValue(value, sizeof(value), field, fieldPrecision(field, cfg.decimalMode), values);
        Creation::drawTextLine(menu, style, textRgb,
                               SUSAMUNE_METADATA_STYLE_TEXT_SLOTS,
                               prefix, style.x, y, size, slot, true,
                               selectedSlot);
        drawFieldValue(menu, style, textRgb, value,
                       style.x + labelValueOffset(prefix, size, valueGap), y, size,
                       slot + prefixSlots, valueSlots, selectedSlot);
        y += lineH;
    }
}

struct HorizontalMetrics {
    int rows;
    int width;
    int widestCell;
    int cellWidths[MetadataDisplay::FIELD_COUNT];
};

bool horizontalWrap(int rowWidth, int rowFields, int cellWidth, int available,
                    const LayoutOptions &layout) {
    return rowFields &&
           ((layout.columns && rowFields >= layout.columns) ||
            rowWidth + layout.fieldGap + cellWidth > available);
}

void wrapHorizontalRows(HorizontalMetrics &metrics, const MetadataDisplayLiveCfg &cfg,
                        bool editing, int available, const LayoutOptions &layout) {
    metrics.width = metrics.rows = 0;
    int rowWidth = 0;
    int rowFields = 0;
    for (int pos = 0; pos < MetadataDisplay::FIELD_COUNT; ++pos) {
        const int field = cfg.order[pos];
        if (!editing && !(cfg.fieldMask & fieldBit(field))) continue;
        const int cellWidth = metrics.cellWidths[field];
        if (horizontalWrap(rowWidth, rowFields, cellWidth, available, layout)) {
            if (rowWidth > metrics.width) metrics.width = rowWidth;
            metrics.rows++;
            rowWidth = 0;
            rowFields = 0;
        }
        rowWidth += (rowFields ? layout.fieldGap : 0) + cellWidth;
        rowFields++;
    }
    if (rowFields || metrics.rows == 0) {
        if (rowWidth > metrics.width) metrics.width = rowWidth;
        metrics.rows++;
    }
}

HorizontalMetrics horizontalMetrics(const MetadataDisplayLiveCfg &cfg,
                                    const CreationStyle &style,
                                    bool editing, int size, const Values &values,
                                    const LayoutOptions &layout) {
    const Values maximum = editorValues();
    HorizontalMetrics metrics = {};
    char prefix[48], value[48];

    for (int pos = 0; pos < MetadataDisplay::FIELD_COUNT; ++pos) {
        const int field = cfg.order[pos];
        if (!editing && !(cfg.fieldMask & fieldBit(field))) continue;
        snprintf(prefix, sizeof(prefix), "%s: ",
                 fieldLabel(cfg,field));
        formatValue(value, sizeof(value), field, fieldPrecision(field, cfg.decimalMode),
                    editing ? maximum : values);
        int valueWidth = Menu::textWidth(value, size);
        if (!layout.compact && !editing) {
            formatValue(value, sizeof(value), field, fieldPrecision(field, cfg.decimalMode), maximum);
            const int reserved = Menu::textWidth(value, size);
            if (reserved > valueWidth) valueWidth = reserved;
        }
        const int cellWidth = labelValueOffset(prefix, size, layout.valueGap) + valueWidth;
        metrics.cellWidths[field] = cellWidth;
        if (cellWidth > metrics.widestCell) metrics.widestCell = cellWidth;
    }
    wrapHorizontalRows(metrics, cfg, editing, kSafeRight - style.x, layout);
    return metrics;
}

void drawStandardHorizontal(Menu *menu, const MetadataDisplayLiveCfg &cfg,
                            const CreationStyle &style,
                            const u8 (*textRgb)[3], const Values &values,
                            bool editing, int size, int lineH,
                            u16 selectedSlot, const LayoutOptions &layout) {
    CreationStyle placed = style;
    HorizontalMetrics metrics = horizontalMetrics(cfg, placed, editing, size, values, layout);
    const int maxX = clampi(kSafeRight - metrics.widestCell, 0, kSafeRight);
    if (placed.x > maxX) {
        placed.x = (u16)maxX;
        wrapHorizontalRows(metrics, cfg, editing, kSafeRight - placed.x, layout);
    }
    lineH = lineHeight(size, layout.rowGap, metrics.rows);
    placed.y = (u16)clampi(placed.y, 0,
                          clampi(kSafeBottom - metrics.rows * lineH, 0, kSafeBottom));
    drawBackground(menu, placed, metrics.width, metrics.rows * lineH);

    const int available = kSafeRight - placed.x;
    int y = placed.y;
    int rowWidth = 0;
    int rowFields = 0;
    u16 slots[MetadataDisplay::FIELD_COUNT];
    fieldSlots(cfg, slots);
    char prefix[48], value[48];

    for (int pos = 0; pos < MetadataDisplay::FIELD_COUNT; ++pos) {
        const int field = cfg.order[pos];
        if (!editing && !(cfg.fieldMask & fieldBit(field))) continue;
        const u16 slot = slots[field];
        snprintf(prefix, sizeof(prefix), "%s: ", fieldLabel(cfg, field));
        const u16 prefixSlots = (u16)Creation::glyphCount(prefix);
        const u16 valueSlots = kMaximumValueSlots[field];
        const int prefixWidth = labelValueOffset(prefix, size, layout.valueGap);
        const int cellWidth = metrics.cellWidths[field];

        if (horizontalWrap(rowWidth, rowFields, cellWidth, available, layout)) {
            y += lineH;
            rowWidth = 0;
            rowFields = 0;
        }
        const int x = placed.x + rowWidth + (rowFields ? layout.fieldGap : 0);

        formatValue(value, sizeof(value), field, fieldPrecision(field, cfg.decimalMode), values);
        Creation::drawTextLine(menu, placed, textRgb,
                               SUSAMUNE_METADATA_STYLE_TEXT_SLOTS,
                               prefix, x, y, size, slot, true,
                               selectedSlot);
        drawFieldValue(menu, placed, textRgb, value, x + prefixWidth, y, size,
                       slot + prefixSlots, valueSlots, selectedSlot);
        rowWidth += (rowFields ? layout.fieldGap : 0) + cellWidth;
        rowFields++;
    }
}

}  // namespace

MetadataDisplay &gMetadataDisplay = *reinterpret_cast<MetadataDisplay *>(
    SUSAMUNE_MEM2_METADATA_RUNTIME_PPC_BASE);
static_assert(sizeof(MetadataDisplay) <= SUSAMUNE_METADATA_RUNTIME_SIZE,
              "metadata display exceeds its MEM2 runtime window");

CreationStyle MetadataDisplay::defaultStyle() {
    return CreationStyle{16, 112, 100, 255, 0, 0, 0, 0, 100, 3};
}

void MetadataDisplay::resetDefaults() {
    MetadataValues::reset();
    MetadataOrder::reset(mCfg.order);
    mCfg.decimalMode = 0;
    mCfg.x            = 16;
    mCfg.y            = 112;
    mCfg.fieldMask    = SUSAMUNE_METADATA_FIELD_ALL;
    mCfg.startVisible = 0;
    mCfg.scale        = 100;
    mCfg.labelMode    = SUSAMUNE_METADATA_LABEL_SHORT;
    mCfg.backgroundAlpha = 0;
    mStyle             = defaultStyle();
    Creation::fillWhite(mTextRgb, SUSAMUNE_METADATA_STYLE_TEXT_SLOTS);
    mFormat            = kDefaultFormat;
    mFormatLength      = sizeof(kDefaultFormat) - 1;
    mFieldGap = 12;
    mRowGap = 0;
    mColumns = 0;
    mCompact = false;
    mValueGap = 7;

    mEditor.reset();
    mEditorPreview[0] = '\0';
    mEditorPreviewSlots = 0;
    mDirty          = false;
    mDirtyBeforeEdit = false;
}

void MetadataDisplay::adopt(const volatile SusamuneMetadataDisplayCfg *src) {
    if (src->magic != SUSAMUNE_METADATA_CFG_MAGIC ||
        src->version != SUSAMUNE_METADATA_CFG_VERSION) {
        return;
    }

    if (src->x != SUSAMUNE_INPUT_CFG_U16_UNSET) mCfg.x = src->x;
    if (src->y != SUSAMUNE_INPUT_CFG_U16_UNSET) mCfg.y = src->y;
    if (src->fieldMask != SUSAMUNE_INPUT_CFG_U16_UNSET) {
        mCfg.fieldMask = src->fieldMask & SUSAMUNE_METADATA_FIELD_ALL;
        mCfg.decimalMode = unpackDecimalMode(src->fieldMask);
    }
    if (src->startVisible != SUSAMUNE_INPUT_CFG_U8_UNSET)
        mCfg.startVisible = src->startVisible != 0;
    if (src->scale != SUSAMUNE_INPUT_CFG_U8_UNSET) mCfg.scale = src->scale;
    if (src->labelMode != SUSAMUNE_INPUT_CFG_U8_UNSET) mCfg.labelMode = src->labelMode;
    if (src->backgroundAlpha != SUSAMUNE_INPUT_CFG_U8_UNSET)
        mCfg.backgroundAlpha = src->backgroundAlpha;

    if ((u8)src->format[0] != SUSAMUNE_METADATA_FORMAT_UNSET) {
        u32 length = 0;
        while (length + 1 < SUSAMUNE_METADATA_FORMAT_SIZE && src->format[length]) {
            length++;
        }
        // Both backends keep this fixed block at a stable address. stageInto()
        // also preserves it when the borrowed pointer aliases its destination.
        mFormat       = const_cast<const char *>(&src->format[0]);
        mFormatLength = (u8)length;
    }

    mCfg.fieldMask &= SUSAMUNE_METADATA_FIELD_ALL;
    mCfg.startVisible = mCfg.startVisible ? 1 : 0;
    mCfg.scale         = (u8)clampi(mCfg.scale, 50, 200);
    mCfg.labelMode     = (u8)clampi(mCfg.labelMode, 0, 2);
    mStyle.x           = mCfg.x;
    mStyle.y           = mCfg.y;
    mStyle.scale       = mCfg.scale;
    mStyle.bgA         = mCfg.backgroundAlpha;
    clampLayout();
    mDirty = false;
}

void MetadataDisplay::adoptStyle(const volatile SusamuneMetadataStyleCfg *src) {
    if (!src || src->magic != SUSAMUNE_METADATA_STYLE_MAGIC ||
        src->version == 0 || src->version > SUSAMUNE_METADATA_STYLE_VERSION) {
        return;
    }

    MetadataOrder::load(mCfg.order, &src->reserved0[6]);
    const u16 p = src->present;
    if(p & SUSAMUNE_METADATA_STYLE_EXTRA_FIELDS) mCfg.fieldMask=(mCfg.fieldMask&0x7FFu)|(u32(src->reserved0[5])<<11);
    if (p & SUSAMUNE_METADATA_STYLE_TEXT_A) mStyle.textA = src->textA;
    if (p & SUSAMUNE_METADATA_STYLE_BG_R) mStyle.bgR = src->bgR;
    if (p & SUSAMUNE_METADATA_STYLE_BG_G) mStyle.bgG = src->bgG;
    if (p & SUSAMUNE_METADATA_STYLE_BG_B) mStyle.bgB = src->bgB;
    if (p & SUSAMUNE_METADATA_STYLE_BG_A) mStyle.bgA = src->bgA;
    if (p & SUSAMUNE_METADATA_STYLE_BRIGHTNESS)
        mStyle.textBrightness = src->textBrightness;
    if (p & SUSAMUNE_METADATA_STYLE_PADDING) mStyle.padding = src->padding;
    if (p & SUSAMUNE_METADATA_STYLE_FIELD_GAP) mFieldGap = src->reserved0[0];
    if (p & SUSAMUNE_METADATA_STYLE_ROW_GAP) mRowGap = src->reserved0[1];
    if (p & SUSAMUNE_METADATA_STYLE_COLUMNS) mColumns = src->reserved0[2];
    if (p & SUSAMUNE_METADATA_STYLE_COMPACT) mCompact = src->reserved0[3] != 0;
    if (p & SUSAMUNE_METADATA_STYLE_VALUE_GAP) mValueGap = src->reserved0[4];

    for (int i = 0; i < SUSAMUNE_METADATA_STYLE_TEXT_SLOTS; i++) {
        if (p & SUSAMUNE_METADATA_STYLE_TEXT_R) mTextRgb[i][0] = src->textR;
        if (p & SUSAMUNE_METADATA_STYLE_TEXT_G) mTextRgb[i][1] = src->textG;
        if (p & SUSAMUNE_METADATA_STYLE_TEXT_B) mTextRgb[i][2] = src->textB;
        if (src->version >= 2 &&
            (src->slotPresent[i >> 3] & (1u << (i & 7)))) {
            for (int c = 0; c < 3; c++) mTextRgb[i][c] = src->textRgb[i][c];
        }
    }
    clampLayout();
    mDirty = false;
}

void MetadataDisplay::stageInto(volatile SusamuneMetadataDisplayCfg *dst) const {
    dst->magic        = SUSAMUNE_METADATA_CFG_MAGIC;
    dst->version      = SUSAMUNE_METADATA_CFG_VERSION;
    dst->x            = mStyle.x;
    dst->y            = mStyle.y;
    dst->fieldMask    = packDisplayFields(mCfg.fieldMask, mCfg.decimalMode);
    dst->startVisible = mCfg.startVisible;
    dst->scale        = mStyle.scale;
    dst->labelMode    = mCfg.labelMode;
    dst->backgroundAlpha = mStyle.bgA;
    const char *dstFormat = const_cast<const char *>(&dst->format[0]);
    if (mFormat != dstFormat) {
        for (u32 i = 0; i < mFormatLength; i++) {
            dst->format[i] = mFormat[i];
        }
    }
    for (u32 i = mFormatLength; i < SUSAMUNE_METADATA_FORMAT_SIZE; i++) {
        dst->format[i] = '\0';
    }
}

void MetadataDisplay::stageStyleInto(volatile SusamuneMetadataStyleCfg *dst) const {
    // Normal layouts never select the final slot, while All still updates it.
    const int base = SUSAMUNE_METADATA_STYLE_TEXT_SLOTS - 1;
    dst->magic          = SUSAMUNE_METADATA_STYLE_MAGIC;
    dst->version        = SUSAMUNE_METADATA_STYLE_VERSION;
    dst->present        = SUSAMUNE_METADATA_STYLE_ALL;
    dst->textR          = mTextRgb[base][0];
    dst->textG          = mTextRgb[base][1];
    dst->textB          = mTextRgb[base][2];
    dst->textA          = mStyle.textA;
    dst->bgR            = mStyle.bgR;
    dst->bgG            = mStyle.bgG;
    dst->bgB            = mStyle.bgB;
    dst->bgA            = mStyle.bgA;
    dst->textBrightness = mStyle.textBrightness;
    dst->padding        = mStyle.padding;
    for (u32 i = 0; i < sizeof(dst->reserved0); i++) dst->reserved0[i] = 0;
    dst->reserved0[0] = mFieldGap;
    dst->reserved0[1] = mRowGap;
    dst->reserved0[2] = mColumns;
    dst->reserved0[3] = mCompact;
    dst->reserved0[4] = mValueGap;
    dst->reserved0[5] = (u8)(mCfg.fieldMask >> 11);
    MetadataOrder::store(mCfg.order, &dst->reserved0[6]);
    for (u32 i = 0; i < sizeof(dst->slotPresent); i++) dst->slotPresent[i] = 0;
    for (int i = 0; i < SUSAMUNE_METADATA_STYLE_TEXT_SLOTS; i++) {
        const bool override = mTextRgb[i][0] != mTextRgb[base][0] ||
                              mTextRgb[i][1] != mTextRgb[base][1] ||
                              mTextRgb[i][2] != mTextRgb[base][2];
        if (override) {
            dst->slotPresent[i >> 3] |= (u8)(1u << (i & 7));
            for (int c = 0; c < 3; c++) dst->textRgb[i][c] = mTextRgb[i][c];
        }
    }
}

void MetadataDisplay::markDirty() {
    mDirty = true;
    clampLayout();
}

void MetadataDisplay::resetLayout() {
    MetadataOrder::reset(mCfg.order);
    mCfg.decimalMode = 0;
    const CreationStyle defaults = defaultStyle();
    mStyle.x     = defaults.x;
    mStyle.y     = defaults.y;
    mStyle.scale = defaults.scale;
    mStyle.bgA   = defaults.bgA;
    gSettings.set(SETTING_METADATA_HORIZONTAL, 0);
    mFieldGap = 12;
    mRowGap = 0;
    mColumns = 0;
    mCompact = false;
    mValueGap = 7;
    markDirty();
}

void MetadataDisplay::clampLayout() {
    const LayoutOptions layout = layoutOptions(mFieldGap, mRowGap, mColumns, mCompact, mValueGap);
    mFieldGap = (u8)layout.fieldGap;
    mRowGap = (u8)layout.rowGap;
    mColumns = (u8)layout.columns;
    mValueGap = (u8)layout.valueGap;
    mStyle.scale          = (u8)clampi(mStyle.scale, 50, 200);
    mStyle.textBrightness = (u8)clampi(mStyle.textBrightness, 25, 200);
    if (mStyle.padding != 0xff)
        mStyle.padding = (u8)clampi(mStyle.padding, 0, 16);
    int size  = textSize(mStyle);
    int lines = enabledLineCount(mCfg, mFormat, mFormatLength);
    if (editing() && mCfg.labelMode != SUSAMUNE_METADATA_LABEL_CUSTOM)
        lines = FIELD_COUNT;
    mStyle.x = (u16)clampi(mStyle.x, 0, 620);
    if (mCfg.labelMode != SUSAMUNE_METADATA_LABEL_CUSTOM &&
        gSettings.getBool(SETTING_METADATA_HORIZONTAL)) {
        const bool editor = editing();
        HorizontalMetrics metrics =
            horizontalMetrics(mCfg, mStyle, editor, size, editorValues(), layout);
        const u16 x = (u16)clampi(mStyle.x, 0, clampi(kSafeRight - metrics.widestCell, 0, kSafeRight));
        if (x != mStyle.x) {
            mStyle.x = x;
            wrapHorizontalRows(metrics, mCfg, editor, kSafeRight - x, layout);
        }
        lines = metrics.rows;
    }
    if (!gSettings.getBool(SETTING_METADATA_HORIZONTAL) && lines > 0)
        size = clampi(size, 7, kSafeBottom / lines - 3);
    int h     = lines * lineHeight(size, layout.rowGap, lines);
    int maxY  = kSafeBottom - h;
    if (maxY < 0) maxY = 0;
    mStyle.y = (u16)clampi(mStyle.y, 0, maxY);
    syncLegacyStyle();
}

void MetadataDisplay::syncLegacyStyle() {
    mCfg.x               = mStyle.x;
    mCfg.y               = mStyle.y;
    mCfg.scale           = mStyle.scale;
    mCfg.backgroundAlpha = mStyle.bgA;
}

const char *MetadataDisplay::orderedFieldName(int row) const {
    const int field = mCfg.order[row];
    return menuRowName(field < 11 ? field + 2 : field + 10);
}

void MetadataDisplay::moveField(int from, int to) {
    const u8 field = mCfg.order[from];
    mCfg.order[from] = mCfg.order[to];
    mCfg.order[to] = field;
    markDirty();
}

const char *MetadataDisplay::menuRowName(int row) {
    if (row == 30) return "Decimal places";
    if (row == 29) return "Field order";
    if (row >= 21 && row < 29) return MetadataValues::label(row-21,true);
    if (row < 0 || row >= menuRowCount()) return "";
    if (row == 11 + 5) return "Field gap";
    if (row == 11 + 6) return "Row gap";
    if (row == 11 + 7) return "Fields per row";
    if (row == 11 + 8) return "Value widths";
    if (row == 11 + 9) return "Value gap";
    if (row == 2 + 11) return "Layout";
    if (row > 2 + 11) row--;
    return kMetadataText + kTextOffsets[11 + row];
}

const char *MetadataDisplay::menuRowValue(int row) const {
    if (row == 30) return mCfg.decimalMode ? numberLabel(mCfg.decimalMode - 1) : "Default";
    if (row == 29) return "Edit";
    if(row>=21 && row<29)return onOffText((mCfg.fieldMask & fieldBit(row-10))!=0);
    if (row == 11 + 5) return numberLabel(mFieldGap);
    if (row == 11 + 6) return numberLabel(mRowGap);
    if (row == 11 + 7) return mColumns ? numberLabel(mColumns) : "Auto";
    if (row == 11 + 8) return mCompact ? "Compact" : "Stable";
    if (row == 11 + 9) return numberLabel(mValueGap);
    if (row == 0) return onOffText(mCfg.startVisible != 0);
    if (row == 1) return labelModeText(mCfg.labelMode);
    if (row >= 2 && row < 2 + 11)
        return onOffText((mCfg.fieldMask & fieldBit(row - 2)) != 0);
    if (row == 2 + 11)
        return gSettings.getBool(SETTING_METADATA_HORIZONTAL)
                   ? "Horizontal" : "Vertical";
    if (row == 3 + 11) return "Edit";
    if (row == 4 + 11) return "Default";
    return "";
}

void MetadataDisplay::adjustMenuRow(int row, int dir) {
    if(row>=21 && row<29){mCfg.fieldMask^=fieldBit(row-10);markDirty();return;}
    if (dir == 0) dir = 1;
    if (row == 0) {
        mCfg.startVisible = !mCfg.startVisible;
        markDirty();
    } else if (row == 1) {
        mCfg.labelMode = (u8)((mCfg.labelMode + (dir > 0 ? 1 : 2)) % 3);
        markDirty();
    } else if (row >= 2 && row < 2 + 11) {
        mCfg.fieldMask ^= fieldBit(row - 2);
        markDirty();
    } else if (row == 2 + 11) {
        gSettings.set(SETTING_METADATA_HORIZONTAL,
                      !gSettings.getBool(SETTING_METADATA_HORIZONTAL));
        clampLayout();
    } else if (row == 3 + 11) {
        beginEditor();
    } else if (row == 4 + 11) {
        resetLayout();
    } else if (row >= 11 + 5 && row < menuRowCount()) {
        const int step = dir > 0 ? 1 : -1;
        if (row == 11 + 5) mFieldGap = (u8)((mFieldGap + step + 33) % 33);
        if (row == 11 + 6) mRowGap = (u8)((mRowGap + step + 17) % 17);
        if (row == 11 + 7) mColumns = (u8)((mColumns + step + FIELD_COUNT + 1) % (FIELD_COUNT + 1));
        if (row == 11 + 8) mCompact = !mCompact;
        if (row == 11 + 9) mValueGap = (u8)((mValueGap + step + 33) % 33);
        if (row == 30) mCfg.decimalMode = (u8)((mCfg.decimalMode + step + 7) % 7);
        markDirty();
    }
}

void MetadataDisplay::buildEditorPreview() {
    Values v = editorValues();
    v.decimalMode = mCfg.decimalMode;
    int out = 0;
    auto appendLine = [&](const char *line) {
        while (*line && out < SUSAMUNE_METADATA_STYLE_TEXT_SLOTS) {
            const int bytes = textGlyphBytes(line);
            if (out + bytes > SUSAMUNE_METADATA_STYLE_TEXT_SLOTS) break;
            for (int i = 0; i < bytes; i++) mEditorPreview[out++] = line[i];
            line += bytes;
        }
    };

    char line[192];
    if (mCfg.labelMode == SUSAMUNE_METADATA_LABEL_CUSTOM) {
        u32 pos = 0;
        bool more;
        do {
            more = formatCustomLine(mFormat, mFormatLength, v, pos,
                                    line, sizeof(line));
            appendLine(line);
        } while (more && out < SUSAMUNE_METADATA_STYLE_TEXT_SLOTS);
    } else {
        for (int field = 0; field < FIELD_COUNT; field++) {
            formatField(line, sizeof(line), field,
                        fieldLabel(mCfg,field), v);
            appendLine(line);
        }
    }

    if (out == 0) {
        const char fallback[] = "Metadata";
        for (u32 i = 0; i < sizeof(fallback); i++) mEditorPreview[i] = fallback[i];
        out = sizeof(fallback) - 1;
    } else {
        mEditorPreview[out] = '\0';
    }
    mEditorPreviewSlots = (u16)Creation::glyphCount(mEditorPreview);
}

void MetadataDisplay::beginEditor() {
    if (editing()) return;
    buildEditorPreview();
    mDirtyBeforeEdit = mDirty;
    mEditor.begin(&mStyle, mTextRgb, mBackupRgb,
                  SUSAMUNE_METADATA_STYLE_TEXT_SLOTS, mEditorPreviewSlots);
}

void MetadataDisplay::updateEditor(TMarioGamePad *pad) {
    const u8 defaultsRgb[1][3] = {{255, 255, 255}};
    const u8 result = mEditor.update(pad, defaultStyle(), defaultsRgb);
    if (result & CreationEditor::UPDATE_CHANGED) markDirty();
    if (result & CreationEditor::UPDATE_CANCELLED) {
        syncLegacyStyle();
        mDirty = mDirtyBeforeEdit;
    }
}

void MetadataDisplay::draw(Menu *menu, bool force) const {
    if (!menu || (!mCfg.startVisible && !force) || !gpMarioOriginal || !gpMarDirector)
        return;

    // Only sample stage-owned objects during ordinary gameplay with no wipe
    // in progress. A departure can begin its fade before the director reaches
    // its final stage-exit state.
    if (gpMarDirector->mCurState != TMarDirector::STATE_NORMAL ||
        !gpApplication.mFader ||
        gpApplication.mFader->mFadeStatus != TSMSFader::FADE_OFF) {
        MetadataValues::reset();
        return;
    }

    const bool editor = editing();
    Values maximum = editorValues();
    maximum.decimalMode = mCfg.decimalMode;
    // Custom format tokens can reference fields hidden in the standard layout.
    const bool custom = mCfg.labelMode == SUSAMUNE_METADATA_LABEL_CUSTOM;
    const unsigned extraFields = custom ? 0xffu : (mCfg.fieldMask >> FIELD_DIRECTION);
    Values v = editor ? maximum : readValues(extraFields);
    v.decimalMode = mCfg.decimalMode;
    const LayoutOptions layout = layoutOptions(mFieldGap, mRowGap, mColumns, mCompact, mValueGap);
    int size  = textSize(mStyle);
    const int lines = editor && mCfg.labelMode != SUSAMUNE_METADATA_LABEL_CUSTOM
                          ? FIELD_COUNT : enabledLineCount(mCfg, mFormat, mFormatLength);
    if (!gSettings.getBool(SETTING_METADATA_HORIZONTAL) && lines > 0)
        size = clampi(size, 7, kSafeBottom / lines - 3);
    int lineH = lineHeight(size, layout.rowGap, lines);
    const u16 selected = editor && mEditor.target()
                             ? mEditor.target() - 1 : 0xffff;

    if (custom) {
        drawCustom(menu, mStyle, mTextRgb, mFormat, mFormatLength,
                   v, maximum, size, lineH, selected);
        return;
    }
    if (gSettings.getBool(SETTING_METADATA_HORIZONTAL)) {
        drawStandardHorizontal(menu, mCfg, mStyle, mTextRgb, v, editor,
                               size, lineH, selected, layout);
    } else {
        drawStandard(menu, mCfg, mStyle, mTextRgb, v, editor,
                     size, lineH, selected, layout.valueGap);
    }
}

void MetadataDisplay::drawEditor(Menu *menu) const {
    draw(menu, true);
    mEditor.draw(menu, "Metadata editor", mEditorPreview);
}
