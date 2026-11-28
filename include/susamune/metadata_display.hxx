#ifndef _SUSAMUNE_METADATA_DISPLAY_HXX
#define _SUSAMUNE_METADATA_DISPLAY_HXX

#include <Dolphin/types.h>

#include "susamune/creation.hxx"
#include "susamune/susamune_cfg.h"

class Menu;
class TMarioGamePad;

struct MetadataDisplayLiveCfg {
    u16 x;
    u16 y;
    u32 fieldMask;
    u8  startVisible;
    u8  scale;
    u8  labelMode;
    u8  backgroundAlpha;
    u8  order[19];
    u8  decimalMode;
};

static_assert(sizeof(MetadataDisplayLiveCfg) == 32, "metadata live config layout changed");

class MetadataDisplay {
public:
    enum Field {
        FIELD_X,
        FIELD_Y,
        FIELD_Z,
        FIELD_ANGLE,
        FIELD_HSPD,
        FIELD_VSPD,
        FIELD_QF,
        FIELD_CANGLE,
        FIELD_INVINC,
        FIELD_GOOP,
        FIELD_SPIN,
        FIELD_DIRECTION, FIELD_GAIN, FIELD_HEIGHT, FIELD_ACTION,
        FIELD_SLOPE, FIELD_FLOOR, FIELD_WATER, FIELD_HOVER,
        FIELD_COUNT
    };

    void resetDefaults();
    void adopt(const volatile SusamuneMetadataDisplayCfg *src);
    void adoptStyle(const volatile SusamuneMetadataStyleCfg *src);
    void stageInto(volatile SusamuneMetadataDisplayCfg *dst) const;
    void stageStyleInto(volatile SusamuneMetadataStyleCfg *dst) const;

    void draw(Menu *menu, bool force = false) const;

    bool dirty() const { return mDirty; }
    void clearDirty() { mDirty = false; }

    static constexpr int menuRowCount() { return 31; }
    const char *orderedFieldName(int row) const;
    void moveField(int from, int to);
    static const char *menuRowName(int row);
    const char        *menuRowValue(int row) const;
    void               adjustMenuRow(int row, int dir);

    void beginEditor();
    void updateEditor(TMarioGamePad *pad);
    void drawEditor(Menu *menu) const;
    bool editing() const { return mEditor.editing(); }

private:
    static CreationStyle defaultStyle();
    void resetLayout();
    void clampLayout();
    void markDirty();
    void syncLegacyStyle();
    void buildEditorPreview();

    const char                *mFormat;
    MetadataDisplayLiveCfg     mCfg;
    CreationStyle              mStyle;
    CreationEditor             mEditor;
    u8 mTextRgb[SUSAMUNE_METADATA_STYLE_TEXT_SLOTS][3];
    u8 mBackupRgb[SUSAMUNE_METADATA_STYLE_TEXT_SLOTS][3];
    char mEditorPreview[SUSAMUNE_METADATA_STYLE_TEXT_SLOTS + 1];
    u16  mEditorPreviewSlots;
    bool                       mDirty;
    bool                       mDirtyBeforeEdit;
    u8                         mFormatLength;
    u8                         mFieldGap;
    u8                         mRowGap;
    u8                         mColumns;
    bool                       mCompact;
    u8                         mValueGap;
};

extern MetadataDisplay &gMetadataDisplay;

#endif  // _SUSAMUNE_METADATA_DISPLAY_HXX
