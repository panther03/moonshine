/*

Susamune settings persistence (Nintendont kernel side).

The mod cannot touch the SD card: file I/O lives on the ARM, and the PPC only
sees the emulated GameCube hardware. So settings move through the MEM2 handoff
block described in susamune_cfg.h:

  boot  -- SusamuneCfgInit() parses /susamune.ini into the block, before the
           game is patched and long before the first frame.
  save  -- the mod stages values into the block and bumps saveSeq;
           SusamuneCfgService() notices, rewrites the ini, and answers through
           status + ackSeq.

The ini is plain text. [settings_<region>] holds the in-game options, keyed by
the stable names in settings_list.h -- shared with the mod, so the key table
here cannot drift from the mod's SettingId order. [binds_<region>] holds one
button combination per configurable action, keyed by binds_list.h and written as
`+`-joined button tokens ("X+DUp") from the same shared list.
[input_display_<region>] holds its wider position/colour configuration.
[metadata_display_<region>] holds the native metadata overlay, including its
optional hand-authored text template. [qft_display_<region>] holds the compact
QFT readout's Creation style. [creation_<region>] holds native HUD
colours and the three custom text overlays.
[nintendont] holds
the launcher's own options -- game version, per-version disc image paths, and
the Nintendont settings that used to live in nincfg.bin -- and belongs to
the loader (SusamuneIni.c); this side only copies it through.

The file lives on the device the launcher was run from, which is not
necessarily the one the game is read from; SusamuneCfgIniPath() (main.c) names
the drive it ended up on.

ILing PBs use a separate fixed binary journal on that same device. Two files
per region alternate generations so an interrupted write leaves one valid
copy, and their independent doorbell avoids rewriting the ini after every PB.
Achievements and statistics use another two-generation journal with no region
suffix. Its achievement bits are global, while its three stat banks preserve
JP/US/PAL values for both regional and combined totals.

One launcher now serves GMSJ/GMSE/GMSP, and each keeps its own settings and
binds, hence the region tag on the section names. Only the running version's
sections are ever parsed: the handoff block holds one set of values, not three.
Consequently a save cannot simply re-emit the file from the block -- it would
drop the other versions. Instead it reads the old file back and copies every
line through verbatim, substituting freshly written sections in place of this
version's five. Sections the launcher does not know stay byte-for-byte intact.

NOTE: keys the launcher does not recognise *inside our own five sections* are
still dropped, since those sections are regenerated wholesale.

*/

#include "susamune/hoverless.h"
#include "SusamuneCfg.h"
#include "susamune/gradient_options.h"
#include "string.h"
#include "alloc.h"
#include "debug.h"
#include "ff_utf8.h"

#include "susamune/susamune_cfg.h"
#include "susamune/stage_playlist_extra.h"
#include "susamune/menu_palette.h"
#include "susamune/extra_hud_styles.h"
const unsigned char MoonshineMenuDefaults[MENU_COLOUR_COUNT][3] = MOONSHINE_MENU_DEFAULT_VALUES;
#include "susamune/data_paths.h"
#include "susamune/layout_profile.h"
#include "susamune/failure_banner_style.h"
#include "susamune/mod_bin.h"

// Set by DIinit() from the disc header; SusamuneCfgInit() runs after it.
extern u32 GAME_ID;

// The ini key table, generated from the same list that defines the mod's
// SettingId enum. The shared accessor maps base and appended wire values.
#define SUSAMUNE_SETTING_KEY(id, key) key,
static const char *const SettingKeys[] = { SUSAMUNE_SETTING_LIST(SUSAMUNE_SETTING_KEY) };
#undef SUSAMUNE_SETTING_KEY

#define SETTING_KEY_COUNT ((u32)(sizeof(SettingKeys) / sizeof(SettingKeys[0])))
typedef char SettingKeyCountFitsCfg[
    SETTING_KEY_COUNT <= SUSAMUNE_CFG_TOTAL_SETTINGS ? 1 : -1];

// Same, for the running disc's [binds_<region>] section.
#define SUSAMUNE_BIND_KEY(id, key) key,
static const char *const BindKeys[] = { SUSAMUNE_BIND_LIST(SUSAMUNE_BIND_KEY) };
#undef SUSAMUNE_BIND_KEY

#define BIND_KEY_COUNT ((u32)(sizeof(BindKeys) / sizeof(BindKeys[0])))
typedef char BindKeyCountFitsCfg[
    BIND_KEY_COUNT <= SUSAMUNE_CFG_MAX_BINDS ? 1 : -1];

// Button bit <-> ini token. The third list field is the mod's font glyph.
struct BindButton { u16 bit; const char *token; };
#define SUSAMUNE_BIND_BUTTON_ROW(bit, token, display) { (u16)(bit), token },
static const struct BindButton BindButtons[] = { SUSAMUNE_BIND_BUTTON_LIST(SUSAMUNE_BIND_BUTTON_ROW) };
#undef SUSAMUNE_BIND_BUTTON_ROW

#define BIND_BUTTON_COUNT ((u32)(sizeof(BindButtons) / sizeof(BindButtons[0])))

static const char *const InputColorKeys[SUSAMUNE_INPUT_COLOR_COUNT] =
{
	"main_stick_rgb", "c_stick_rgb", "a_rgb", "b_rgb", "x_rgb", "y_rgb",
	"l_rgb", "r_rgb", "start_rgb", "z_rgb", "value_rgb",
	"trigger_outline_rgb"
};

static const char *const CreationColorKeys[SUSAMUNE_CREATION_COLOR_COUNT] =
{
	// Slot zero is retained so older Creation payloads keep their layout.
	"water_text_rgb", "fludd_tank_rgb", "timer_streak_rgb",
	"coin_streak_rgb", "red_streak_rgb", "blue_streak_rgb",
	"lives_streak_rgb", "shines_streak_rgb", "life_counter_rgb",
	"timer_normal_1_rgb", "timer_normal_2_rgb", "timer_normal_3_rgb",
	"timer_normal_4_rgb", "timer_normal_5_rgb", "timer_normal_6_rgb",
	"timer_rush_1_rgb", "timer_rush_2_rgb", "timer_rush_3_rgb",
	"timer_rush_4_rgb", "timer_separator_1_rgb", "timer_separator_2_rgb",
	"timer_separator_3_rgb", "timer_label_rgb", "mario_hat_rgb",
	"menu_background_rgb"
};

static const char *const MenuColourKeys[MENU_COLOUR_COUNT] = {
    "menu_paper_rgb", "menu_header_rgb", "menu_categories_rgb", "menu_sidebar_rgb",
    "menu_trim_rgb", "menu_trim_light_rgb", "menu_selected_tab_rgb", "menu_highlight_rgb",
    "menu_text_rgb", "menu_help_text_rgb", "menu_values_rgb", "menu_selected_text_rgb",
    "menu_title_rgb", "menu_sidebar_text_rgb", "menu_spine_rgb", "menu_footer_rgb"
};

static const char *const MarioColorKeys[SUSAMUNE_MARIO_COLORS_COUNT] =
{
	"mario_cap_rgb", "mario_shirt_rgb", "mario_overalls_rgb",
	"mario_gloves_rgb", "mario_shoes_rgb", "mario_sunglasses_rgb",
	"mario_sunshine_shirt_rgb"
};
static const char *const FluddColorKeys[SUSAMUNE_FLUDD_COLORS_COUNT] =
{
    "fludd_paint_rgb", "fludd_metal_rgb", "fludd_straps_rgb", "fludd_model_tank_rgb",
    "fludd_spray_nozzle_rgb", "fludd_hover_nozzle_rgb", "fludd_rocket_nozzle_rgb",
    "fludd_turbo_nozzle_rgb", "fludd_water_rgb", "fludd_water_highlight_rgb"
};


// Enough for the whole file: the settings plus display payloads for all
// three versions, section headers, and the comment banner.
// A file larger than this is refused rather than truncated (see WriteIniFile).
#define SUSAMUNE_INI_BUF_SIZE MOONSHINE_INI_BUFFER_LIMIT

// Longest section name we build: "settings" + '_' + "pal" + NUL.
#define SUSAMUNE_SECTION_NAME_MAX 24
#define SUSAMUNE_INI_TRANSACTION_PATH_MAX 64

static bool CfgReady = false;
static u32  CfgAckSeq = 0;

#define SUSAMUNE_PB_FILE_COUNT 2
#define SUSAMUNE_PB_PATH_SIZE  64
typedef char JournalPathsFit[
	sizeof("1:" MOONSHINE_DATA_ROOT "/moonshine_stage_playlists_v2_a.bin") <=
	        SUSAMUNE_PB_PATH_SIZE ? 1 : -1];

static u32 PbAckSeq = 0;
static u32 PbGeneration = 0;
static s32 PbActiveFile = -1;
static bool PbReady = false;
static char PbPaths[SUSAMUNE_PB_FILE_COUNT][SUSAMUNE_PB_PATH_SIZE];

static u32 ProgressAckSeq = 0;
static u32 ProgressGeneration = 0;
static s32 ProgressActiveFile = -1;
static bool ProgressReady = false;
static char ProgressPaths[SUSAMUNE_PB_FILE_COUNT][SUSAMUNE_PB_PATH_SIZE];
static u32 StagePlaylistAckSeq = 0;
static u32 StagePlaylistGeneration = 0;
static s32 StagePlaylistActiveFile = -1;
static bool StagePlaylistReady = false;
static bool StagePlaylistActiveV3;
static u32 StagePlaylistCommittedRevisions[SUSAMUNE_STAGE_PLAYLIST_COUNT];
static u32 StagePlaylistCommittedHashes[SUSAMUNE_STAGE_PLAYLIST_TOTAL_COUNT];
static u16 StagePlaylistCommittedBestMask = 0;
static u32 StageTargetAckSeq = 0;
static u32 StageTargetGeneration = 0;
static s32 StageTargetActiveFile = -1;
static bool StageTargetReady = false;
static char StageTargetPaths[SUSAMUNE_PB_FILE_COUNT][SUSAMUNE_PB_PATH_SIZE];
static u32 SplitStatsAckSeq = 0;
static u32 SplitStatsGeneration = 0;
static s32 SplitStatsActiveFile = -1;
static bool SplitStatsReady = false;
static char SplitStatsPaths[SUSAMUNE_PB_FILE_COUNT][SUSAMUNE_PB_PATH_SIZE];
static union
{
	struct SusamuneSplitStatsFile current;
	struct SusamuneSplitStatsFileV8 v8;
	struct SusamuneSplitStatsFileV7 v7;
	struct SusamuneSplitStatsFileV6 v6;
	struct SusamuneSplitStatsFileV5 v5;
	struct SusamuneSplitStatsFileV4 v4;
	struct SusamuneSplitStatsFileV3 v3;
	struct SusamuneSplitStatsFileV2 v2;
	struct SusamuneSplitStatsFileV1 v1;
} SplitStatsFileScratch;
static struct SusamuneSplitStatsPayloadV2 SplitStatsV2Selected;
static struct SusamuneSplitStatsPayloadV1 SplitStatsV1Selected;

enum PbReadResult
{
	PB_READ_INVALID,
	PB_READ_VALID,
	PB_READ_UNSAFE
};

// "[settings_jp]" and friends for the running disc, built once in
// SusamuneCfgInit. Empty for a game we have no mod for, which is also what
// leaves CfgReady false.
static char SettingsSection[SUSAMUNE_SECTION_NAME_MAX];
static char BindsSection[SUSAMUNE_SECTION_NAME_MAX];
static char InputDisplaySection[SUSAMUNE_SECTION_NAME_MAX];
static char MetadataDisplaySection[SUSAMUNE_SECTION_NAME_MAX];
static char QftDisplaySection[SUSAMUNE_SECTION_NAME_MAX];
static char CreationSection[SUSAMUNE_SECTION_NAME_MAX];

// name + '_' + region tag, e.g. "settings" + "jp".
static void BuildSectionName(char *out, const char *base, const char *region)
{
	u32 n = 0;

	while (*base)
		out[n++] = *base++;
	out[n++] = SUSAMUNE_INI_SECTION_SEPARATOR;
	while (*region)
		out[n++] = *region++;
	out[n] = '\0';
}

static bool BuildIniSiblingPath(char *out, u32 capacity, const char *path,
	const char *suffix)
{
	u32 pathLength = (u32)strlen(path);
	u32 suffixLength = (u32)strlen(suffix);

	if (pathLength + suffixLength + 1 > capacity)
		return false;
	memcpy(out, path, pathLength);
	memcpy(out + pathLength, suffix, suffixLength + 1);
	return true;
}

static int IniPathExists(const char *path, bool *exists)
{
	FILINFO info;
	int ret = f_stat_char(path, &info);

	if (ret == FR_OK)
	{
		*exists = true;
		return FR_OK;
	}
	if (ret == FR_NO_FILE || ret == FR_NO_PATH)
	{
		*exists = false;
		return FR_OK;
	}
	return ret;
}

static int IniPathCluster(const char *path, bool *exists, DWORD *cluster,
	FSIZE_t *size)
{
	FIL f;
	int ret = f_open_char(&f, path, FA_READ | FA_OPEN_EXISTING);

	if (ret == FR_NO_FILE || ret == FR_NO_PATH)
	{
		*exists = false;
		*cluster = 0;
		*size = 0;
		return FR_OK;
	}
	if (ret != FR_OK)
		return ret;
	*exists = true;
	*cluster = f.obj.sclust;
	*size = f_size(&f);
	return f_close(&f);
}

static int CheckIniAliases(const char *path, const char *tempPath,
	const char *backupPath)
{
	bool mainExists;
	bool tempExists;
	bool backupExists;
	DWORD mainCluster;
	DWORD tempCluster;
	DWORD backupCluster;
	FSIZE_t mainSize;
	FSIZE_t tempSize;
	FSIZE_t backupSize;
	int ret;

	ret = IniPathCluster(path, &mainExists, &mainCluster, &mainSize);
	if (ret != FR_OK)
		return ret;
	ret = IniPathCluster(tempPath, &tempExists, &tempCluster, &tempSize);
	if (ret != FR_OK)
		return ret;
	ret = IniPathCluster(backupPath, &backupExists, &backupCluster,
	                     &backupSize);
	if (ret != FR_OK)
		return ret;
	if ((mainExists && mainSize != 0 && mainCluster == 0) ||
	    (tempExists && tempSize != 0 && tempCluster == 0) ||
	    (backupExists && backupSize != 0 && backupCluster == 0))
		return FR_INT_ERR;

	// FatFs rename registers the destination before removing the source. If
	// power failed between them, mutating either alias could free live data.
	if ((mainExists && tempExists && mainCluster != 0 &&
	     mainCluster == tempCluster) ||
	    (mainExists && backupExists && mainCluster != 0 &&
	     mainCluster == backupCluster) ||
	    (tempExists && backupExists && tempCluster != 0 &&
	     tempCluster == backupCluster))
		return FR_INT_ERR;
	// An empty main beside a nonempty backup is an ambiguous interrupted
	// install. Leave both intact instead of deleting the only useful copy.
	if (mainExists && mainSize == 0 && backupExists && backupSize != 0)
		return FR_INT_ERR;
	return FR_OK;
}

static int RecoverIniFile(const char *path)
{
	char tempPath[SUSAMUNE_INI_TRANSACTION_PATH_MAX];
	char backupPath[SUSAMUNE_INI_TRANSACTION_PATH_MAX];
	bool exists;
	int ret;

	if (!BuildIniSiblingPath(tempPath, sizeof(tempPath), path, ".tmp") ||
	    !BuildIniSiblingPath(backupPath, sizeof(backupPath), path, ".bak"))
		return FR_INVALID_NAME;
	ret = CheckIniAliases(path, tempPath, backupPath);
	if (ret != FR_OK)
		return ret;
	ret = IniPathExists(path, &exists);
	if (ret != FR_OK || exists)
		return ret;

	// A backup exists only after the old file was safely moved aside.
	ret = IniPathExists(backupPath, &exists);
	if (ret != FR_OK)
		return ret;
	if (exists)
		return f_rename_char(backupPath, path);

	// A temp without a backup may be an interrupted first write. It has no
	// commit marker, so never promote it over clean compiled-in defaults.
	ret = IniPathExists(tempPath, &exists);
	return ret;
}

static int CommitIniFile(const char *path, const char *tempPath,
	const char *backupPath, bool hadOriginal)
{
	int ret;
	int restoreRet;

	ret = CheckIniAliases(path, tempPath, backupPath);
	if (ret != FR_OK)
		return ret;

	if (hadOriginal)
	{
		// FatFs rename does not replace an existing destination. The live
		// file remains untouched unless stale-backup cleanup succeeds.
		ret = f_unlink_char(backupPath);
		if (ret != FR_OK && ret != FR_NO_FILE && ret != FR_NO_PATH)
			return ret;
		ret = f_rename_char(path, backupPath);
		if (ret != FR_OK)
			return ret;
	}

	ret = f_rename_char(tempPath, path);
	if (ret != FR_OK)
	{
		if (hadOriginal)
		{
			restoreRet = f_rename_char(backupPath, path);
			if (restoreRet != FR_OK)
				return restoreRet;
		}
		return ret;
	}

	if (hadOriginal)
		(void)f_unlink_char(backupPath);
	return FR_OK;
}

static struct SusamuneCfg *CfgBlock(void)
{
	return SUSAMUNE_CFG_PHYS_PTR;
}

static struct SusamuneMarioColorsCfg *MarioColorsBlock(void)
{
	return SUSAMUNE_MARIO_COLORS_PHYS_PTR;
}

static struct SusamuneFluddColorsCfg *FluddColorsBlock(void)
{
	return SUSAMUNE_FLUDD_COLORS_PHYS_PTR;
}

static struct SusamuneProgressCfg *ProgressBlock(void)
{
	return SUSAMUNE_PROGRESS_PHYS_PTR;
}

static struct SusamuneStagePlaylistsCfg *StagePlaylistBlock(void)
{
	return SUSAMUNE_STAGE_PLAYLIST_PHYS_PTR;
}

static struct SusamuneStageTargetsCfg *StageTargetBlock(void)
{
	return SUSAMUNE_STAGE_TARGETS_PHYS_PTR;
}

static struct SusamuneSplitStatsCfg *SplitStatsBlock(void)
{
	return SUSAMUNE_SPLIT_STATS_PHYS_PTR;
}

// ---------------------------------------------------------------------
// ILing PB binary files
// ---------------------------------------------------------------------

static u32 PbHashWord(u32 hash, u32 value)
{
	return (hash ^ value) * 16777619u;
}

static u32 PbChecksum(const struct SusamuneILingPbFile *file)
{
	u32 hash = 2166136261u;
	u32 i;

	hash = PbHashWord(hash, ((u32)file->version << 16) | file->count);
	hash = PbHashWord(hash, file->gameId);
	hash = PbHashWord(hash, file->generation);
	for (i = 0; i < SUSAMUNE_ILING_PB_LEGACY_MAX_SLOTS; i++)
		hash = PbHashWord(hash, (u32)file->values[i]);
	return hash;
}

static bool PbGenerationIsNewer(u32 candidate, u32 current)
{
	return (s32)(candidate - current) > 0;
}

static bool PbValueIsValid(s32 value)
{
	return value >= SUSAMUNE_ILING_PB_UNSET &&
	       value <= SUSAMUNE_ILING_PB_MAX_QF;
}

static enum PbReadResult ReadPbFile(const char *path,
	                               struct SusamuneILingPbFile *file)
{
	FIL f;
	UINT read = 0;
	u32 i;
	int ret;
	int closeRet;

	ret = f_open_char(&f, path, FA_READ | FA_OPEN_EXISTING);
	if (ret == FR_NO_FILE || ret == FR_NO_PATH)
		return PB_READ_INVALID;
	if (ret != FR_OK)
	{
		dbgprintf("Susamune: could not read PB file %s (%d)\r\n", path, ret);
		return PB_READ_UNSAFE;
	}

	if (f_size(&f) != sizeof(*file))
	{
		closeRet = f_close(&f);
		if (closeRet != FR_OK)
			return PB_READ_UNSAFE;
		dbgprintf("Susamune: ignored invalid PB file %s (size)\r\n", path);
		return PB_READ_INVALID;
	}

	ret = f_read(&f, file, sizeof(*file), &read);
	closeRet = f_close(&f);
	if (ret != FR_OK || read != sizeof(*file) || closeRet != FR_OK)
	{
		dbgprintf("Susamune: ignored unreadable PB file %s\r\n", path);
		return PB_READ_UNSAFE;
	}

	if (file->magic == SUSAMUNE_ILING_PB_FILE_MAGIC &&
	    file->version != SUSAMUNE_ILING_PB_VERSION)
	{
		dbgprintf("Susamune: unsupported PB file %s (version %u)\r\n",
		          path, file->version);
		return PB_READ_UNSAFE;
	}

	if (file->magic != SUSAMUNE_ILING_PB_FILE_MAGIC ||
	    file->count == 0 ||
	    file->count > SUSAMUNE_ILING_PB_LEGACY_MAX_SLOTS ||
	    file->gameId != GAME_ID || file->checksum != PbChecksum(file))
	{
		dbgprintf("Susamune: ignored invalid PB file %s (header)\r\n", path);
		return PB_READ_INVALID;
	}

	for (i = 0; i < file->count; i++)
	{
		if (!PbValueIsValid(file->values[i]))
		{
			dbgprintf("Susamune: ignored invalid PB file %s (value)\r\n", path);
			return PB_READ_INVALID;
		}
	}
	return PB_READ_VALID;
}

static u32 PbProfilesChecksum(const struct SusamuneILingProfilesFile *file)
{
	u32 hash = 2166136261u;
	u32 p;
	u32 i;

	hash = PbHashWord(hash, ((u32)file->version << 16) |
	                         ((u32)file->profileCount << 8) |
	                         file->activeProfile);
	hash = PbHashWord(hash, ((u32)file->slotCount << 16) | file->nameSize);
	hash = PbHashWord(hash, file->gameId);
	hash = PbHashWord(hash, file->generation);
	for (p = 0; p < SUSAMUNE_ILING_PROFILE_COUNT; p++)
		for (i = 0; i < SUSAMUNE_ILING_PB_MAX_SLOTS; i++)
			hash = PbHashWord(hash, (u32)file->values[p][i]);
	for (p = 0; p < SUSAMUNE_ILING_CUSTOM_NAME_COUNT; p++)
		for (i = 0; i < SUSAMUNE_ILING_PROFILE_NAME_SIZE; i++)
			hash = (hash ^ (u8)file->customNames[p][i]) * 16777619u;
	return hash;
}

static u32 PbProfilesChecksumV1(
	const struct SusamuneILingProfilesFileV1 *file)
{
	u32 hash = 2166136261u;
	u32 p;
	u32 i;

	hash = PbHashWord(hash, ((u32)file->version << 16) |
	                         ((u32)file->profileCount << 8) |
	                         file->activeProfile);
	hash = PbHashWord(hash, ((u32)file->slotCount << 16) | file->nameSize);
	hash = PbHashWord(hash, file->gameId);
	hash = PbHashWord(hash, file->generation);
	for (p = 0; p < SUSAMUNE_ILING_PROFILE_COUNT; p++)
		for (i = 0; i < SUSAMUNE_ILING_PB_LEGACY_MAX_SLOTS; i++)
			hash = PbHashWord(hash, (u32)file->values[p][i]);
	for (p = 0; p < SUSAMUNE_ILING_CUSTOM_NAME_COUNT; p++)
		for (i = 0; i < SUSAMUNE_ILING_PROFILE_NAME_SIZE; i++)
			hash = (hash ^ (u8)file->customNames[p][i]) * 16777619u;
	return hash;
}

static bool PbProfileNameIsValid(const char *name)
{
	u32 i;
	for (i = 0; i < SUSAMUNE_ILING_PROFILE_NAME_SIZE; i++)
	{
		const u8 c = (u8)name[i];
		if (c == 0)
			return true;
		if (c < 0x20 || c > 0x7E)
			return false;
	}
	return false;
}

static enum PbReadResult ReadPbProfilesFile(
	const char *path, struct SusamuneILingProfilesFile *file, bool *migrated)
{
	FIL f;
	UINT read = 0;
	u32 size;
	u32 p;
	u32 i;
	int ret;
	int closeRet;
	*migrated = false;

	ret = f_open_char(&f, path, FA_READ | FA_OPEN_EXISTING);
	if (ret == FR_NO_FILE || ret == FR_NO_PATH)
		return PB_READ_INVALID;
	if (ret != FR_OK)
		return PB_READ_UNSAFE;
	size = (u32)f_size(&f);
	if (size != sizeof(*file) &&
	    size != sizeof(struct SusamuneILingProfilesFileV1))
	{
		const u32 prefixSize = sizeof(file->magic) + sizeof(file->version);
		memset(file, 0, sizeof(*file));
		if (size >= prefixSize)
			ret = f_read(&f, file, prefixSize, &read);
		closeRet = f_close(&f);
		if (ret != FR_OK || closeRet != FR_OK ||
		    (size >= prefixSize && read != prefixSize))
			return PB_READ_UNSAFE;
		if (size >= prefixSize &&
		    file->magic == SUSAMUNE_ILING_PROFILE_FILE_MAGIC &&
		    file->version != SUSAMUNE_ILING_PROFILE_VERSION &&
		    file->version != SUSAMUNE_ILING_PROFILE_VERSION_V1)
			return PB_READ_UNSAFE;
		return PB_READ_INVALID;
	}
	memset(file, 0, sizeof(*file));
	ret = f_read(&f, file, size, &read);
	closeRet = f_close(&f);
	if (ret != FR_OK || read != size || closeRet != FR_OK)
		return PB_READ_UNSAFE;

	if (size == sizeof(struct SusamuneILingProfilesFileV1))
	{
		struct SusamuneILingProfilesFileV1 *v1 =
			(struct SusamuneILingProfilesFileV1 *)file;
		char names[SUSAMUNE_ILING_CUSTOM_NAME_COUNT]
		          [SUSAMUNE_ILING_PROFILE_NAME_SIZE];
		u16 slotCount;

		if (v1->magic == SUSAMUNE_ILING_PROFILE_FILE_MAGIC &&
		    v1->version != SUSAMUNE_ILING_PROFILE_VERSION_V1)
			return PB_READ_UNSAFE;
		if (v1->magic != SUSAMUNE_ILING_PROFILE_FILE_MAGIC ||
		    v1->profileCount != SUSAMUNE_ILING_PROFILE_COUNT ||
		    v1->activeProfile >= SUSAMUNE_ILING_PROFILE_COUNT ||
		    v1->slotCount == 0 ||
		    v1->slotCount > SUSAMUNE_ILING_PB_LEGACY_MAX_SLOTS ||
		    v1->nameSize != SUSAMUNE_ILING_PROFILE_NAME_SIZE ||
		    v1->gameId != GAME_ID ||
		    v1->checksum != PbProfilesChecksumV1(v1))
			return PB_READ_INVALID;
		for (p = 0; p < SUSAMUNE_ILING_PROFILE_COUNT; p++)
			for (i = 0; i < v1->slotCount; i++)
				if (!PbValueIsValid(v1->values[p][i]))
					return PB_READ_INVALID;
		for (p = 0; p < SUSAMUNE_ILING_CUSTOM_NAME_COUNT; p++)
			if (!PbProfileNameIsValid(v1->customNames[p]))
				return PB_READ_INVALID;

		slotCount = v1->slotCount;
		memcpy(names, v1->customNames, sizeof(names));
		for (p = SUSAMUNE_ILING_PROFILE_COUNT; p-- > 0;)
		{
			for (i = SUSAMUNE_ILING_PB_LEGACY_MAX_SLOTS; i-- > 0;)
				file->values[p][i] = v1->values[p][i];
			for (i = slotCount; i < SUSAMUNE_ILING_PB_MAX_SLOTS; i++)
				file->values[p][i] = SUSAMUNE_ILING_PB_UNSET;
		}
		memcpy(file->customNames, names, sizeof(names));
		file->version = SUSAMUNE_ILING_PROFILE_VERSION;
		file->slotCount = SUSAMUNE_ILING_PB_SLOT_COUNT;
		*migrated = true;
		return PB_READ_VALID;
	}

	if (file->magic == SUSAMUNE_ILING_PROFILE_FILE_MAGIC &&
	    file->version != SUSAMUNE_ILING_PROFILE_VERSION)
		return PB_READ_UNSAFE;
	if (file->magic != SUSAMUNE_ILING_PROFILE_FILE_MAGIC ||
	    file->profileCount != SUSAMUNE_ILING_PROFILE_COUNT ||
	    file->activeProfile >= SUSAMUNE_ILING_PROFILE_COUNT ||
	    file->slotCount == 0 ||
	    file->slotCount > SUSAMUNE_ILING_PB_MAX_SLOTS ||
	    file->nameSize != SUSAMUNE_ILING_PROFILE_NAME_SIZE ||
	    file->gameId != GAME_ID ||
	    file->checksum != PbProfilesChecksum(file))
		return PB_READ_INVALID;

	for (p = 0; p < SUSAMUNE_ILING_PROFILE_COUNT; p++)
		for (i = 0; i < file->slotCount; i++)
			if (!PbValueIsValid(file->values[p][i]))
				return PB_READ_INVALID;
	for (p = 0; p < SUSAMUNE_ILING_CUSTOM_NAME_COUNT; p++)
		if (!PbProfileNameIsValid(file->customNames[p]))
			return PB_READ_INVALID;
	return PB_READ_VALID;
}

static void InitPbProfileDefaults(struct SusamuneILingProfilesCfg *profiles)
{
	u32 p;
	u32 i;
	memset(profiles, 0, sizeof(*profiles));
	profiles->magic = SUSAMUNE_ILING_PROFILE_MAGIC;
	profiles->version = SUSAMUNE_ILING_PROFILE_VERSION;
	profiles->profileCount = SUSAMUNE_ILING_PROFILE_COUNT;
	profiles->activeProfile = 0;
	profiles->slotCount = SUSAMUNE_ILING_PB_SLOT_COUNT;
	profiles->nameSize = SUSAMUNE_ILING_PROFILE_NAME_SIZE;
	for (p = 0; p < SUSAMUNE_ILING_PROFILE_COUNT; p++)
		for (i = 0; i < SUSAMUNE_ILING_PB_MAX_SLOTS; i++)
			profiles->values[p][i] = SUSAMUNE_ILING_PB_UNSET;
	strcpy(profiles->customNames[0], "Custom 1");
	strcpy(profiles->customNames[1], "Custom 2");
}

static bool InitPbFiles(struct SusamuneCfg *cfg, const char *region)
{
	struct SusamuneILingPbCfg *pbs = &cfg->ilingPbs;
	struct SusamuneILingProfilesCfg *profiles = &cfg->ilingProfiles;
	struct SusamuneILingPbFile legacyFile;
	struct SusamuneILingProfilesFile file;
	u32 i;
	u32 p;
	u32 fileIndex;
	bool legacySafe = true;
	bool safe = true;
	bool selectedMigrated = false;
	s32 legacyActive = -1;
	u32 legacyGeneration = 0;

	pbs->magic   = SUSAMUNE_ILING_PB_MAGIC;
	pbs->version = SUSAMUNE_ILING_PB_VERSION;
	pbs->count   = SUSAMUNE_ILING_PB_LEGACY_SLOT_COUNT;
	for (i = 0; i < SUSAMUNE_ILING_PB_LEGACY_MAX_SLOTS; i++)
		pbs->values[i] = SUSAMUNE_ILING_PB_UNSET;

	_sprintf(PbPaths[0], "%s/moonshine_pbs_v1_%s_a.bin",
	         SusamuneCfgStoragePrefix(), region);
	_sprintf(PbPaths[1], "%s/moonshine_pbs_v1_%s_b.bin",
	         SusamuneCfgStoragePrefix(), region);

	for (fileIndex = 0; fileIndex < SUSAMUNE_PB_FILE_COUNT; fileIndex++)
	{
		enum PbReadResult readResult = ReadPbFile(PbPaths[fileIndex], &legacyFile);
		if (readResult == PB_READ_UNSAFE)
		{
			legacySafe = false;
			continue;
		}
		if (readResult != PB_READ_VALID)
			continue;
		if (legacyActive >= 0 &&
		    !PbGenerationIsNewer(legacyFile.generation, legacyGeneration))
			continue;

		for (i = 0; i < SUSAMUNE_ILING_PB_LEGACY_MAX_SLOTS; i++)
			pbs->values[i] = SUSAMUNE_ILING_PB_UNSET;
		for (i = 0; i < legacyFile.count; i++)
			pbs->values[i] = legacyFile.values[i];
		pbs->count = legacyFile.count > SUSAMUNE_ILING_PB_LEGACY_SLOT_COUNT
		                 ? legacyFile.count
		                 : SUSAMUNE_ILING_PB_LEGACY_SLOT_COUNT;
		legacyGeneration = legacyFile.generation;
		legacyActive = (s32)fileIndex;
	}

	InitPbProfileDefaults(profiles);
	_sprintf(PbPaths[0], "%s/moonshine_pbs_v2_%s_a.bin",
	         SusamuneCfgStoragePrefix(), region);
	_sprintf(PbPaths[1], "%s/moonshine_pbs_v2_%s_b.bin",
	         SusamuneCfgStoragePrefix(), region);
	PbGeneration = 0;
	PbActiveFile = -1;
	for (fileIndex = 0; fileIndex < SUSAMUNE_PB_FILE_COUNT; fileIndex++)
	{
		bool migrated;
		enum PbReadResult readResult =
			ReadPbProfilesFile(PbPaths[fileIndex], &file, &migrated);
		if (readResult == PB_READ_UNSAFE)
		{
			safe = false;
			continue;
		}
		if (readResult != PB_READ_VALID)
			continue;
		if (PbActiveFile >= 0 &&
		    !PbGenerationIsNewer(file.generation, PbGeneration))
			continue;

		profiles->activeProfile = file.activeProfile;
		profiles->slotCount = file.slotCount > SUSAMUNE_ILING_PB_SLOT_COUNT
			? file.slotCount : SUSAMUNE_ILING_PB_SLOT_COUNT;
		for (p = 0; p < SUSAMUNE_ILING_PROFILE_COUNT; p++)
		{
			for (i = 0; i < SUSAMUNE_ILING_PB_MAX_SLOTS; i++)
				profiles->values[p][i] = SUSAMUNE_ILING_PB_UNSET;
			for (i = 0; i < file.slotCount; i++)
				profiles->values[p][i] = file.values[p][i];
		}
		for (p = 0; p < SUSAMUNE_ILING_CUSTOM_NAME_COUNT; p++)
			memcpy(profiles->customNames[p], file.customNames[p],
			       SUSAMUNE_ILING_PROFILE_NAME_SIZE);
		PbGeneration = file.generation;
		PbActiveFile = (s32)fileIndex;
		selectedMigrated = migrated;
	}

	if (PbActiveFile < 0)
	{
		if (!legacySafe)
			safe = false;
		else if (legacyActive >= 0)
		{
			for (i = 0; i < SUSAMUNE_ILING_PB_LEGACY_MAX_SLOTS; i++)
				profiles->values[0][i] = pbs->values[i];
			profiles->saveSeq = 1;
		}
	}
	else if (selectedMigrated)
	{
		// Publish V2 to the other journal without touching the valid V1 copy.
		profiles->saveSeq = 1;
	}

	PbAckSeq = 0;
	PbReady = safe;
	if (!safe)
		dbgprintf("Susamune: PB persistence disabled to preserve unreadable files\r\n");
	return safe;
}

static int WritePbProfilesFile(const struct SusamuneILingProfilesCfg *profiles)
{
	struct SusamuneILingProfilesFile file;
	FIL f;
	UINT wrote = 0;
	u32 i;
	u32 p;
	u32 target = PbActiveFile == 0 ? 1u : 0u;
	int ret;
	int closeRet;

	if (profiles->profileCount != SUSAMUNE_ILING_PROFILE_COUNT ||
	    profiles->activeProfile >= SUSAMUNE_ILING_PROFILE_COUNT ||
	    profiles->slotCount == 0 ||
	    profiles->slotCount > SUSAMUNE_ILING_PB_MAX_SLOTS ||
	    profiles->nameSize != SUSAMUNE_ILING_PROFILE_NAME_SIZE)
		return FR_INVALID_PARAMETER;
	for (p = 0; p < SUSAMUNE_ILING_PROFILE_COUNT; p++)
		for (i = 0; i < profiles->slotCount; i++)
			if (!PbValueIsValid(profiles->values[p][i]))
				return FR_INVALID_PARAMETER;
	for (p = 0; p < SUSAMUNE_ILING_CUSTOM_NAME_COUNT; p++)
		if (!PbProfileNameIsValid(profiles->customNames[p]))
			return FR_INVALID_PARAMETER;

	memset(&file, 0, sizeof(file));
	file.magic      = SUSAMUNE_ILING_PROFILE_FILE_MAGIC;
	file.version    = SUSAMUNE_ILING_PROFILE_VERSION;
	file.profileCount = SUSAMUNE_ILING_PROFILE_COUNT;
	file.activeProfile = profiles->activeProfile;
	file.slotCount = profiles->slotCount;
	file.nameSize = SUSAMUNE_ILING_PROFILE_NAME_SIZE;
	file.gameId     = GAME_ID;
	file.generation = PbGeneration + 1;
	for (p = 0; p < SUSAMUNE_ILING_PROFILE_COUNT; p++)
		for (i = 0; i < SUSAMUNE_ILING_PB_MAX_SLOTS; i++)
			file.values[p][i] = profiles->values[p][i];
	for (p = 0; p < SUSAMUNE_ILING_CUSTOM_NAME_COUNT; p++)
		memcpy(file.customNames[p], profiles->customNames[p],
		       SUSAMUNE_ILING_PROFILE_NAME_SIZE);
	file.checksum = PbProfilesChecksum(&file);

	ret = f_open_char(&f, PbPaths[target], FA_WRITE | FA_CREATE_ALWAYS);
	if (ret != FR_OK)
		return ret;

	ret = f_write(&f, &file, sizeof(file), &wrote);
	if (ret == FR_OK && wrote != sizeof(file))
		ret = FR_DISK_ERR;
	closeRet = f_close(&f);
	if (ret == FR_OK && closeRet != FR_OK)
		ret = closeRet;

	if (ret == FR_OK)
	{
		PbGeneration = file.generation;
		PbActiveFile = (s32)target;
	}
	return ret;
}

#include "SusamuneHoverless.inc"

// ---------------------------------------------------------------------
// Global achievement/statistics binary files
// ---------------------------------------------------------------------

static u32 ProgressChecksum(const struct SusamuneProgressFile *file)
{
	u32 hash = 2166136261u;
	u32 region;
	u32 i;

	hash = PbHashWord(hash, ((u32)file->version << 16) |
	                         file->achievementBytes);
	hash = PbHashWord(hash, ((u32)file->statCount << 16) |
	                         file->regionCount);
	hash = PbHashWord(hash, file->generation);
	for (i = 0; i < SUSAMUNE_PROGRESS_ACHIEVEMENT_BYTES; i++)
		hash = (hash ^ file->achievements[i]) * 16777619u;
	for (region = 0; region < SUSAMUNE_PROGRESS_REGION_COUNT; region++)
		for (i = 0; i < SUSAMUNE_PROGRESS_STAT_COUNT; i++)
			hash = PbHashWord(hash, file->stats[region][i]);
	return hash;
}

static enum PbReadResult ReadProgressFile(
	const char *path, struct SusamuneProgressFile *file)
{
	FIL f;
	UINT read = 0;
	u32 size;
	u32 prefixSize = sizeof(file->magic) + sizeof(file->version);
	int ret;
	int closeRet;

	ret = f_open_char(&f, path, FA_READ | FA_OPEN_EXISTING);
	if (ret == FR_NO_FILE || ret == FR_NO_PATH)
		return PB_READ_INVALID;
	if (ret != FR_OK)
		return PB_READ_UNSAFE;
	size = (u32)f_size(&f);
	if (size != sizeof(*file))
	{
		// Inspect a recognized future header before rejecting its size. An old
		// launcher must never treat both generations of a newer format as junk
		// and overwrite them with a blank V1 journal.
		memset(file, 0, sizeof(*file));
		if (size >= prefixSize)
			ret = f_read(&f, file, prefixSize, &read);
		closeRet = f_close(&f);
		if (ret != FR_OK || closeRet != FR_OK ||
		    (size >= prefixSize && read != prefixSize))
			return PB_READ_UNSAFE;
		if (size >= prefixSize &&
		    file->magic == SUSAMUNE_PROGRESS_FILE_MAGIC &&
		    file->version != SUSAMUNE_PROGRESS_VERSION)
			return PB_READ_UNSAFE;
		return PB_READ_INVALID;
	}
	ret = f_read(&f, file, sizeof(*file), &read);
	closeRet = f_close(&f);
	if (ret != FR_OK || read != sizeof(*file) || closeRet != FR_OK)
		return PB_READ_UNSAFE;

	if (file->magic == SUSAMUNE_PROGRESS_FILE_MAGIC &&
	    file->version != SUSAMUNE_PROGRESS_VERSION)
		return PB_READ_UNSAFE;
	if (file->magic != SUSAMUNE_PROGRESS_FILE_MAGIC ||
	    file->achievementBytes != SUSAMUNE_PROGRESS_ACHIEVEMENT_BYTES ||
	    file->statCount != SUSAMUNE_PROGRESS_STAT_COUNT ||
	    file->regionCount != SUSAMUNE_PROGRESS_REGION_COUNT ||
	    file->checksum != ProgressChecksum(file))
		return PB_READ_INVALID;
	return PB_READ_VALID;
}

static void InitProgressDefaults(struct SusamuneProgressCfg *progress)
{
	memset(progress, 0, sizeof(*progress));
	progress->magic = SUSAMUNE_PROGRESS_MAGIC;
	progress->version = SUSAMUNE_PROGRESS_VERSION;
	progress->achievementBytes = SUSAMUNE_PROGRESS_ACHIEVEMENT_BYTES;
	progress->statCount = SUSAMUNE_PROGRESS_STAT_COUNT;
	progress->regionCount = SUSAMUNE_PROGRESS_REGION_COUNT;
}

static bool InitProgressFiles(struct SusamuneProgressCfg *progress)
{
	struct SusamuneProgressFile file;
	u32 fileIndex;
	bool safe = true;

	InitProgressDefaults(progress);
	_sprintf(ProgressPaths[0], "%s/moonshine_progress_v1_a.bin",
	         SusamuneCfgStoragePrefix());
	_sprintf(ProgressPaths[1], "%s/moonshine_progress_v1_b.bin",
	         SusamuneCfgStoragePrefix());
	ProgressGeneration = 0;
	ProgressActiveFile = -1;
	for (fileIndex = 0; fileIndex < SUSAMUNE_PB_FILE_COUNT; fileIndex++)
	{
		enum PbReadResult readResult =
			ReadProgressFile(ProgressPaths[fileIndex], &file);
		if (readResult == PB_READ_UNSAFE)
		{
			safe = false;
			continue;
		}
		if (readResult != PB_READ_VALID)
			continue;
		if (ProgressActiveFile >= 0 &&
		    !PbGenerationIsNewer(file.generation, ProgressGeneration))
			continue;

		memcpy(progress->achievements, file.achievements,
		       sizeof(progress->achievements));
		memcpy(progress->stats, file.stats, sizeof(progress->stats));
		ProgressGeneration = file.generation;
		ProgressActiveFile = (s32)fileIndex;
	}

	ProgressAckSeq = 0;
	ProgressReady = safe;
	if (safe)
		progress->flags |= SUSAMUNE_PROGRESS_FLAG_WRITABLE;
	else
		dbgprintf("Susamune: progress persistence disabled to preserve unreadable files\r\n");
	return safe;
}

static int WriteProgressFile(const struct SusamuneProgressCfg *progress)
{
	struct SusamuneProgressFile file;
	FIL f;
	UINT wrote = 0;
	u32 target = ProgressActiveFile == 0 ? 1u : 0u;
	int ret;
	int closeRet;

	if (progress->magic != SUSAMUNE_PROGRESS_MAGIC ||
	    progress->version != SUSAMUNE_PROGRESS_VERSION ||
	    progress->achievementBytes != SUSAMUNE_PROGRESS_ACHIEVEMENT_BYTES ||
	    progress->statCount != SUSAMUNE_PROGRESS_STAT_COUNT ||
	    progress->regionCount != SUSAMUNE_PROGRESS_REGION_COUNT)
		return FR_INVALID_PARAMETER;

	memset(&file, 0, sizeof(file));
	file.magic = SUSAMUNE_PROGRESS_FILE_MAGIC;
	file.version = SUSAMUNE_PROGRESS_VERSION;
	file.achievementBytes = SUSAMUNE_PROGRESS_ACHIEVEMENT_BYTES;
	file.statCount = SUSAMUNE_PROGRESS_STAT_COUNT;
	file.regionCount = SUSAMUNE_PROGRESS_REGION_COUNT;
	file.generation = ProgressGeneration + 1;
	memcpy(file.achievements, progress->achievements,
	       sizeof(file.achievements));
	memcpy(file.stats, progress->stats, sizeof(file.stats));
	file.checksum = ProgressChecksum(&file);

	ret = f_open_char(&f, ProgressPaths[target], FA_WRITE | FA_CREATE_ALWAYS);
	if (ret != FR_OK)
		return ret;
	ret = f_write(&f, &file, sizeof(file), &wrote);
	if (ret == FR_OK && wrote != sizeof(file))
		ret = FR_DISK_ERR;
	closeRet = f_close(&f);
	if (ret == FR_OK && closeRet != FR_OK)
		ret = closeRet;

	if (ret == FR_OK)
	{
		ProgressGeneration = file.generation;
		ProgressActiveFile = (s32)target;
	}
	return ret;
}

// ---------------------------------------------------------------------
// Stage Loader custom-playlist binary files
// ---------------------------------------------------------------------

static bool StagePlaylistBytesZero(const u8 *bytes, u32 size)
{
	u32 i;
	for (i = 0; i < size; i++)
		if (bytes[i] != 0)
			return false;
	return true;
}

static bool StagePlaylistActionAt(
	const u8 actions[SUSAMUNE_STAGE_PLAYLIST_ACTION_BYTES], u32 position)
{
	return (actions[position >> 3] & (1u << (position & 7))) != 0;
}

static bool StagePlaylistActionAllowed(u8 entry)
{
	return entry == SUSAMUNE_STAGE_PLAYLIST_ACTION_BIANCO_1 ||
	       entry == SUSAMUNE_STAGE_PLAYLIST_ACTION_GELATO_1 ||
	       entry == SUSAMUNE_STAGE_PLAYLIST_ACTION_PIANTA_5;
}

static u32 StagePlaylistContentHash(
	u32 playlistId, u32 revision, u8 count,
	const u8 entries[SUSAMUNE_STAGE_PLAYLIST_CAPACITY],
	const u8 actions[SUSAMUNE_STAGE_PLAYLIST_ACTION_BYTES])
{
	u32 hash = 2166136261u;
	u32 i;

	hash = PbHashWord(hash,
		(SUSAMUNE_STAGE_PLAYLIST_ACTION_SCHEMA << 24) |
		((playlistId & 0xffu) << 16) | count);
	hash = PbHashWord(hash, revision);
	for (i = 0; i < SUSAMUNE_STAGE_PLAYLIST_CAPACITY; i++)
	{
		hash = (hash ^ entries[i]) * 16777619u;
		hash = (hash ^ (StagePlaylistActionAt(actions, i) ? 1u : 0u)) *
		       16777619u;
	}
	return hash;
}

static bool StagePlaylistV1PayloadValid(
	const u8 counts[SUSAMUNE_STAGE_PLAYLIST_COUNT],
	const u8 entries[SUSAMUNE_STAGE_PLAYLIST_COUNT]
	                [SUSAMUNE_STAGE_PLAYLIST_CAPACITY])
{
	u32 slot;
	u32 i;

	for (slot = 0; slot < SUSAMUNE_STAGE_PLAYLIST_COUNT; slot++)
	{
		if (counts[slot] > SUSAMUNE_STAGE_PLAYLIST_CAPACITY)
			return false;
		for (i = 0; i < counts[slot]; i++)
			if (entries[slot][i] >= SUSAMUNE_STAGE_PLAYLIST_ROUTE_COUNT)
				return false;
		for (; i < SUSAMUNE_STAGE_PLAYLIST_CAPACITY; i++)
			if (entries[slot][i] != 0)
				return false;
	}
	return true;
}

static bool StagePlaylistPayloadValid(
	const u8 counts[SUSAMUNE_STAGE_PLAYLIST_COUNT],
	const u8 entries[SUSAMUNE_STAGE_PLAYLIST_COUNT]
	                [SUSAMUNE_STAGE_PLAYLIST_CAPACITY],
	const u8 actions[SUSAMUNE_STAGE_PLAYLIST_COUNT]
	                [SUSAMUNE_STAGE_PLAYLIST_ACTION_BYTES],
	const u32 revisions[SUSAMUNE_STAGE_PLAYLIST_COUNT],
	const u32 contentHashes[SUSAMUNE_STAGE_PLAYLIST_TOTAL_COUNT],
	const u32 bestQf[SUSAMUNE_STAGE_PLAYLIST_REGION_COUNT]
	                [SUSAMUNE_STAGE_PLAYLIST_TOTAL_COUNT])
{
	u32 slot;
	u32 position;
	u32 region;
	u32 id;

	if (!StagePlaylistV1PayloadValid(counts, entries))
		return false;
	for (slot = 0; slot < SUSAMUNE_STAGE_PLAYLIST_COUNT; slot++)
	{
		for (position = 0; position < counts[slot]; position++)
			if (StagePlaylistActionAt(actions[slot], position) &&
			    !StagePlaylistActionAllowed(entries[slot][position]))
				return false;
		for (; position < SUSAMUNE_STAGE_PLAYLIST_CAPACITY; position++)
			if (StagePlaylistActionAt(actions[slot], position))
				return false;
		if (contentHashes[SUSAMUNE_STAGE_PLAYLIST_BUILTIN_COUNT + slot] !=
		    StagePlaylistContentHash(
			    SUSAMUNE_STAGE_PLAYLIST_BUILTIN_COUNT + slot,
			    revisions[slot], counts[slot], entries[slot], actions[slot]))
			return false;
	}
	for (region = 0; region < SUSAMUNE_STAGE_PLAYLIST_REGION_COUNT; region++)
	{
		for (id = 0; id < SUSAMUNE_STAGE_PLAYLIST_TOTAL_COUNT; id++)
		{
			const u32 best = bestQf[region][id];
			if (best != SUSAMUNE_STAGE_PLAYLIST_BEST_UNSET && best == 0)
				return false;
			if (id >= SUSAMUNE_STAGE_PLAYLIST_BUILTIN_COUNT &&
			    counts[id - SUSAMUNE_STAGE_PLAYLIST_BUILTIN_COUNT] == 0 &&
			    best != SUSAMUNE_STAGE_PLAYLIST_BEST_UNSET)
				return false;
		}
	}
	return true;
}

static bool StagePlaylistIdentityChangesValid(
	const u32 revisions[SUSAMUNE_STAGE_PLAYLIST_COUNT],
	const u32 contentHashes[SUSAMUNE_STAGE_PLAYLIST_TOTAL_COUNT],
	const u32 bestQf[SUSAMUNE_STAGE_PLAYLIST_REGION_COUNT]
	                [SUSAMUNE_STAGE_PLAYLIST_TOTAL_COUNT])
{
	u32 id;
	u32 region;
	bool changed;

	for (id = 0; id < SUSAMUNE_STAGE_PLAYLIST_TOTAL_COUNT; id++)
	{
		changed = contentHashes[id] != StagePlaylistCommittedHashes[id];
		if (id >= SUSAMUNE_STAGE_PLAYLIST_BUILTIN_COUNT)
			changed = changed ||
				revisions[id - SUSAMUNE_STAGE_PLAYLIST_BUILTIN_COUNT] !=
				StagePlaylistCommittedRevisions[
					id - SUSAMUNE_STAGE_PLAYLIST_BUILTIN_COUNT];
		if (!changed ||
		    !(StagePlaylistCommittedBestMask & (1u << id)))
			continue;
		for (region = 0; region < SUSAMUNE_STAGE_PLAYLIST_REGION_COUNT;
		     region++)
			if (bestQf[region][id] !=
			    SUSAMUNE_STAGE_PLAYLIST_BEST_UNSET)
				return false;
	}
	return true;
}

static void StagePlaylistRememberIdentities(
	const u32 revisions[SUSAMUNE_STAGE_PLAYLIST_COUNT],
	const u32 contentHashes[SUSAMUNE_STAGE_PLAYLIST_TOTAL_COUNT],
	const u32 bestQf[SUSAMUNE_STAGE_PLAYLIST_REGION_COUNT]
	                [SUSAMUNE_STAGE_PLAYLIST_TOTAL_COUNT])
{
	u32 id;
	u32 region;

	memcpy(StagePlaylistCommittedRevisions, revisions,
	       sizeof(StagePlaylistCommittedRevisions));
	memcpy(StagePlaylistCommittedHashes, contentHashes,
	       sizeof(StagePlaylistCommittedHashes));
	StagePlaylistCommittedBestMask = 0;
	for (region = 0; region < SUSAMUNE_STAGE_PLAYLIST_REGION_COUNT; region++)
		for (id = 0; id < SUSAMUNE_STAGE_PLAYLIST_TOTAL_COUNT; id++)
			if (bestQf[region][id] !=
			    SUSAMUNE_STAGE_PLAYLIST_BEST_UNSET)
				StagePlaylistCommittedBestMask |= 1u << id;
}

static u32 StagePlaylistV1Checksum(
	const struct SusamuneStagePlaylistsFileV1 *file)
{
	u32 hash = 2166136261u;
	u32 slot;
	u32 i;

	hash = PbHashWord(hash, ((u32)file->version << 16) |
	                         ((u32)file->slotCount << 8) | file->capacity);
	hash = PbHashWord(hash, file->generation);
	for (slot = 0; slot < SUSAMUNE_STAGE_PLAYLIST_COUNT; slot++)
	{
		hash = (hash ^ file->counts[slot]) * 16777619u;
		for (i = 0; i < SUSAMUNE_STAGE_PLAYLIST_CAPACITY; i++)
			hash = (hash ^ file->entries[slot][i]) * 16777619u;
	}
	return hash;
}

static u32 StagePlaylistChecksum(const struct SusamuneStagePlaylistsFile *file)
{
	u32 hash = 2166136261u;
	u32 slot;
	u32 region;
	u32 id;
	u32 i;

	hash = PbHashWord(hash, ((u32)file->version << 16) |
	                         ((u32)file->slotCount << 8) | file->capacity);
	hash = PbHashWord(hash, file->generation);
	hash = PbHashWord(hash, ((u32)file->builtinCount << 24) |
	                         ((u32)file->regionCount << 16) |
	                         ((u32)file->actionBytes << 8) |
	                         file->actionSchema);
	for (slot = 0; slot < SUSAMUNE_STAGE_PLAYLIST_COUNT; slot++)
	{
		hash = (hash ^ file->counts[slot]) * 16777619u;
		for (i = 0; i < SUSAMUNE_STAGE_PLAYLIST_CAPACITY; i++)
			hash = (hash ^ file->entries[slot][i]) * 16777619u;
		for (i = 0; i < SUSAMUNE_STAGE_PLAYLIST_ACTION_BYTES; i++)
			hash = (hash ^ file->actions[slot][i]) * 16777619u;
		hash = PbHashWord(hash, file->revisions[slot]);
	}
	for (id = 0; id < SUSAMUNE_STAGE_PLAYLIST_TOTAL_COUNT; id++)
		hash = PbHashWord(hash, file->contentHashes[id]);
	for (region = 0; region < SUSAMUNE_STAGE_PLAYLIST_REGION_COUNT; region++)
		for (id = 0; id < SUSAMUNE_STAGE_PLAYLIST_TOTAL_COUNT; id++)
			hash = PbHashWord(hash, file->bestQf[region][id]);
	return hash;
}

static int OpenStagePlaylistFile(FIL *file, u32 version, u32 bank, int flags)
{
	char path[SUSAMUNE_PB_PATH_SIZE];
	_sprintf(path, "%s/moonshine_stage_playlists_v%u_%c.bin", SusamuneCfgStoragePrefix(), version, 'a' + bank);
	return f_open_char(file, path, flags);
}

// Read only a recognized prefix when a generation is incomplete. Unknown
// versions stay protected even when their size differs from this build.
static __attribute__((noinline)) enum PbReadResult ReadStagePlaylistBytes(
	u32 generation, u32 bank, void *data, u32 size, struct SusamunePlaylistLabels *labels)
{
	FIL f;
	UINT moved = 0;
	u32 fileSize, bytes, magic;
	u16 version;
	const u32 prefix = sizeof(magic) + sizeof(version);
	int ret = OpenStagePlaylistFile(&f, generation, bank, FA_READ | FA_OPEN_EXISTING);
	bool complete;
	int closeRet;
	if (ret == FR_NO_FILE || ret == FR_NO_PATH) return PB_READ_INVALID;
	if (ret != FR_OK) return PB_READ_UNSAFE;
	fileSize = (u32)f_size(&f);
	complete = fileSize == (labels ? SUSAMUNE_PLAYLIST_V3_FILE_SIZE : size);
	bytes = complete ? size : fileSize >= prefix ? prefix : 0;
	if (bytes) {
		ret = f_read(&f, data, bytes, &moved);
		if (ret == FR_OK && moved != bytes) ret = FR_DISK_ERR;
	}
	if (ret == FR_OK && complete && labels) {
		ret = f_read(&f, labels, sizeof(*labels), &moved);
		if (ret == FR_OK && moved != sizeof(*labels)) ret = FR_DISK_ERR;
	}
	closeRet = f_close(&f);
	if (ret != FR_OK || closeRet != FR_OK) return PB_READ_UNSAFE;
	if (bytes) {
		memcpy(&magic, data, sizeof(magic));
		memcpy(&version, (const u8 *)data + sizeof(magic), sizeof(version));
		if (magic == SUSAMUNE_STAGE_PLAYLIST_FILE_MAGIC &&
		    version != (generation == 1 ? SUSAMUNE_STAGE_PLAYLIST_VERSION_V1 : SUSAMUNE_STAGE_PLAYLIST_VERSION))
			return PB_READ_UNSAFE;
	}
	return complete ? PB_READ_VALID : PB_READ_INVALID;
}

static enum PbReadResult ReadStagePlaylistV1File(
	u32 bank, struct SusamuneStagePlaylistsFileV1 *file)
{
	const enum PbReadResult result = ReadStagePlaylistBytes(1, bank, file, sizeof(*file), NULL);
	if (result != PB_READ_VALID) return result;
	if (file->magic != SUSAMUNE_STAGE_PLAYLIST_FILE_MAGIC ||
	    file->slotCount != SUSAMUNE_STAGE_PLAYLIST_COUNT ||
	    file->capacity != SUSAMUNE_STAGE_PLAYLIST_CAPACITY ||
	    !StagePlaylistBytesZero(file->reserved0,
	                            sizeof(file->reserved0)) ||
	    !StagePlaylistBytesZero(file->reserved1,
	                            sizeof(file->reserved1)) ||
	    file->checksum != StagePlaylistV1Checksum(file) ||
	    !StagePlaylistV1PayloadValid(file->counts, file->entries))
		return PB_READ_INVALID;
	return PB_READ_VALID;
}

static u32 StagePlaylistLabelChecksum(const struct SusamunePlaylistLabels *labels)
{
	const u8 *p = (const u8 *)labels->names;
	u32 i, hash = 2166136261u;
	for (i = 0; i < sizeof(labels->names); ++i)
		hash = (hash ^ p[i]) * 16777619u;
	return hash;
}

static bool StagePlaylistLabelsValid(const struct SusamunePlaylistLabels *labels)
{
	u32 slot;
	if (labels->magic != SUSAMUNE_PLAYLIST_EXTRA_MAGIC ||
	    labels->checksum != StagePlaylistLabelChecksum(labels))
		return false;
	for (slot = 0; slot < SUSAMUNE_STAGE_PLAYLIST_COUNT; ++slot)
		if (labels->names[slot][SUSAMUNE_PLAYLIST_NAME_BYTES - 1]) return false;
	return true;
}

static enum PbReadResult ReadStagePlaylistFile(
	u32 generation, u32 bank, struct SusamuneStagePlaylistsFile *file,
	struct SusamunePlaylistLabels *labels)
{
	const enum PbReadResult result = ReadStagePlaylistBytes(generation, bank, file, sizeof(*file), labels);
	if (result != PB_READ_VALID) return result;
	if (labels && !StagePlaylistLabelsValid(labels)) return PB_READ_INVALID;
	if (file->magic != SUSAMUNE_STAGE_PLAYLIST_FILE_MAGIC ||
	    file->slotCount != SUSAMUNE_STAGE_PLAYLIST_COUNT ||
	    file->capacity != SUSAMUNE_STAGE_PLAYLIST_CAPACITY ||
	    file->builtinCount != SUSAMUNE_STAGE_PLAYLIST_BUILTIN_COUNT ||
	    file->regionCount != SUSAMUNE_STAGE_PLAYLIST_REGION_COUNT ||
	    file->actionBytes != SUSAMUNE_STAGE_PLAYLIST_ACTION_BYTES ||
	    file->actionSchema != SUSAMUNE_STAGE_PLAYLIST_ACTION_SCHEMA ||
	    !StagePlaylistBytesZero(file->reserved0,
	                            sizeof(file->reserved0)) ||
	    !StagePlaylistBytesZero(file->reserved1,
	                            sizeof(file->reserved1)) ||
	    file->checksum != StagePlaylistChecksum(file) ||
	    !StagePlaylistPayloadValid(
		    file->counts, file->entries, file->actions, file->revisions,
		    file->contentHashes, file->bestQf))
		return PB_READ_INVALID;
	return PB_READ_VALID;
}

static void InitStagePlaylistDefaults(
	struct SusamuneStagePlaylistsCfg *playlists)
{
	u32 slot;
	u32 region;
	u32 id;

	memset(playlists, 0, sizeof(*playlists));
	playlists->magic = SUSAMUNE_STAGE_PLAYLIST_MAGIC;
	playlists->version = SUSAMUNE_STAGE_PLAYLIST_VERSION;
	playlists->slotCount = SUSAMUNE_STAGE_PLAYLIST_COUNT;
	playlists->capacity = SUSAMUNE_STAGE_PLAYLIST_CAPACITY;
	playlists->builtinCount = SUSAMUNE_STAGE_PLAYLIST_BUILTIN_COUNT;
	playlists->regionCount = SUSAMUNE_STAGE_PLAYLIST_REGION_COUNT;
	playlists->actionBytes = SUSAMUNE_STAGE_PLAYLIST_ACTION_BYTES;
	playlists->actionSchema = SUSAMUNE_STAGE_PLAYLIST_ACTION_SCHEMA;
	for (slot = 0; slot < SUSAMUNE_STAGE_PLAYLIST_COUNT; slot++)
		playlists->contentHashes[SUSAMUNE_STAGE_PLAYLIST_BUILTIN_COUNT + slot] =
			StagePlaylistContentHash(
				SUSAMUNE_STAGE_PLAYLIST_BUILTIN_COUNT + slot, 0, 0,
				playlists->entries[slot], playlists->actions[slot]);
	for (region = 0; region < SUSAMUNE_STAGE_PLAYLIST_REGION_COUNT; region++)
		for (id = 0; id < SUSAMUNE_STAGE_PLAYLIST_TOTAL_COUNT; id++)
			playlists->bestQf[region][id] =
				SUSAMUNE_STAGE_PLAYLIST_BEST_UNSET;
}

static bool InitStagePlaylistFiles(
	struct SusamuneStagePlaylistsCfg *playlists)
{
	struct SusamuneStagePlaylistsFile file;
	struct SusamuneStagePlaylistsFileV1 v1File;
	struct SusamunePlaylistExtra *extra = SUSAMUNE_PLAYLIST_EXTRA_PHYS_PTR;
	struct SusamunePlaylistLabels labels;
	u32 fileIndex, generation;
	u32 v1Generation = 0;
	s32 v1ActiveFile = -1;
	u32 slot;
	bool safe = true;

	InitStagePlaylistDefaults(playlists);
	memset(extra, 0, sizeof(*extra));
	extra->labels.magic = SUSAMUNE_PLAYLIST_EXTRA_MAGIC;
	StagePlaylistGeneration = 0;
	StagePlaylistActiveFile = -1;
	StagePlaylistActiveV3 = false;
	for (generation = 3; generation >= 2 && StagePlaylistActiveFile < 0 && safe; --generation) {
		for (fileIndex = 0; fileIndex < SUSAMUNE_PB_FILE_COUNT; ++fileIndex) {
			enum PbReadResult readResult = ReadStagePlaylistFile(
				generation, fileIndex,
				&file, generation == 3 ? &labels : NULL);
			if (readResult == PB_READ_UNSAFE) { safe = false; continue; }
			if (readResult != PB_READ_VALID ||
			    (StagePlaylistActiveFile >= 0 &&
			     !PbGenerationIsNewer(file.generation, StagePlaylistGeneration)))
				continue;
			memcpy(playlists->counts, file.counts,
			       sizeof(file) - __builtin_offsetof(struct SusamuneStagePlaylistsFile, counts));
			if (generation == 3) extra->labels = labels;
			StagePlaylistGeneration = file.generation;
			StagePlaylistActiveFile = (s32)fileIndex;
			StagePlaylistActiveV3 = generation == 3;
		}
	}
	if (StagePlaylistActiveFile < 0 && safe)
	{
		for (fileIndex = 0; fileIndex < SUSAMUNE_PB_FILE_COUNT; fileIndex++)
		{
			enum PbReadResult readResult =
				ReadStagePlaylistV1File(fileIndex,
				                            &v1File);
			if (readResult == PB_READ_UNSAFE)
			{
				safe = false;
				continue;
			}
			if (readResult != PB_READ_VALID)
				continue;
			if (v1ActiveFile >= 0 &&
			    !PbGenerationIsNewer(v1File.generation, v1Generation))
				continue;

			memcpy(playlists->counts, v1File.counts,
			       sizeof(playlists->counts));
			memcpy(playlists->entries, v1File.entries,
			       sizeof(playlists->entries));
			v1Generation = v1File.generation;
			v1ActiveFile = (s32)fileIndex;
		}
		if (safe && v1ActiveFile >= 0)
		{
			for (slot = 0; slot < SUSAMUNE_STAGE_PLAYLIST_COUNT; slot++)
				playlists->contentHashes[
					SUSAMUNE_STAGE_PLAYLIST_BUILTIN_COUNT + slot] =
					StagePlaylistContentHash(
						SUSAMUNE_STAGE_PLAYLIST_BUILTIN_COUNT + slot,
						0, playlists->counts[slot],
						playlists->entries[slot],
						playlists->actions[slot]);
			// Publish the migrated playlist without replacing the V1 files.
			playlists->saveSeq = 1;
		}
	}

	StagePlaylistAckSeq = 0;
	StagePlaylistReady = safe;
	if (safe)
		playlists->flags |= SUSAMUNE_STAGE_PLAYLIST_FLAG_WRITABLE | SUSAMUNE_PLAYLIST_EXTRA_FLAG;
	else
		dbgprintf("Susamune: playlist persistence disabled to preserve unreadable files\r\n");
	sync_after_write(extra, sizeof(*extra));
	StagePlaylistRememberIdentities(playlists->revisions,
	                                playlists->contentHashes,
	                                playlists->bestQf);
	return safe;
}

static int ReadStagePlaylistSplits(struct SusamunePlaylistExtra *extra)
{
	FIL f;
	UINT got = 0;
	int closeRet, ret;
	memset(&extra->splits, 0, sizeof(extra->splits));
	if (extra->index >= SUSAMUNE_PLAYLIST_SPLIT_RECORDS) return FR_INVALID_PARAMETER;
	if (!StagePlaylistActiveV3) return FR_OK;
	ret = OpenStagePlaylistFile(&f, 3, StagePlaylistActiveFile, FA_READ | FA_OPEN_EXISTING);
	if (ret != FR_OK) return ret;
	ret = f_lseek(&f, SUSAMUNE_PLAYLIST_SPLIT_FILE_OFFSET + extra->index * sizeof(extra->splits));
	if (ret == FR_OK) ret = f_read(&f, &extra->splits, sizeof(extra->splits), &got);
	closeRet = f_close(&f);
	if (ret != FR_OK || closeRet != FR_OK || got != sizeof(extra->splits)) return FR_DISK_ERR;
	if (!SusamunePlaylistSplitsValid(&extra->splits, extra->key, extra->count))
		memset(&extra->splits, 0, sizeof(extra->splits));
	return FR_OK;
}

static int WriteStagePlaylistTail(FIL *out, const struct SusamunePlaylistExtra *extra)
{
	struct SusamunePlaylistSplits split;
	FIL previous;
	UINT moved;
	u32 index;
	int ret, closeRet;
	ret = f_write(out, &extra->labels, sizeof(extra->labels), &moved);
	if (ret != FR_OK || moved != sizeof(extra->labels)) return FR_DISK_ERR;
	if (StagePlaylistActiveV3) {
		ret = OpenStagePlaylistFile(&previous, 3, StagePlaylistActiveFile, FA_READ | FA_OPEN_EXISTING);
		if (ret != FR_OK) return ret;
		ret = f_lseek(&previous, SUSAMUNE_PLAYLIST_SPLIT_FILE_OFFSET);
	} else {
		memset(&split, 0, sizeof(split));
	}
	for (index = 0; ret == FR_OK && index < SUSAMUNE_PLAYLIST_SPLIT_RECORDS; ++index) {
		const struct SusamunePlaylistSplits *value = &split;
		if (StagePlaylistActiveV3) {
			ret = f_read(&previous, &split, sizeof(split), &moved);
			if (ret != FR_OK || moved != sizeof(split)) { ret = FR_DISK_ERR; break; }
		}
		if (extra->operation == SUSAMUNE_PLAYLIST_EXTRA_BEST && extra->index == index)
			value = &extra->splits;
		ret = f_write(out, value, sizeof(split), &moved);
		if (ret == FR_OK && moved != sizeof(split)) ret = FR_DISK_ERR;
	}
	if (StagePlaylistActiveV3) {
		closeRet = f_close(&previous);
		if (ret == FR_OK) ret = closeRet;
	}
	return ret;
}

static int WriteStagePlaylistFile(
	const struct SusamuneStagePlaylistsCfg *playlists)
{
	struct SusamuneStagePlaylistsFile file;
	struct SusamunePlaylistExtra *extra = SUSAMUNE_PLAYLIST_EXTRA_PHYS_PTR;
	FIL f;
	UINT wrote = 0;
	u32 target = StagePlaylistActiveV3 && StagePlaylistActiveFile == 0 ? 1u : 0u;
	int ret;
	int syncRet;
	int closeRet;

	if (playlists->magic != SUSAMUNE_STAGE_PLAYLIST_MAGIC ||
	    playlists->version != SUSAMUNE_STAGE_PLAYLIST_VERSION ||
	    playlists->slotCount != SUSAMUNE_STAGE_PLAYLIST_COUNT ||
	    playlists->capacity != SUSAMUNE_STAGE_PLAYLIST_CAPACITY ||
	    playlists->builtinCount != SUSAMUNE_STAGE_PLAYLIST_BUILTIN_COUNT ||
	    playlists->regionCount != SUSAMUNE_STAGE_PLAYLIST_REGION_COUNT ||
	    playlists->actionBytes != SUSAMUNE_STAGE_PLAYLIST_ACTION_BYTES ||
	    playlists->actionSchema != SUSAMUNE_STAGE_PLAYLIST_ACTION_SCHEMA ||
	    !StagePlaylistBytesZero(playlists->reserved,
	                            sizeof(playlists->reserved)) ||
	    !StagePlaylistPayloadValid(
		    playlists->counts, playlists->entries, playlists->actions,
		    playlists->revisions, playlists->contentHashes,
		    playlists->bestQf) ||
	    !StagePlaylistIdentityChangesValid(
		    playlists->revisions, playlists->contentHashes,
		    playlists->bestQf))
		return FR_INVALID_PARAMETER;

	memset(&file, 0, sizeof(file));
	file.magic = SUSAMUNE_STAGE_PLAYLIST_FILE_MAGIC;
	file.version = SUSAMUNE_STAGE_PLAYLIST_VERSION;
	file.slotCount = SUSAMUNE_STAGE_PLAYLIST_COUNT;
	file.capacity = SUSAMUNE_STAGE_PLAYLIST_CAPACITY;
	file.generation = StagePlaylistGeneration + 1;
	file.builtinCount = SUSAMUNE_STAGE_PLAYLIST_BUILTIN_COUNT;
	file.regionCount = SUSAMUNE_STAGE_PLAYLIST_REGION_COUNT;
	file.actionBytes = SUSAMUNE_STAGE_PLAYLIST_ACTION_BYTES;
	file.actionSchema = SUSAMUNE_STAGE_PLAYLIST_ACTION_SCHEMA;
	memcpy(file.counts, playlists->counts,
	       sizeof(file) - __builtin_offsetof(
	           struct SusamuneStagePlaylistsFile, counts));
	file.checksum = StagePlaylistChecksum(&file);
	extra->labels.checksum = StagePlaylistLabelChecksum(&extra->labels);
	if (!StagePlaylistLabelsValid(&extra->labels) ||
	    extra->operation > SUSAMUNE_PLAYLIST_EXTRA_BEST ||
	    (extra->operation == SUSAMUNE_PLAYLIST_EXTRA_BEST &&
	     (extra->index >= SUSAMUNE_PLAYLIST_SPLIT_RECORDS ||
	      !SusamunePlaylistSplitsValid(&extra->splits, extra->key, extra->count))))
		return FR_INVALID_PARAMETER;

	ret = OpenStagePlaylistFile(&f, 3, target,
	                  FA_WRITE | FA_CREATE_ALWAYS);
	if (ret != FR_OK)
		return ret;
	ret = f_write(&f, &file, sizeof(file), &wrote);
	if (ret == FR_OK) ret = wrote == sizeof(file) ? WriteStagePlaylistTail(&f, extra) : FR_DISK_ERR;
	syncRet = f_sync(&f);
	if (ret == FR_OK && syncRet != FR_OK)
		ret = syncRet;
	closeRet = f_close(&f);
	if (ret == FR_OK && closeRet != FR_OK)
		ret = closeRet;

	if (ret == FR_OK)
	{
		StagePlaylistActiveV3 = true;
		StagePlaylistGeneration = file.generation;
		StagePlaylistActiveFile = (s32)target;
		StagePlaylistRememberIdentities(file.revisions,
		                                file.contentHashes,
		                                file.bestQf);
	}
	return ret;
}

// ---------------------------------------------------------------------
// Per-level Stage Loader target binary files
// ---------------------------------------------------------------------

static bool StageTargetValueValid(s32 value)
{
	return value >= SUSAMUNE_STAGE_TARGET_UNSET &&
	       value <= SUSAMUNE_ILING_PB_MAX_QF;
}

static u32 StageTargetChecksum(const struct SusamuneStageTargetsFile *file)
{
	u32 hash = 2166136261u;
	u32 slot;

	hash = PbHashWord(hash, ((u32)file->version << 16) | file->slotCount);
	hash = PbHashWord(hash, file->gameId);
	hash = PbHashWord(hash, file->generation);
	for (slot = 0; slot < SUSAMUNE_STAGE_TARGET_SLOT_COUNT; slot++)
		hash = PbHashWord(hash, (u32)file->targets[slot]);
	return hash;
}

static u32 StageTargetChecksumV1(
	const struct SusamuneStageTargetsFileV1 *file)
{
	u32 hash = 2166136261u;
	u32 slot;

	hash = PbHashWord(hash, ((u32)file->version << 16) | file->slotCount);
	hash = PbHashWord(hash, file->gameId);
	hash = PbHashWord(hash, file->generation);
	for (slot = 0; slot < SUSAMUNE_STAGE_TARGET_SLOT_COUNT_V1; slot++)
		hash = PbHashWord(hash, (u32)file->targets[slot]);
	return hash;
}

static enum PbReadResult ReadStageTargetFile(
	const char *path, struct SusamuneStageTargetsFile *file, bool *migrated)
{
	FIL f;
	UINT read = 0;
	u32 size;
	u32 slot;
	u32 prefixSize = sizeof(file->magic) + sizeof(file->version);
	int ret;
	int closeRet;
	*migrated = false;

	ret = f_open_char(&f, path, FA_READ | FA_OPEN_EXISTING);
	if (ret == FR_NO_FILE || ret == FR_NO_PATH)
		return PB_READ_INVALID;
	if (ret != FR_OK)
		return PB_READ_UNSAFE;
	size = (u32)f_size(&f);
	if (size != sizeof(*file) &&
	    size != sizeof(struct SusamuneStageTargetsFileV1))
	{
		memset(file, 0, sizeof(*file));
		if (size >= prefixSize)
			ret = f_read(&f, file, prefixSize, &read);
		closeRet = f_close(&f);
		if (ret != FR_OK || closeRet != FR_OK ||
		    (size >= prefixSize && read != prefixSize))
			return PB_READ_UNSAFE;
		if (size >= prefixSize &&
		    file->magic == SUSAMUNE_STAGE_TARGET_FILE_MAGIC &&
		    file->version != SUSAMUNE_STAGE_TARGET_VERSION &&
		    file->version != SUSAMUNE_STAGE_TARGET_VERSION_V1)
			return PB_READ_UNSAFE;
		return PB_READ_INVALID;
	}
	memset(file, 0, sizeof(*file));
	ret = f_read(&f, file, size, &read);
	closeRet = f_close(&f);
	if (ret != FR_OK || read != size || closeRet != FR_OK)
		return PB_READ_UNSAFE;
	if (size == sizeof(struct SusamuneStageTargetsFileV1))
	{
		struct SusamuneStageTargetsFileV1 *v1 =
			(struct SusamuneStageTargetsFileV1 *)file;
		if (v1->magic == SUSAMUNE_STAGE_TARGET_FILE_MAGIC &&
		    v1->version != SUSAMUNE_STAGE_TARGET_VERSION_V1)
			return PB_READ_UNSAFE;
		if (v1->magic != SUSAMUNE_STAGE_TARGET_FILE_MAGIC ||
		    v1->slotCount != SUSAMUNE_STAGE_TARGET_SLOT_COUNT_V1 ||
		    v1->gameId != GAME_ID ||
		    !StagePlaylistBytesZero(v1->reserved, sizeof(v1->reserved)) ||
		    v1->checksum != StageTargetChecksumV1(v1))
			return PB_READ_INVALID;
		for (slot = 0; slot < SUSAMUNE_STAGE_TARGET_SLOT_COUNT_V1; slot++)
			if (!StageTargetValueValid(v1->targets[slot]))
				return PB_READ_INVALID;
		file->version = SUSAMUNE_STAGE_TARGET_VERSION;
		file->slotCount = SUSAMUNE_STAGE_TARGET_SLOT_COUNT;
		for (slot = SUSAMUNE_STAGE_TARGET_SLOT_COUNT_V1;
		     slot < SUSAMUNE_STAGE_TARGET_SLOT_COUNT; slot++)
			file->targets[slot] = SUSAMUNE_STAGE_TARGET_UNSET;
		*migrated = true;
		return PB_READ_VALID;
	}
	if (file->magic == SUSAMUNE_STAGE_TARGET_FILE_MAGIC &&
	    file->version != SUSAMUNE_STAGE_TARGET_VERSION)
		return PB_READ_UNSAFE;
	if (file->magic != SUSAMUNE_STAGE_TARGET_FILE_MAGIC ||
	    file->slotCount != SUSAMUNE_STAGE_TARGET_SLOT_COUNT ||
	    file->gameId != GAME_ID ||
	    !StagePlaylistBytesZero(file->reserved, sizeof(file->reserved)) ||
	    file->checksum != StageTargetChecksum(file))
		return PB_READ_INVALID;
	for (slot = 0; slot < SUSAMUNE_STAGE_TARGET_SLOT_COUNT; slot++)
		if (!StageTargetValueValid(file->targets[slot]))
			return PB_READ_INVALID;
	return PB_READ_VALID;
}

static void InitStageTargetDefaults(struct SusamuneStageTargetsCfg *targets)
{
	u32 slot;

	memset(targets, 0, sizeof(*targets));
	targets->magic = SUSAMUNE_STAGE_TARGET_MAGIC;
	targets->version = SUSAMUNE_STAGE_TARGET_VERSION;
	targets->slotCount = SUSAMUNE_STAGE_TARGET_SLOT_COUNT;
	for (slot = 0; slot < SUSAMUNE_STAGE_TARGET_SLOT_COUNT; slot++)
		targets->targets[slot] = SUSAMUNE_STAGE_TARGET_UNSET;
}

static void InitStageTargetFiles(struct SusamuneStageTargetsCfg *targets,
	                             const char *region)
{
	struct SusamuneStageTargetsFile file;
	u32 fileIndex;
	bool safe = true;
	bool selectedMigrated = false;

	InitStageTargetDefaults(targets);
	_sprintf(StageTargetPaths[0], "%s/moonshine_stage_targets_%s_a.bin",
	         SusamuneCfgStoragePrefix(), region);
	_sprintf(StageTargetPaths[1], "%s/moonshine_stage_targets_%s_b.bin",
	         SusamuneCfgStoragePrefix(), region);
	StageTargetGeneration = 0;
	StageTargetActiveFile = -1;
	for (fileIndex = 0; fileIndex < SUSAMUNE_PB_FILE_COUNT; fileIndex++)
	{
		bool migrated;
		enum PbReadResult readResult =
			ReadStageTargetFile(StageTargetPaths[fileIndex], &file, &migrated);
		if (readResult == PB_READ_UNSAFE)
		{
			safe = false;
			continue;
		}
		if (readResult != PB_READ_VALID)
			continue;
		if (StageTargetActiveFile >= 0 &&
		    !PbGenerationIsNewer(file.generation, StageTargetGeneration))
			continue;

		memcpy(targets->targets, file.targets, sizeof(targets->targets));
		StageTargetGeneration = file.generation;
		StageTargetActiveFile = (s32)fileIndex;
		selectedMigrated = migrated;
	}

	if (selectedMigrated)
		targets->saveSeq = 1;
	StageTargetAckSeq = 0;
	StageTargetReady = safe;
	if (safe)
		targets->flags |= SUSAMUNE_STAGE_TARGET_FLAG_WRITABLE;
	else
		dbgprintf("Susamune: stage-target persistence disabled to preserve unreadable files\r\n");
}

static int WriteStageTargetFile(const struct SusamuneStageTargetsCfg *targets)
{
	struct SusamuneStageTargetsFile file;
	FIL f;
	UINT wrote = 0;
	u32 slot;
	u32 target = StageTargetActiveFile == 0 ? 1u : 0u;
	int ret;
	int syncRet;
	int closeRet;

	if (targets->magic != SUSAMUNE_STAGE_TARGET_MAGIC ||
	    targets->version != SUSAMUNE_STAGE_TARGET_VERSION ||
	    targets->slotCount != SUSAMUNE_STAGE_TARGET_SLOT_COUNT)
		return FR_INVALID_PARAMETER;
	for (slot = 0; slot < SUSAMUNE_STAGE_TARGET_SLOT_COUNT; slot++)
		if (!StageTargetValueValid(targets->targets[slot]))
			return FR_INVALID_PARAMETER;

	memset(&file, 0, sizeof(file));
	file.magic = SUSAMUNE_STAGE_TARGET_FILE_MAGIC;
	file.version = SUSAMUNE_STAGE_TARGET_VERSION;
	file.slotCount = SUSAMUNE_STAGE_TARGET_SLOT_COUNT;
	file.gameId = GAME_ID;
	file.generation = StageTargetGeneration + 1;
	memcpy(file.targets, targets->targets, sizeof(file.targets));
	file.checksum = StageTargetChecksum(&file);

	ret = f_open_char(&f, StageTargetPaths[target],
	                  FA_WRITE | FA_CREATE_ALWAYS);
	if (ret != FR_OK)
		return ret;
	ret = f_write(&f, &file, sizeof(file), &wrote);
	if (ret == FR_OK && wrote != sizeof(file))
		ret = FR_DISK_ERR;
	syncRet = f_sync(&f);
	if (ret == FR_OK && syncRet != FR_OK)
		ret = syncRet;
	closeRet = f_close(&f);
	if (ret == FR_OK && closeRet != FR_OK)
		ret = closeRet;
	if (ret == FR_OK)
	{
		StageTargetGeneration = file.generation;
		StageTargetActiveFile = (s32)target;
	}
	return ret;
}

// ---------------------------------------------------------------------
// Regional IL split/statistics binary files
// ---------------------------------------------------------------------

static const u16 SplitV8RouteFirst[SUSAMUNE_SPLIT_STATS_V8_ROUTE_COUNT] =
{
	0, 4, 7, 12, 16, 21, 24, 28, 32, 36,
	38, 39, 43, 45, 51, 55, 57, 62, 67, 72,
	75, 77, 82, 84, 88, 90, 93, 96, 102, 106,
	108, 110, 111, 114, 116, 120, 123, 127, 129, 131,
	134, 139, 142, 145, 151, 154, 160, 163, 166, 171,
	175, 178, 183, 187, 189, 194, 197, 199, 203, 208,
	212, 214, 215, 216, 217, 218, 219, 220, 221, 222,
	223, 224, 225, 226, 227, 228, 229, 230, 231, 232,
	233, 234, 235, 236, 237, 238, 239, 240, 241, 242,
	243, 244, 245, 246, 247, 248, 249, 250, 251, 252,
	253, 254, 255, 256, 257, 258, 259, 260, 261, 262,
	263, 264, 265, 266, 267, 268, 269, 270, 271, 272,
	273, 274, 275, 276, 277, 278, 279, 280, 281, 282,
	283, 284
};

static const u8 SplitV8RouteCount[SUSAMUNE_SPLIT_STATS_V8_ROUTE_COUNT] =
{
	4, 3, 5, 4, 5, 3, 4, 4, 4, 2,
	1, 4, 2, 6, 4, 2, 5, 5, 5, 3,
	2, 5, 2, 4, 2, 3, 3, 6, 4, 2,
	2, 1, 3, 2, 4, 3, 4, 2, 2, 3,
	5, 3, 3, 6, 3, 6, 3, 3, 5, 4,
	3, 5, 4, 2, 5, 3, 2, 4, 5, 4,
	2,
	1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
	1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
	1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
	1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
	1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
	1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
	1,
	1, 1, 1, 1, 1, 1, 1, 1, 1, 1
};

static const u16 SplitV6RouteFirst[SUSAMUNE_SPLIT_STATS_V6_ROUTE_COUNT] =
{
	0, 4, 7, 12, 16, 21, 24, 28, 32, 36,
	38, 39, 43, 45, 50, 54, 56, 61, 66, 71,
	74, 76, 81, 83, 87, 89, 92, 95, 101, 105,
	107, 109, 110, 113, 115, 119, 122, 126, 128, 130,
	133, 138, 141, 144, 150, 153, 159, 162, 165, 170,
	174, 177, 182, 186, 188, 193, 196, 198, 202, 207,
	211, 213, 214, 215, 216, 217, 218, 219, 220, 221,
	222, 223, 224, 225, 226, 227, 228, 229, 230, 231,
	232, 233, 234, 235, 236, 237, 238, 239, 240, 241,
	242, 243, 244, 245, 246, 247, 248, 249, 250, 251,
	252, 253, 254, 255, 256, 257, 258, 259, 260, 261,
	262, 263, 264, 265, 266, 267, 268, 269, 270, 271,
	272, 273
};

static const u8 SplitV6RouteCount[SUSAMUNE_SPLIT_STATS_V6_ROUTE_COUNT] =
{
	4, 3, 5, 4, 5, 3, 4, 4, 4, 2,
	1, 4, 2, 5, 4, 2, 5, 5, 5, 3,
	2, 5, 2, 4, 2, 3, 3, 6, 4, 2,
	2, 1, 3, 2, 4, 3, 4, 2, 2, 3,
	5, 3, 3, 6, 3, 6, 3, 3, 5, 4,
	3, 5, 4, 2, 5, 3, 2, 4, 5, 4,
	2,
	1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
	1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
	1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
	1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
	1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
	1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
	1
};

static const u16 SplitV5RouteFirst[SUSAMUNE_SPLIT_STATS_V5_ROUTE_COUNT] =
{
	0, 4, 7, 12, 16, 21, 24, 28, 32, 36,
	38, 41, 45, 47, 52, 56, 58, 63, 68, 73,
	76, 78, 83, 85, 89, 91, 94, 97, 103, 107,
	109, 111, 114, 117, 119, 123, 126, 130, 132, 134,
	137, 142, 145, 148, 154, 157, 163, 166, 169, 174,
	178, 181, 186, 190, 192, 197, 200, 202, 206, 211,
	215
};

static const u8 SplitV5RouteCount[SUSAMUNE_SPLIT_STATS_V5_ROUTE_COUNT] =
{
	4, 3, 5, 4, 5, 3, 4, 4, 4, 2,
	3, 4, 2, 5, 4, 2, 5, 5, 5, 3,
	2, 5, 2, 4, 2, 3, 3, 6, 4, 2,
	2, 3, 3, 2, 4, 3, 4, 2, 2, 3,
	5, 3, 3, 6, 3, 6, 3, 3, 5, 4,
	3, 5, 4, 2, 5, 3, 2, 4, 5, 4,
	2
};

static const u16 SplitV4RouteFirst[SUSAMUNE_SPLIT_STATS_V4_ROUTE_COUNT] =
{
	0, 4, 7, 12, 16, 21, 24, 28, 32, 36,
	38, 41, 45, 47, 53, 57, 59, 64, 69, 74,
	77, 79, 84, 86, 90, 92, 95, 98, 104, 108,
	110, 112, 115, 118, 120, 124, 127, 131, 133, 135,
	138, 144, 148, 151, 157, 160, 166, 169, 172, 177,
	181, 184, 189, 193, 195, 200, 203, 205, 209, 214,
	218
};

static const u8 SplitV4RouteCount[SUSAMUNE_SPLIT_STATS_V4_ROUTE_COUNT] =
{
	4, 3, 5, 4, 5, 3, 4, 4, 4, 2,
	3, 4, 2, 6, 4, 2, 5, 5, 5, 3,
	2, 5, 2, 4, 2, 3, 3, 6, 4, 2,
	2, 3, 3, 2, 4, 3, 4, 2, 2, 3,
	6, 4, 3, 6, 3, 6, 3, 3, 5, 4,
	3, 5, 4, 2, 5, 3, 2, 4, 5, 4,
	2
};

static const u16 SplitV3RouteFirst[SUSAMUNE_SPLIT_STATS_V3_ROUTE_COUNT] =
{
	0, 4, 7, 12, 16, 21, 24, 28, 32, 36,
	38, 41, 45, 47, 53, 57, 59, 64, 69, 74,
	77, 79, 84, 86, 90, 92, 95, 98, 104, 108,
	110, 112, 115, 118, 120, 125, 128, 131, 133, 135,
	138, 144, 148, 151, 157, 160, 166, 168, 171, 176,
	180, 183, 188, 192, 194, 199, 202, 204, 207
};

static const u8 SplitV3RouteCount[SUSAMUNE_SPLIT_STATS_V3_ROUTE_COUNT] =
{
	4, 3, 5, 4, 5, 3, 4, 4, 4, 2,
	3, 4, 2, 6, 4, 2, 5, 5, 5, 3,
	2, 5, 2, 4, 2, 3, 3, 6, 4, 2,
	2, 3, 3, 2, 5, 3, 3, 2, 2, 3,
	6, 4, 3, 6, 3, 6, 2, 3, 5, 4,
	3, 5, 4, 2, 5, 3, 2, 3, 5
};

static const u8 SplitV2RouteFirst[SUSAMUNE_SPLIT_STATS_V2_ROUTE_COUNT] =
{
	0, 4, 7, 12, 16, 21, 24, 28, 32, 36
};

static const u8 SplitV2RouteCount[SUSAMUNE_SPLIT_STATS_V2_ROUTE_COUNT] =
{
	4, 3, 5, 4, 5, 3, 4, 4, 4, 2
};

static const u8 SplitV1RouteFirst[SUSAMUNE_SPLIT_STATS_V1_ROUTE_COUNT] =
{
	0, 3, 5
};

static const u8 SplitV1RouteCount[SUSAMUNE_SPLIT_STATS_V1_ROUTE_COUNT] =
{
	3, 2, 4
};

static bool SplitStatsBytesZero(const u8 *bytes, u32 size)
{
	u32 i;
	for (i = 0; i < size; i++)
		if (bytes[i] != 0)
			return false;
	return true;
}

static bool SplitStatsQfValid(u32 value)
{
	return value == SUSAMUNE_SPLIT_STATS_QF_UNSET ||
	       value <= (u32)SUSAMUNE_ILING_PB_MAX_QF;
}

static bool SplitStatsV7SchemaSupported(u32 schemaHash)
{
	return schemaHash == SUSAMUNE_SPLIT_STATS_V7_SCHEMA_HASH ||
	       schemaHash == SUSAMUNE_SPLIT_STATS_PREVIOUS_SCHEMA_HASH ||
	       schemaHash == SUSAMUNE_SPLIT_STATS_LEGACY_BIANCO_SCHEMA_HASH;
}

static bool SplitStatsV8SchemaSupported(u32 schemaHash)
{
	return schemaHash == SUSAMUNE_SPLIT_STATS_V8_SCHEMA_HASH ||
	       schemaHash == SUSAMUNE_SPLIT_STATS_V8_PREVIOUS_SCHEMA_HASH;
}

static bool SplitStatsV8PayloadValid(
	const struct SusamuneSplitStatsPayloadV8 *payload)
{
	u32 region;
	u32 profile;
	u32 route;
	u32 segment;

	for (region = 0; region < SUSAMUNE_SPLIT_STATS_REGION_COUNT; region++)
	{
		for (route = 0; route < SUSAMUNE_SPLIT_STATS_V8_ROUTE_COUNT; route++)
		{
			if (payload->routeStats[region][route].finishes >
			    payload->routeStats[region][route].attempts)
				return false;
		}
		for (segment = 0; segment < SUSAMUNE_SPLIT_STATS_V8_SEGMENT_COUNT;
		     segment++)
			if (!SplitStatsQfValid(payload->bestQf[region][segment]))
				return false;

		for (profile = 0; profile < SUSAMUNE_SPLIT_STATS_PROFILE_COUNT;
		     profile++)
		{
			for (route = 0; route < SUSAMUNE_SPLIT_STATS_V8_ROUTE_COUNT;
			     route++)
			{
				const u32 identity =
					payload->pbIdentityQf[region][profile][route];
				const u32 first = SplitV8RouteFirst[route];
				const u32 end = first + SplitV8RouteCount[route];
				if (!SplitStatsQfValid(identity))
					return false;
				for (segment = first; segment < end; segment++)
				{
					const u32 value =
						payload->pbQf[region][profile][segment];
					if (!SplitStatsQfValid(value))
						return false;
				}
			}
		}
	}
	return true;
}

static u32 SplitStatsV8Checksum(const struct SusamuneSplitStatsFileV8 *file)
{
	const struct SusamuneSplitStatsPayloadV8 *payload = &file->payload;
	u32 hash = 2166136261u;
	u32 region;
	u32 profile;
	u32 route;
	u32 segment;

	hash = PbHashWord(hash, ((u32)file->version << 16) |
	                         ((u32)file->routeCount << 8) |
	                         file->regionCount);
	hash = PbHashWord(hash, ((u32)file->segmentCount << 16) |
	                         ((u32)file->profileCount << 8) |
	                         file->headerReserved);
	hash = PbHashWord(hash, file->payloadBytes);
	hash = PbHashWord(hash, file->schemaHash);
	hash = PbHashWord(hash, file->generation);
	for (region = 0; region < SUSAMUNE_SPLIT_STATS_REGION_COUNT; region++)
	{
		for (route = 0; route < SUSAMUNE_SPLIT_STATS_V8_ROUTE_COUNT; route++)
		{
			const struct SusamuneSplitRouteStats *stats =
				&payload->routeStats[region][route];
			hash = PbHashWord(hash, stats->attempts);
			hash = PbHashWord(hash, stats->finishes);
			hash = PbHashWord(hash, stats->golds);
		}
		for (route = 0; route < SUSAMUNE_SPLIT_STATS_V8_ROUTE_COUNT; route++)
			hash = PbHashWord(hash, payload->playedQf[region][route]);
		for (segment = 0; segment < SUSAMUNE_SPLIT_STATS_V8_SEGMENT_COUNT;
		     segment++)
			hash = PbHashWord(hash, payload->bestQf[region][segment]);
		for (profile = 0; profile < SUSAMUNE_SPLIT_STATS_PROFILE_COUNT;
		     profile++)
		{
			for (route = 0; route < SUSAMUNE_SPLIT_STATS_V8_ROUTE_COUNT;
			     route++)
				hash = PbHashWord(
					hash,
					payload->pbIdentityQf[region][profile][route]);
			for (segment = 0; segment < SUSAMUNE_SPLIT_STATS_V8_SEGMENT_COUNT;
			     segment++)
				hash = PbHashWord(
					hash, payload->pbQf[region][profile][segment]);
		}
	}
	return hash;
}

/* Preserve future-format detection even when the legacy file length differs. */
static __attribute__((noinline)) enum PbReadResult ReadLegacySplitStatsBytes(
	const char *path, void *file, u32 fileBytes, u32 prefixBytes, bool *hasPrefix)
{
	FIL f;
	UINT read = 0;
	u32 size;
	int ret;
	int closeRet;

	*hasPrefix = false;
	ret = f_open_char(&f, path, FA_READ | FA_OPEN_EXISTING);
	if (ret == FR_NO_FILE || ret == FR_NO_PATH)
		return PB_READ_INVALID;
	if (ret != FR_OK)
		return PB_READ_UNSAFE;
	size = (u32)f_size(&f);
	if (size != fileBytes)
	{
		memset(file, 0, fileBytes);
		if (size >= prefixBytes)
			ret = f_read(&f, file, prefixBytes, &read);
		closeRet = f_close(&f);
		if (ret != FR_OK || closeRet != FR_OK ||
		    (size >= prefixBytes && read != prefixBytes))
			return PB_READ_UNSAFE;
		*hasPrefix = size >= prefixBytes;
		return PB_READ_INVALID;
	}
	ret = f_read(&f, file, fileBytes, &read);
	closeRet = f_close(&f);
	if (ret != FR_OK || read != fileBytes || closeRet != FR_OK)
		return PB_READ_UNSAFE;
	return PB_READ_VALID;
}

static enum PbReadResult ReadSplitStatsV8File(
	const char *path, struct SusamuneSplitStatsFileV8 *file)
{
	const u32 prefixSize = __builtin_offsetof(
		struct SusamuneSplitStatsFileV8, generation);
	bool hasPrefix;
	const enum PbReadResult readResult =
		ReadLegacySplitStatsBytes(path, file, sizeof(*file), prefixSize, &hasPrefix);
	if (readResult != PB_READ_VALID)
	{
		if (hasPrefix &&
		    file->magic == SUSAMUNE_SPLIT_STATS_FILE_MAGIC &&
		    (file->version != SUSAMUNE_SPLIT_STATS_VERSION_V8 ||
		     !SplitStatsV8SchemaSupported(file->schemaHash)))
			return PB_READ_UNSAFE;
		return readResult;
	}
	if (file->magic == SUSAMUNE_SPLIT_STATS_FILE_MAGIC &&
	    file->version != SUSAMUNE_SPLIT_STATS_VERSION_V8)
		return PB_READ_UNSAFE;
	if (file->magic == SUSAMUNE_SPLIT_STATS_FILE_MAGIC &&
	    file->version == SUSAMUNE_SPLIT_STATS_VERSION_V8 &&
	    !SplitStatsV8SchemaSupported(file->schemaHash))
		return PB_READ_UNSAFE;
	if (file->magic != SUSAMUNE_SPLIT_STATS_FILE_MAGIC ||
	    file->routeCount != SUSAMUNE_SPLIT_STATS_V8_ROUTE_COUNT ||
	    file->segmentCount != SUSAMUNE_SPLIT_STATS_V8_SEGMENT_COUNT ||
	    file->regionCount != SUSAMUNE_SPLIT_STATS_REGION_COUNT ||
	    file->profileCount != SUSAMUNE_SPLIT_STATS_PROFILE_COUNT ||
	    file->headerReserved != 0 ||
	    file->payloadBytes != sizeof(file->payload) ||
	    !SplitStatsV8SchemaSupported(file->schemaHash) ||
	    !SplitStatsBytesZero(file->reserved0, sizeof(file->reserved0)) ||
	    !SplitStatsBytesZero(file->reserved1, sizeof(file->reserved1)) ||
	    !SplitStatsBytesZero(file->tailPad, sizeof(file->tailPad)) ||
	    file->checksum != SplitStatsV8Checksum(file) ||
	    !SplitStatsV8PayloadValid(&file->payload))
		return PB_READ_INVALID;
	return PB_READ_VALID;
}

static bool SplitStatsV7PayloadValid(
	const struct SusamuneSplitStatsPayloadV7 *payload)
{
	u32 region;
	u32 profile;
	u32 route;
	u32 segment;

	for (region = 0; region < SUSAMUNE_SPLIT_STATS_REGION_COUNT; region++)
	{
		for (route = 0; route < SUSAMUNE_SPLIT_STATS_V7_ROUTE_COUNT; route++)
			if (payload->routeStats[region][route].finishes >
			    payload->routeStats[region][route].attempts)
				return false;
		for (segment = 0; segment < SUSAMUNE_SPLIT_STATS_V7_SEGMENT_COUNT;
		     segment++)
			if (!SplitStatsQfValid(payload->bestQf[region][segment]))
				return false;
		for (profile = 0; profile < SUSAMUNE_SPLIT_STATS_PROFILE_COUNT;
		     profile++)
		{
			for (route = 0; route < SUSAMUNE_SPLIT_STATS_V7_ROUTE_COUNT;
			     route++)
				if (!SplitStatsQfValid(
				        payload->pbIdentityQf[region][profile][route]))
					return false;
			for (segment = 0;
			     segment < SUSAMUNE_SPLIT_STATS_V7_SEGMENT_COUNT; segment++)
				if (!SplitStatsQfValid(
				        payload->pbQf[region][profile][segment]))
					return false;
		}
	}
	return true;
}

static u32 SplitStatsV7Checksum(
	const struct SusamuneSplitStatsFileV7 *file)
{
	const struct SusamuneSplitStatsPayloadV7 *payload = &file->payload;
	u32 hash = 2166136261u;
	u32 region;
	u32 profile;
	u32 route;
	u32 segment;

	hash = PbHashWord(hash, ((u32)file->version << 16) |
	                         ((u32)file->routeCount << 8) |
	                         file->regionCount);
	hash = PbHashWord(hash, ((u32)file->segmentCount << 16) |
	                         ((u32)file->profileCount << 8) |
	                         file->headerReserved);
	hash = PbHashWord(hash, file->payloadBytes);
	hash = PbHashWord(hash, file->schemaHash);
	hash = PbHashWord(hash, file->generation);
	for (region = 0; region < SUSAMUNE_SPLIT_STATS_REGION_COUNT; region++)
	{
		for (route = 0; route < SUSAMUNE_SPLIT_STATS_V7_ROUTE_COUNT; route++)
		{
			const struct SusamuneSplitRouteStats *stats =
				&payload->routeStats[region][route];
			hash = PbHashWord(hash, stats->attempts);
			hash = PbHashWord(hash, stats->finishes);
			hash = PbHashWord(hash, stats->golds);
		}
		for (route = 0; route < SUSAMUNE_SPLIT_STATS_V7_ROUTE_COUNT; route++)
			hash = PbHashWord(hash, payload->playedQf[region][route]);
		for (segment = 0; segment < SUSAMUNE_SPLIT_STATS_V7_SEGMENT_COUNT;
		     segment++)
			hash = PbHashWord(hash, payload->bestQf[region][segment]);
		for (profile = 0; profile < SUSAMUNE_SPLIT_STATS_PROFILE_COUNT;
		     profile++)
		{
			for (route = 0; route < SUSAMUNE_SPLIT_STATS_V7_ROUTE_COUNT;
			     route++)
				hash = PbHashWord(
					hash,
					payload->pbIdentityQf[region][profile][route]);
			for (segment = 0;
			     segment < SUSAMUNE_SPLIT_STATS_V7_SEGMENT_COUNT; segment++)
				hash = PbHashWord(
					hash, payload->pbQf[region][profile][segment]);
		}
	}
	return hash;
}

static enum PbReadResult ReadSplitStatsV7File(
	const char *path, struct SusamuneSplitStatsFileV7 *file)
{
	const u32 prefixSize = __builtin_offsetof(
		struct SusamuneSplitStatsFileV7, generation);
	bool hasPrefix;
	const enum PbReadResult readResult =
		ReadLegacySplitStatsBytes(path, file, sizeof(*file), prefixSize, &hasPrefix);
	if (readResult != PB_READ_VALID)
	{
		if (hasPrefix &&
		    file->magic == SUSAMUNE_SPLIT_STATS_FILE_MAGIC &&
		    (file->version != SUSAMUNE_SPLIT_STATS_VERSION_V7 ||
		     !SplitStatsV7SchemaSupported(file->schemaHash)))
			return PB_READ_UNSAFE;
		return readResult;
	}
	if (file->magic == SUSAMUNE_SPLIT_STATS_FILE_MAGIC &&
	    file->version != SUSAMUNE_SPLIT_STATS_VERSION_V7)
		return PB_READ_UNSAFE;
	if (file->magic == SUSAMUNE_SPLIT_STATS_FILE_MAGIC &&
	    file->version == SUSAMUNE_SPLIT_STATS_VERSION_V7 &&
	    !SplitStatsV7SchemaSupported(file->schemaHash))
		return PB_READ_UNSAFE;
	if (file->magic != SUSAMUNE_SPLIT_STATS_FILE_MAGIC ||
	    file->routeCount != SUSAMUNE_SPLIT_STATS_V7_ROUTE_COUNT ||
	    file->segmentCount != SUSAMUNE_SPLIT_STATS_V7_SEGMENT_COUNT ||
	    file->regionCount != SUSAMUNE_SPLIT_STATS_REGION_COUNT ||
	    file->profileCount != SUSAMUNE_SPLIT_STATS_PROFILE_COUNT ||
	    file->headerReserved != 0 ||
	    file->payloadBytes != sizeof(file->payload) ||
	    !SplitStatsV7SchemaSupported(file->schemaHash) ||
	    !SplitStatsBytesZero(file->reserved0, sizeof(file->reserved0)) ||
	    !SplitStatsBytesZero(file->reserved1, sizeof(file->reserved1)) ||
	    !SplitStatsBytesZero(file->tailPad, sizeof(file->tailPad)) ||
	    file->checksum != SplitStatsV7Checksum(file) ||
	    !SplitStatsV7PayloadValid(&file->payload))
		return PB_READ_INVALID;
	return PB_READ_VALID;
}

static void MigrateSplitStatsV7(
	struct SusamuneSplitStatsPayloadV8 *dst,
	const struct SusamuneSplitStatsPayloadV7 *src)
{
	u32 region;
	u32 profile;

	for (region = 0; region < SUSAMUNE_SPLIT_STATS_REGION_COUNT; region++)
	{
		memcpy(dst->routeStats[region], src->routeStats[region],
		       sizeof(src->routeStats[region]));
		memcpy(dst->playedQf[region], src->playedQf[region],
		       sizeof(src->playedQf[region]));
		memcpy(dst->bestQf[region], src->bestQf[region],
		       sizeof(src->bestQf[region]));
		for (profile = 0; profile < SUSAMUNE_SPLIT_STATS_PROFILE_COUNT;
		     profile++)
		{
			memcpy(dst->pbIdentityQf[region][profile],
			       src->pbIdentityQf[region][profile],
			       sizeof(src->pbIdentityQf[region][profile]));
			memcpy(dst->pbQf[region][profile],
			       src->pbQf[region][profile],
			       sizeof(src->pbQf[region][profile]));
		}
	}
}

static bool SplitStatsV6PayloadValid(
	const struct SusamuneSplitStatsPayloadV6 *payload)
{
	u32 region;
	u32 profile;
	u32 route;
	u32 segment;

	for (region = 0; region < SUSAMUNE_SPLIT_STATS_REGION_COUNT; region++)
	{
		for (route = 0; route < SUSAMUNE_SPLIT_STATS_V6_ROUTE_COUNT; route++)
		{
			if (payload->routeStats[region][route].finishes >
			    payload->routeStats[region][route].attempts)
				return false;
		}
		for (segment = 0; segment < SUSAMUNE_SPLIT_STATS_V6_SEGMENT_COUNT;
		     segment++)
			if (!SplitStatsQfValid(payload->bestQf[region][segment]))
				return false;

		for (profile = 0; profile < SUSAMUNE_SPLIT_STATS_PROFILE_COUNT;
		     profile++)
		{
			for (route = 0; route < SUSAMUNE_SPLIT_STATS_V6_ROUTE_COUNT;
			     route++)
			{
				const u32 identity =
					payload->pbIdentityQf[region][profile][route];
				const u32 first = SplitV6RouteFirst[route];
				const u32 end = first + SplitV6RouteCount[route];
				if (!SplitStatsQfValid(identity))
					return false;
				for (segment = first; segment < end; segment++)
					if (!SplitStatsQfValid(
					        payload->pbQf[region][profile][segment]))
						return false;
			}
		}
	}
	return true;
}

static u32 SplitStatsV6Checksum(
	const struct SusamuneSplitStatsFileV6 *file)
{
	const struct SusamuneSplitStatsPayloadV6 *payload = &file->payload;
	u32 hash = 2166136261u;
	u32 region;
	u32 profile;
	u32 route;
	u32 segment;

	hash = PbHashWord(hash, ((u32)file->version << 16) |
	                         ((u32)file->routeCount << 8) |
	                         file->regionCount);
	hash = PbHashWord(hash, ((u32)file->segmentCount << 16) |
	                         ((u32)file->profileCount << 8) |
	                         file->headerReserved);
	hash = PbHashWord(hash, file->payloadBytes);
	hash = PbHashWord(hash, file->schemaHash);
	hash = PbHashWord(hash, file->generation);
	for (region = 0; region < SUSAMUNE_SPLIT_STATS_REGION_COUNT; region++)
	{
		for (route = 0; route < SUSAMUNE_SPLIT_STATS_V6_ROUTE_COUNT; route++)
		{
			const struct SusamuneSplitRouteStats *stats =
				&payload->routeStats[region][route];
			hash = PbHashWord(hash, stats->attempts);
			hash = PbHashWord(hash, stats->finishes);
			hash = PbHashWord(hash, stats->golds);
		}
		for (route = 0; route < SUSAMUNE_SPLIT_STATS_V6_ROUTE_COUNT; route++)
			hash = PbHashWord(hash, payload->playedQf[region][route]);
		for (segment = 0; segment < SUSAMUNE_SPLIT_STATS_V6_SEGMENT_COUNT;
		     segment++)
			hash = PbHashWord(hash, payload->bestQf[region][segment]);
		for (profile = 0; profile < SUSAMUNE_SPLIT_STATS_PROFILE_COUNT;
		     profile++)
		{
			for (route = 0; route < SUSAMUNE_SPLIT_STATS_V6_ROUTE_COUNT;
			     route++)
				hash = PbHashWord(
					hash,
					payload->pbIdentityQf[region][profile][route]);
			for (segment = 0;
			     segment < SUSAMUNE_SPLIT_STATS_V6_SEGMENT_COUNT; segment++)
				hash = PbHashWord(
					hash, payload->pbQf[region][profile][segment]);
		}
	}
	return hash;
}

static enum PbReadResult ReadSplitStatsV6File(
	const char *path, struct SusamuneSplitStatsFileV6 *file)
{
	const u32 prefixSize = __builtin_offsetof(
		struct SusamuneSplitStatsFileV6, generation);
	bool hasPrefix;
	const enum PbReadResult readResult =
		ReadLegacySplitStatsBytes(path, file, sizeof(*file), prefixSize, &hasPrefix);
	if (readResult != PB_READ_VALID)
	{
		if (hasPrefix &&
		    file->magic == SUSAMUNE_SPLIT_STATS_FILE_MAGIC &&
		    (file->version != SUSAMUNE_SPLIT_STATS_VERSION_V6 ||
		     file->schemaHash != SUSAMUNE_SPLIT_STATS_V6_SCHEMA_HASH))
			return PB_READ_UNSAFE;
		return readResult;
	}
	if (file->magic == SUSAMUNE_SPLIT_STATS_FILE_MAGIC &&
	    file->version != SUSAMUNE_SPLIT_STATS_VERSION_V6)
		return PB_READ_UNSAFE;
	if (file->magic == SUSAMUNE_SPLIT_STATS_FILE_MAGIC &&
	    file->version == SUSAMUNE_SPLIT_STATS_VERSION_V6 &&
	    file->schemaHash != SUSAMUNE_SPLIT_STATS_V6_SCHEMA_HASH)
		return PB_READ_UNSAFE;
	if (file->magic != SUSAMUNE_SPLIT_STATS_FILE_MAGIC ||
	    file->routeCount != SUSAMUNE_SPLIT_STATS_V6_ROUTE_COUNT ||
	    file->segmentCount != SUSAMUNE_SPLIT_STATS_V6_SEGMENT_COUNT ||
	    file->regionCount != SUSAMUNE_SPLIT_STATS_REGION_COUNT ||
	    file->profileCount != SUSAMUNE_SPLIT_STATS_PROFILE_COUNT ||
	    file->headerReserved != 0 ||
	    file->payloadBytes != sizeof(file->payload) ||
	    file->schemaHash != SUSAMUNE_SPLIT_STATS_V6_SCHEMA_HASH ||
	    !SplitStatsBytesZero(file->reserved0, sizeof(file->reserved0)) ||
	    !SplitStatsBytesZero(file->reserved1, sizeof(file->reserved1)) ||
	    !SplitStatsBytesZero(file->tailPad, sizeof(file->tailPad)) ||
	    file->checksum != SplitStatsV6Checksum(file) ||
	    !SplitStatsV6PayloadValid(&file->payload))
		return PB_READ_INVALID;
	return PB_READ_VALID;
}

static void MigrateSplitStatsV6(
	struct SusamuneSplitStatsPayloadV8 *dst,
	const struct SusamuneSplitStatsPayloadV6 *src)
{
	u32 region;
	u32 profile;
	u32 route;
	u32 local;

	for (region = 0; region < SUSAMUNE_SPLIT_STATS_REGION_COUNT; region++)
	{
		for (route = 0; route < SUSAMUNE_SPLIT_STATS_V6_ROUTE_COUNT; route++)
		{
			const bool b2 = route == 13;
			dst->routeStats[region][route] = src->routeStats[region][route];
			dst->playedQf[region][route] = src->playedQf[region][route];
			if (b2)
				dst->routeStats[region][route].golds = 0;
			for (local = 0; local < SplitV6RouteCount[route]; local++)
			{
				if (b2 && local == 0)
					continue;
				dst->bestQf[region][SplitV8RouteFirst[route] + local +
				                         (b2 ? 1u : 0u)] =
					src->bestQf[region]
					           [SplitV6RouteFirst[route] + local];
			}

			for (profile = 0;
			     profile < SUSAMUNE_SPLIT_STATS_PROFILE_COUNT; profile++)
			{
				dst->pbIdentityQf[region][profile][route] =
					src->pbIdentityQf[region][profile][route];
				for (local = 0;
				     local < SplitV6RouteCount[route]; local++)
				{
					if (b2 && local == 0)
						continue;
					dst->pbQf[region][profile]
					         [SplitV8RouteFirst[route] + local +
					          (b2 ? 1u : 0u)] =
						src->pbQf[region][profile]
							         [SplitV6RouteFirst[route] + local];
				}
			}
		}
	}
}

static bool SplitStatsV5PayloadValid(
	const struct SusamuneSplitStatsPayloadV5 *payload)
{
	u32 region;
	u32 profile;
	u32 route;
	u32 segment;

	for (region = 0; region < SUSAMUNE_SPLIT_STATS_REGION_COUNT; region++)
	{
		for (route = 0; route < SUSAMUNE_SPLIT_STATS_V5_ROUTE_COUNT;
		     route++)
			if (payload->routeStats[region][route].finishes >
			    payload->routeStats[region][route].attempts)
				return false;
		for (segment = 0; segment < SUSAMUNE_SPLIT_STATS_V5_SEGMENT_COUNT;
		     segment++)
			if (!SplitStatsQfValid(payload->bestQf[region][segment]))
				return false;
		for (profile = 0; profile < SUSAMUNE_SPLIT_STATS_PROFILE_COUNT;
		     profile++)
		{
			for (route = 0; route < SUSAMUNE_SPLIT_STATS_V5_ROUTE_COUNT;
			     route++)
			{
				const u32 identity =
					payload->pbIdentityQf[region][profile][route];
				const u32 first = SplitV5RouteFirst[route];
				const u32 end = first + SplitV5RouteCount[route];
				if (!SplitStatsQfValid(identity))
					return false;
				for (segment = first; segment < end; segment++)
					if (!SplitStatsQfValid(
					        payload->pbQf[region][profile][segment]))
						return false;
			}
		}
	}
	return true;
}

static u32 SplitStatsV5Checksum(
	const struct SusamuneSplitStatsFileV5 *file)
{
	const struct SusamuneSplitStatsPayloadV5 *payload = &file->payload;
	u32 hash = 2166136261u;
	u32 region;
	u32 profile;
	u32 route;
	u32 segment;

	hash = PbHashWord(hash, ((u32)file->version << 16) |
	                         ((u32)file->routeCount << 8) |
	                         file->regionCount);
	hash = PbHashWord(hash, ((u32)file->segmentCount << 16) |
	                         ((u32)file->profileCount << 8) |
	                         file->headerReserved);
	hash = PbHashWord(hash, file->payloadBytes);
	hash = PbHashWord(hash, file->schemaHash);
	hash = PbHashWord(hash, file->generation);
	for (region = 0; region < SUSAMUNE_SPLIT_STATS_REGION_COUNT; region++)
	{
		for (route = 0; route < SUSAMUNE_SPLIT_STATS_V5_ROUTE_COUNT;
		     route++)
		{
			const struct SusamuneSplitRouteStats *stats =
				&payload->routeStats[region][route];
			hash = PbHashWord(hash, stats->attempts);
			hash = PbHashWord(hash, stats->finishes);
			hash = PbHashWord(hash, stats->golds);
		}
		for (segment = 0; segment < SUSAMUNE_SPLIT_STATS_V5_SEGMENT_COUNT;
		     segment++)
			hash = PbHashWord(hash, payload->bestQf[region][segment]);
		for (profile = 0; profile < SUSAMUNE_SPLIT_STATS_PROFILE_COUNT;
		     profile++)
		{
			for (route = 0; route < SUSAMUNE_SPLIT_STATS_V5_ROUTE_COUNT;
			     route++)
				hash = PbHashWord(
					hash,
					payload->pbIdentityQf[region][profile][route]);
			for (segment = 0;
			     segment < SUSAMUNE_SPLIT_STATS_V5_SEGMENT_COUNT; segment++)
				hash = PbHashWord(
					hash, payload->pbQf[region][profile][segment]);
		}
	}
	return hash;
}

static enum PbReadResult ReadSplitStatsV5File(
	const char *path, struct SusamuneSplitStatsFileV5 *file)
{
	const u32 prefixSize = __builtin_offsetof(
		struct SusamuneSplitStatsFileV5, generation);
	bool hasPrefix;
	const enum PbReadResult readResult =
		ReadLegacySplitStatsBytes(path, file, sizeof(*file), prefixSize, &hasPrefix);
	if (readResult != PB_READ_VALID)
	{
		if (hasPrefix &&
		    file->magic == SUSAMUNE_SPLIT_STATS_FILE_MAGIC &&
		    (file->version != SUSAMUNE_SPLIT_STATS_VERSION_V5 ||
		     file->schemaHash != SUSAMUNE_SPLIT_STATS_V5_SCHEMA_HASH))
			return PB_READ_UNSAFE;
		return readResult;
	}
	if (file->magic == SUSAMUNE_SPLIT_STATS_FILE_MAGIC &&
	    file->version != SUSAMUNE_SPLIT_STATS_VERSION_V5)
		return PB_READ_UNSAFE;
	if (file->magic == SUSAMUNE_SPLIT_STATS_FILE_MAGIC &&
	    file->version == SUSAMUNE_SPLIT_STATS_VERSION_V5 &&
	    file->schemaHash != SUSAMUNE_SPLIT_STATS_V5_SCHEMA_HASH)
		return PB_READ_UNSAFE;
	if (file->magic != SUSAMUNE_SPLIT_STATS_FILE_MAGIC ||
	    file->routeCount != SUSAMUNE_SPLIT_STATS_V5_ROUTE_COUNT ||
	    file->segmentCount != SUSAMUNE_SPLIT_STATS_V5_SEGMENT_COUNT ||
	    file->regionCount != SUSAMUNE_SPLIT_STATS_REGION_COUNT ||
	    file->profileCount != SUSAMUNE_SPLIT_STATS_PROFILE_COUNT ||
	    file->headerReserved != 0 ||
	    file->payloadBytes != sizeof(file->payload) ||
	    file->schemaHash != SUSAMUNE_SPLIT_STATS_V5_SCHEMA_HASH ||
	    !SplitStatsBytesZero(file->reserved0, sizeof(file->reserved0)) ||
	    !SplitStatsBytesZero(file->reserved1, sizeof(file->reserved1)) ||
	    !SplitStatsBytesZero(file->tailPad, sizeof(file->tailPad)) ||
	    file->checksum != SplitStatsV5Checksum(file) ||
	    !SplitStatsV5PayloadValid(&file->payload))
		return PB_READ_INVALID;
	return PB_READ_VALID;
}

static bool SplitStatsV5RouteBecameTerminal(u32 route)
{
	return route == 10 || route == 31;
}

static void MigrateSplitStatsV5(
	struct SusamuneSplitStatsPayloadV8 *dst,
	const struct SusamuneSplitStatsPayloadV5 *src)
{
	u32 region;
	u32 profile;
	u32 route;
	u32 local;

	for (region = 0; region < SUSAMUNE_SPLIT_STATS_REGION_COUNT; region++)
	{
		for (route = 0; route < SUSAMUNE_SPLIT_STATS_V5_ROUTE_COUNT;
		     route++)
		{
			const bool b2 = route == 13;
			dst->routeStats[region][route].attempts =
				src->routeStats[region][route].attempts;
			dst->routeStats[region][route].finishes =
				src->routeStats[region][route].finishes;
			if (!SplitStatsV5RouteBecameTerminal(route) && !b2)
			{
				dst->routeStats[region][route].golds =
					src->routeStats[region][route].golds;
			}
			for (local = 0; !SplitStatsV5RouteBecameTerminal(route) &&
			     local < SplitV5RouteCount[route]; local++)
			{
				if (b2 && local == 0)
					continue;
				dst->bestQf[region][SplitV8RouteFirst[route] + local +
				                         (b2 ? 1u : 0u)] =
					src->bestQf[region]
					           [SplitV5RouteFirst[route] + local];
			}

			for (profile = 0;
			     profile < SUSAMUNE_SPLIT_STATS_PROFILE_COUNT; profile++)
			{
				const u32 identity =
					src->pbIdentityQf[region][profile][route];
				dst->pbIdentityQf[region][profile][route] = identity;
				if (SplitStatsV5RouteBecameTerminal(route))
				{
					dst->pbQf[region][profile]
					          [SplitV8RouteFirst[route]] = identity;
					continue;
				}
				for (local = 0;
				     local < SplitV5RouteCount[route]; local++)
				{
					if (b2 && local == 0)
						continue;
					dst->pbQf[region][profile]
					          [SplitV8RouteFirst[route] + local +
					           (b2 ? 1u : 0u)] =
						src->pbQf[region][profile]
						         [SplitV5RouteFirst[route] + local];
				}
			}
		}
	}
}

static bool SplitStatsV4PayloadValid(
	const struct SusamuneSplitStatsPayloadV4 *payload)
{
	u32 region;
	u32 profile;
	u32 route;
	u32 segment;

	for (region = 0; region < SUSAMUNE_SPLIT_STATS_REGION_COUNT; region++)
	{
		for (route = 0; route < SUSAMUNE_SPLIT_STATS_V4_ROUTE_COUNT;
		     route++)
			if (payload->routeStats[region][route].finishes >
			    payload->routeStats[region][route].attempts)
				return false;
		for (segment = 0; segment < SUSAMUNE_SPLIT_STATS_V4_SEGMENT_COUNT;
		     segment++)
			if (!SplitStatsQfValid(payload->bestQf[region][segment]))
				return false;
		for (profile = 0; profile < SUSAMUNE_SPLIT_STATS_PROFILE_COUNT;
		     profile++)
		{
			for (route = 0; route < SUSAMUNE_SPLIT_STATS_V4_ROUTE_COUNT;
			     route++)
			{
				const u32 identity =
					payload->pbIdentityQf[region][profile][route];
				const u32 first = SplitV4RouteFirst[route];
				const u32 end = first + SplitV4RouteCount[route];
				if (!SplitStatsQfValid(identity))
					return false;
				for (segment = first; segment < end; segment++)
					if (!SplitStatsQfValid(
					        payload->pbQf[region][profile][segment]))
						return false;
			}
		}
	}
	return true;
}

static u32 SplitStatsV4Checksum(
	const struct SusamuneSplitStatsFileV4 *file)
{
	const struct SusamuneSplitStatsPayloadV4 *payload = &file->payload;
	u32 hash = 2166136261u;
	u32 region;
	u32 profile;
	u32 route;
	u32 segment;

	hash = PbHashWord(hash, ((u32)file->version << 16) |
	                         ((u32)file->routeCount << 8) |
	                         file->regionCount);
	hash = PbHashWord(hash, ((u32)file->segmentCount << 16) |
	                         ((u32)file->profileCount << 8) |
	                         file->headerReserved);
	hash = PbHashWord(hash, file->payloadBytes);
	hash = PbHashWord(hash, file->schemaHash);
	hash = PbHashWord(hash, file->generation);
	for (region = 0; region < SUSAMUNE_SPLIT_STATS_REGION_COUNT; region++)
	{
		for (route = 0; route < SUSAMUNE_SPLIT_STATS_V4_ROUTE_COUNT;
		     route++)
		{
			const struct SusamuneSplitRouteStats *stats =
				&payload->routeStats[region][route];
			hash = PbHashWord(hash, stats->attempts);
			hash = PbHashWord(hash, stats->finishes);
			hash = PbHashWord(hash, stats->golds);
		}
		for (segment = 0; segment < SUSAMUNE_SPLIT_STATS_V4_SEGMENT_COUNT;
		     segment++)
			hash = PbHashWord(hash, payload->bestQf[region][segment]);
		for (profile = 0; profile < SUSAMUNE_SPLIT_STATS_PROFILE_COUNT;
		     profile++)
		{
			for (route = 0; route < SUSAMUNE_SPLIT_STATS_V4_ROUTE_COUNT;
			     route++)
				hash = PbHashWord(
					hash,
					payload->pbIdentityQf[region][profile][route]);
			for (segment = 0;
			     segment < SUSAMUNE_SPLIT_STATS_V4_SEGMENT_COUNT; segment++)
				hash = PbHashWord(
					hash, payload->pbQf[region][profile][segment]);
		}
	}
	return hash;
}

static enum PbReadResult ReadSplitStatsV4File(
	const char *path, struct SusamuneSplitStatsFileV4 *file)
{
	const u32 prefixSize = __builtin_offsetof(
		struct SusamuneSplitStatsFileV4, generation);
	bool hasPrefix;
	const enum PbReadResult readResult =
		ReadLegacySplitStatsBytes(path, file, sizeof(*file), prefixSize, &hasPrefix);
	if (readResult != PB_READ_VALID)
	{
		if (hasPrefix &&
		    file->magic == SUSAMUNE_SPLIT_STATS_FILE_MAGIC &&
		    (file->version != SUSAMUNE_SPLIT_STATS_VERSION_V4 ||
		     file->schemaHash != SUSAMUNE_SPLIT_STATS_V4_SCHEMA_HASH))
			return PB_READ_UNSAFE;
		return readResult;
	}
	if (file->magic == SUSAMUNE_SPLIT_STATS_FILE_MAGIC &&
	    file->version != SUSAMUNE_SPLIT_STATS_VERSION_V4)
		return PB_READ_UNSAFE;
	if (file->magic == SUSAMUNE_SPLIT_STATS_FILE_MAGIC &&
	    file->version == SUSAMUNE_SPLIT_STATS_VERSION_V4 &&
	    file->schemaHash != SUSAMUNE_SPLIT_STATS_V4_SCHEMA_HASH)
		return PB_READ_UNSAFE;
	if (file->magic != SUSAMUNE_SPLIT_STATS_FILE_MAGIC ||
	    file->routeCount != SUSAMUNE_SPLIT_STATS_V4_ROUTE_COUNT ||
	    file->segmentCount != SUSAMUNE_SPLIT_STATS_V4_SEGMENT_COUNT ||
	    file->regionCount != SUSAMUNE_SPLIT_STATS_REGION_COUNT ||
	    file->profileCount != SUSAMUNE_SPLIT_STATS_PROFILE_COUNT ||
	    file->headerReserved != 0 ||
	    file->payloadBytes != sizeof(file->payload) ||
	    file->schemaHash != SUSAMUNE_SPLIT_STATS_V4_SCHEMA_HASH ||
	    !SplitStatsBytesZero(file->reserved0, sizeof(file->reserved0)) ||
	    !SplitStatsBytesZero(file->reserved1, sizeof(file->reserved1)) ||
	    !SplitStatsBytesZero(file->tailPad, sizeof(file->tailPad)) ||
	    file->checksum != SplitStatsV4Checksum(file) ||
	    !SplitStatsV4PayloadValid(&file->payload))
		return PB_READ_INVALID;
	return PB_READ_VALID;
}

static bool SplitStatsV4RemovedCheckpoint(u32 route, u32 *local)
{
	if (route == 41)
	{
		*local = 0;
		return true;
	}
	if (route == 40)
	{
		*local = 2;
		return true;
	}
	return false;
}

static u32 SplitStatsMergeQf(u32 first, u32 second)
{
	if (first == SUSAMUNE_SPLIT_STATS_QF_UNSET ||
	    second == SUSAMUNE_SPLIT_STATS_QF_UNSET ||
	    first > (u32)SUSAMUNE_ILING_PB_MAX_QF - second)
		return SUSAMUNE_SPLIT_STATS_QF_UNSET;
	return first + second;
}

static void MigrateSplitStatsV4(
	struct SusamuneSplitStatsPayloadV8 *dst,
	const struct SusamuneSplitStatsPayloadV4 *src)
{
	u32 region;
	u32 profile;
	u32 route;
	u32 local;

	for (region = 0; region < SUSAMUNE_SPLIT_STATS_REGION_COUNT; region++)
	{
		for (route = 0; route < SUSAMUNE_SPLIT_STATS_V4_ROUTE_COUNT;
		     route++)
		{
			u32 removed = 0;
			const bool b2 = route == 13;
			const bool changed =
				SplitStatsV4RemovedCheckpoint(route, &removed);
			const bool terminal = SplitStatsV5RouteBecameTerminal(route);
			dst->routeStats[region][route].attempts =
				src->routeStats[region][route].attempts;
			dst->routeStats[region][route].finishes =
				src->routeStats[region][route].finishes;
			if (!changed && !terminal && !b2)
				dst->routeStats[region][route].golds =
					src->routeStats[region][route].golds;
			if (b2)
				continue;

			for (local = 0; !terminal &&
			                local < SplitV8RouteCount[route]; local++)
			{
				u32 oldLocal = local;
				if (changed && local == removed)
					continue;
				if (changed && local > removed)
					oldLocal++;
				dst->bestQf[region][SplitV8RouteFirst[route] + local] =
					src->bestQf[region]
					           [SplitV4RouteFirst[route] + oldLocal];
			}

			for (profile = 0;
			     profile < SUSAMUNE_SPLIT_STATS_PROFILE_COUNT; profile++)
			{
				const u32 identity =
					src->pbIdentityQf[region][profile][route];
				dst->pbIdentityQf[region][profile][route] = identity;
				if (terminal)
				{
					dst->pbQf[region][profile]
					          [SplitV8RouteFirst[route]] = identity;
					continue;
				}
				for (local = 0; local < SplitV8RouteCount[route]; local++)
				{
					u32 value;
					if (changed && local == removed)
					{
						const u32 first = SplitV4RouteFirst[route] +
						                  removed;
						value = SplitStatsMergeQf(
							src->pbQf[region][profile][first],
							src->pbQf[region][profile][first + 1]);
					}
					else
					{
						u32 oldLocal = local;
						if (changed && local > removed)
							oldLocal++;
						value = src->pbQf[region][profile]
						                 [SplitV4RouteFirst[route] +
						                  oldLocal];
					}
					dst->pbQf[region][profile]
					         [SplitV8RouteFirst[route] + local] = value;
				}
			}
		}
	}
}

static bool SplitStatsV3PayloadValid(
	const struct SusamuneSplitStatsPayloadV3 *payload)
{
	u32 region;
	u32 profile;
	u32 route;
	u32 segment;

	for (region = 0; region < SUSAMUNE_SPLIT_STATS_REGION_COUNT; region++)
	{
		for (route = 0; route < SUSAMUNE_SPLIT_STATS_V3_ROUTE_COUNT;
		     route++)
			if (payload->routeStats[region][route].finishes >
			    payload->routeStats[region][route].attempts)
				return false;
		for (segment = 0; segment < SUSAMUNE_SPLIT_STATS_V3_SEGMENT_COUNT;
		     segment++)
			if (!SplitStatsQfValid(payload->bestQf[region][segment]))
				return false;
		for (profile = 0; profile < SUSAMUNE_SPLIT_STATS_PROFILE_COUNT;
		     profile++)
		{
			for (route = 0; route < SUSAMUNE_SPLIT_STATS_V3_ROUTE_COUNT;
			     route++)
			{
				const u32 identity =
					payload->pbIdentityQf[region][profile][route];
				const u32 first = SplitV3RouteFirst[route];
				const u32 end = first + SplitV3RouteCount[route];
				if (!SplitStatsQfValid(identity))
					return false;
				for (segment = first; segment < end; segment++)
					if (!SplitStatsQfValid(
					        payload->pbQf[region][profile][segment]))
						return false;
			}
		}
	}
	return true;
}

static u32 SplitStatsV3Checksum(
	const struct SusamuneSplitStatsFileV3 *file)
{
	const struct SusamuneSplitStatsPayloadV3 *payload = &file->payload;
	u32 hash = 2166136261u;
	u32 region;
	u32 profile;
	u32 route;
	u32 segment;

	hash = PbHashWord(hash, ((u32)file->version << 16) |
	                         ((u32)file->routeCount << 8) |
	                         file->regionCount);
	hash = PbHashWord(hash, ((u32)file->segmentCount << 16) |
	                         ((u32)file->profileCount << 8) |
	                         file->headerReserved);
	hash = PbHashWord(hash, file->payloadBytes);
	hash = PbHashWord(hash, file->schemaHash);
	hash = PbHashWord(hash, file->generation);
	for (region = 0; region < SUSAMUNE_SPLIT_STATS_REGION_COUNT; region++)
	{
		for (route = 0; route < SUSAMUNE_SPLIT_STATS_V3_ROUTE_COUNT;
		     route++)
		{
			const struct SusamuneSplitRouteStats *stats =
				&payload->routeStats[region][route];
			hash = PbHashWord(hash, stats->attempts);
			hash = PbHashWord(hash, stats->finishes);
			hash = PbHashWord(hash, stats->golds);
		}
		for (segment = 0; segment < SUSAMUNE_SPLIT_STATS_V3_SEGMENT_COUNT;
		     segment++)
			hash = PbHashWord(hash, payload->bestQf[region][segment]);
		for (profile = 0; profile < SUSAMUNE_SPLIT_STATS_PROFILE_COUNT;
		     profile++)
		{
			for (route = 0; route < SUSAMUNE_SPLIT_STATS_V3_ROUTE_COUNT;
			     route++)
				hash = PbHashWord(
					hash,
					payload->pbIdentityQf[region][profile][route]);
			for (segment = 0;
			     segment < SUSAMUNE_SPLIT_STATS_V3_SEGMENT_COUNT; segment++)
				hash = PbHashWord(
					hash, payload->pbQf[region][profile][segment]);
		}
	}
	return hash;
}

static enum PbReadResult ReadSplitStatsV3File(
	const char *path, struct SusamuneSplitStatsFileV3 *file)
{
	const u32 prefixSize = __builtin_offsetof(
		struct SusamuneSplitStatsFileV3, generation);
	bool hasPrefix;
	const enum PbReadResult readResult =
		ReadLegacySplitStatsBytes(path, file, sizeof(*file), prefixSize, &hasPrefix);
	if (readResult != PB_READ_VALID)
	{
		if (hasPrefix &&
		    file->magic == SUSAMUNE_SPLIT_STATS_FILE_MAGIC &&
		    (file->version != SUSAMUNE_SPLIT_STATS_VERSION_V3 ||
		     file->schemaHash != SUSAMUNE_SPLIT_STATS_V3_SCHEMA_HASH))
			return PB_READ_UNSAFE;
		return readResult;
	}
	if (file->magic == SUSAMUNE_SPLIT_STATS_FILE_MAGIC &&
	    file->version != SUSAMUNE_SPLIT_STATS_VERSION_V3)
		return PB_READ_UNSAFE;
	if (file->magic == SUSAMUNE_SPLIT_STATS_FILE_MAGIC &&
	    file->version == SUSAMUNE_SPLIT_STATS_VERSION_V3 &&
	    file->schemaHash != SUSAMUNE_SPLIT_STATS_V3_SCHEMA_HASH)
		return PB_READ_UNSAFE;
	if (file->magic != SUSAMUNE_SPLIT_STATS_FILE_MAGIC ||
	    file->routeCount != SUSAMUNE_SPLIT_STATS_V3_ROUTE_COUNT ||
	    file->segmentCount != SUSAMUNE_SPLIT_STATS_V3_SEGMENT_COUNT ||
	    file->regionCount != SUSAMUNE_SPLIT_STATS_REGION_COUNT ||
	    file->profileCount != SUSAMUNE_SPLIT_STATS_PROFILE_COUNT ||
	    file->headerReserved != 0 ||
	    file->payloadBytes != sizeof(file->payload) ||
	    file->schemaHash != SUSAMUNE_SPLIT_STATS_V3_SCHEMA_HASH ||
	    !SplitStatsBytesZero(file->reserved0, sizeof(file->reserved0)) ||
	    !SplitStatsBytesZero(file->reserved1, sizeof(file->reserved1)) ||
	    !SplitStatsBytesZero(file->tailPad, sizeof(file->tailPad)) ||
	    file->checksum != SplitStatsV3Checksum(file) ||
	    !SplitStatsV3PayloadValid(&file->payload))
		return PB_READ_INVALID;
	return PB_READ_VALID;
}

static void MigrateSplitStatsV3(
	struct SusamuneSplitStatsPayloadV4 *dst,
	const struct SusamuneSplitStatsPayloadV3 *src)
{
	static const u8 changedRoutes[] = {5, 34, 36, 37, 46, 48, 49, 57};
	u32 region;
	u32 profile;
	u32 route;
	u32 local;
	u32 changed;

	for (region = 0; region < SUSAMUNE_SPLIT_STATS_REGION_COUNT; region++)
	{
		for (route = 0; route < SUSAMUNE_SPLIT_STATS_V3_ROUTE_COUNT;
		     route++)
		{
			bool reset = false;
			for (changed = 0;
			     changed < sizeof(changedRoutes) / sizeof(changedRoutes[0]);
			     changed++)
				if (route == changedRoutes[changed])
					reset = true;

			dst->routeStats[region][route].attempts =
				src->routeStats[region][route].attempts;
			dst->routeStats[region][route].finishes =
				src->routeStats[region][route].finishes;
			if (reset)
				continue;

			dst->routeStats[region][route].golds =
				src->routeStats[region][route].golds;
			for (local = 0; local < SplitV3RouteCount[route]; local++)
				dst->bestQf[region][SplitV4RouteFirst[route] + local] =
					src->bestQf[region]
					           [SplitV3RouteFirst[route] + local];
			for (profile = 0;
			     profile < SUSAMUNE_SPLIT_STATS_PROFILE_COUNT; profile++)
			{
				dst->pbIdentityQf[region][profile][route] =
					src->pbIdentityQf[region][profile][route];
				for (local = 0; local < SplitV3RouteCount[route]; local++)
					dst->pbQf[region][profile]
					          [SplitV4RouteFirst[route] + local] =
						src->pbQf[region][profile]
						          [SplitV3RouteFirst[route] + local];
			}
		}
	}
}

static bool SplitStatsV2PayloadValid(
	const struct SusamuneSplitStatsPayloadV2 *payload)
{
	u32 region;
	u32 profile;
	u32 route;
	u32 segment;

	for (region = 0; region < SUSAMUNE_SPLIT_STATS_REGION_COUNT; region++)
	{
		for (route = 0; route < SUSAMUNE_SPLIT_STATS_V2_ROUTE_COUNT; route++)
			if (payload->routeStats[region][route].finishes >
			    payload->routeStats[region][route].attempts)
				return false;
		for (segment = 0; segment < SUSAMUNE_SPLIT_STATS_V2_SEGMENT_COUNT;
		     segment++)
			if (!SplitStatsQfValid(payload->bestQf[region][segment]))
				return false;
		for (profile = 0; profile < SUSAMUNE_SPLIT_STATS_PROFILE_COUNT;
		     profile++)
		{
			for (route = 0; route < SUSAMUNE_SPLIT_STATS_V2_ROUTE_COUNT;
			     route++)
			{
				const u32 identity =
					payload->pbIdentityQf[region][profile][route];
				const u32 first = SplitV2RouteFirst[route];
				const u32 end = first + SplitV2RouteCount[route];
				if (!SplitStatsQfValid(identity))
					return false;
				for (segment = first; segment < end; segment++)
					if (!SplitStatsQfValid(
					        payload->pbQf[region][profile][segment]))
						return false;
			}
		}
	}
	return true;
}

static u32 SplitStatsV2Checksum(const struct SusamuneSplitStatsFileV2 *file)
{
	const struct SusamuneSplitStatsPayloadV2 *payload = &file->payload;
	u32 hash = 2166136261u;
	u32 region;
	u32 profile;
	u32 route;
	u32 segment;

	hash = PbHashWord(hash, ((u32)file->version << 16) |
	                         ((u32)file->routeCount << 8) |
	                         file->segmentCount);
	hash = PbHashWord(hash, ((u32)file->regionCount << 24) |
	                         ((u32)file->profileCount << 16) |
	                         file->payloadBytes);
	hash = PbHashWord(hash, file->schemaHash);
	hash = PbHashWord(hash, file->generation);
	for (region = 0; region < SUSAMUNE_SPLIT_STATS_REGION_COUNT; region++)
	{
		for (route = 0; route < SUSAMUNE_SPLIT_STATS_V2_ROUTE_COUNT; route++)
		{
			const struct SusamuneSplitRouteStats *stats =
				&payload->routeStats[region][route];
			hash = PbHashWord(hash, stats->attempts);
			hash = PbHashWord(hash, stats->finishes);
			hash = PbHashWord(hash, stats->golds);
		}
		for (segment = 0; segment < SUSAMUNE_SPLIT_STATS_V2_SEGMENT_COUNT;
		     segment++)
			hash = PbHashWord(hash, payload->bestQf[region][segment]);
		for (profile = 0; profile < SUSAMUNE_SPLIT_STATS_PROFILE_COUNT;
		     profile++)
		{
			for (route = 0; route < SUSAMUNE_SPLIT_STATS_V2_ROUTE_COUNT;
			     route++)
				hash = PbHashWord(
					hash,
					payload->pbIdentityQf[region][profile][route]);
			for (segment = 0;
			     segment < SUSAMUNE_SPLIT_STATS_V2_SEGMENT_COUNT; segment++)
				hash = PbHashWord(
					hash, payload->pbQf[region][profile][segment]);
		}
	}
	return hash;
}

static enum PbReadResult ReadSplitStatsV2File(
	const char *path, struct SusamuneSplitStatsFileV2 *file)
{
	const u32 prefixSize = __builtin_offsetof(
		struct SusamuneSplitStatsFileV2, generation);
	bool hasPrefix;
	const enum PbReadResult readResult =
		ReadLegacySplitStatsBytes(path, file, sizeof(*file), prefixSize, &hasPrefix);
	if (readResult != PB_READ_VALID)
	{
		if (hasPrefix &&
		    file->magic == SUSAMUNE_SPLIT_STATS_FILE_MAGIC &&
		    (file->version != SUSAMUNE_SPLIT_STATS_VERSION_V2 ||
		     (file->schemaHash != SUSAMUNE_SPLIT_STATS_V2_SCHEMA_HASH &&
		      file->schemaHash != SUSAMUNE_SPLIT_STATS_PR7_SCHEMA_HASH)))
			return PB_READ_UNSAFE;
		return readResult;
	}
	if (file->magic == SUSAMUNE_SPLIT_STATS_FILE_MAGIC &&
	    file->version != SUSAMUNE_SPLIT_STATS_VERSION_V2)
		return PB_READ_UNSAFE;
	if (file->magic == SUSAMUNE_SPLIT_STATS_FILE_MAGIC &&
	    file->version == SUSAMUNE_SPLIT_STATS_VERSION_V2 &&
	    file->schemaHash != SUSAMUNE_SPLIT_STATS_V2_SCHEMA_HASH &&
	    file->schemaHash != SUSAMUNE_SPLIT_STATS_PR7_SCHEMA_HASH)
		return PB_READ_UNSAFE;
	if (file->magic != SUSAMUNE_SPLIT_STATS_FILE_MAGIC ||
	    file->routeCount != SUSAMUNE_SPLIT_STATS_V2_ROUTE_COUNT ||
	    file->segmentCount != SUSAMUNE_SPLIT_STATS_V2_SEGMENT_COUNT ||
	    file->regionCount != SUSAMUNE_SPLIT_STATS_REGION_COUNT ||
	    file->profileCount != SUSAMUNE_SPLIT_STATS_PROFILE_COUNT ||
	    file->payloadBytes != sizeof(file->payload) ||
	    (file->schemaHash != SUSAMUNE_SPLIT_STATS_V2_SCHEMA_HASH &&
	     file->schemaHash != SUSAMUNE_SPLIT_STATS_PR7_SCHEMA_HASH) ||
	    !SplitStatsBytesZero(file->reserved0, sizeof(file->reserved0)) ||
	    !SplitStatsBytesZero(file->reserved1, sizeof(file->reserved1)) ||
	    file->checksum != SplitStatsV2Checksum(file) ||
	    !SplitStatsV2PayloadValid(&file->payload))
		return PB_READ_INVALID;
	return PB_READ_VALID;
}

static void MigrateSplitStatsPr7(struct SusamuneSplitStatsPayloadV2 *payload)
{
	static const u8 changedRoutes[] = {4, 5, 6};
	u32 region;
	u32 profile;
	u32 changed;
	u32 segment;

	for (region = 0; region < SUSAMUNE_SPLIT_STATS_REGION_COUNT; region++)
	{
		for (changed = 0;
		     changed < sizeof(changedRoutes) / sizeof(changedRoutes[0]);
		     changed++)
		{
			const u32 route = changedRoutes[changed];
			const u32 first = SplitV2RouteFirst[route];
			const u32 end = first + SplitV2RouteCount[route];

			/* Attempts and finishes still describe the same full IL. */
			payload->routeStats[region][route].golds = 0;
			for (segment = first; segment < end; segment++)
				payload->bestQf[region][segment] =
					SUSAMUNE_SPLIT_STATS_QF_UNSET;
			for (profile = 0;
			     profile < SUSAMUNE_SPLIT_STATS_PROFILE_COUNT; profile++)
			{
				payload->pbIdentityQf[region][profile][route] =
					SUSAMUNE_SPLIT_STATS_QF_UNSET;
				for (segment = first; segment < end; segment++)
					payload->pbQf[region][profile][segment] =
						SUSAMUNE_SPLIT_STATS_QF_UNSET;
			}
		}
	}
}

static void MigrateSplitStatsV2(
	struct SusamuneSplitStatsPayloadV4 *dst,
	const struct SusamuneSplitStatsPayloadV2 *src)
{
	static const u8 changedRoutes[] = {1, 2, 5};
	u32 region;
	u32 profile;
	u32 route;
	u32 local;
	u32 changed;

	for (region = 0; region < SUSAMUNE_SPLIT_STATS_REGION_COUNT; region++)
	{
		for (route = 0; route < SUSAMUNE_SPLIT_STATS_V2_ROUTE_COUNT;
		     route++)
		{
			bool reset = false;
			for (changed = 0;
			     changed < sizeof(changedRoutes) / sizeof(changedRoutes[0]);
			     changed++)
				if (route == changedRoutes[changed])
					reset = true;

			dst->routeStats[region][route].attempts =
				src->routeStats[region][route].attempts;
			dst->routeStats[region][route].finishes =
				src->routeStats[region][route].finishes;
			if (reset)
				continue;

			dst->routeStats[region][route].golds =
				src->routeStats[region][route].golds;
			for (local = 0; local < SplitV2RouteCount[route]; local++)
				dst->bestQf[region][SplitV4RouteFirst[route] + local] =
					src->bestQf[region]
					           [SplitV2RouteFirst[route] + local];
			for (profile = 0;
			     profile < SUSAMUNE_SPLIT_STATS_PROFILE_COUNT; profile++)
			{
				dst->pbIdentityQf[region][profile][route] =
					src->pbIdentityQf[region][profile][route];
				for (local = 0; local < SplitV2RouteCount[route]; local++)
					dst->pbQf[region][profile]
					          [SplitV4RouteFirst[route] + local] =
						src->pbQf[region][profile]
						          [SplitV2RouteFirst[route] + local];
			}
		}
	}
}

static bool SplitStatsV1PayloadValid(
	const struct SusamuneSplitStatsPayloadV1 *payload)
{
	u32 region;
	u32 profile;
	u32 route;
	u32 segment;

	for (region = 0; region < SUSAMUNE_SPLIT_STATS_REGION_COUNT; region++)
	{
		for (route = 0; route < SUSAMUNE_SPLIT_STATS_V1_ROUTE_COUNT; route++)
			if (payload->routeStats[region][route].finishes >
			    payload->routeStats[region][route].attempts)
				return false;
		for (segment = 0; segment < SUSAMUNE_SPLIT_STATS_V1_SEGMENT_COUNT;
		     segment++)
			if (!SplitStatsQfValid(payload->bestQf[region][segment]))
				return false;
		for (profile = 0; profile < SUSAMUNE_SPLIT_STATS_PROFILE_COUNT;
		     profile++)
		{
			for (route = 0; route < SUSAMUNE_SPLIT_STATS_V1_ROUTE_COUNT;
			     route++)
			{
				const u32 identity =
					payload->pbIdentityQf[region][profile][route];
				const u32 first = SplitV1RouteFirst[route];
				const u32 end = first + SplitV1RouteCount[route];
				if (!SplitStatsQfValid(identity))
					return false;
				for (segment = first; segment < end; segment++)
				{
					const u32 value =
						payload->pbQf[region][profile][segment];
					if (!SplitStatsQfValid(value) ||
					    (identity == SUSAMUNE_SPLIT_STATS_QF_UNSET) !=
					        (value == SUSAMUNE_SPLIT_STATS_QF_UNSET))
						return false;
				}
			}
		}
	}
	return true;
}

static u32 SplitStatsV1Checksum(const struct SusamuneSplitStatsFileV1 *file)
{
	const struct SusamuneSplitStatsPayloadV1 *payload = &file->payload;
	u32 hash = 2166136261u;
	u32 region;
	u32 profile;
	u32 route;
	u32 segment;

	hash = PbHashWord(hash, ((u32)file->version << 16) |
	                         ((u32)file->routeCount << 8) |
	                         file->segmentCount);
	hash = PbHashWord(hash, ((u32)file->regionCount << 24) |
	                         ((u32)file->profileCount << 16) |
	                         file->payloadBytes);
	hash = PbHashWord(hash, file->schemaHash);
	hash = PbHashWord(hash, file->generation);
	for (region = 0; region < SUSAMUNE_SPLIT_STATS_REGION_COUNT; region++)
	{
		for (route = 0; route < SUSAMUNE_SPLIT_STATS_V1_ROUTE_COUNT; route++)
		{
			const struct SusamuneSplitRouteStats *stats =
				&payload->routeStats[region][route];
			hash = PbHashWord(hash, stats->attempts);
			hash = PbHashWord(hash, stats->finishes);
			hash = PbHashWord(hash, stats->golds);
		}
		for (segment = 0; segment < SUSAMUNE_SPLIT_STATS_V1_SEGMENT_COUNT;
		     segment++)
			hash = PbHashWord(hash, payload->bestQf[region][segment]);
		for (profile = 0; profile < SUSAMUNE_SPLIT_STATS_PROFILE_COUNT;
		     profile++)
		{
			for (route = 0; route < SUSAMUNE_SPLIT_STATS_V1_ROUTE_COUNT;
			     route++)
				hash = PbHashWord(
					hash,
					payload->pbIdentityQf[region][profile][route]);
			for (segment = 0;
			     segment < SUSAMUNE_SPLIT_STATS_V1_SEGMENT_COUNT; segment++)
				hash = PbHashWord(
					hash, payload->pbQf[region][profile][segment]);
		}
	}
	return hash;
}

static enum PbReadResult ReadSplitStatsV1File(
	const char *path, struct SusamuneSplitStatsFileV1 *file)
{
	const u32 prefixSize = sizeof(file->magic) + sizeof(file->version);
	bool hasPrefix;
	const enum PbReadResult readResult =
		ReadLegacySplitStatsBytes(path, file, sizeof(*file), prefixSize, &hasPrefix);
	if (readResult != PB_READ_VALID)
	{
		if (hasPrefix &&
		    file->magic == SUSAMUNE_SPLIT_STATS_FILE_MAGIC &&
		    file->version != SUSAMUNE_SPLIT_STATS_VERSION_V1)
			return PB_READ_UNSAFE;
		return readResult;
	}
	if (file->magic == SUSAMUNE_SPLIT_STATS_FILE_MAGIC &&
	    file->version != SUSAMUNE_SPLIT_STATS_VERSION_V1)
		return PB_READ_UNSAFE;
	if (file->magic != SUSAMUNE_SPLIT_STATS_FILE_MAGIC ||
	    file->routeCount != SUSAMUNE_SPLIT_STATS_V1_ROUTE_COUNT ||
	    file->segmentCount != SUSAMUNE_SPLIT_STATS_V1_SEGMENT_COUNT ||
	    file->regionCount != SUSAMUNE_SPLIT_STATS_REGION_COUNT ||
	    file->profileCount != SUSAMUNE_SPLIT_STATS_PROFILE_COUNT ||
	    file->payloadBytes != sizeof(file->payload) ||
	    file->schemaHash != SUSAMUNE_SPLIT_STATS_V1_SCHEMA_HASH ||
	    !SplitStatsBytesZero(file->reserved0, sizeof(file->reserved0)) ||
	    !SplitStatsBytesZero(file->reserved1, sizeof(file->reserved1)) ||
	    file->checksum != SplitStatsV1Checksum(file) ||
	    !SplitStatsV1PayloadValid(&file->payload))
		return PB_READ_INVALID;
	return PB_READ_VALID;
}

static void MigrateSplitStatsV1(
	struct SusamuneSplitStatsPayloadV4 *dst,
	const struct SusamuneSplitStatsPayloadV1 *src)
{
	u32 region;
	u32 profile;
	u32 route;
	u32 local;

	/* V1 identity named the ordinary IL PB, not this split set. */
	for (region = 0; region < SUSAMUNE_SPLIT_STATS_REGION_COUNT; region++)
	{
		/* B4's coin-5 edit invalidates both segments after coin 1. */
		for (route = 0; route < SUSAMUNE_SPLIT_STATS_V1_ROUTE_COUNT; route++)
		{
			dst->routeStats[region][route] = src->routeStats[region][route];
			dst->routeStats[region][route].golds = 0;
			for (local = 0; local < SplitV1RouteCount[route] &&
			                route == 0 && local == 0; local++)
				dst->bestQf[region][SplitV4RouteFirst[route] + local] =
					src->bestQf[region][SplitV1RouteFirst[route] + local];
		}
		for (profile = 0; profile < SUSAMUNE_SPLIT_STATS_PROFILE_COUNT;
		     profile++)
		{
			for (route = 0; route < SUSAMUNE_SPLIT_STATS_V1_ROUTE_COUNT;
			     route++)
			{
				for (local = 0; local < SplitV1RouteCount[route] &&
				                route == 0 && local == 0; local++)
					dst->pbQf[region][profile]
					         [SplitV4RouteFirst[route] + local] =
						src->pbQf[region][profile]
						         [SplitV1RouteFirst[route] + local];
			}
		}
	}
}

static void ResetSplitStatsV8Payload(struct SusamuneSplitStatsPayloadV8 *payload)
{
	memset(&payload->routeStats, 0, sizeof(payload->routeStats));
	memset(&payload->playedQf, 0, sizeof(payload->playedQf));
	memset(&payload->bestQf, 0xff,
	       sizeof(*payload) -
	           __builtin_offsetof(struct SusamuneSplitStatsPayloadV8, bestQf));
}

static void MigrateSplitStatsV8PreviousSchema(
	struct SusamuneSplitStatsPayloadV8 *payload)
{
	const u32 route = 13;
	const u32 first = SplitV8RouteFirst[route];
	u32 region;
	u32 profile;

	for (region = 0; region < SUSAMUNE_SPLIT_STATS_REGION_COUNT; region++)
	{
		payload->routeStats[region][route].golds = 0;
		payload->bestQf[region][first + 5] =
			payload->bestQf[region][first + 4];
		payload->bestQf[region][first + 4] =
			payload->bestQf[region][first + 3];
		payload->bestQf[region][first + 3] =
			payload->bestQf[region][first + 2];
		payload->bestQf[region][first + 1] =
			SUSAMUNE_SPLIT_STATS_QF_UNSET;
		payload->bestQf[region][first + 2] =
			SUSAMUNE_SPLIT_STATS_QF_UNSET;
		for (profile = 0; profile < SUSAMUNE_SPLIT_STATS_PROFILE_COUNT;
		     profile++)
		{
			payload->pbQf[region][profile][first + 5] =
				payload->pbQf[region][profile][first + 4];
			payload->pbQf[region][profile][first + 4] =
				payload->pbQf[region][profile][first + 3];
			payload->pbQf[region][profile][first + 3] =
				payload->pbQf[region][profile][first + 2];
			payload->pbQf[region][profile][first + 1] =
				SUSAMUNE_SPLIT_STATS_QF_UNSET;
			payload->pbQf[region][profile][first + 2] =
				SUSAMUNE_SPLIT_STATS_QF_UNSET;
		}
	}
}

static void MigrateSplitStatsPreviousSchema(
	struct SusamuneSplitStatsPayloadV8 *payload)
{
	const u32 route = 13;
	const u32 first = SplitV8RouteFirst[route];
	const u32 count = SplitV8RouteCount[route];
	u32 region;
	u32 profile;

	for (region = 0; region < SUSAMUNE_SPLIT_STATS_REGION_COUNT; region++)
	{
		payload->routeStats[region][route].golds = 0;
		memset(&payload->bestQf[region][first], 0xff,
		       count * sizeof(payload->bestQf[region][first]));
		for (profile = 0; profile < SUSAMUNE_SPLIT_STATS_PROFILE_COUNT;
		     profile++)
		{
			payload->pbIdentityQf[region][profile][route] =
				SUSAMUNE_SPLIT_STATS_QF_UNSET;
			memset(&payload->pbQf[region][profile][first], 0xff,
			       count * sizeof(payload->pbQf[region][profile][first]));
		}
	}
}

static void ResetSplitStatsV4Payload(
	struct SusamuneSplitStatsPayloadV4 *payload)
{
	memset(&payload->routeStats, 0, sizeof(payload->routeStats));
	memset(&payload->bestQf, 0xff,
	       sizeof(*payload) - sizeof(payload->routeStats));
}

static void InitSplitStatsV8Defaults(struct SusamuneSplitStatsCfgV8 *stats)
{

	memset(stats, 0, sizeof(*stats));
	stats->magic = SUSAMUNE_SPLIT_STATS_MAGIC;
	stats->version = SUSAMUNE_SPLIT_STATS_VERSION_V8;
	stats->routeCount = SUSAMUNE_SPLIT_STATS_V8_ROUTE_COUNT;
	stats->segmentCount = SUSAMUNE_SPLIT_STATS_V8_SEGMENT_COUNT;
	stats->regionCount = SUSAMUNE_SPLIT_STATS_REGION_COUNT;
	stats->profileCount = SUSAMUNE_SPLIT_STATS_PROFILE_COUNT;
	stats->payloadBytes = sizeof(stats->payload);
	stats->schemaHash = SUSAMUNE_SPLIT_STATS_V8_SCHEMA_HASH;
	ResetSplitStatsV8Payload(&stats->payload);
}

static bool InitSplitStatsV8Files(struct SusamuneSplitStatsCfgV8 *stats)
{
	struct SusamuneSplitStatsFileV8 *file = &SplitStatsFileScratch.v8;
	u32 fileIndex;
	u32 selectedSchemaHash = SUSAMUNE_SPLIT_STATS_V8_SCHEMA_HASH;
	bool safe = true;
	bool migrated = false;

	InitSplitStatsV8Defaults(stats);
	_sprintf(SplitStatsPaths[0], "%s/moonshine_il_stats_v8_a.bin",
	         SusamuneCfgStoragePrefix());
	_sprintf(SplitStatsPaths[1], "%s/moonshine_il_stats_v8_b.bin",
	         SusamuneCfgStoragePrefix());
	SplitStatsGeneration = 0;
	SplitStatsActiveFile = -1;
	for (fileIndex = 0; fileIndex < SUSAMUNE_PB_FILE_COUNT; fileIndex++)
	{
		enum PbReadResult readResult =
			ReadSplitStatsV8File(SplitStatsPaths[fileIndex], file);
		if (readResult == PB_READ_UNSAFE)
		{
			safe = false;
			continue;
		}
		if (readResult != PB_READ_VALID)
			continue;
		if (SplitStatsActiveFile >= 0 &&
		    file->generation == SplitStatsGeneration)
		{
			if (file->schemaHash != selectedSchemaHash)
			{
				if (file->schemaHash ==
				        SUSAMUNE_SPLIT_STATS_V8_SCHEMA_HASH)
				{
					memcpy(&stats->payload, &file->payload,
					       sizeof(stats->payload));
					selectedSchemaHash = file->schemaHash;
					SplitStatsActiveFile = (s32)fileIndex;
				}
				continue;
			}
			if (memcmp(&file->payload, &stats->payload,
			           sizeof(file->payload)) != 0)
				safe = false;
			continue;
		}
		if (SplitStatsActiveFile >= 0 &&
		    !PbGenerationIsNewer(file->generation, SplitStatsGeneration))
			continue;

		memcpy(&stats->payload, &file->payload, sizeof(stats->payload));
		SplitStatsGeneration = file->generation;
		SplitStatsActiveFile = (s32)fileIndex;
		selectedSchemaHash = file->schemaHash;
	}

	if (safe && SplitStatsActiveFile >= 0 &&
	    selectedSchemaHash != SUSAMUNE_SPLIT_STATS_V8_SCHEMA_HASH)
	{
		MigrateSplitStatsV8PreviousSchema(&stats->payload);
		migrated = true;
	}

	if (safe && SplitStatsActiveFile < 0)
	{
		char v7Paths[SUSAMUNE_PB_FILE_COUNT][SUSAMUNE_PB_PATH_SIZE];
		struct SusamuneSplitStatsFileV7 *v7 = &SplitStatsFileScratch.v7;
		u32 selectedGeneration = 0;
		u32 selectedChecksum = 0;
		s32 selectedFile = -1;

		_sprintf(v7Paths[0], "%s/moonshine_il_stats_v7_a.bin",
		         SusamuneCfgStoragePrefix());
		_sprintf(v7Paths[1], "%s/moonshine_il_stats_v7_b.bin",
		         SusamuneCfgStoragePrefix());
		for (fileIndex = 0; fileIndex < SUSAMUNE_PB_FILE_COUNT; fileIndex++)
		{
			enum PbReadResult readResult =
				ReadSplitStatsV7File(v7Paths[fileIndex], v7);
			if (readResult == PB_READ_UNSAFE)
			{
				safe = false;
				continue;
			}
			if (readResult != PB_READ_VALID)
				continue;
			if (selectedFile >= 0 && v7->generation == selectedGeneration)
			{
				if (v7->checksum != selectedChecksum)
					safe = false;
				continue;
			}
			if (selectedFile >= 0 &&
			    !PbGenerationIsNewer(v7->generation, selectedGeneration))
				continue;
			selectedGeneration = v7->generation;
			selectedChecksum = v7->checksum;
			selectedFile = (s32)fileIndex;
		}
		if (safe && selectedFile >= 0)
		{
			enum PbReadResult readResult =
				ReadSplitStatsV7File(v7Paths[selectedFile], v7);
			if (readResult != PB_READ_VALID ||
			    v7->generation != selectedGeneration ||
			    v7->checksum != selectedChecksum)
			{
				safe = false;
			}
			else
			{
				ResetSplitStatsV8Payload(&stats->payload);
				MigrateSplitStatsV7(&stats->payload, &v7->payload);
				if (v7->schemaHash == SUSAMUNE_SPLIT_STATS_V7_SCHEMA_HASH)
					MigrateSplitStatsV8PreviousSchema(&stats->payload);
				else
					MigrateSplitStatsPreviousSchema(&stats->payload);
				SplitStatsGeneration = selectedGeneration;
				migrated = true;
			}
		}
	}

	if (safe && SplitStatsActiveFile < 0 && !migrated)
	{
		char v6Paths[SUSAMUNE_PB_FILE_COUNT][SUSAMUNE_PB_PATH_SIZE];
		struct SusamuneSplitStatsFileV6 *v6 = &SplitStatsFileScratch.v6;
		struct SusamuneSplitStatsPayloadV6 *selectedPayload =
			(struct SusamuneSplitStatsPayloadV6 *)&stats->payload;
		u32 selectedGeneration = 0;
		s32 selectedFile = -1;

		_sprintf(v6Paths[0], "%s/moonshine_il_stats_v6_a.bin",
		         SusamuneCfgStoragePrefix());
		_sprintf(v6Paths[1], "%s/moonshine_il_stats_v6_b.bin",
		         SusamuneCfgStoragePrefix());
		for (fileIndex = 0; fileIndex < SUSAMUNE_PB_FILE_COUNT; fileIndex++)
		{
			enum PbReadResult readResult =
				ReadSplitStatsV6File(v6Paths[fileIndex], v6);
			if (readResult == PB_READ_UNSAFE)
			{
				safe = false;
				continue;
			}
			if (readResult != PB_READ_VALID)
				continue;
			if (selectedFile >= 0 && v6->generation == selectedGeneration)
			{
				if (memcmp(&v6->payload, selectedPayload,
				           sizeof(*selectedPayload)) != 0)
					safe = false;
				continue;
			}
			if (selectedFile >= 0 &&
			    !PbGenerationIsNewer(v6->generation, selectedGeneration))
				continue;
			memcpy(selectedPayload, &v6->payload, sizeof(*selectedPayload));
			selectedGeneration = v6->generation;
			selectedFile = (s32)fileIndex;
		}
		if (safe && selectedFile >= 0)
		{
			enum PbReadResult readResult =
				ReadSplitStatsV6File(v6Paths[selectedFile], v6);
			if (readResult != PB_READ_VALID ||
			    v6->generation != selectedGeneration ||
			    memcmp(&v6->payload, selectedPayload,
			           sizeof(*selectedPayload)) != 0)
			{
				safe = false;
			}
			else
			{
				ResetSplitStatsV8Payload(&stats->payload);
				MigrateSplitStatsV6(&stats->payload, &v6->payload);
				SplitStatsGeneration = selectedGeneration;
				migrated = true;
			}
		}
	}

	if (safe && SplitStatsActiveFile < 0 && !migrated)
	{
		char v5Paths[SUSAMUNE_PB_FILE_COUNT][SUSAMUNE_PB_PATH_SIZE];
		struct SusamuneSplitStatsFileV5 *v5 = &SplitStatsFileScratch.v5;
		struct SusamuneSplitStatsPayloadV5 *selectedPayload =
			(struct SusamuneSplitStatsPayloadV5 *)&stats->payload;
		u32 selectedGeneration = 0;
		s32 selectedFile = -1;

		_sprintf(v5Paths[0], "%s/moonshine_il_stats_v5_a.bin",
		         SusamuneCfgStoragePrefix());
		_sprintf(v5Paths[1], "%s/moonshine_il_stats_v5_b.bin",
		         SusamuneCfgStoragePrefix());
		for (fileIndex = 0; fileIndex < SUSAMUNE_PB_FILE_COUNT; fileIndex++)
		{
			enum PbReadResult readResult =
				ReadSplitStatsV5File(v5Paths[fileIndex], v5);
			if (readResult == PB_READ_UNSAFE)
			{
				safe = false;
				continue;
			}
			if (readResult != PB_READ_VALID)
				continue;
			if (selectedFile >= 0 && v5->generation == selectedGeneration)
			{
				if (memcmp(&v5->payload, selectedPayload,
				           sizeof(*selectedPayload)) != 0)
					safe = false;
				continue;
			}
			if (selectedFile >= 0 &&
			    !PbGenerationIsNewer(v5->generation, selectedGeneration))
				continue;
			memcpy(selectedPayload, &v5->payload, sizeof(*selectedPayload));
			selectedGeneration = v5->generation;
			selectedFile = (s32)fileIndex;
		}
		if (safe && selectedFile >= 0)
		{
			enum PbReadResult readResult =
				ReadSplitStatsV5File(v5Paths[selectedFile], v5);
			if (readResult != PB_READ_VALID ||
			    v5->generation != selectedGeneration ||
			    memcmp(&v5->payload, selectedPayload,
			           sizeof(*selectedPayload)) != 0)
			{
				safe = false;
			}
			else
			{
				ResetSplitStatsV8Payload(&stats->payload);
				MigrateSplitStatsV5(&stats->payload, &v5->payload);
				SplitStatsGeneration = selectedGeneration;
				migrated = true;
			}
		}
	}

	if (safe && SplitStatsActiveFile < 0 && !migrated)
	{
		char v4Paths[SUSAMUNE_PB_FILE_COUNT][SUSAMUNE_PB_PATH_SIZE];
		struct SusamuneSplitStatsFileV4 *v4 = &SplitStatsFileScratch.v4;
		u32 selectedGeneration = 0;
		u32 selectedChecksum = 0;
		s32 selectedFile = -1;

		_sprintf(v4Paths[0], "%s/moonshine_il_stats_v4_a.bin",
		         SusamuneCfgStoragePrefix());
		_sprintf(v4Paths[1], "%s/moonshine_il_stats_v4_b.bin",
		         SusamuneCfgStoragePrefix());
		for (fileIndex = 0; fileIndex < SUSAMUNE_PB_FILE_COUNT; fileIndex++)
		{
			enum PbReadResult readResult =
				ReadSplitStatsV4File(v4Paths[fileIndex], v4);
			if (readResult == PB_READ_UNSAFE)
			{
				safe = false;
				continue;
			}
			if (readResult != PB_READ_VALID)
				continue;
			if (selectedFile >= 0 && v4->generation == selectedGeneration)
			{
				if (v4->checksum != selectedChecksum)
					safe = false;
				continue;
			}
			if (selectedFile >= 0 &&
			    !PbGenerationIsNewer(v4->generation, selectedGeneration))
				continue;
			selectedGeneration = v4->generation;
			selectedChecksum = v4->checksum;
			selectedFile = (s32)fileIndex;
		}
		if (safe && selectedFile >= 0)
		{
			enum PbReadResult readResult =
				ReadSplitStatsV4File(v4Paths[selectedFile], v4);
			if (readResult != PB_READ_VALID ||
			    v4->generation != selectedGeneration ||
			    v4->checksum != selectedChecksum)
			{
				safe = false;
			}
			else
			{
				ResetSplitStatsV8Payload(&stats->payload);
				MigrateSplitStatsV4(&stats->payload, &v4->payload);
				SplitStatsGeneration = selectedGeneration;
				migrated = true;
			}
		}
	}

	if (safe && SplitStatsActiveFile < 0 && !migrated)
	{
		char v3Paths[SUSAMUNE_PB_FILE_COUNT][SUSAMUNE_PB_PATH_SIZE];
		struct SusamuneSplitStatsFileV3 *v3 = &SplitStatsFileScratch.v3;
		u32 selectedGeneration = 0;
		bool selected = false;

		_sprintf(v3Paths[0], "%s/moonshine_il_stats_v3_a.bin",
		         SusamuneCfgStoragePrefix());
		_sprintf(v3Paths[1], "%s/moonshine_il_stats_v3_b.bin",
		         SusamuneCfgStoragePrefix());
		for (fileIndex = 0; fileIndex < SUSAMUNE_PB_FILE_COUNT; fileIndex++)
		{
			enum PbReadResult readResult =
				ReadSplitStatsV3File(v3Paths[fileIndex], v3);
			if (readResult == PB_READ_UNSAFE)
			{
				safe = false;
				continue;
			}
			if (readResult != PB_READ_VALID)
				continue;
			if (selected && v3->generation == selectedGeneration)
			{
				if (memcmp(&v3->payload, &stats->payload,
				           sizeof(v3->payload)) != 0)
					safe = false;
				continue;
			}
			if (selected &&
			    !PbGenerationIsNewer(v3->generation, selectedGeneration))
				continue;
			memcpy(&stats->payload, &v3->payload, sizeof(v3->payload));
			selectedGeneration = v3->generation;
			selected = true;
		}
		if (safe && selected)
		{
			struct SusamuneSplitStatsPayloadV3 *selectedPayload =
				(struct SusamuneSplitStatsPayloadV3 *)&stats->payload;
			struct SusamuneSplitStatsPayloadV4 *v4Payload =
				&SplitStatsFileScratch.v4.payload;
			ResetSplitStatsV4Payload(v4Payload);
			MigrateSplitStatsV3(v4Payload, selectedPayload);
			ResetSplitStatsV8Payload(&stats->payload);
			MigrateSplitStatsV4(&stats->payload, v4Payload);
			SplitStatsGeneration = selectedGeneration;
			migrated = true;
		}
	}

	if (safe && SplitStatsActiveFile < 0 && !migrated)
	{
		char v2Paths[SUSAMUNE_PB_FILE_COUNT][SUSAMUNE_PB_PATH_SIZE];
		struct SusamuneSplitStatsFileV2 *v2 = &SplitStatsFileScratch.v2;
		u32 selectedGeneration = 0;
		u32 selectedSchemaHash = SUSAMUNE_SPLIT_STATS_V2_SCHEMA_HASH;
		bool selected = false;

		_sprintf(v2Paths[0], "%s/moonshine_il_stats_v2_a.bin",
		         SusamuneCfgStoragePrefix());
		_sprintf(v2Paths[1], "%s/moonshine_il_stats_v2_b.bin",
		         SusamuneCfgStoragePrefix());
		for (fileIndex = 0; fileIndex < SUSAMUNE_PB_FILE_COUNT; fileIndex++)
		{
			enum PbReadResult readResult =
				ReadSplitStatsV2File(v2Paths[fileIndex], v2);
			if (readResult == PB_READ_UNSAFE)
			{
				safe = false;
				continue;
			}
			if (readResult != PB_READ_VALID)
				continue;
			if (selected && v2->generation == selectedGeneration)
			{
				if (memcmp(&v2->payload, &SplitStatsV2Selected,
				           sizeof(v2->payload)) != 0)
					safe = false;
				if (selectedSchemaHash ==
				        SUSAMUNE_SPLIT_STATS_PR7_SCHEMA_HASH &&
				    v2->schemaHash == SUSAMUNE_SPLIT_STATS_V2_SCHEMA_HASH)
				{
					memcpy(&SplitStatsV2Selected, &v2->payload,
					       sizeof(SplitStatsV2Selected));
					selectedSchemaHash = v2->schemaHash;
				}
				continue;
			}
			if (selected &&
			    !PbGenerationIsNewer(v2->generation, selectedGeneration))
				continue;
			memcpy(&SplitStatsV2Selected, &v2->payload,
			       sizeof(SplitStatsV2Selected));
			selectedGeneration = v2->generation;
			selectedSchemaHash = v2->schemaHash;
			selected = true;
		}
		if (safe && selected)
		{
			struct SusamuneSplitStatsPayloadV4 *v4Payload =
				&SplitStatsFileScratch.v4.payload;
			if (selectedSchemaHash == SUSAMUNE_SPLIT_STATS_PR7_SCHEMA_HASH)
				MigrateSplitStatsPr7(&SplitStatsV2Selected);
			ResetSplitStatsV4Payload(v4Payload);
			MigrateSplitStatsV2(v4Payload, &SplitStatsV2Selected);
			ResetSplitStatsV8Payload(&stats->payload);
			MigrateSplitStatsV4(&stats->payload, v4Payload);
			SplitStatsGeneration = selectedGeneration;
			migrated = true;
		}
	}

	if (safe && SplitStatsActiveFile < 0 && !migrated)
	{
		char v1Paths[SUSAMUNE_PB_FILE_COUNT][SUSAMUNE_PB_PATH_SIZE];
		struct SusamuneSplitStatsFileV1 *v1 = &SplitStatsFileScratch.v1;
		u32 selectedGeneration = 0;
		bool selected = false;

		_sprintf(v1Paths[0], "%s/moonshine_il_stats_v1_a.bin",
		         SusamuneCfgStoragePrefix());
		_sprintf(v1Paths[1], "%s/moonshine_il_stats_v1_b.bin",
		         SusamuneCfgStoragePrefix());
		for (fileIndex = 0; fileIndex < SUSAMUNE_PB_FILE_COUNT; fileIndex++)
		{
			enum PbReadResult readResult =
				ReadSplitStatsV1File(v1Paths[fileIndex], v1);
			if (readResult == PB_READ_UNSAFE)
			{
				safe = false;
				continue;
			}
			if (readResult != PB_READ_VALID)
				continue;
			if (selected && v1->generation == selectedGeneration)
			{
				if (memcmp(&v1->payload, &SplitStatsV1Selected,
				           sizeof(v1->payload)) != 0)
					safe = false;
				continue;
			}
			if (selected &&
			    !PbGenerationIsNewer(v1->generation, selectedGeneration))
				continue;
			memcpy(&SplitStatsV1Selected, &v1->payload,
			       sizeof(SplitStatsV1Selected));
			selectedGeneration = v1->generation;
			selected = true;
		}
		if (safe && selected)
		{
			struct SusamuneSplitStatsPayloadV4 *v4Payload =
				&SplitStatsFileScratch.v4.payload;
			ResetSplitStatsV4Payload(v4Payload);
			MigrateSplitStatsV1(v4Payload, &SplitStatsV1Selected);
			ResetSplitStatsV8Payload(&stats->payload);
			MigrateSplitStatsV4(&stats->payload, v4Payload);
			SplitStatsGeneration = selectedGeneration;
			migrated = true;
		}
	}

	SplitStatsAckSeq = 0;
	memset(stats->reserved, 0, sizeof(stats->reserved));
	memset(stats->tailPad, 0, sizeof(stats->tailPad));
	SplitStatsReady = safe;
	if (safe)
	{
		stats->flags |= SUSAMUNE_SPLIT_STATS_FLAG_WRITABLE;
		if (migrated)
			stats->flags |= SUSAMUNE_SPLIT_STATS_FLAG_MIGRATED;
	}
	else
	{
		ResetSplitStatsV8Payload(&stats->payload);
		dbgprintf("Susamune: split persistence disabled to preserve unreadable files\r\n");
	}
	return safe;
}


static const u16 SplitRouteFirst[132] = {
    0, 4, 7, 12, 16, 21, 24, 28, 32, 36, 38, 43,
    47, 49, 55, 59, 61, 65, 70, 75, 78, 80, 84, 86,
    90, 92, 95, 98, 104, 108, 110, 112, 118, 121, 123, 127,
    130, 134, 136, 138, 141, 146, 149, 152, 158, 161, 167, 170,
    173, 178, 182, 185, 190, 194, 196, 201, 204, 206, 210, 215,
    219, 221, 226, 230, 234, 238, 244, 249, 251, 257, 262, 265,
    269, 273, 277, 283, 287, 289, 293, 294, 295, 301, 305, 306,
    310, 315, 320, 326, 332, 336, 341, 347, 353, 356, 359, 365,
    370, 375, 377, 383, 388, 389, 393, 394, 399, 404, 406, 407,
    408, 410, 413, 414, 417, 418, 419, 421, 423, 424, 425, 426,
    428, 429, 430, 435, 440, 447, 453, 458, 465, 473, 480, 488,
};
static const u8 SplitRouteCount[132] = {
    4, 3, 5, 4, 5, 3, 4, 4, 4, 2, 5, 4,
    2, 6, 4, 2, 4, 5, 5, 3, 2, 4, 2, 4,
    2, 3, 3, 6, 4, 2, 2, 6, 3, 2, 4, 3,
    4, 2, 2, 3, 5, 3, 3, 6, 3, 6, 3, 3,
    5, 4, 3, 5, 4, 2, 5, 3, 2, 4, 5, 4,
    2, 5, 4, 4, 4, 6, 5, 2, 6, 5, 3, 4,
    4, 4, 6, 4, 2, 4, 1, 1, 6, 4, 1, 4,
    5, 5, 6, 6, 4, 5, 6, 6, 3, 3, 6, 5,
    5, 2, 6, 5, 1, 4, 1, 5, 5, 2, 1, 1,
    2, 3, 1, 3, 1, 1, 2, 2, 1, 1, 1, 2,
    1, 1, 5, 5, 7, 6, 5, 7, 8, 7, 8, 7,
};

static bool SplitStatsCurrentSchemaSupported(u32 schemaHash)
{
    return schemaHash == SUSAMUNE_SPLIT_STATS_SCHEMA_HASH;
}

static bool SplitStatsPayloadValid(
	const struct SusamuneSplitStatsPayload *payload)
{
	u32 region;
	u32 profile;
	u32 route;
	u32 segment;

	for (region = 0; region < SUSAMUNE_SPLIT_STATS_REGION_COUNT; region++)
	{
		for (route = 0; route < SUSAMUNE_SPLIT_STATS_ROUTE_COUNT; route++)
		{
			if (payload->routeStats[region][route].finishes >
			    payload->routeStats[region][route].attempts)
				return false;
		}
		for (segment = 0; segment < SUSAMUNE_SPLIT_STATS_SEGMENT_COUNT;
		     segment++)
			if (!SplitStatsQfValid(payload->bestQf[region][segment]))
				return false;

		for (profile = 0; profile < SUSAMUNE_SPLIT_STATS_PROFILE_COUNT;
		     profile++)
		{
			for (route = 0; route < SUSAMUNE_SPLIT_STATS_ROUTE_COUNT;
			     route++)
			{
				const u32 identity =
					payload->pbIdentityQf[region][profile][route];
				const u32 first = SplitRouteFirst[route];
				const u32 end = first + SplitRouteCount[route];
				if (!SplitStatsQfValid(identity))
					return false;
				for (segment = first; segment < end; segment++)
				{
					const u32 value =
						payload->pbQf[region][profile][segment];
					if (!SplitStatsQfValid(value))
						return false;
				}
			}
		}
	}
	return true;
}

static u32 SplitStatsChecksum(const struct SusamuneSplitStatsFile *file)
{
	const struct SusamuneSplitStatsPayload *payload = &file->payload;
	u32 hash = 2166136261u;
	u32 region;
	u32 profile;
	u32 route;
	u32 segment;

	hash = PbHashWord(hash, ((u32)file->version << 16) |
	                         ((u32)file->routeCount << 8) |
	                         file->regionCount);
	hash = PbHashWord(hash, ((u32)file->segmentCount << 16) |
	                         ((u32)file->profileCount << 8) |
	                         file->headerReserved);
	hash = PbHashWord(hash, file->payloadBytes);
	hash = PbHashWord(hash, file->schemaHash);
	hash = PbHashWord(hash, file->generation);
	for (region = 0; region < SUSAMUNE_SPLIT_STATS_REGION_COUNT; region++)
	{
		for (route = 0; route < SUSAMUNE_SPLIT_STATS_ROUTE_COUNT; route++)
		{
			const struct SusamuneSplitRouteStats *stats =
				&payload->routeStats[region][route];
			hash = PbHashWord(hash, stats->attempts);
			hash = PbHashWord(hash, stats->finishes);
			hash = PbHashWord(hash, stats->golds);
		}
		for (route = 0; route < SUSAMUNE_SPLIT_STATS_ROUTE_COUNT; route++)
			hash = PbHashWord(hash, payload->playedQf[region][route]);
		for (segment = 0; segment < SUSAMUNE_SPLIT_STATS_SEGMENT_COUNT;
		     segment++)
			hash = PbHashWord(hash, payload->bestQf[region][segment]);
		for (profile = 0; profile < SUSAMUNE_SPLIT_STATS_PROFILE_COUNT;
		     profile++)
		{
			for (route = 0; route < SUSAMUNE_SPLIT_STATS_ROUTE_COUNT;
			     route++)
				hash = PbHashWord(
					hash,
					payload->pbIdentityQf[region][profile][route]);
			for (segment = 0; segment < SUSAMUNE_SPLIT_STATS_SEGMENT_COUNT;
			     segment++)
				hash = PbHashWord(
					hash, payload->pbQf[region][profile][segment]);
		}
	}
	return hash;
}

static enum PbReadResult ReadSplitStatsFile(
	const char *path, struct SusamuneSplitStatsFile *file)
{
	FIL f;
	UINT read = 0;
	u32 size;
	u32 prefixSize = __builtin_offsetof(
		struct SusamuneSplitStatsFile, generation);
	int ret;
	int closeRet;

	ret = f_open_char(&f, path, FA_READ | FA_OPEN_EXISTING);
	if (ret == FR_NO_FILE || ret == FR_NO_PATH)
		return PB_READ_INVALID;
	if (ret != FR_OK)
		return PB_READ_UNSAFE;
	size = (u32)f_size(&f);
	if (size != sizeof(*file))
	{
		memset(file, 0, sizeof(*file));
		if (size >= prefixSize)
			ret = f_read(&f, file, prefixSize, &read);
		closeRet = f_close(&f);
		if (ret != FR_OK || closeRet != FR_OK ||
		    (size >= prefixSize && read != prefixSize))
			return PB_READ_UNSAFE;
		if (size >= prefixSize &&
		    file->magic == SUSAMUNE_SPLIT_STATS_FILE_MAGIC &&
		    (file->version != SUSAMUNE_SPLIT_STATS_VERSION ||
		     !SplitStatsCurrentSchemaSupported(file->schemaHash)))
			return PB_READ_UNSAFE;
		return PB_READ_INVALID;
	}
	ret = f_read(&f, file, sizeof(*file), &read);
	closeRet = f_close(&f);
	if (ret != FR_OK || read != sizeof(*file) || closeRet != FR_OK)
		return PB_READ_UNSAFE;
	if (file->magic == SUSAMUNE_SPLIT_STATS_FILE_MAGIC &&
	    file->version != SUSAMUNE_SPLIT_STATS_VERSION)
		return PB_READ_UNSAFE;
	if (file->magic == SUSAMUNE_SPLIT_STATS_FILE_MAGIC &&
	    file->version == SUSAMUNE_SPLIT_STATS_VERSION &&
	    !SplitStatsCurrentSchemaSupported(file->schemaHash))
		return PB_READ_UNSAFE;
	if (file->magic != SUSAMUNE_SPLIT_STATS_FILE_MAGIC ||
	    file->routeCount != SUSAMUNE_SPLIT_STATS_ROUTE_COUNT ||
	    file->segmentCount != SUSAMUNE_SPLIT_STATS_SEGMENT_COUNT ||
	    file->regionCount != SUSAMUNE_SPLIT_STATS_REGION_COUNT ||
	    file->profileCount != SUSAMUNE_SPLIT_STATS_PROFILE_COUNT ||
	    file->headerReserved != 0 ||
	    file->payloadBytes != sizeof(file->payload) ||
	    !SplitStatsCurrentSchemaSupported(file->schemaHash) ||
	    !SplitStatsBytesZero(file->reserved0, sizeof(file->reserved0)) ||
	    !SplitStatsBytesZero(file->reserved1, sizeof(file->reserved1)) ||
	    !SplitStatsBytesZero(file->tailPad, sizeof(file->tailPad)) ||
	    file->checksum != SplitStatsChecksum(file) ||
	    !SplitStatsPayloadValid(&file->payload))
		return PB_READ_INVALID;
	return PB_READ_VALID;
}

static void ResetSplitStatsPayload(struct SusamuneSplitStatsPayload *payload)
{
	memset(&payload->routeStats, 0, sizeof(payload->routeStats));
	memset(&payload->playedQf, 0, sizeof(payload->playedQf));
	memset(&payload->bestQf, 0xff,
	       sizeof(*payload) -
	           __builtin_offsetof(struct SusamuneSplitStatsPayload, bestQf));
}

static void InitSplitStatsDefaults(struct SusamuneSplitStatsCfg *stats)
{

	memset(stats, 0, sizeof(*stats));
	stats->magic = SUSAMUNE_SPLIT_STATS_MAGIC;
	stats->version = SUSAMUNE_SPLIT_STATS_VERSION;
	stats->routeCount = SUSAMUNE_SPLIT_STATS_ROUTE_COUNT;
	stats->segmentCount = SUSAMUNE_SPLIT_STATS_SEGMENT_COUNT;
	stats->regionCount = SUSAMUNE_SPLIT_STATS_REGION_COUNT;
	stats->profileCount = SUSAMUNE_SPLIT_STATS_PROFILE_COUNT;
	stats->payloadBytes = sizeof(stats->payload);
	stats->schemaHash = SUSAMUNE_SPLIT_STATS_SCHEMA_HASH;
	ResetSplitStatsPayload(&stats->payload);
}

// A segment survives only when both of its semantic endpoints are unchanged.
static const u16 SplitV8SegmentMap[495] = {
    0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11,
    12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23,
    24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35,
    0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 41, 0xffffu, 0xffffu, 0xffffu,
    0xffffu, 45, 46, 47, 48, 49, 50, 51, 52, 53, 54, 55,
    56, 0xffffu, 59, 60, 61, 62, 63, 64, 65, 66, 67, 68,
    69, 70, 71, 72, 73, 74, 0xffffu, 0xffffu, 0xffffu, 79, 80, 81,
    0xffffu, 0xffffu, 84, 85, 86, 87, 88, 89, 90, 91, 92, 93,
    94, 95, 96, 97, 98, 99, 100, 101, 102, 103, 104, 105,
    0xffffu, 0xffffu, 108, 109, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 111, 112,
    113, 114, 115, 116, 117, 118, 119, 120, 121, 122, 123, 124,
    125, 126, 127, 128, 0xffffu, 0xffffu, 131, 132, 133, 134, 135, 136,
    137, 138, 139, 140, 141, 142, 143, 144, 145, 146, 147, 148,
    149, 150, 151, 152, 153, 154, 155, 156, 157, 158, 159, 160,
    161, 162, 0xffffu, 0xffffu, 0xffffu, 166, 167, 168, 169, 170, 171, 172,
    173, 174, 175, 176, 177, 178, 179, 180, 181, 182, 183, 184,
    185, 186, 187, 188, 189, 190, 191, 192, 193, 194, 195, 196,
    0xffffu, 0xffffu, 199, 200, 201, 202, 203, 204, 205, 206, 207, 208,
    209, 210, 211, 212, 213, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu,
    0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu,
    0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu,
    0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu,
    0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu,
    0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu,
    0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 231, 232, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu,
    0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 235, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu,
    0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu,
    0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu,
    0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu,
    0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu,
    0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu,
    0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu,
    0xffffu, 0xffffu, 0xffffu, 0xffffu, 253, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 255, 0xffffu, 0xffffu,
    0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 259, 260,
    0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 263, 0xffffu, 0xffffu, 0xffffu, 265, 266, 0xffffu,
    0xffffu, 0xffffu, 0xffffu, 269, 270, 271, 0xffffu, 0xffffu, 273, 274, 0xffffu, 0xffffu,
    0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu,
    0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu,
    0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu,
    0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu,
    0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu, 0xffffu,
    0xffffu, 0xffffu, 0xffffu,
};
static const u8 SplitV8RouteUnchanged[132] = {
    1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0,
    0, 1, 1, 1, 0, 1, 1, 1, 0, 0, 0, 1,
    1, 1, 1, 1, 1, 0, 1, 0, 1, 1, 1, 1,
    1, 1, 0, 1, 1, 1, 1, 1, 1, 1, 1, 0,
    1, 1, 1, 1, 1, 1, 1, 1, 0, 1, 1, 1,
    1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 1, 1, 0, 0, 1, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 1, 0, 1, 0, 0, 0, 1, 1,
    0, 0, 1, 0, 1, 1, 0, 0, 1, 1, 1, 0,
    1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
};

static void MigrateSplitStatsV8(struct SusamuneSplitStatsPayload *dst,
    const struct SusamuneSplitStatsPayloadV8 *src)
{
    u32 region, profile, route, segment;
    ResetSplitStatsPayload(dst);
    for (region = 0; region < SUSAMUNE_SPLIT_STATS_REGION_COUNT; region++)
    {
        for (route = 0; route < SUSAMUNE_SPLIT_STATS_ROUTE_COUNT; route++)
        {
            dst->routeStats[region][route] = src->routeStats[region][route];
            dst->playedQf[region][route] = src->playedQf[region][route];
            if (!SplitV8RouteUnchanged[route])
                dst->routeStats[region][route].golds = 0;
            for (profile = 0; profile < SUSAMUNE_SPLIT_STATS_PROFILE_COUNT; profile++)
                dst->pbIdentityQf[region][profile][route] =
                    src->pbIdentityQf[region][profile][route];
        }
        for (segment = 0; segment < SUSAMUNE_SPLIT_STATS_SEGMENT_COUNT; segment++)
        {
            const u32 previous = SplitV8SegmentMap[segment];
            if (previous == 0xffffu) continue;
            dst->bestQf[region][segment] = src->bestQf[region][previous];
            for (profile = 0; profile < SUSAMUNE_SPLIT_STATS_PROFILE_COUNT; profile++)
                dst->pbQf[region][profile][segment] =
                    src->pbQf[region][profile][previous];
        }
    }
}

static void SplitStatsCurrentPaths(void)
{
    _sprintf(SplitStatsPaths[0], "%s/moonshine_il_stats_v9_a.bin",
             SusamuneCfgStoragePrefix());
    _sprintf(SplitStatsPaths[1], "%s/moonshine_il_stats_v9_b.bin",
             SusamuneCfgStoragePrefix());
}

static bool InitSplitStatsFiles(struct SusamuneSplitStatsCfg *stats)
{
    struct SusamuneSplitStatsFile *file = &SplitStatsFileScratch.current;
    u32 fileIndex;
    bool safe = true;
    bool migrated = false;

    InitSplitStatsDefaults(stats);
    SplitStatsCurrentPaths();
    SplitStatsGeneration = 0;
    SplitStatsActiveFile = -1;
    for (fileIndex = 0; fileIndex < SUSAMUNE_PB_FILE_COUNT; fileIndex++)
    {
        const enum PbReadResult readResult =
            ReadSplitStatsFile(SplitStatsPaths[fileIndex], file);
        if (readResult == PB_READ_UNSAFE)
        {
            safe = false;
            continue;
        }
        if (readResult != PB_READ_VALID) continue;
        if (SplitStatsActiveFile >= 0 && file->generation == SplitStatsGeneration)
        {
            if (memcmp(&file->payload, &stats->payload, sizeof(file->payload)) != 0)
                safe = false;
            continue;
        }
        if (SplitStatsActiveFile >= 0 &&
            !PbGenerationIsNewer(file->generation, SplitStatsGeneration)) continue;
        memcpy(&stats->payload, &file->payload, sizeof(stats->payload));
        SplitStatsGeneration = file->generation;
        SplitStatsActiveFile = (s32)fileIndex;
    }
    if (safe && SplitStatsActiveFile < 0)
    {
        struct SusamuneSplitStatsCfgV8 *legacy = SUSAMUNE_SPLIT_STATS_V8_PHYS_PTR;
        safe = InitSplitStatsV8Files(legacy);
        if (safe && (SplitStatsActiveFile >= 0 ||
                     (legacy->flags & SUSAMUNE_SPLIT_STATS_FLAG_MIGRATED)))
        {
            MigrateSplitStatsV8(&stats->payload, &legacy->payload);
            migrated = true;
        }
        SplitStatsActiveFile = -1;
        SplitStatsCurrentPaths();
    }
    SplitStatsAckSeq = 0;
    SplitStatsReady = safe;
    if (safe)
    {
        stats->flags = SUSAMUNE_SPLIT_STATS_FLAG_WRITABLE;
        if (migrated) stats->flags |= SUSAMUNE_SPLIT_STATS_FLAG_MIGRATED;
    }
    else
    {
        ResetSplitStatsPayload(&stats->payload);
        dbgprintf("Susamune: split persistence disabled to preserve unreadable files\r\n");
    }
    return safe;
}

static int WriteSplitStatsFile(const struct SusamuneSplitStatsCfg *stats)
{
	struct SusamuneSplitStatsFile *file = &SplitStatsFileScratch.current;
	FIL f;
	UINT wrote = 0;
	u32 target = SplitStatsActiveFile == 0 ? 1u : 0u;
	int ret;
	int syncRet;
	int closeRet;

	if (stats->magic != SUSAMUNE_SPLIT_STATS_MAGIC ||
	    stats->version != SUSAMUNE_SPLIT_STATS_VERSION ||
	    stats->routeCount != SUSAMUNE_SPLIT_STATS_ROUTE_COUNT ||
	    stats->segmentCount != SUSAMUNE_SPLIT_STATS_SEGMENT_COUNT ||
	    stats->regionCount != SUSAMUNE_SPLIT_STATS_REGION_COUNT ||
	    stats->profileCount != SUSAMUNE_SPLIT_STATS_PROFILE_COUNT ||
	    stats->headerReserved != 0 ||
	    stats->payloadBytes != sizeof(stats->payload) ||
	    stats->schemaHash != SUSAMUNE_SPLIT_STATS_SCHEMA_HASH ||
	    !SplitStatsBytesZero(stats->reserved, sizeof(stats->reserved)) ||
	    !SplitStatsBytesZero(stats->tailPad, sizeof(stats->tailPad)) ||
	    !SplitStatsPayloadValid(&stats->payload))
		return FR_INVALID_PARAMETER;

	memset(file, 0, sizeof(*file));
	file->magic = SUSAMUNE_SPLIT_STATS_FILE_MAGIC;
	file->version = SUSAMUNE_SPLIT_STATS_VERSION;
	file->routeCount = SUSAMUNE_SPLIT_STATS_ROUTE_COUNT;
	file->regionCount = SUSAMUNE_SPLIT_STATS_REGION_COUNT;
	file->segmentCount = SUSAMUNE_SPLIT_STATS_SEGMENT_COUNT;
	file->profileCount = SUSAMUNE_SPLIT_STATS_PROFILE_COUNT;
	file->headerReserved = 0;
	file->payloadBytes = sizeof(file->payload);
	file->schemaHash = SUSAMUNE_SPLIT_STATS_SCHEMA_HASH;
	file->generation = SplitStatsGeneration + 1;
	memcpy(&file->payload, &stats->payload, sizeof(file->payload));
	file->checksum = SplitStatsChecksum(file);

	ret = f_open_char(&f, SplitStatsPaths[target],
	                  FA_WRITE | FA_CREATE_ALWAYS);
	if (ret != FR_OK)
		return ret;
	ret = f_write(&f, file, sizeof(*file), &wrote);
	if (ret == FR_OK && wrote != sizeof(*file))
		ret = FR_DISK_ERR;
	syncRet = f_sync(&f);
	if (ret == FR_OK && syncRet != FR_OK)
		ret = syncRet;
	closeRet = f_close(&f);
	if (ret == FR_OK && closeRet != FR_OK)
		ret = closeRet;

	if (ret == FR_OK)
	{
		SplitStatsGeneration = file->generation;
		SplitStatsActiveFile = (s32)target;
	}
	return ret;
}

// ---------------------------------------------------------------------
// Parsing
// ---------------------------------------------------------------------

static bool IsSpace(char c)
{
	return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static char *SkipIniPrefix(char *s)
{
	while (*s && IsSpace(*s))
		s++;
	if ((u8)s[0] == 0xEF && (u8)s[1] == 0xBB && (u8)s[2] == 0xBF)
	{
		s += 3;
		while (*s && IsSpace(*s))
			s++;
	}
	return s;
}

// Trim in place for parsing. Copy-through uses the unmodified source bytes.
static char *Trim(char *s)
{
	char *end;
	s = SkipIniPrefix(s);

	end = s + strlen(s);
	while (end > s && IsSpace(end[-1]))
		end--;
	*end = '\0';

	return s;
}

// Parse an unsigned decimal. Returns false on anything that is not all digits,
// so a typo in a hand-edited ini leaves the mod's default in place rather than
// silently applying a garbage value.
static bool ParseU8(const char *s, u8 *out)
{
	u32 v = 0;

	if (*s == '\0')
		return false;

	for (; *s; s++)
	{
		if (*s < '0' || *s > '9')
			return false;
		v = v * 10 + (u32)(*s - '0');
		if (v > 254)  /* 0xFF is reserved for SUSAMUNE_CFG_UNSET */
			return false;
	}

	*out = (u8)v;
	return true;
}

static bool ParseU16(const char *s, u16 *out)
{
	u32 v = 0;

	if (*s == '\0')
		return false;
	for (; *s; s++)
	{
		if (*s < '0' || *s > '9')
			return false;
		v = v * 10 + (u32)(*s - '0');
		if (v > 65534)  /* 0xFFFF is the unset sentinel */
			return false;
	}
	*out = (u16)v;
	return true;
}

static s32 FindSettingKey(const char *key)
{
	u32 i;

	for (i = 0; i < SETTING_KEY_COUNT; i++)
	{
		if (strcmp(key, SettingKeys[i]) == 0)
			return (s32)i;
	}
	return -1;
}

static s32 FindBindKey(const char *key)
{
	u32 i;

	for (i = 0; i < BIND_KEY_COUNT; i++)
	{
		if (strcmp(key, BindKeys[i]) == 0)
			return (s32)i;
	}
	return -1;
}

static char LowerChar(char c)
{
	return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

// Length-delimited, case-insensitive compare against a NUL-terminated token,
// so the file may spell buttons "dup" or "DUp" interchangeably.
static bool TokenEquals(const char *s, u32 len, const char *token)
{
	u32 i;

	for (i = 0; i < len; i++)
	{
		if (token[i] == '\0' || LowerChar(s[i]) != LowerChar(token[i]))
			return false;
	}
	return token[len] == '\0';
}

// Parse "X+DUp" into a button mask. Returns false on any unrecognised token, so
// a typo leaves the mod's compiled-in default in place rather than silently
// producing a half-bind. The literal "none" (and an empty value) is a valid
// unbound entry.
static bool ParseBindMask(const char *s, u16 *out)
{
	u16 mask = 0;

	if (*s == '\0' || TokenEquals(s, (u32)strlen(s), SUSAMUNE_BIND_NONE_TOKEN))
	{
		*out = 0;
		return true;
	}

	while (*s)
	{
		const char *end = s;
		u32         len;
		u32         i;
		bool        found = false;

		while (*end && *end != SUSAMUNE_BIND_SEPARATOR)
			end++;
		len = (u32)(end - s);

		for (i = 0; i < BIND_BUTTON_COUNT; i++)
		{
			if (TokenEquals(s, len, BindButtons[i].token))
			{
				mask |= BindButtons[i].bit;
				found = true;
				break;
			}
		}
		if (!found)
			return false;

		s = (*end == SUSAMUNE_BIND_SEPARATOR) ? end + 1 : end;
	}

	*out = mask;
	return true;
}

// Which section the parser is currently inside. Anything that is not one of
// this version's six sections -- [nintendont], or another version's settings --
// is SECTION_OTHER and left alone.
enum IniSection {
	SECTION_OTHER,
	SECTION_SETTINGS,
	SECTION_BINDS,
	SECTION_INPUT_DISPLAY,
	SECTION_METADATA_DISPLAY,
	SECTION_QFT_DISPLAY,
	SECTION_CREATION
};

static enum IniSection ClassifySection(const char *name)
{
	if (strcmp(name, SettingsSection) == 0)
		return SECTION_SETTINGS;
	if (strcmp(name, BindsSection) == 0)
		return SECTION_BINDS;
	if (strcmp(name, InputDisplaySection) == 0)
		return SECTION_INPUT_DISPLAY;
	if (strcmp(name, MetadataDisplaySection) == 0)
		return SECTION_METADATA_DISPLAY;
	if (strcmp(name, QftDisplaySection) == 0)
		return SECTION_QFT_DISPLAY;
	if (strcmp(name, CreationSection) == 0)
		return SECTION_CREATION;
	return SECTION_OTHER;
}

static void ApplyInputDisplayKey(struct SusamuneInputDisplayCfg *cfg,
				 const char *key, const char *text)
{
	u8  v8;
	u16 v16;

	if (strcmp(key, "x") == 0)
	{
		if (ParseU16(text, &v16)) cfg->x = v16;
	}
	else if (strcmp(key, "y") == 0)
	{
		if (ParseU16(text, &v16)) cfg->y = v16;
	}
	else if (ParseU8(text, &v8))
	{
		if (strcmp(key, "start_visible") == 0) cfg->startVisible = v8;
		else if (strcmp(key, "scale") == 0) cfg->scale = v8;
		else if (strcmp(key, "background_r") == 0) cfg->bgR = v8;
		else if (strcmp(key, "background_g") == 0) cfg->bgG = v8;
		else if (strcmp(key, "background_b") == 0) cfg->bgB = v8;
		else if (strcmp(key, "background_alpha") == 0) cfg->bgA = v8;
		else if (strcmp(key, "brightness") == 0) cfg->brightness = v8;
		else if (strcmp(key, "value_mode") == 0) cfg->valueMode = v8;
		else if (strcmp(key, "value_source") == 0) cfg->valueSource = v8;
		else if (strcmp(key, "value_position") == 0) cfg->valuePlacement = v8;
	}
}

static void CopyMetadataFormat(char *dst, const char *src)
{
	u32 i = 0;

	while (i + 1 < SUSAMUNE_METADATA_FORMAT_SIZE && src[i])
	{
		dst[i] = src[i];
		i++;
	}
	dst[i] = '\0';
}

static void ApplyMetadataDisplayKey(struct SusamuneMetadataDisplayCfg *cfg,
				    const char *key, const char *text)
{
	u8  v8;
	u16 v16;

	if (strcmp(key, "format") == 0)
	{
		CopyMetadataFormat(cfg->format, text);
	}
	else if (strcmp(key, "x") == 0)
	{
		if (ParseU16(text, &v16)) cfg->x = v16;
	}
	else if (strcmp(key, "y") == 0)
	{
		if (ParseU16(text, &v16)) cfg->y = v16;
	}
	else if (strcmp(key, "fields") == 0)
	{
		if (ParseU16(text, &v16)) cfg->fieldMask = v16;
	}
	else if (ParseU8(text, &v8))
	{
		if (strcmp(key, "start_visible") == 0) cfg->startVisible = v8;
		else if (strcmp(key, "scale") == 0) cfg->scale = v8;
		else if (strcmp(key, "label_mode") == 0) cfg->labelMode = v8;
		else if (strcmp(key, "background_alpha") == 0) cfg->backgroundAlpha = v8;
	}
}

static bool ParseQftU8(const char *s, u8 *out)
{
	u32 v = 0;

	if (*s == '\0')
		return false;
	for (; *s; s++)
	{
		if (*s < '0' || *s > '9')
			return false;
		v = v * 10 + (u32)(*s - '0');
		if (v > 255)
			return false;
	}
	*out = (u8)v;
	return true;
}

static bool ParseQftRgb(const char *s, u8 out[3])
{
	u32 channel;

	for (channel = 0; channel < 3; channel++)
	{
		u32 v = 0;
		bool any = false;

		while (*s == ' ' || *s == '\t') s++;
		while (*s >= '0' && *s <= '9')
		{
			any = true;
			v = v * 10 + (u32)(*s++ - '0');
			if (v > 255) return false;
		}
		if (!any) return false;
		out[channel] = (u8)v;
		while (*s == ' ' || *s == '\t') s++;
		if (channel < 2)
		{
			if (*s++ != ',') return false;
		}
	}
	return *s == '\0';
}

static void ApplyInputStyleKey(struct SusamuneInputStyleCfg *cfg,
			       const char *key, const char *text)
{
	u8 value;
	u8 rgb[3];
	u32 i;

	if (strcmp(key, "element_alpha") == 0 && ParseQftU8(text, &value))
	{
		cfg->elementOpacity = value;
		cfg->present |= SUSAMUNE_INPUT_STYLE_OPACITY;
		return;
	}
	if (strcmp(key, "padding") == 0 && ParseQftU8(text, &value))
	{
		cfg->padding = value;
		cfg->present |= SUSAMUNE_INPUT_STYLE_PADDING;
		return;
	}
	for (i = 0; i < SUSAMUNE_INPUT_COLOR_COUNT; i++)
	{
		if (strcmp(key, InputColorKeys[i]) == 0 && ParseQftRgb(text, rgb))
		{
			cfg->rgb[i][0] = rgb[0];
			cfg->rgb[i][1] = rgb[1];
			cfg->rgb[i][2] = rgb[2];
			cfg->present |= SUSAMUNE_INPUT_STYLE_COLOR(i);
			return;
		}
	}
}

static void ApplyQftDisplayKey(struct SusamuneQftDisplayCfg *cfg,
			       const char *key, const char *text)
{
	u8  v8;
	u16 v16;
	u32 i;
	u8  rgb[3];

    if (strcmp(key, "section_history_style") == 0 && ParseQftU8(text, &v8) && v8 < 96) {
        cfg->reservedV1[7] = v8; cfg->reservedV1[8] = 0x48;
        return;
    }
	if (strcmp(key, "gradient_stops") == 0 && ParseQftU8(text, &v8) && v8 <= 5)
	{
		cfg->reserved[0] = v8;
		cfg->reserved[1] = 0x47;
		return;
	}

	if (strlen(key) == 10 && memcmp(key, "text_", 5) == 0 &&
	    key[5] >= '1' && key[5] <= '9' && strcmp(key + 6, "_rgb") == 0 &&
	    ParseQftRgb(text, rgb))
	{
		i = (u32)(key[5] - '1');
		cfg->textRgb[i][0] = rgb[0];
		cfg->textRgb[i][1] = rgb[1];
		cfg->textRgb[i][2] = rgb[2];
		cfg->slotPresent |= SUSAMUNE_QFT_DISPLAY_SLOT(i);
		return;
	}

	if (strcmp(key, "x") == 0)
	{
		if (ParseU16(text, &v16))
		{
			cfg->x = v16;
			cfg->present |= SUSAMUNE_QFT_DISPLAY_X;
		}
	}
	else if (strcmp(key, "y") == 0)
	{
		if (ParseU16(text, &v16))
		{
			cfg->y = v16;
			cfg->present |= SUSAMUNE_QFT_DISPLAY_Y;
		}
	}
	else if (ParseQftU8(text, &v8))
	{
		if (strcmp(key, "scale") == 0)
		{
			cfg->scale = v8;
			cfg->present |= SUSAMUNE_QFT_DISPLAY_SCALE;
		}
		else if (strcmp(key, "text_r") == 0)
		{
			cfg->textR = v8;
			cfg->present |= SUSAMUNE_QFT_DISPLAY_TEXT_R;
		}
		else if (strcmp(key, "text_g") == 0)
		{
			cfg->textG = v8;
			cfg->present |= SUSAMUNE_QFT_DISPLAY_TEXT_G;
		}
		else if (strcmp(key, "text_b") == 0)
		{
			cfg->textB = v8;
			cfg->present |= SUSAMUNE_QFT_DISPLAY_TEXT_B;
		}
		else if (strcmp(key, "text_alpha") == 0)
		{
			cfg->textA = v8;
			cfg->present |= SUSAMUNE_QFT_DISPLAY_TEXT_A;
		}
		else if (strcmp(key, "background_r") == 0)
		{
			cfg->bgR = v8;
			cfg->present |= SUSAMUNE_QFT_DISPLAY_BG_R;
		}
		else if (strcmp(key, "background_g") == 0)
		{
			cfg->bgG = v8;
			cfg->present |= SUSAMUNE_QFT_DISPLAY_BG_G;
		}
		else if (strcmp(key, "background_b") == 0)
		{
			cfg->bgB = v8;
			cfg->present |= SUSAMUNE_QFT_DISPLAY_BG_B;
		}
		else if (strcmp(key, "background_alpha") == 0)
		{
			cfg->bgA = v8;
			cfg->present |= SUSAMUNE_QFT_DISPLAY_BG_A;
		}
		else if (strcmp(key, "text_brightness") == 0 ||
		         strcmp(key, "brightness") == 0)
		{
			cfg->textBrightness = v8;
			cfg->present |= SUSAMUNE_QFT_DISPLAY_TEXT_BRIGHTNESS;
		}
		else if (strcmp(key, "padding") == 0)
		{
			cfg->padding = v8;
			cfg->present |= SUSAMUNE_QFT_DISPLAY_PADDING;
		}
		else if (strcmp(key, "leading_zero") == 0)
		{
			cfg->leadingZero = v8;
			cfg->present |= SUSAMUNE_QFT_DISPLAY_LEADING_ZERO;
		}
	}
}

static void ApplyMenuColourKey(const char *key, const char *text) {
    struct MoonshineMenuPalette *p = MOONSHINE_MENU_PALETTE_PHYS_PTR;
    u16 mask; u32 i; u8 rgb[3];
    if (strcmp(key, "menu_colours_custom") == 0) {
        // All sixteen custom roles is a valid mask, not the settings unset marker.
        if (strcmp(text,"65535") == 0) p->custom=0xFFFF;
        else if (ParseU16(text,&mask)) p->custom=mask;
    }
    for (i=0; i<MENU_COLOUR_COUNT; ++i)
        if (strcmp(key, MenuColourKeys[i]) == 0 && ParseQftRgb(text, rgb)) memcpy(p->rgb[i],rgb,3);
}

static bool ParseMetadataRgbKey(const char *key, u32 *slot)
{
	u32 value = 0;
	const char *p;

	if (memcmp(key, "char_", 5) != 0)
		return false;
	p = key + 5;
	if (*p < '0' || *p > '9')
		return false;
	while (*p >= '0' && *p <= '9')
	{
		value = value * 10 + (u32)(*p++ - '0');
		if (value > SUSAMUNE_METADATA_STYLE_TEXT_SLOTS)
			return false;
	}
	if (value == 0 || strcmp(p, "_rgb") != 0)
		return false;
	*slot = value - 1;
	return true;
}

static void ApplyMetadataStyleKey(struct SusamuneMetadataStyleCfg *cfg,
				  const char *key, const char *text)
{
	u8 rgb[3];
	u8 v8;
	u32 slot;

	if (strcmp(key, "field_order") == 0)
	{
		u8 bytes[8];
		u32 i;
		if (strlen(text) != sizeof(bytes) * 2u)
			return;
		for (i = 0; i < sizeof(bytes) * 2u; ++i)
		{
			const char c = text[i];
			u8 nibble;
			if (c >= '0' && c <= '9') nibble = c - '0';
			else if (c >= 'a' && c <= 'f') nibble = c - 'a' + 10;
			else if (c >= 'A' && c <= 'F') nibble = c - 'A' + 10;
			else return;
			if (i & 1u) bytes[i / 2] |= nibble;
			else bytes[i / 2] = nibble << 4;
		}
		memcpy(&cfg->reserved0[6], bytes, sizeof(bytes));
		return;
	}
	if (ParseMetadataRgbKey(key, &slot) && ParseQftRgb(text, rgb))
	{
		cfg->textRgb[slot][0] = rgb[0];
		cfg->textRgb[slot][1] = rgb[1];
		cfg->textRgb[slot][2] = rgb[2];
		cfg->slotPresent[slot >> 3] |= (u8)(1u << (slot & 7));
		return;
	}
	if (!ParseQftU8(text, &v8))
		return;

	if (strcmp(key, "text_r") == 0)
	{
		cfg->textR = v8;
		cfg->present |= SUSAMUNE_METADATA_STYLE_TEXT_R;
	}
	else if (strcmp(key, "text_g") == 0)
	{
		cfg->textG = v8;
		cfg->present |= SUSAMUNE_METADATA_STYLE_TEXT_G;
	}
	else if (strcmp(key, "text_b") == 0)
	{
		cfg->textB = v8;
		cfg->present |= SUSAMUNE_METADATA_STYLE_TEXT_B;
	}
	else if (strcmp(key, "text_alpha") == 0)
	{
		cfg->textA = v8;
		cfg->present |= SUSAMUNE_METADATA_STYLE_TEXT_A;
	}
	else if (strcmp(key, "background_r") == 0)
	{
		cfg->bgR = v8;
		cfg->present |= SUSAMUNE_METADATA_STYLE_BG_R;
	}
	else if (strcmp(key, "background_g") == 0)
	{
		cfg->bgG = v8;
		cfg->present |= SUSAMUNE_METADATA_STYLE_BG_G;
	}
	else if (strcmp(key, "background_b") == 0)
	{
		cfg->bgB = v8;
		cfg->present |= SUSAMUNE_METADATA_STYLE_BG_B;
	}
	else if (strcmp(key, "background_alpha") == 0)
	{
		cfg->bgA = v8;
		cfg->present |= SUSAMUNE_METADATA_STYLE_BG_A;
	}
	else if (strcmp(key, "text_brightness") == 0 || strcmp(key, "brightness") == 0)
	{
		cfg->textBrightness = v8;
		cfg->present |= SUSAMUNE_METADATA_STYLE_BRIGHTNESS;
	}
	else if (strcmp(key, "padding") == 0)
	{
		cfg->padding = v8;
		cfg->present |= SUSAMUNE_METADATA_STYLE_PADDING;
	}
	else if (strcmp(key, "field_gap") == 0 && v8 <= 32)
	{
		cfg->reserved0[0] = v8;
		cfg->present |= SUSAMUNE_METADATA_STYLE_FIELD_GAP;
	}
	else if (strcmp(key, "row_gap") == 0 && v8 <= 16)
	{
		cfg->reserved0[1] = v8;
		cfg->present |= SUSAMUNE_METADATA_STYLE_ROW_GAP;
	}
	else if (strcmp(key, "columns") == 0 && v8 <= 19)
	{
		cfg->reserved0[2] = v8;
		cfg->present |= SUSAMUNE_METADATA_STYLE_COLUMNS;
	}
	else if (strcmp(key, "compact") == 0 && v8 <= 1)
	{
		cfg->reserved0[3] = v8;
		cfg->present |= SUSAMUNE_METADATA_STYLE_COMPACT;
	}
	else if (strcmp(key, "value_gap") == 0 && v8 <= 32)
	{
		cfg->reserved0[4] = v8;
		cfg->present |= SUSAMUNE_METADATA_STYLE_VALUE_GAP;
	}
	else if (strcmp(key,"extra_fields") == 0) {cfg->reserved0[5]=v8;cfg->present|=SUSAMUNE_METADATA_STYLE_EXTRA_FIELDS;}
}

static bool ParseCreationWordKey(const char *key, u32 *word, const char **field)
{
	if (memcmp(key, "word", 4) != 0 || key[4] < '1' || key[4] > '3' ||
	    key[5] != '_')
		return false;
	*word = (u32)(key[4] - '1');
	*field = key + 6;
	return true;
}

static bool ParseCreationCharKey(const char *field, u32 *slot)
{
	u32 value = 0;
	const char *p;

	if (memcmp(field, "char_", 5) != 0)
		return false;
	p = field + 5;
	if (*p < '0' || *p > '9')
		return false;
	while (*p >= '0' && *p <= '9')
	{
		value = value * 10 + (u32)(*p++ - '0');
		if (value > SUSAMUNE_CREATION_WORD_CHARS)
			return false;
	}
	if (value == 0 || strcmp(p, "_rgb") != 0)
		return false;
	*slot = value - 1;
	return true;
}

static void ApplyCreationKey(struct SusamuneCreationCfg *cfg,
	                         const char *key, const char *text)
{
	u8 rgb[3];
	u8 v8;
	u16 v16;
	u32 i;
	u32 word;
	u32 slot;
	const char *field;

	if (strcmp(key, "native_timer_gradient_stops") == 0 && ParseQftU8(text, &v8) && v8 <= 6)
	{
		cfg->reservedAchievement0 = 0xd0 | v8;
		return;
	}

	for (i = 0; i < SUSAMUNE_CREATION_COLOR_COUNT; i++)
	{
		if (strcmp(key, CreationColorKeys[i]) == 0 && ParseQftRgb(text, rgb))
		{
			cfg->rgb[i][0] = rgb[0];
			cfg->rgb[i][1] = rgb[1];
			cfg->rgb[i][2] = rgb[2];
			cfg->colorPresent |= SUSAMUNE_CREATION_COLOR(i);
			return;
		}
	}
	if ((strcmp(key, "health_rgb") == 0 || strcmp(key, "air_rgb") == 0) &&
	    ParseQftRgb(text, rgb))
	{
		const u32 health = strcmp(key, "air_rgb") == 0;
		memcpy(cfg->healthRgb[health], rgb, 3);
		cfg->healthStyleMagic = SUSAMUNE_CREATION_HEALTH_STYLE_MAGIC;
		cfg->colorPresent |= SUSAMUNE_CREATION_COLOR(SUSAMUNE_CREATION_HEALTH_COLOR + health);
		return;
	}
	if (strcmp(key, "show_timer_label") == 0 && ParseQftU8(text, &v8))
	{
		cfg->timerLabelVisible = v8 ? 1 : 0;
		cfg->timerLabelVisiblePresent = 1;
		return;
	}
	if (strcmp(key, "recent_ils_x") == 0 && ParseU16(text, &v16))
	{
		cfg->recentIlX = v16;
		cfg->recentIlPositionPresent = 1;
		return;
	}
	if (strcmp(key, "recent_ils_y") == 0 && ParseU16(text, &v16))
	{
		cfg->recentIlY = v16;
		cfg->recentIlPositionPresent = 1;
		return;
	}
	if (strcmp(key, "recent_ils_scale") == 0 && ParseQftU8(text, &v8))
	{
		cfg->recentIlScale = v8;
		cfg->recentIlPositionPresent = 1;
		return;
	}
	if (strcmp(key, "recent_ils_text_rgb") == 0 && ParseQftRgb(text, rgb))
	{
		cfg->recentIlTextRgb[0] = rgb[0];
		cfg->recentIlTextRgb[1] = rgb[1];
		cfg->recentIlTextRgb[2] = rgb[2];
		return;
	}
	if (strcmp(key, "recent_ils_background_rgb") == 0 && ParseQftRgb(text, rgb))
	{
		cfg->recentIlBgR = rgb[0];
		cfg->recentIlBgG = rgb[1];
		cfg->recentIlBgB = rgb[2];
		return;
	}
	if (strcmp(key, "recent_ils_text_alpha") == 0 && ParseQftU8(text, &v8))
	{
		cfg->recentIlTextA = v8;
		return;
	}
	if (strcmp(key, "recent_ils_background_alpha") == 0 &&
	    ParseQftU8(text, &v8))
	{
		cfg->recentIlBgA = v8;
		return;
	}
	if (strcmp(key, "recent_ils_text_brightness") == 0 &&
	    ParseQftU8(text, &v8))
	{
		cfg->recentIlTextBrightness = v8;
		return;
	}
	if (strcmp(key, "recent_ils_padding") == 0 && ParseQftU8(text, &v8))
	{
		cfg->recentIlPadding = v8;
		return;
	}
	if (strcmp(key, "savestate_feedback_x") == 0 && ParseU16(text, &v16))
	{
		cfg->savestateX = v16;
		return;
	}
	if (strcmp(key, "savestate_feedback_y") == 0 && ParseU16(text, &v16))
	{
		cfg->savestateY = v16;
		return;
	}
	if (strcmp(key, "savestate_feedback_scale") == 0 &&
	    ParseQftU8(text, &v8))
	{
		cfg->savestateScale = v8;
		return;
	}
	if (strcmp(key, "savestate_feedback_text_rgb") == 0 &&
	    ParseQftRgb(text, rgb))
	{
		cfg->savestateTextRgb[0] = rgb[0];
		cfg->savestateTextRgb[1] = rgb[1];
		cfg->savestateTextRgb[2] = rgb[2];
		return;
	}
	if (strcmp(key, "savestate_feedback_text_alpha") == 0 &&
	    ParseQftU8(text, &v8))
	{
		cfg->savestateTextA = v8;
		return;
	}
	if (strcmp(key, "savestate_feedback_background_rgb") == 0 &&
	    ParseQftRgb(text, rgb))
	{
		cfg->savestateBgR = rgb[0];
		cfg->savestateBgG = rgb[1];
		cfg->savestateBgB = rgb[2];
		return;
	}
	if (strcmp(key, "savestate_feedback_background_alpha") == 0 &&
	    ParseQftU8(text, &v8))
	{
		cfg->savestateBgA = v8;
		return;
	}
	if (strcmp(key, "savestate_feedback_text_brightness") == 0 &&
	    ParseQftU8(text, &v8))
	{
		cfg->savestateTextBrightness = v8;
		return;
	}
	if (strcmp(key, "savestate_feedback_padding") == 0 &&
	    ParseQftU8(text, &v8))
	{
		cfg->savestatePadding = v8;
		return;
	}
	if (strcmp(key, "achievement_popup_x") == 0 && ParseU16(text, &v16))
	{
		cfg->achievementX = v16;
		return;
	}
	if (strcmp(key, "achievement_popup_y") == 0 && ParseU16(text, &v16))
	{
		cfg->achievementY = v16;
		return;
	}
	if (strcmp(key, "achievement_popup_scale") == 0 &&
	    ParseQftU8(text, &v8))
	{
		cfg->achievementScale = v8;
		return;
	}
	if (strcmp(key, "stage_session_counter_x") == 0 &&
	    ParseU16(text, &v16))
	{
		cfg->stageSessionStyleMagic =
			SUSAMUNE_CREATION_STAGE_SESSION_STYLE_MAGIC;
		cfg->stageSessionX = v16;
		return;
	}
	if (strcmp(key, "stage_session_counter_y") == 0 &&
	    ParseU16(text, &v16))
	{
		cfg->stageSessionStyleMagic =
			SUSAMUNE_CREATION_STAGE_SESSION_STYLE_MAGIC;
		cfg->stageSessionY = v16;
		return;
	}
	if (strcmp(key, "stage_session_counter_scale") == 0 &&
	    ParseQftU8(text, &v8))
	{
		cfg->stageSessionStyleMagic =
			SUSAMUNE_CREATION_STAGE_SESSION_STYLE_MAGIC;
		cfg->stageSessionScale = v8;
		return;
	}
	if (!ParseCreationWordKey(key, &word, &field))
		return;
	if (strcmp(field, "gradient_stops") == 0 || strcmp(field, "gradient_motion") == 0 ||
	    strcmp(field, "gradient_speed") == 0)
	{
		const u8 shift = strcmp(field, "gradient_motion") == 0 ? 3 : strcmp(field, "gradient_speed") == 0 ? 5 : 0;
		const u8 mask = shift ? 3 : 7;
		if (ParseQftU8(text, &v8) && v8 <= (shift == 3 ? SUSAMUNE_GRADIENT_MOTION_COUNT - 1 : shift ? 2 : 5)) {
			if (!(cfg->words[word].reserved & 0x80)) cfg->words[word].reserved = 0xa0;
			cfg->words[word].reserved = (cfg->words[word].reserved & ~(mask << shift)) | ((v8 & mask) << shift);
			if (shift == 3) {
				cfg->stageSessionReserved = SusamuneWordMotionExtra(cfg->stageSessionReserved, word, v8);
			}
		}
		return;
	}

	if (strcmp(field, "text") == 0)
	{
		u32 length = (u32)strlen(text);
		if (length > SUSAMUNE_CREATION_WORD_CHARS)
			length = SUSAMUNE_CREATION_WORD_CHARS;
		memcpy(cfg->words[word].text, text, length);
		cfg->words[word].text[length] = '\0';
		cfg->words[word].length = (u8)length;
		return;
	}
	if (strcmp(field, "text_rgb") == 0 && ParseQftRgb(text, rgb))
	{
		for (i = 0; i < SUSAMUNE_CREATION_WORD_CHARS; i++)
		{
			cfg->words[word].rgb[i][0] = rgb[0];
			cfg->words[word].rgb[i][1] = rgb[1];
			cfg->words[word].rgb[i][2] = rgb[2];
		}
		return;
	}
	if (ParseCreationCharKey(field, &slot) && ParseQftRgb(text, rgb))
	{
		cfg->words[word].rgb[slot][0] = rgb[0];
		cfg->words[word].rgb[slot][1] = rgb[1];
		cfg->words[word].rgb[slot][2] = rgb[2];
		return;
	}
	if ((strcmp(field, "x") == 0 || strcmp(field, "y") == 0) &&
	    ParseU16(text, &v16))
	{
		if (field[0] == 'x') cfg->words[word].x = v16;
		else cfg->words[word].y = v16;
		return;
	}
	if (!ParseQftU8(text, &v8))
		return;
	if (strcmp(field, "scale") == 0) cfg->words[word].scale = v8;
	else if (strcmp(field, "text_alpha") == 0) cfg->words[word].textA = v8;
	else if (strcmp(field, "background_r") == 0) cfg->words[word].bgR = v8;
	else if (strcmp(field, "background_g") == 0) cfg->words[word].bgG = v8;
	else if (strcmp(field, "background_b") == 0) cfg->words[word].bgB = v8;
	else if (strcmp(field, "background_alpha") == 0) cfg->words[word].bgA = v8;
	else if (strcmp(field, "text_brightness") == 0) cfg->words[word].textBrightness = v8;
	else if (strcmp(field, "padding") == 0) cfg->words[word].padding = v8;
	else if (strcmp(field, "visible") == 0) cfg->words[word].visible = v8;
}

static void ApplyWallkickStyleKey(struct SusamuneWallkickStyleCfg *cfg,
	                              const char *key, const char *text)
{
	u8 rgb[3];
	u8 v8;
	u16 v16;
	u32 i;
	char expected[24];

	if (strcmp(key, "wallkick_x") == 0 && ParseU16(text, &v16)) cfg->x = v16;
	else if (strcmp(key, "wallkick_y") == 0 && ParseU16(text, &v16)) cfg->y = v16;
	else if (strcmp(key, "wallkick_scale") == 0 && ParseQftU8(text, &v8)) cfg->scale = v8;
	else if (strcmp(key, "notification_x") == 0 && ParseU16(text, &v16)) cfg->toastX = v16;
	else if (strcmp(key, "notification_y") == 0 && ParseU16(text, &v16)) cfg->toastY = v16;
	else if (strcmp(key, "notification_scale") == 0 && ParseQftU8(text, &v8)) cfg->toastScale = v8;
	else if (strcmp(key, "il_pb_popup_x") == 0 && ParseU16(text, &v16)) cfg->pbPopupX = v16;
	else if (strcmp(key, "il_pb_popup_y") == 0 && ParseU16(text, &v16)) cfg->pbPopupY = v16;
	else if (strcmp(key, "il_pb_popup_scale") == 0 && ParseQftU8(text, &v8)) cfg->pbPopupScale = v8;
	else if (strcmp(key, "wallkick_text_alpha") == 0 && ParseQftU8(text, &v8)) cfg->textA = v8;
	else if (strcmp(key, "wallkick_background_rgb") == 0 && ParseQftRgb(text, rgb))
	{
		cfg->bgR = rgb[0]; cfg->bgG = rgb[1]; cfg->bgB = rgb[2];
	}
	else if (strcmp(key, "wallkick_background_alpha") == 0 && ParseQftU8(text, &v8)) cfg->bgA = v8;
	else if (strcmp(key, "wallkick_text_brightness") == 0 && ParseQftU8(text, &v8)) cfg->textBrightness = v8;
	else if (strcmp(key, "wallkick_padding") == 0 && ParseQftU8(text, &v8)) cfg->padding = v8;
	else
	{
		for (i = 0; i < SUSAMUNE_WALLKICK_STYLE_COLOR_COUNT; i++)
		{
			_sprintf(expected, "wallkick_%u_rgb", i + 1);
			if (strcmp(key, expected) == 0 && ParseQftRgb(text, rgb))
			{
				cfg->rgb[i][0] = rgb[0];
				cfg->rgb[i][1] = rgb[1];
				cfg->rgb[i][2] = rgb[2];
				return;
			}
		}
	}
}

static bool ApplyMovementOverlayStyleKey(
	struct SusamuneMovementOverlayStyleCfg *cfg, const char *prefix,
	const char *key, const char *text, u32 colors)
{
	u8 rgb[3];
	u8 v8;
	u16 v16;
	u32 i;
	char expected[16];
	const u32 prefixLen = (u32)strlen(prefix);
	const char *field;

	if (strncmp(key, prefix, prefixLen) != 0 || key[prefixLen] != '_')
		return false;
	field = key + prefixLen + 1;
	if (strcmp(field, "x") == 0 && ParseU16(text, &v16)) cfg->x = v16;
	else if (strcmp(field, "y") == 0 && ParseU16(text, &v16)) cfg->y = v16;
	else if (strcmp(field, "scale") == 0 && ParseQftU8(text, &v8))
		cfg->scale = v8;
	else if (strcmp(field, "text_alpha") == 0 && ParseQftU8(text, &v8))
		cfg->textA = v8;
	else if (strcmp(field, "background_rgb") == 0 && ParseQftRgb(text, rgb))
	{
		cfg->bgR = rgb[0]; cfg->bgG = rgb[1]; cfg->bgB = rgb[2];
	}
	else if (strcmp(field, "background_alpha") == 0 && ParseQftU8(text, &v8))
		cfg->bgA = v8;
	else if (strcmp(field, "text_brightness") == 0 && ParseQftU8(text, &v8))
		cfg->textBrightness = v8;
	else if (strcmp(field, "padding") == 0 && ParseQftU8(text, &v8))
		cfg->padding = v8;
	else
	{
		for (i = 0; i < colors; i++)
		{
			_sprintf(expected, "%u_rgb", i + 1);
			if (strcmp(field, expected) == 0 && ParseQftRgb(text, rgb))
			{
				cfg->rgb[i][0] = rgb[0];
				cfg->rgb[i][1] = rgb[1];
				cfg->rgb[i][2] = rgb[2];
				return true;
			}
		}
		return false;
	}
	return true;
}

static void ApplyMovementStyleKey(struct SusamuneMovementStyleCfg *cfg,
	                              const char *key, const char *text)
{
	ApplyMovementOverlayStyleKey(&cfg->rollout, "rollout", key, text,
	                             SUSAMUNE_ROLLOUT_STYLE_COLOR_COUNT);
	ApplyMovementOverlayStyleKey(&cfg->dust, "dust", key, text,
	                             SUSAMUNE_DUST_STYLE_COLOR_COUNT);
}

static void ApplyFinishBreakdownKey(const char *key, const char *text)
{
	struct SusamuneFinishBreakdownCfg next = *SUSAMUNE_FINISH_BREAKDOWN_PHYS_PTR;
	struct SusamuneMovementOverlayStyleCfg style;
	u8 value;
	if (strncmp(key, "finish_breakdown_", 17) != 0) return;
	if (strcmp(key + 17, "rows") == 0) {
		if (!ParseQftU8(text, &value)) return;
		next.rows = value;
	} else if (strcmp(key + 17, "duration_half_seconds") == 0) {
		if (!ParseQftU8(text, &value)) return;
		next.halfSeconds = value;
	} else {
		memset(&style, 0, sizeof(style));
		memcpy(&style, &next.x, 21);
		if (!ApplyMovementOverlayStyleKey(&style, "finish_breakdown", key, text, 3)) return;
		memcpy(&next.x, &style, 21);
	}
	if (SusamuneFinishBreakdownValid(&next)) *SUSAMUNE_FINISH_BREAKDOWN_PHYS_PTR = next;
}

static int OnlineNameValid(const char *name)
{
	u32 i;
	if (!name[0]) return 0;
	for (i = 0; i < SUSAMUNE_ONLINE_NAME_SIZE; ++i)
	{
		if (!name[i]) return 1;
		if ((u8)name[i] < 0x20 || (u8)name[i] > 0x7e) return 0;
	}
	return 0;
}

/* Comma-separated decimal values, each 0..65535, exactly `count` of them. */
static int ParseOnlineList(const char *s, u32 *out, u32 count)
{
	u32 i;
	for (i = 0; i < count; ++i)
	{
		u32 v = 0, digits = 0;
		while (*s == ' ') ++s;
		while (*s >= '0' && *s <= '9' && digits < 6) { v = v * 10 + (u32)(*s++ - '0'); ++digits; }
		if (!digits || v > 65535) return 0;
		out[i] = v;
		while (*s == ' ') ++s;
		if (i + 1 < count) { if (*s != ',') return 0; ++s; }
	}
	return *s == '\0';
}

static void ApplyOnlineContactKey(const char *key, const char *text)
{
    struct SusamuneOnlineContact *row;
    u32 v[6], i;
    if (strncmp(key, "online_contact_", 15) || key[15] < '0' || key[15] > '7' || key[16] != '_') return;
    row = &SUSAMUNE_ONLINE_CONTACTS_PHYS_PTR->rows[key[15] - '0'];
    if (strcmp(key + 17, "name") == 0) {
        if (strlen(text) >= sizeof(row->name) || !OnlineNameValid(text)) return;
        memset(row->name, 0, sizeof(row->name));
        memcpy(row->name, text, strlen(text));
    } else if (strcmp(key + 17, "code") == 0) {
        if (!ParseOnlineList(text, v, 6) || !v[0] || !v[4] || !v[5] || v[5] > 8191) return;
        for (i = 0; i < 4; ++i) if (v[i] > 255) return;
        for (i = 0; i < 4; ++i) row->code[i] = (u8)v[i];
        row->code[4] = (u8)(v[4] >> 8); row->code[5] = (u8)v[4];
        row->code[6] = (u8)(v[5] >> 8); row->code[7] = (u8)v[5];
    }
}

/* Online prototype 19: per-console room secret and its day, last public
 * endpoint, last friend, opponent model, hide flags and score bar layout. */
static void ApplyOnlineKey(struct SusamuneOnlineNameCfg *cfg, const char *key, const char *text)
{
	u32 v[6], i;
	if (strcmp(key, "online_secret") == 0) {
		if (ParseOnlineList(text, v, 1) && v[0] && v[0] <= 8191) cfg->secret = (u16)v[0];
	} else if (strcmp(key, "online_day") == 0) {
		if (ParseOnlineList(text, v, 1)) cfg->secretDay = (u16)v[0];
	} else if (strcmp(key, "online_model") == 0) {
		if (ParseOnlineList(text, v, 1) && v[0] <= 2) cfg->model = (u8)v[0];
	} else if (strcmp(key, "online_flags") == 0) {
		if (ParseOnlineList(text, v, 1) && v[0] <= 3) cfg->flags = (u8)v[0];
	} else if (strcmp(key, "online_score") == 0) {
		if (ParseOnlineList(text, v, 3) && v[0] <= 640 && v[1] <= 480 && v[2] >= 50 && v[2] <= 200) {
			cfg->scoreX = (u16)v[0]; cfg->scoreY = (u16)v[1]; cfg->scoreScale = (u8)v[2];
		}
	} else if (strcmp(key, "online_last") == 0 || strcmp(key, "online_friend") == 0) {
		const int last = key[7] == 'l';
		u8 *out = last ? cfg->last : cfg->friendCode;
		if (!ParseOnlineList(text, v, last ? 5 : 6)) return;
		for (i = 0; i < 4; ++i) if (v[i] > 255) return;
		for (i = 0; i < 4; ++i) out[i] = (u8)v[i];
		out[4] = (u8)(v[4] >> 8); out[5] = (u8)v[4];
		if (!last) { out[6] = (u8)(v[5] >> 8); out[7] = (u8)v[5]; }
	}
}

static void ApplyOnlineNameKey(const char *key, const char *text)
{
	struct SusamuneOnlineNameCfg *cfg = SUSAMUNE_ONLINE_NAME_PHYS_PTR;
	u32 length = (u32)strlen(text);
	ApplyOnlineContactKey(key, text);
	ApplyOnlineKey(cfg, key, text);
	if (strcmp(key, "online_name") != 0 || length >= SUSAMUNE_ONLINE_NAME_SIZE ||
	    !OnlineNameValid(text)) return;
	memset(cfg->name, 0, sizeof(cfg->name));
	memcpy(cfg->name, text, length);
}

static void ApplyFailureBannerStyleKey(struct SusamuneWallkickStyleCfg *wallkick,
	const char *key, const char *text)
{
	struct MoonshineFailureStyle failure;
	struct SusamuneMovementOverlayStyleCfg style;
	if (strncmp(key, "streak_failure_", 15) != 0) return;
	MoonshineFailureStyleRead(&failure, wallkick,
		SUSAMUNE_PRACTICE_DISPLAY_STYLE_PHYS_PTR);
	if (!MoonshineFailureStyleValid(&failure))
		MoonshineFailureStyleInit(&failure);
	memset(&style, 0, sizeof(style));
	memcpy(&style, &failure.x, sizeof(failure) - sizeof(failure.magic));
	if (!ApplyMovementOverlayStyleKey(&style, "streak_failure", key, text, 1)) return;
	memcpy(&failure.x, &style, sizeof(failure) - sizeof(failure.magic));
	MoonshineFailureStyleWrite(&failure, wallkick,
		SUSAMUNE_PRACTICE_DISPLAY_STYLE_PHYS_PTR);
}

static const char *const PracticeDisplayKeys[] = {
	"gb_timing", "jump_timing", "buttslide", "swim_jump", "stage_delta"
};
#define PRACTICE_STYLE_COUNT (sizeof(PracticeDisplayKeys) / sizeof(PracticeDisplayKeys[0]))

static struct SusamunePracticeDisplayStyle *PracticeDisplayStyle(u32 index)
{
	return index < SUSAMUNE_PRACTICE_DISPLAY_COUNT
	    ? &SUSAMUNE_PRACTICE_DISPLAY_STYLE_PHYS_PTR->entries[index]
	    : &MOONSHINE_HUD_STYLES_PHYS->entries[index - SUSAMUNE_PRACTICE_DISPLAY_COUNT];
}

static u8 ApplyPracticeDisplayStyleKey(const char *key, const char *text)
{
	u32 i;
	if (strcmp(key, "stage_delta_enabled") == 0) {
		u8 value;
		if (ParseQftU8(text, &value) && value <= 1) MOONSHINE_HUD_STYLES_PHYS->showStageDelta = value;
		return 0;
	}
	for (i = 0; i < PRACTICE_STYLE_COUNT; ++i) {
		const char *prefix = PracticeDisplayKeys[i];
		const u32 length = strlen(prefix);
		struct SusamuneMovementOverlayStyleCfg style;
		struct SusamunePracticeDisplayStyle *target;
		if (strncmp(key, prefix, length) || key[length] != '_') continue;
		target = PracticeDisplayStyle(i);
		memcpy(&style, target, sizeof(*target));
		if (!ApplyMovementOverlayStyleKey(&style, prefix, key, text,
		        i == SUSAMUNE_PRACTICE_DISPLAY_COUNT + MOONSHINE_HUD_STAGE_DELTA ? 4 : SUSAMUNE_PRACTICE_DISPLAY_COLOR_COUNT))
			return 0;
		memcpy(target, &style, sizeof(*target));
		return 1u << i;
	}
	return 0;
}

static void InheritPracticeDisplayStyles(const struct SusamuneWallkickStyleCfg *wallkick, u8 present)
{
	struct SusamunePracticeDisplayStyleCfg inherited;
	u32 i;
	if (present == (1u << SUSAMUNE_PRACTICE_DISPLAY_COUNT) - 1u) return;
	SusamunePracticeDisplayStyleFromWallkick(&inherited, wallkick);
	for (i = 0; i < SUSAMUNE_PRACTICE_DISPLAY_COUNT; ++i)
		if (!(present & (1u << i)))
			memcpy(&SUSAMUNE_PRACTICE_DISPLAY_STYLE_PHYS_PTR->entries[i], &inherited.entries[i], sizeof(inherited.entries[i]));
}

static bool ParseNativeTimerOffset(const char *text, u16 bias, u16 *out)
{
	u16 magnitude;
	const bool negative = *text == '-';
	if (*text == '-' || *text == '+') text++;
	if (!ParseU16(text, &magnitude) || magnitude > bias) return false;
	*out = negative ? bias - magnitude : bias + magnitude;
	return true;
}

static void ApplyNativeTimerModesKey(struct SusamuneWallkickStyleCfg *cfg,
	                                  const char *key, const char *text)
{
	u16 value;
	if (strcmp(key, "native_timer_custom_mask") != 0 ||
	    !ParseU16(text, &value) || value > SUSAMUNE_NATIVE_TIMER_CUSTOM_MASK)
		return;
	cfg->nativeTimerModesMagic = SUSAMUNE_NATIVE_TIMER_MODES_MAGIC;
	cfg->nativeTimerCustomMask[0] = (u8)(value >> 8);
	cfg->nativeTimerCustomMask[1] = (u8)value;
}

static void ApplyNativeTimerStyleKey(struct SusamuneNativeTimerStyleCfg *cfg,
	                                 const char *key, const char *text)
{
	u16 position;
	u8 value;
	if (strcmp(key, "native_timer_offset_x") == 0 &&
	    ParseNativeTimerOffset(text, SUSAMUNE_NATIVE_TIMER_X_BIAS, &position))
	{
		cfg->x = position;
		cfg->present |= SUSAMUNE_NATIVE_TIMER_PRESENT_X;
	}
	else if (strcmp(key, "native_timer_offset_y") == 0 &&
	         ParseNativeTimerOffset(text, SUSAMUNE_NATIVE_TIMER_Y_BIAS, &position))
	{
		cfg->y = position;
		cfg->present |= SUSAMUNE_NATIVE_TIMER_PRESENT_Y;
	}
	else if (ParseQftU8(text, &value))
	{
		if (strcmp(key, "native_timer_scale") == 0 && value >= 50 && value <= 200)
		{
			cfg->scale = value;
			cfg->present |= SUSAMUNE_NATIVE_TIMER_PRESENT_SCALE;
		}
		else if (strcmp(key, "native_timer_alpha") == 0)
		{
			cfg->textA = value;
			cfg->present |= SUSAMUNE_NATIVE_TIMER_PRESENT_ALPHA;
		}
		else if (strcmp(key, "native_timer_brightness") == 0 && value >= 25 && value <= 200)
		{
			cfg->textBrightness = value;
			cfg->present |= SUSAMUNE_NATIVE_TIMER_PRESENT_BRIGHTNESS;
		}
	}
}

// Whether the file already carries settings for this game version. When it does
// not, the mod is asked to author them (SUSAMUNE_CFG_FLAG_NO_CONFIG).
static bool SawSettingsSection = false;

static void ApplyMarioColorsKey(struct SusamuneMarioColorsCfg *cfg,
	                            const char *key, const char *text,
	                            u8 *explicitEnabled)
{
	u8 rgb[3], value;
	u32 i;
	if (strcmp(key, "mario_colors_enabled") == 0)
	{
		if (ParseQftU8(text, &value) && value <= SUSAMUNE_MARIO_COLORS_MASK)
			cfg->enabled = *explicitEnabled = value;
		return;
	}
	for (i = 0; i < SUSAMUNE_MARIO_COLORS_COUNT; ++i)
		if (strcmp(key, MarioColorKeys[i]) == 0 && ParseQftRgb(text, rgb))
		{
			memcpy(cfg->rgb[i], rgb, sizeof(rgb));
			// An explicit mask wins even when it appears before the RGB keys.
			if (*explicitEnabled == 0xff) cfg->enabled |= 1u << i;
			return;
		}
}

static void ApplyFluddColorsKey(struct SusamuneFluddColorsCfg *cfg,
	                            const char *key, const char *text,
	                            u16 *explicitEnabled)
{
	u8 rgb[3];
	u16 value;
	u32 i;
	if (strcmp(key, "fludd_colors_enabled") == 0)
	{
		if (ParseU16(text, &value) && value <= SUSAMUNE_FLUDD_COLORS_MASK)
			cfg->enabled = *explicitEnabled = value;
		return;
	}
	for (i = 0; i < SUSAMUNE_FLUDD_COLORS_COUNT; ++i)
		if (strcmp(key, FluddColorKeys[i]) == 0 && ParseQftRgb(text, rgb))
		{
			memcpy(cfg->rgb[i], rgb, sizeof(rgb));
			// An explicit mask wins even when it appears before the RGB keys.
			if (*explicitEnabled == 0xffff) cfg->enabled |= 1u << i;
			return;
		}
}

#define IL_EPISODE_KEY(slot, key) "il_episode_" key,
static const char *const ILEpisodeKeys[] = {
	SUSAMUNE_IL_EPISODE_LIST(IL_EPISODE_KEY)
};
#undef IL_EPISODE_KEY

static void ApplyILEpisodeKey(const char *key, const char *text)
{
	u32 i;
	u8 entry, value;
	if (!ParseU8(text, &value)) return;
	if (strncmp(key, "il_start_", 9) == 0 && ParseU8(key + 9, &entry))
	{
		const int index = SusamuneILStartIndex(entry);
		if (index >= 0 && value <= 10)
			SusamuneSetILStartValue(SUSAMUNE_IL_EPISODES_PHYS_PTR->starts, index, value);
		return;
	}
	for (i = 0; i < SUSAMUNE_IL_EPISODE_COUNT; ++i)
		if (strcmp(key, ILEpisodeKeys[i]) == 0 && value <= 8)
		{
			SUSAMUNE_IL_EPISODES_PHYS_PTR->episodes[i] = value;
			return;
		}
}

static void ParseIni(char *text, struct SusamuneCfg *cfg)
{
	char *line = text;
	enum IniSection section = SECTION_OTHER;
	u8 marioEnabled = 0xff;
	u16 fluddEnabled = 0xffff;
	u8 practiceStylesPresent = 0;

	SawSettingsSection = false;

	while (*line)
	{
		char *next;
		char *eq;
		s32   idx;
		u8    value;
		u16   mask;

		// Split off this line.
		next = strchr(line, '\n');
		if (next)
			*next++ = '\0';
		else
			next = line + strlen(line);

		line = Trim(line);

		if (*line == '\0' || *line == ';' || *line == '#')
		{
			line = next;
			continue;
		}

		if (*line == '[')
		{
			char *close = strchr(line, ']');
			if (close)
			{
				char *name;
				*close = '\0';
				name = Trim(line + 1);
				section = ClassifySection(name);
				if (section == SECTION_SETTINGS)
					SawSettingsSection = true;
			}
			line = next;
			continue;
		}

		eq = strchr(line, '=');
		if (eq == NULL)
		{
			line = next;
			continue;
		}
		*eq = '\0';

		if (section == SECTION_SETTINGS)
		{
			idx = FindSettingKey(Trim(line));
			if (idx >= 0 && ParseU8(Trim(eq + 1), &value))
				SusamuneCfgSetSetting(cfg, (u32)idx, value);
		}
		else if (section == SECTION_BINDS)
		{
			idx = FindBindKey(Trim(line));
			if (idx >= 0 && ParseBindMask(Trim(eq + 1), &mask))
				cfg->binds[idx] = (u16)(mask & SUSAMUNE_BIND_BUTTON_MASK);
		}
		else if (section == SECTION_INPUT_DISPLAY)
		{
			ApplyInputDisplayKey(&cfg->inputDisplay, Trim(line), Trim(eq + 1));
			ApplyInputStyleKey(&cfg->inputStyle, Trim(line), Trim(eq + 1));
		}
		else if (section == SECTION_METADATA_DISPLAY)
		{
			ApplyMetadataDisplayKey(&cfg->metadataDisplay, Trim(line), Trim(eq + 1));
			ApplyMetadataStyleKey(&cfg->metadataStyle, Trim(line), Trim(eq + 1));
		}
		else if (section == SECTION_QFT_DISPLAY)
		{
			ApplyQftDisplayKey(&cfg->qftDisplay, Trim(line), Trim(eq + 1));
		}
		else if (section == SECTION_CREATION)
		{
			ApplyCreationKey(&cfg->creation, Trim(line), Trim(eq + 1));
			ApplyMenuColourKey(Trim(line), Trim(eq + 1));
			ApplyWallkickStyleKey(&cfg->wallkickStyle, Trim(line), Trim(eq + 1));
			ApplyMovementStyleKey(&cfg->movementStyle, Trim(line), Trim(eq + 1));
			ApplyFinishBreakdownKey(Trim(line), Trim(eq + 1));
			ApplyOnlineNameKey(Trim(line), Trim(eq + 1));
			ApplyFailureBannerStyleKey(&cfg->wallkickStyle, Trim(line), Trim(eq + 1));
			practiceStylesPresent |= ApplyPracticeDisplayStyleKey(Trim(line), Trim(eq + 1));
			ApplyNativeTimerStyleKey(&cfg->nativeTimerStyle, Trim(line), Trim(eq + 1));
			ApplyNativeTimerModesKey(&cfg->wallkickStyle, Trim(line), Trim(eq + 1));
			ApplyMarioColorsKey(MarioColorsBlock(), Trim(line), Trim(eq + 1), &marioEnabled);
			ApplyFluddColorsKey(FluddColorsBlock(), Trim(line), Trim(eq + 1), &fluddEnabled);
			ApplyILEpisodeKey(Trim(line), Trim(eq + 1));
		}

		line = next;
	}
	InheritPracticeDisplayStyles(&cfg->wallkickStyle, practiceStylesPresent);
}

// ---------------------------------------------------------------------
// Serialisation
// ---------------------------------------------------------------------

// Render a bind mask as "X+DUp", or the "none" token when it has no buttons.
static u32 FormatBindMask(char *buf, u16 mask)
{
	u32 n = 0;
	u32 i;

	for (i = 0; i < BIND_BUTTON_COUNT; i++)
	{
		const char *p;

		if (!(mask & BindButtons[i].bit))
			continue;
		if (n > 0)
			buf[n++] = SUSAMUNE_BIND_SEPARATOR;
		for (p = BindButtons[i].token; *p; p++)
			buf[n++] = *p;
	}

	if (n == 0)
	{
		const char *p;
		for (p = SUSAMUNE_BIND_NONE_TOKEN; *p; p++)
			buf[n++] = *p;
	}

	buf[n] = '\0';
	return n;
}

// Append to an output file, latching the first error so the caller can check
// once at the end instead of after every line.
static void Emit(FIL *f, int *err, const char *s, u32 len);

/* Keys stay absent until the game first sets them, so older files stay as they were. */
static void EmitOnline(FIL *f, int *err, const struct SusamuneOnlineNameCfg *o)
{
    unsigned int i;
    char line[96];
    const struct SusamuneOnlineContacts *contacts = SUSAMUNE_ONLINE_CONTACTS_PHYS_PTR;
    if (contacts->magic == SUSAMUNE_ONLINE_CONTACTS_MAGIC) {
        for (i = 0; i < SUSAMUNE_ONLINE_CONTACTS_COUNT; ++i) {
            const struct SusamuneOnlineContact *row = &contacts->rows[i];
            const unsigned char *c = row->code;
            if (!row->name[0] || row->name[15] || !OnlineNameValid(row->name) || !c[0] ||
                !(c[4] | c[5]) || !(c[6] | c[7]) || c[6] > 31) continue;
            Emit(f, err, line, (u32)_sprintf(line, "online_contact_%u_name = %s\r\n", i, row->name));
            Emit(f, err, line, (u32)_sprintf(line, "online_contact_%u_code = %u,%u,%u,%u,%u,%u\r\n",
                i, (u32)c[0], (u32)c[1], (u32)c[2], (u32)c[3], (u32)c[4] << 8 | c[5], (u32)c[6] << 8 | c[7]));
        }
    }
	if (o->magic != SUSAMUNE_ONLINE_NAME_MAGIC) return;
	if (o->secret && o->secret <= 8191)
		Emit(f, err, line, (u32)_sprintf(line, "online_secret = %u\r\nonline_day = %u\r\n",
			(u32)o->secret, (u32)o->secretDay));
	if (o->last[0])
		Emit(f, err, line, (u32)_sprintf(line, "online_last = %u,%u,%u,%u,%u\r\n", (u32)o->last[0],
			(u32)o->last[1], (u32)o->last[2], (u32)o->last[3], (u32)o->last[4] << 8 | o->last[5]));
	if (o->friendCode[0])
		Emit(f, err, line, (u32)_sprintf(line, "online_friend = %u,%u,%u,%u,%u,%u\r\n",
			(u32)o->friendCode[0], (u32)o->friendCode[1], (u32)o->friendCode[2], (u32)o->friendCode[3],
			(u32)o->friendCode[4] << 8 | o->friendCode[5], (u32)o->friendCode[6] << 8 | o->friendCode[7]));
	if (o->model && o->model <= 2)
		Emit(f, err, line, (u32)_sprintf(line, "online_model = %u\r\n", (u32)o->model));
	if (o->flags && o->flags <= 3)
		Emit(f, err, line, (u32)_sprintf(line, "online_flags = %u\r\n", (u32)o->flags));
	if (o->scoreScale >= 50 && o->scoreScale <= 200 && o->scoreX <= 640 && o->scoreY <= 480)
		Emit(f, err, line, (u32)_sprintf(line, "online_score = %u,%u,%u\r\n",
			(u32)o->scoreX, (u32)o->scoreY, (u32)o->scoreScale));
}

static void Emit(FIL *f, int *err, const char *s, u32 len)
{
	UINT wrote;
	int  ret;

	if (*err != FR_OK)
		return;

	ret = f_write(f, s, len, &wrote);
	if (ret == FR_OK && wrote != len)
		ret = FR_DISK_ERR;
	*err = ret;
}

static void EmitStr(FIL *f, int *err, const char *s)
{
	Emit(f, err, s, (u32)strlen(s));
}

// Write out this version's [settings_<region>] section, header included.
static void EmitSettingsSection(FIL *f, int *err, const struct SusamuneCfg *cfg)
{
	char line[96];
	u32  count = cfg->count;
	u32  i;

	if (count > SETTING_KEY_COUNT)
		count = SETTING_KEY_COUNT;

	EmitStr(f, err, "[");
	EmitStr(f, err, SettingsSection);
	EmitStr(f, err, "]\r\n");

	for (i = 0; i < count; i++)
	{
		const u8 value = SusamuneCfgGetSetting(cfg, i);
		if (value == SUSAMUNE_CFG_UNSET)
			continue;
		Emit(f, err, line,
		     (u32)_sprintf(line, "%s = %u\r\n", SettingKeys[i], value));
	}
}

static void EmitBindsSection(FIL *f, int *err, const struct SusamuneCfg *cfg)
{
	char line[128];
	char combo[64];
	u32  bindCount = cfg->bindCount;
	u32  i;

	if (bindCount > BIND_KEY_COUNT)
		bindCount = BIND_KEY_COUNT;

	EmitStr(f, err, "[");
	EmitStr(f, err, BindsSection);
	EmitStr(f, err, "]\r\n");

	for (i = 0; i < bindCount; i++)
	{
		if (cfg->binds[i] == SUSAMUNE_CFG_BIND_UNSET)
			continue;
		FormatBindMask(combo, cfg->binds[i]);
		Emit(f, err, line,
		     (u32)_sprintf(line, "%s = %s\r\n", BindKeys[i], combo));
	}
}

static void EmitInputU8(FIL *f, int *err, const char *key, u8 value)
{
	char line[96];
	if (value != SUSAMUNE_INPUT_CFG_U8_UNSET)
		Emit(f, err, line, (u32)_sprintf(line, "%s = %u\r\n", key, value));
}

static void EmitInputU16(FIL *f, int *err, const char *key, u16 value)
{
	char line[96];
	if (value != SUSAMUNE_INPUT_CFG_U16_UNSET)
		Emit(f, err, line, (u32)_sprintf(line, "%s = %u\r\n", key, value));
}

static void EmitMetadataStyleU8(FIL *f, int *err, const char *key, u8 value,
				u16 present, u16 bit)
{
	char line[96];
	if (present & bit)
		Emit(f, err, line, (u32)_sprintf(line, "%s = %u\r\n", key, value));
}

static void EmitInputDisplaySection(FIL *f, int *err, const struct SusamuneCfg *cfg)
{
	const struct SusamuneInputDisplayCfg *d = &cfg->inputDisplay;
	const struct SusamuneInputStyleCfg *s = &cfg->inputStyle;
	char line[96];
	u32 i;

	EmitStr(f, err, "[");
	EmitStr(f, err, InputDisplaySection);
	EmitStr(f, err, "]\r\n");
	EmitInputU16(f, err, "x", d->x);
	EmitInputU16(f, err, "y", d->y);
	EmitInputU8(f, err, "start_visible", d->startVisible);
	EmitInputU8(f, err, "scale", d->scale);
	EmitInputU8(f, err, "background_r", d->bgR);
	EmitInputU8(f, err, "background_g", d->bgG);
	EmitInputU8(f, err, "background_b", d->bgB);
	EmitInputU8(f, err, "background_alpha", d->bgA);
	EmitInputU8(f, err, "brightness", d->brightness);
	EmitInputU8(f, err, "value_mode", d->valueMode);
	EmitInputU8(f, err, "value_source", d->valueSource);
	EmitInputU8(f, err, "value_position", d->valuePlacement);
	if (s->magic != SUSAMUNE_INPUT_STYLE_MAGIC ||
	    s->version != SUSAMUNE_INPUT_STYLE_VERSION)
		return;
	EmitMetadataStyleU8(f, err, "element_alpha", s->elementOpacity, s->present,
	                    SUSAMUNE_INPUT_STYLE_OPACITY);
	EmitMetadataStyleU8(f, err, "padding", s->padding, s->present,
	                    SUSAMUNE_INPUT_STYLE_PADDING);
	for (i = 0; i < SUSAMUNE_INPUT_COLOR_COUNT; i++)
	{
		if (s->present & SUSAMUNE_INPUT_STYLE_COLOR(i))
		{
			Emit(f, err, line, (u32)_sprintf(
				line, "%s = %u,%u,%u\r\n", InputColorKeys[i],
				s->rgb[i][0], s->rgb[i][1], s->rgb[i][2]));
		}
	}
}

static void EmitMetadataDisplaySection(FIL *f, int *err, const struct SusamuneCfg *cfg)
{
	const struct SusamuneMetadataDisplayCfg *d = &cfg->metadataDisplay;
	const struct SusamuneMetadataStyleCfg *s = &cfg->metadataStyle;
	u8 backgroundAlpha = d->backgroundAlpha;
	u32 i;
	char line[96];
	if (s->magic == SUSAMUNE_METADATA_STYLE_MAGIC &&
	    s->version == SUSAMUNE_METADATA_STYLE_VERSION &&
	    (s->present & SUSAMUNE_METADATA_STYLE_BG_A) &&
	    (backgroundAlpha == SUSAMUNE_INPUT_CFG_U8_UNSET ||
	     backgroundAlpha == s->bgA))
		backgroundAlpha = s->bgA;

	EmitStr(f, err, "[");
	EmitStr(f, err, MetadataDisplaySection);
	EmitStr(f, err, "]\r\n");
	EmitInputU16(f, err, "x", d->x);
	EmitInputU16(f, err, "y", d->y);
	EmitInputU16(f, err, "fields", d->fieldMask);
	EmitInputU8(f, err, "start_visible", d->startVisible);
	EmitInputU8(f, err, "scale", d->scale);
	EmitInputU8(f, err, "label_mode", d->labelMode);
	if ((u8)d->format[0] != SUSAMUNE_METADATA_FORMAT_UNSET)
	{
		EmitStr(f, err, "format = ");
		EmitStr(f, err, d->format);
		EmitStr(f, err, "\r\n");
	}
	if (s->magic != SUSAMUNE_METADATA_STYLE_MAGIC ||
	    s->version != SUSAMUNE_METADATA_STYLE_VERSION)
	{
		EmitInputU8(f, err, "background_alpha", backgroundAlpha);
		return;
	}
	EmitMetadataStyleU8(f, err, "text_r", s->textR, s->present,
	                    SUSAMUNE_METADATA_STYLE_TEXT_R);
	EmitMetadataStyleU8(f, err, "text_g", s->textG, s->present,
	                    SUSAMUNE_METADATA_STYLE_TEXT_G);
	EmitMetadataStyleU8(f, err, "text_b", s->textB, s->present,
	                    SUSAMUNE_METADATA_STYLE_TEXT_B);
	EmitMetadataStyleU8(f, err, "text_alpha", s->textA, s->present,
	                    SUSAMUNE_METADATA_STYLE_TEXT_A);
	EmitMetadataStyleU8(f, err, "background_r", s->bgR, s->present,
	                    SUSAMUNE_METADATA_STYLE_BG_R);
	EmitMetadataStyleU8(f, err, "background_g", s->bgG, s->present,
	                    SUSAMUNE_METADATA_STYLE_BG_G);
	EmitMetadataStyleU8(f, err, "background_b", s->bgB, s->present,
	                    SUSAMUNE_METADATA_STYLE_BG_B);
	if (s->present & SUSAMUNE_METADATA_STYLE_BG_A)
		Emit(f, err, line, (u32)_sprintf(
			line, "background_alpha = %u\r\n", backgroundAlpha));
	else
		EmitInputU8(f, err, "background_alpha", backgroundAlpha);
	EmitMetadataStyleU8(f, err, "text_brightness", s->textBrightness, s->present,
	                    SUSAMUNE_METADATA_STYLE_BRIGHTNESS);
	EmitMetadataStyleU8(f, err, "padding", s->padding, s->present,
	                    SUSAMUNE_METADATA_STYLE_PADDING);
	EmitMetadataStyleU8(f, err, "field_gap", s->reserved0[0], s->present,
	                    SUSAMUNE_METADATA_STYLE_FIELD_GAP);
	EmitMetadataStyleU8(f, err, "row_gap", s->reserved0[1], s->present,
	                    SUSAMUNE_METADATA_STYLE_ROW_GAP);
	EmitMetadataStyleU8(f, err, "columns", s->reserved0[2], s->present,
	                    SUSAMUNE_METADATA_STYLE_COLUMNS);
	EmitMetadataStyleU8(f, err, "compact", s->reserved0[3], s->present,
	                    SUSAMUNE_METADATA_STYLE_COMPACT);
	EmitMetadataStyleU8(f, err, "value_gap", s->reserved0[4], s->present,
	                    SUSAMUNE_METADATA_STYLE_VALUE_GAP);
	EmitMetadataStyleU8(f,err,"extra_fields",s->reserved0[5],s->present,SUSAMUNE_METADATA_STYLE_EXTRA_FIELDS);
	for (i = 6; i < 14; ++i)
	{
		if (!s->reserved0[i]) continue;
		char *at = line + _sprintf(line, "field_order = ");
		static const char hex[] = "0123456789abcdef";
		for (i = 6; i < 14; ++i)
		{
			*at++ = hex[s->reserved0[i] >> 4];
			*at++ = hex[s->reserved0[i] & 15];
		}
		*at++ = '\r';
		*at++ = '\n';
		Emit(f, err, line, at - line);
		break;
	}
	for (i = 0; i < SUSAMUNE_METADATA_STYLE_TEXT_SLOTS; i++)
	{
		if (s->slotPresent[i >> 3] & (1u << (i & 7)))
		{
			Emit(f, err, line, (u32)_sprintf(
				line, "char_%u_rgb = %u,%u,%u\r\n", i + 1,
				s->textRgb[i][0], s->textRgb[i][1], s->textRgb[i][2]));
		}
	}
}

static void EmitQftU8(FIL *f, int *err, const char *key, u8 value,
		      u32 present, u32 bit)
{
	char line[96];
	if (present & bit)
		Emit(f, err, line, (u32)_sprintf(line, "%s = %u\r\n", key, value));
}

static void EmitQftU16(FIL *f, int *err, const char *key, u16 value,
		       u32 present, u32 bit)
{
	char line[96];
	if (present & bit)
		Emit(f, err, line, (u32)_sprintf(line, "%s = %u\r\n", key, value));
}

static void EmitQftDisplaySection(FIL *f, int *err, const struct SusamuneCfg *cfg)
{
	const struct SusamuneQftDisplayCfg *d = &cfg->qftDisplay;
	const u16 p = d->present;
	u32 i;
	char line[96];

	EmitStr(f, err, "[");
	EmitStr(f, err, QftDisplaySection);
	EmitStr(f, err, "]\r\n");
	if (d->reserved[1] == 0x47 && d->reserved[0] <= 5)
		Emit(f, err, line, (u32)_sprintf(line, "gradient_stops = %u\r\n", d->reserved[0]));

    if (d->reservedV1[8] == 0x48 && d->reservedV1[7] < 96)
        Emit(f, err, line, (u32)_sprintf(line, "section_history_style = %u\r\n", d->reservedV1[7]));
	EmitQftU16(f, err, "x", d->x, p, SUSAMUNE_QFT_DISPLAY_X);
	EmitQftU16(f, err, "y", d->y, p, SUSAMUNE_QFT_DISPLAY_Y);
	EmitQftU8(f, err, "scale", d->scale, p, SUSAMUNE_QFT_DISPLAY_SCALE);
	if (d->version == 1 || d->slotPresent == 0)
	{
		EmitQftU8(f, err, "text_r", d->textR, p, SUSAMUNE_QFT_DISPLAY_TEXT_R);
		EmitQftU8(f, err, "text_g", d->textG, p, SUSAMUNE_QFT_DISPLAY_TEXT_G);
		EmitQftU8(f, err, "text_b", d->textB, p, SUSAMUNE_QFT_DISPLAY_TEXT_B);
	}
	else
	{
		for (i = 0; i < SUSAMUNE_QFT_DISPLAY_TEXT_SLOTS; i++)
		{
			if (d->slotPresent & SUSAMUNE_QFT_DISPLAY_SLOT(i))
			{
				Emit(f, err, line, (u32)_sprintf(
					line, "text_%u_rgb = %u,%u,%u\r\n", i + 1,
					d->textRgb[i][0], d->textRgb[i][1], d->textRgb[i][2]));
			}
		}
	}
	EmitQftU8(f, err, "text_alpha", d->textA, p, SUSAMUNE_QFT_DISPLAY_TEXT_A);
	EmitQftU8(f, err, "background_r", d->bgR, p, SUSAMUNE_QFT_DISPLAY_BG_R);
	EmitQftU8(f, err, "background_g", d->bgG, p, SUSAMUNE_QFT_DISPLAY_BG_G);
	EmitQftU8(f, err, "background_b", d->bgB, p, SUSAMUNE_QFT_DISPLAY_BG_B);
	EmitQftU8(f, err, "background_alpha", d->bgA, p, SUSAMUNE_QFT_DISPLAY_BG_A);
	EmitQftU8(f, err, "text_brightness", d->textBrightness, p,
	          SUSAMUNE_QFT_DISPLAY_TEXT_BRIGHTNESS);
	EmitQftU8(f, err, "padding", d->padding, p, SUSAMUNE_QFT_DISPLAY_PADDING);
	EmitQftU8(f, err, "leading_zero", d->leadingZero, p,
	          SUSAMUNE_QFT_DISPLAY_LEADING_ZERO);
}

static void EmitMovementOverlayStyle(
	FIL *f, int *err, const char *prefix,
	const struct SusamuneMovementOverlayStyleCfg *style, u32 colors)
{
	char line[160];
	u32 i;
	Emit(f, err, line,
	     (u32)_sprintf(line, "%s_x = %u\r\n", prefix, style->x));
	Emit(f, err, line,
	     (u32)_sprintf(line, "%s_y = %u\r\n", prefix, style->y));
	Emit(f, err, line,
	     (u32)_sprintf(line, "%s_scale = %u\r\n", prefix, style->scale));
	Emit(f, err, line, (u32)_sprintf(
		line, "%s_text_alpha = %u\r\n", prefix, style->textA));
	Emit(f, err, line, (u32)_sprintf(
		line, "%s_background_rgb = %u,%u,%u\r\n", prefix,
		style->bgR, style->bgG, style->bgB));
	Emit(f, err, line, (u32)_sprintf(
		line, "%s_background_alpha = %u\r\n", prefix, style->bgA));
	Emit(f, err, line, (u32)_sprintf(
		line, "%s_text_brightness = %u\r\n", prefix,
		style->textBrightness));
	Emit(f, err, line, (u32)_sprintf(
		line, "%s_padding = %u\r\n", prefix, style->padding));
	for (i = 0; i < colors; i++)
		Emit(f, err, line, (u32)_sprintf(
			line, "%s_%u_rgb = %u,%u,%u\r\n", prefix, i + 1,
			style->rgb[i][0], style->rgb[i][1], style->rgb[i][2]));
}

static void EmitPracticeDisplayStyles(FIL *f, int *err)
{
	const struct SusamunePracticeDisplayStyleCfg *cfg = SUSAMUNE_PRACTICE_DISPLAY_STYLE_PHYS_PTR;
	u32 i;
	if (cfg->magic != SUSAMUNE_PRACTICE_DISPLAY_STYLE_MAGIC ||
	    cfg->version != SUSAMUNE_PRACTICE_DISPLAY_STYLE_VERSION ||
	    cfg->count != SUSAMUNE_PRACTICE_DISPLAY_COUNT) return;
	EmitQftU8(f, err, "stage_delta_enabled", MOONSHINE_HUD_STYLES_PHYS->showStageDelta, 1, 1);
	for (i = 0; i < PRACTICE_STYLE_COUNT; ++i) {
		struct SusamuneMovementOverlayStyleCfg style;
		memcpy(&style, PracticeDisplayStyle(i), sizeof(cfg->entries[0]));
		EmitMovementOverlayStyle(f, err, PracticeDisplayKeys[i], &style,
		    i == SUSAMUNE_PRACTICE_DISPLAY_COUNT + MOONSHINE_HUD_STAGE_DELTA ? 4 : SUSAMUNE_PRACTICE_DISPLAY_COLOR_COUNT);
	}
}

static void EmitFinishBreakdown(FIL *f, int *err)
{
	const struct SusamuneFinishBreakdownCfg *cfg = SUSAMUNE_FINISH_BREAKDOWN_PHYS_PTR;
	struct SusamuneMovementOverlayStyleCfg style;
	char line[80];
	if (!SusamuneFinishBreakdownValid(cfg)) return;
	memset(&style, 0, sizeof(style));
	memcpy(&style, &cfg->x, 21);
	EmitMovementOverlayStyle(f, err, "finish_breakdown", &style, 3);
	Emit(f, err, line, (u32)_sprintf(line, "finish_breakdown_rows = %u\r\n", cfg->rows));
	Emit(f, err, line, (u32)_sprintf(line, "finish_breakdown_duration_half_seconds = %u\r\n", cfg->halfSeconds));
}

static void EmitFailureBannerStyle(FIL *f, int *err,
	const struct SusamuneWallkickStyleCfg *wallkick)
{
	struct MoonshineFailureStyle failure;
	struct SusamuneMovementOverlayStyleCfg style;
	MoonshineFailureStyleRead(&failure, wallkick,
		SUSAMUNE_PRACTICE_DISPLAY_STYLE_PHYS_PTR);
	if (!MoonshineFailureStyleValid(&failure)) return;
	memset(&style, 0, sizeof(style));
	memcpy(&style, &failure.x, sizeof(failure) - sizeof(failure.magic));
	EmitMovementOverlayStyle(f, err, "streak_failure", &style, 1);
}

static void EmitNativeTimerStyle(FIL *f, int *err,
	                             const struct SusamuneNativeTimerStyleCfg *cfg)
{
	char line[64];
	if (cfg->present & SUSAMUNE_NATIVE_TIMER_PRESENT_X)
		Emit(f, err, line, (u32)_sprintf(line, "native_timer_offset_x = %d\r\n",
		     (int)cfg->x - SUSAMUNE_NATIVE_TIMER_X_BIAS));
	if (cfg->present & SUSAMUNE_NATIVE_TIMER_PRESENT_Y)
		Emit(f, err, line, (u32)_sprintf(line, "native_timer_offset_y = %d\r\n",
		     (int)cfg->y - SUSAMUNE_NATIVE_TIMER_Y_BIAS));
	if (cfg->present & SUSAMUNE_NATIVE_TIMER_PRESENT_SCALE)
		Emit(f, err, line, (u32)_sprintf(line, "native_timer_scale = %u\r\n", cfg->scale));
	if (cfg->present & SUSAMUNE_NATIVE_TIMER_PRESENT_ALPHA)
		Emit(f, err, line, (u32)_sprintf(line, "native_timer_alpha = %u\r\n", cfg->textA));
	if (cfg->present & SUSAMUNE_NATIVE_TIMER_PRESENT_BRIGHTNESS)
		Emit(f, err, line, (u32)_sprintf(line, "native_timer_brightness = %u\r\n", cfg->textBrightness));
}

static void EmitMarioColors(FIL *f, int *err,
	                        const struct SusamuneMarioColorsCfg *colors)
{
	char line[80];
	u32 i;
	if (colors->magic != SUSAMUNE_MARIO_COLORS_MAGIC ||
	    colors->version != SUSAMUNE_MARIO_COLORS_VERSION) return;
	for (i = 0; i < SUSAMUNE_MARIO_COLORS_COUNT; ++i)
		Emit(f, err, line, (u32)_sprintf(line, "%s = %u,%u,%u\r\n",
			MarioColorKeys[i], colors->rgb[i][0], colors->rgb[i][1], colors->rgb[i][2]));
	Emit(f, err, line, (u32)_sprintf(line, "mario_colors_enabled = %u\r\n",
		colors->enabled & SUSAMUNE_MARIO_COLORS_MASK));
}

static void EmitFluddColors(FIL *f, int *err,
	                        const struct SusamuneFluddColorsCfg *colors)
{
	char line[80];
	u32 i;
	if (colors->magic != SUSAMUNE_FLUDD_COLORS_MAGIC ||
	    colors->version != SUSAMUNE_FLUDD_COLORS_VERSION) return;
	for (i = 0; i < SUSAMUNE_FLUDD_COLORS_COUNT; ++i)
		Emit(f, err, line, (u32)_sprintf(line, "%s = %u,%u,%u\r\n",
			FluddColorKeys[i], colors->rgb[i][0], colors->rgb[i][1], colors->rgb[i][2]));
	Emit(f, err, line, (u32)_sprintf(line, "fludd_colors_enabled = %u\r\n",
		colors->enabled & SUSAMUNE_FLUDD_COLORS_MASK));
}

static void EmitILEpisodes(FIL *f, int *err)
{
	const struct SusamuneILEpisodesCfg *choices = SUSAMUNE_IL_EPISODES_PHYS_PTR;
	char line[80];
	u32 i;
	if (choices->magic != SUSAMUNE_IL_EPISODE_MAGIC ||
	    choices->version != SUSAMUNE_IL_EPISODE_VERSION ||
	    choices->count > SUSAMUNE_IL_EPISODE_COUNT) return;
	for (i = 0; i < choices->count; ++i)
		if (choices->episodes[i] <= 8)
			Emit(f, err, line, (u32)_sprintf(line, "%s = %u\r\n",
				ILEpisodeKeys[i], choices->episodes[i]));
	for (i = 0; i < SUSAMUNE_IL_START_COUNT; ++i)
	{
		const u32 start = SusamuneILStartValue(choices->starts, i);
		if (start && start <= 10)
			Emit(f, err, line, (u32)_sprintf(line, "il_start_%u = %u\r\n",
				SusamuneILStartEntry(i), start));
	}
}

static void EmitCreationSection(FIL *f, int *err,
	                            const struct SusamuneCfg *cfg)
{
	const struct SusamuneCreationCfg *d = &cfg->creation;
	char key[40];
	char line[160];
	u32 i;
	u32 word;

	EmitStr(f, err, "[");
	EmitStr(f, err, CreationSection);
	EmitStr(f, err, "]\r\n");
	if ((d->reservedAchievement0 & 0xf8) == 0xd0 && (d->reservedAchievement0 & 7) <= 6)
		Emit(f, err, line, (u32)_sprintf(line, "native_timer_gradient_stops = %u\r\n", d->reservedAchievement0 & 7));

	for (i = 0; i < SUSAMUNE_CREATION_COLOR_COUNT; i++)
	{
		if (d->colorPresent & SUSAMUNE_CREATION_COLOR(i))
			Emit(f, err, line, (u32)_sprintf(
				line, "%s = %u,%u,%u\r\n", CreationColorKeys[i],
				d->rgb[i][0], d->rgb[i][1], d->rgb[i][2]));
	}
	if (d->timerLabelVisiblePresent)
		Emit(f, err, line, (u32)_sprintf(line, "show_timer_label = %u\r\n",
			d->timerLabelVisible));
	if (d->healthStyleMagic == SUSAMUNE_CREATION_HEALTH_STYLE_MAGIC)
		for (i = 0; i < 2; ++i)
			if (d->colorPresent & SUSAMUNE_CREATION_COLOR(SUSAMUNE_CREATION_HEALTH_COLOR + i))
				Emit(f, err, line, (u32)_sprintf(line, "%s_rgb = %u,%u,%u\r\n",
				     i ? "air" : "health", d->healthRgb[i][0], d->healthRgb[i][1], d->healthRgb[i][2]));
	if (d->recentIlPositionPresent)
	{
		Emit(f, err, line, (u32)_sprintf(line, "recent_ils_x = %u\r\n",
			d->recentIlX));
		Emit(f, err, line, (u32)_sprintf(line, "recent_ils_y = %u\r\n",
			d->recentIlY));
		Emit(f, err, line, (u32)_sprintf(line, "recent_ils_scale = %u\r\n",
			d->recentIlScale));
	}
	if (d->reserved0 == SUSAMUNE_CREATION_RECENT_STYLE_MAGIC)
	{
		Emit(f, err, line, (u32)_sprintf(
			line, "recent_ils_text_rgb = %u,%u,%u\r\n",
			d->recentIlTextRgb[0], d->recentIlTextRgb[1], d->recentIlTextRgb[2]));
		Emit(f, err, line, (u32)_sprintf(line, "recent_ils_text_alpha = %u\r\n",
			d->recentIlTextA));
		Emit(f, err, line, (u32)_sprintf(
			line, "recent_ils_background_rgb = %u,%u,%u\r\n",
			d->recentIlBgR, d->recentIlBgG, d->recentIlBgB));
		Emit(f, err, line, (u32)_sprintf(
			line, "recent_ils_background_alpha = %u\r\n", d->recentIlBgA));
		Emit(f, err, line, (u32)_sprintf(
			line, "recent_ils_text_brightness = %u\r\n",
			d->recentIlTextBrightness));
		Emit(f, err, line, (u32)_sprintf(line, "recent_ils_padding = %u\r\n",
			d->recentIlPadding));
	}
	if (d->savestateStyleMagic ==
	    SUSAMUNE_CREATION_SAVESTATE_STYLE_MAGIC)
	{
		Emit(f, err, line, (u32)_sprintf(
			line, "savestate_feedback_x = %u\r\n", d->savestateX));
		Emit(f, err, line, (u32)_sprintf(
			line, "savestate_feedback_y = %u\r\n", d->savestateY));
		Emit(f, err, line, (u32)_sprintf(
			line, "savestate_feedback_scale = %u\r\n", d->savestateScale));
		Emit(f, err, line, (u32)_sprintf(
			line, "savestate_feedback_text_rgb = %u,%u,%u\r\n",
			d->savestateTextRgb[0], d->savestateTextRgb[1],
			d->savestateTextRgb[2]));
		Emit(f, err, line, (u32)_sprintf(
			line, "savestate_feedback_text_alpha = %u\r\n",
			d->savestateTextA));
		Emit(f, err, line, (u32)_sprintf(
			line, "savestate_feedback_background_rgb = %u,%u,%u\r\n",
			d->savestateBgR, d->savestateBgG, d->savestateBgB));
		Emit(f, err, line, (u32)_sprintf(
			line, "savestate_feedback_background_alpha = %u\r\n",
			d->savestateBgA));
		Emit(f, err, line, (u32)_sprintf(
			line, "savestate_feedback_text_brightness = %u\r\n",
			d->savestateTextBrightness));
		Emit(f, err, line, (u32)_sprintf(
			line, "savestate_feedback_padding = %u\r\n",
			d->savestatePadding));
	}
	if (d->achievementStyleMagic ==
	    SUSAMUNE_CREATION_ACHIEVEMENT_STYLE_MAGIC)
	{
		Emit(f, err, line, (u32)_sprintf(
			line, "achievement_popup_x = %u\r\n", d->achievementX));
		Emit(f, err, line, (u32)_sprintf(
			line, "achievement_popup_y = %u\r\n", d->achievementY));
		Emit(f, err, line, (u32)_sprintf(
			line, "achievement_popup_scale = %u\r\n",
			d->achievementScale));
	}
	if (d->stageSessionStyleMagic ==
	    SUSAMUNE_CREATION_STAGE_SESSION_STYLE_MAGIC)
	{
		Emit(f, err, line, (u32)_sprintf(
			line, "stage_session_counter_x = %u\r\n",
			d->stageSessionX));
		Emit(f, err, line, (u32)_sprintf(
			line, "stage_session_counter_y = %u\r\n",
			d->stageSessionY));
		Emit(f, err, line, (u32)_sprintf(
			line, "stage_session_counter_scale = %u\r\n",
			d->stageSessionScale));
	}
	{
		const struct SusamuneWallkickStyleCfg *w = &cfg->wallkickStyle;
		Emit(f, err, line, (u32)_sprintf(line, "wallkick_x = %u\r\n", w->x));
		Emit(f, err, line, (u32)_sprintf(line, "wallkick_y = %u\r\n", w->y));
		Emit(f, err, line, (u32)_sprintf(line, "wallkick_scale = %u\r\n", w->scale));
		Emit(f, err, line, (u32)_sprintf(line, "wallkick_text_alpha = %u\r\n", w->textA));
		Emit(f, err, line, (u32)_sprintf(
			line, "wallkick_background_rgb = %u,%u,%u\r\n",
			w->bgR, w->bgG, w->bgB));
		Emit(f, err, line, (u32)_sprintf(
			line, "wallkick_background_alpha = %u\r\n", w->bgA));
		Emit(f, err, line, (u32)_sprintf(
			line, "wallkick_text_brightness = %u\r\n", w->textBrightness));
		Emit(f, err, line, (u32)_sprintf(line, "wallkick_padding = %u\r\n", w->padding));
		for (i = 0; i < SUSAMUNE_WALLKICK_STYLE_COLOR_COUNT; i++)
			Emit(f, err, line, (u32)_sprintf(
				line, "wallkick_%u_rgb = %u,%u,%u\r\n", i + 1,
				w->rgb[i][0], w->rgb[i][1], w->rgb[i][2]));
		Emit(f, err, line, (u32)_sprintf(
			line, "notification_x = %u\r\n", w->toastX));
		Emit(f, err, line, (u32)_sprintf(
			line, "notification_y = %u\r\n", w->toastY));
		Emit(f, err, line, (u32)_sprintf(
			line, "notification_scale = %u\r\n", w->toastScale));
		Emit(f, err, line, (u32)_sprintf(
			line, "il_pb_popup_x = %u\r\n", w->pbPopupX));
		Emit(f, err, line, (u32)_sprintf(
			line, "il_pb_popup_y = %u\r\n", w->pbPopupY));
		Emit(f, err, line, (u32)_sprintf(
			line, "il_pb_popup_scale = %u\r\n", w->pbPopupScale));
	}
	EmitMovementOverlayStyle(
		f, err, "rollout", &cfg->movementStyle.rollout,
		SUSAMUNE_ROLLOUT_STYLE_COLOR_COUNT);
	EmitMovementOverlayStyle(
		f, err, "dust", &cfg->movementStyle.dust,
		SUSAMUNE_DUST_STYLE_COLOR_COUNT);
	EmitNativeTimerStyle(f, err, &cfg->nativeTimerStyle);
	EmitMarioColors(f, err, MarioColorsBlock());
	EmitFluddColors(f, err, FluddColorsBlock());
	EmitILEpisodes(f, err);
	EmitPracticeDisplayStyles(f, err);
	EmitFinishBreakdown(f, err);
    {
        const struct MoonshineMenuPalette *palette = MOONSHINE_MENU_PALETTE_PHYS_PTR;
        if (MoonshineMenuPaletteValid(palette)) {
            Emit(f, err, line, (u32)_sprintf(line, "menu_colours_custom = %u\r\n", palette->custom));
            for (i=0; i<MENU_COLOUR_COUNT; ++i)
                Emit(f, err, line, (u32)_sprintf(line, "%s = %u,%u,%u\r\n", MenuColourKeys[i],
                    palette->rgb[i][0],palette->rgb[i][1],palette->rgb[i][2]));
        }
    }
	{
		const struct SusamuneOnlineNameCfg *name = SUSAMUNE_ONLINE_NAME_PHYS_PTR;
		if (name->magic == SUSAMUNE_ONLINE_NAME_MAGIC && OnlineNameValid(name->name))
			Emit(f, err, line, (u32)_sprintf(line, "online_name = %s\r\n", name->name));
		EmitOnline(f, err, name);
	}
	EmitFailureBannerStyle(f, err, &cfg->wallkickStyle);
	if (cfg->wallkickStyle.nativeTimerModesMagic == SUSAMUNE_NATIVE_TIMER_MODES_MAGIC)
		Emit(f, err, line, (u32)_sprintf(line, "native_timer_custom_mask = %u\r\n",
		     (((u32)cfg->wallkickStyle.nativeTimerCustomMask[0] << 8) |
		      cfg->wallkickStyle.nativeTimerCustomMask[1]) & SUSAMUNE_NATIVE_TIMER_CUSTOM_MASK));
	for (word = 0; word < SUSAMUNE_CREATION_WORD_COUNT; word++)
	{
		const struct SusamuneCreationWordCfg *w = &d->words[word];
		const u32 n = word + 1;
		if (w->reserved & 0x80) {
			Emit(f, err, line, (u32)_sprintf(line, "word%u_gradient_stops = %u\r\n", n, w->reserved & 7));
			const u32 motion = SusamuneWordMotion(w->reserved, d->stageSessionReserved, word);
			Emit(f, err, line, (u32)_sprintf(line, "word%u_gradient_motion = %u\r\n", n, motion));
			Emit(f, err, line, (u32)_sprintf(line, "word%u_gradient_speed = %u\r\n", n, (w->reserved >> 5) & 3));
		}

		Emit(f, err, line, (u32)_sprintf(line, "word%u_text = %s\r\n", n, w->text));
		Emit(f, err, line, (u32)_sprintf(line, "word%u_visible = %u\r\n", n, w->visible));
		Emit(f, err, line, (u32)_sprintf(line, "word%u_x = %u\r\n", n, w->x));
		Emit(f, err, line, (u32)_sprintf(line, "word%u_y = %u\r\n", n, w->y));
		Emit(f, err, line, (u32)_sprintf(line, "word%u_scale = %u\r\n", n, w->scale));
		Emit(f, err, line, (u32)_sprintf(line, "word%u_text_alpha = %u\r\n", n, w->textA));
		Emit(f, err, line, (u32)_sprintf(line, "word%u_text_brightness = %u\r\n", n, w->textBrightness));
		Emit(f, err, line, (u32)_sprintf(line, "word%u_background_r = %u\r\n", n, w->bgR));
		Emit(f, err, line, (u32)_sprintf(line, "word%u_background_g = %u\r\n", n, w->bgG));
		Emit(f, err, line, (u32)_sprintf(line, "word%u_background_b = %u\r\n", n, w->bgB));
		Emit(f, err, line, (u32)_sprintf(line, "word%u_background_alpha = %u\r\n", n, w->bgA));
		Emit(f, err, line, (u32)_sprintf(line, "word%u_padding = %u\r\n", n, w->padding));
		Emit(f, err, line, (u32)_sprintf(
			line, "word%u_text_rgb = %u,%u,%u\r\n", n,
			w->rgb[0][0], w->rgb[0][1], w->rgb[0][2]));
		for (i = 1; i < SUSAMUNE_CREATION_WORD_CHARS; i++)
		{
			if (w->rgb[i][0] == w->rgb[0][0] &&
			    w->rgb[i][1] == w->rgb[0][1] &&
			    w->rgb[i][2] == w->rgb[0][2])
				continue;
			_sprintf(key, "word%u_char_%u_rgb", n, i + 1);
			Emit(f, err, line, (u32)_sprintf(
				line, "%s = %u,%u,%u\r\n", key,
				w->rgb[i][0], w->rgb[i][1], w->rgb[i][2]));
		}
	}
}

static const char kIniBanner[] =
	"; Moonshine settings\r\n"
	"; Written by the Moonshine Launcher. Values are edited in-game from the\r\n"
	"; mod menu; the section for the game version you are running is rewritten\r\n"
	"; whenever the menu is closed with changes pending, so comments added\r\n"
	"; inside it are lost. Everything else in this file is preserved.\r\n"
	";\r\n"
	"; Each disc has settings, binds, input_display, metadata_display,\r\n"
	"; qft_display and creation sections.\r\n"
	"; Their suffix is jp = GMSJ, us = GMSE, or pal = GMSP.\r\n"
	"; Metadata format uses \\n for lines and placeholders such as <x> or <HSpd|.2>.\r\n"
	";\r\n"
	"; Bind values are button combinations like Y+Start, or none. menu_toggle\r\n"
	"; is what opens the mod menu -- if you rebind it to something you cannot\r\n"
	"; reproduce, set it back here.\r\n"
	"\r\n"
	"[" SUSAMUNE_INI_SECTION_NINTENDONT "]\r\n";

// Rewrite the ini with this version's six sections replaced.
//
// The whole point of the copy-through is that the other versions' settings are
// never materialised: they exist only as the text we are reading back here.
// Everything outside our six sections -- other regions, [nintendont], comments,
// blank lines -- lands in the output unchanged and in its original order.
static int WriteIniFile(const struct SusamuneCfg *cfg)
{
	FIL   f;
	FILINFO info;
	const char *path = SusamuneCfgIniPath();
	char  tempPath[SUSAMUNE_INI_TRANSACTION_PATH_MAX];
	char  backupPath[SUSAMUNE_INI_TRANSACTION_PATH_MAX];
	char *buf = NULL;
	char *line;
	UINT  read = 0;
	FSIZE_t fileSize = 0;
	int   ret;
	int   closeRet;
	int   err = FR_OK;
	bool  skipping = false;
	bool  wroteSettings = false;
	bool  wroteBinds = false;
	bool  wroteInputDisplay = false;
	bool  wroteMetadataDisplay = false;
	bool  wroteQftDisplay = false;
	bool  wroteCreation = false;
	bool  hadOriginal = false;

	if (!BuildIniSiblingPath(tempPath, sizeof(tempPath), path, ".tmp") ||
	    !BuildIniSiblingPath(backupPath, sizeof(backupPath), path, ".bak"))
	{
		free(buf);
		return FR_INVALID_NAME;
	}
	ret = RecoverIniFile(path);
	if (ret != FR_OK)
	{
		free(buf);
		return ret;
	}

	ret = f_open_char(&f, path, FA_READ | FA_OPEN_EXISTING);
	if (ret == FR_OK)
	{
		hadOriginal = true;
		// FatFs f_open does not initialize FIL.obj.attr.
		ret = f_stat_char(path, &info);
		if (ret != FR_OK || (info.fattrib & AM_RDO))
		{
			closeRet = f_close(&f);
			free(buf);
			if (ret != FR_OK)
				return ret;
			return closeRet == FR_OK ? FR_DENIED : closeRet;
		}
		fileSize = f_size(&f);
		// Refuse rather than truncate: a partial copy-through would silently
		// delete another version's settings.
		if (fileSize >= SUSAMUNE_INI_BUF_SIZE)
		{
			closeRet = f_close(&f);
			free(buf);
			return closeRet == FR_OK ? FR_NOT_ENOUGH_CORE : closeRet;
		}
		buf = (char*)malloca((u32)fileSize + 1, 32);
		if (buf == NULL)
		{
			closeRet = f_close(&f);
			return closeRet == FR_OK ? FR_NOT_ENOUGH_CORE : closeRet;
		}
		ret = f_read(&f, buf, (u32)fileSize, &read);
		closeRet = f_close(&f);
		if (ret != FR_OK || read != fileSize || closeRet != FR_OK)
		{
			free(buf);
			if (ret != FR_OK)
				return ret;
			return closeRet != FR_OK ? closeRet : FR_DISK_ERR;
		}
		if (memchr(buf, '\0', read))
		{
			free(buf);
			return FR_INT_ERR;
		}
		buf[read] = '\0';
	}
	else if (ret != FR_NO_FILE && ret != FR_NO_PATH)
	{
		free(buf);
		return ret;
	}
	else
	{
		buf = (char*)malloca(1, 32);
		if (buf == NULL)
			return FR_NOT_ENOUGH_CORE;
		buf[0] = '\0';
	}

	ret = f_open_char(&f, tempPath, FA_WRITE | FA_CREATE_ALWAYS);
	if (ret != FR_OK)
	{
		free(buf);
		return ret;
	}

	if (read == 0)
		Emit(&f, &err, kIniBanner, (u32)(sizeof(kIniBanner) - 1));

	line = buf;
	while (*line)
	{
		char *newline = strchr(line, '\n');
		char *next = newline ? newline + 1 : line + strlen(line);
		if (newline)
			*newline = '\0';
		const char *text = SkipIniPrefix(line);

		if (text[0] == '[')
		{
			const char *close = strchr(text, ']');
			if (close)
			{
				// Copy the name out rather than punching a NUL into the line:
				// the OTHER branch below has to emit it back verbatim.
				char sect[SUSAMUNE_SECTION_NAME_MAX];
				enum IniSection kind = SECTION_OTHER;
				u32  len = (u32)(close - text - 1);

				if (len < sizeof(sect))
				{
					memcpy(sect, text + 1, len);
					sect[len] = '\0';
					kind = ClassifySection(Trim(sect));
				}

				skipping = (kind != SECTION_OTHER);
				if (kind == SECTION_SETTINGS && !wroteSettings)
				{
					EmitSettingsSection(&f, &err, cfg);
					wroteSettings = true;
				}
				else if (kind == SECTION_BINDS && !wroteBinds)
				{
					EmitBindsSection(&f, &err, cfg);
					wroteBinds = true;
				}
				else if (kind == SECTION_INPUT_DISPLAY && !wroteInputDisplay)
				{
					EmitInputDisplaySection(&f, &err, cfg);
					wroteInputDisplay = true;
				}
				else if (kind == SECTION_METADATA_DISPLAY && !wroteMetadataDisplay)
				{
					EmitMetadataDisplaySection(&f, &err, cfg);
					wroteMetadataDisplay = true;
				}
				else if (kind == SECTION_QFT_DISPLAY && !wroteQftDisplay)
				{
					EmitQftDisplaySection(&f, &err, cfg);
					wroteQftDisplay = true;
				}
				else if (kind == SECTION_CREATION && !wroteCreation)
				{
					EmitCreationSection(&f, &err, cfg);
					wroteCreation = true;
				}
			}
		}

		if (!skipping)
		{
			if (newline)
				*newline = '\n';
			Emit(&f, &err, line, (u32)(next - line));
		}
		line = next;
	}

	// Absent sections (a fresh file, or a version this card has not run yet)
	// are appended.
	if (!wroteSettings)
	{
		EmitStr(&f, &err, "\r\n");
		EmitSettingsSection(&f, &err, cfg);
	}
	if (!wroteBinds)
	{
		EmitStr(&f, &err, "\r\n");
		EmitBindsSection(&f, &err, cfg);
	}
	if (!wroteInputDisplay)
	{
		EmitStr(&f, &err, "\r\n");
		EmitInputDisplaySection(&f, &err, cfg);
	}
	if (!wroteMetadataDisplay)
	{
		EmitStr(&f, &err, "\r\n");
		EmitMetadataDisplaySection(&f, &err, cfg);
	}
	if (!wroteQftDisplay)
	{
		EmitStr(&f, &err, "\r\n");
		EmitQftDisplaySection(&f, &err, cfg);
	}
	if (!wroteCreation)
	{
		EmitStr(&f, &err, "\r\n");
		EmitCreationSection(&f, &err, cfg);
	}

	if (err == FR_OK && f_size(&f) >= SUSAMUNE_INI_BUF_SIZE)
		err = FR_NOT_ENOUGH_CORE;
	ret = f_close(&f);
	if (err == FR_OK && ret != FR_OK)
		err = ret;
	if (err == FR_OK)
		err = CommitIniFile(path, tempPath, backupPath, hadOriginal);
	free(buf);
	return err;
}

// ---------------------------------------------------------------------
// Entry points
// ---------------------------------------------------------------------

static void InitCreationDefaults(struct SusamuneCreationCfg *cfg)
{
	u32 i;
	u32 word;

	cfg->magic = SUSAMUNE_CREATION_CFG_MAGIC;
	cfg->version = SUSAMUNE_CREATION_CFG_VERSION;
	cfg->reserved0 = SUSAMUNE_CREATION_RECENT_STYLE_MAGIC;
	cfg->colorPresent = 0;
	cfg->recentIlScale = 100;
	cfg->recentIlX = 382;
	cfg->recentIlY = 92;
	cfg->recentIlPositionPresent = 0;
	cfg->timerLabelVisible = 1;
	cfg->timerLabelVisiblePresent = 0;
	cfg->healthStyleMagic = 0;
	cfg->recentIlTextRgb[0] = 255;
	cfg->recentIlTextRgb[1] = 255;
	cfg->recentIlTextRgb[2] = 255;
	cfg->recentIlTextA = 255;
	cfg->recentIlBgR = 12;
	cfg->recentIlBgG = 20;
	cfg->recentIlBgB = 34;
	cfg->recentIlBgA = 205;
	cfg->recentIlTextBrightness = 100;
	cfg->recentIlPadding = 10;
	memset(cfg->healthRgb, 0, sizeof(cfg->healthRgb));
	cfg->savestateStyleMagic = SUSAMUNE_CREATION_SAVESTATE_STYLE_MAGIC;
	cfg->savestateX = 30;
	cfg->savestateY = 418;
	cfg->savestateScale = 80;
	cfg->savestateTextA = 255;
	cfg->savestateBgR = 0;
	cfg->savestateBgG = 0;
	cfg->savestateBgB = 0;
	cfg->savestateBgA = 200;
	cfg->savestateTextBrightness = 100;
	cfg->savestatePadding = 8;
	cfg->savestateTextRgb[0] = 255;
	cfg->savestateTextRgb[1] = 255;
	cfg->savestateTextRgb[2] = 255;
	cfg->achievementStyleMagic =
		SUSAMUNE_CREATION_ACHIEVEMENT_STYLE_MAGIC;
	cfg->reservedAchievement0 = 0;
	cfg->achievementX = 115;
	cfg->achievementY = 96;
	cfg->achievementScale = 100;
	cfg->stageSessionStyleMagic =
		SUSAMUNE_CREATION_STAGE_SESSION_STYLE_MAGIC;
	cfg->stageSessionX = 570;
	cfg->stageSessionY = 40;
	cfg->stageSessionScale = 100;
	cfg->stageSessionReserved = 0;
	for (i = 0; i < SUSAMUNE_CREATION_COLOR_COUNT; i++)
	{
		cfg->rgb[i][0] = 255;
		cfg->rgb[i][1] = 255;
		cfg->rgb[i][2] = 255;
	}
	cfg->rgb[SUSAMUNE_CREATION_MENU_BG][0] = 24;
	cfg->rgb[SUSAMUNE_CREATION_MENU_BG][1] = 28;
	cfg->rgb[SUSAMUNE_CREATION_MENU_BG][2] = 40;
	for (word = 0; word < SUSAMUNE_CREATION_WORD_COUNT; word++)
	{
		struct SusamuneCreationWordCfg *w = &cfg->words[word];
		w->x = 220;
		w->y = (u16)(80 + word * 42);
		w->scale = 100;
		w->textA = 255;
		w->bgR = w->bgG = w->bgB = 0;
		w->bgA = 128;
		w->textBrightness = 100;
		w->padding = 2;
		w->visible = 0;
		w->length = (u8)_sprintf(w->text, "Custom Text %u", word + 1);
		for (i = 0; i < SUSAMUNE_CREATION_WORD_CHARS; i++)
			w->rgb[i][0] = w->rgb[i][1] = w->rgb[i][2] = 255;
	}
}

static void InitWallkickStyleDefaults(struct SusamuneWallkickStyleCfg *cfg)
{
	u32 i;
	memset(cfg, 0, sizeof(*cfg));
	cfg->magic = SUSAMUNE_WALLKICK_STYLE_MAGIC;
	cfg->version = SUSAMUNE_WALLKICK_STYLE_VERSION;
	cfg->x = 300;
	cfg->y = 106;
	cfg->scale = 90;
	cfg->textA = 255;
	cfg->bgA = 185;
	cfg->textBrightness = 100;
	cfg->padding = 5;
	cfg->notificationStyleMagic = SUSAMUNE_NOTIFICATION_STYLE_MAGIC;
	cfg->toastX = 20;
	cfg->toastY = 412;
	cfg->toastScale = 100;
	cfg->pbPopupX = 320;
	cfg->pbPopupY = 42;
	cfg->pbPopupScale = 100;
	for (i = 0; i < SUSAMUNE_WALLKICK_STYLE_COLOR_COUNT; i++)
		cfg->rgb[i][0] = cfg->rgb[i][1] = cfg->rgb[i][2] = 255;
}

static void InitMovementOverlayStyleDefaults(
	struct SusamuneMovementOverlayStyleCfg *cfg)
{
	u32 i;
	cfg->x = 300;
	cfg->y = 106;
	cfg->scale = 90;
	cfg->textA = 255;
	cfg->bgA = 185;
	cfg->textBrightness = 100;
	cfg->padding = 5;
	for (i = 0; i < SUSAMUNE_MOVEMENT_STYLE_COLOR_COUNT; i++)
		cfg->rgb[i][0] = cfg->rgb[i][1] = cfg->rgb[i][2] = 255;
}

static void InitMovementStyleDefaults(struct SusamuneMovementStyleCfg *cfg)
{
	memset(cfg, 0, sizeof(*cfg));
	cfg->magic = SUSAMUNE_MOVEMENT_STYLE_MAGIC;
	cfg->version = SUSAMUNE_MOVEMENT_STYLE_VERSION;
	InitMovementOverlayStyleDefaults(&cfg->rollout);
	InitMovementOverlayStyleDefaults(&cfg->dust);
}

static void InitMarioColorsDefaults(struct SusamuneMarioColorsCfg *colors)
{
	memset(colors, 0, sizeof(*colors));
	colors->magic = SUSAMUNE_MARIO_COLORS_MAGIC;
	colors->version = SUSAMUNE_MARIO_COLORS_VERSION;
	memset(colors->rgb, 255, sizeof(colors->rgb));
}

static void InitFluddColorsDefaults(struct SusamuneFluddColorsCfg *colors)
{
	memset(colors, 0, sizeof(*colors));
	colors->magic = SUSAMUNE_FLUDD_COLORS_MAGIC;
	colors->version = SUSAMUNE_FLUDD_COLORS_VERSION;
	memset(colors->rgb, 255, sizeof(colors->rgb));
}

void SusamuneCfgInit(void)
{
	struct SusamuneCfg *cfg = CfgBlock();
	struct SusamuneMarioColorsCfg *marioColors = MarioColorsBlock();
	struct SusamuneFluddColorsCfg *fluddColors = FluddColorsBlock();
	struct SusamuneProgressCfg *progress = ProgressBlock();
	struct SusamuneStagePlaylistsCfg *playlists = StagePlaylistBlock();
	struct SusamuneStageTargetsCfg *targets = StageTargetBlock();
	struct SusamuneSplitStatsCfg *splitStats = SplitStatsBlock();
	const char *region = SUSAMUNE_MOD_REGION_TAG(GAME_ID);
	FIL   f;
	char *buf;
	UINT  read;
	FSIZE_t fileSize;
	u32   i;
	int   ret;
	int   closeRet;
	bool  settingsReadSafe;
	bool  noConfig;

	// Zero the block unconditionally: it survives across app launches, and a
	// stale one left by an earlier boot would be adopted wholesale by a mod
	// that happens to be running now.
	memset(cfg, 0, sizeof(struct SusamuneCfg));
	memset(marioColors, 0, sizeof(*marioColors));
	memset(fluddColors, 0, sizeof(*fluddColors));
	memset(progress, 0, sizeof(struct SusamuneProgressCfg));
	memset(playlists, 0, sizeof(struct SusamuneStagePlaylistsCfg));
	memset(targets, 0, sizeof(struct SusamuneStageTargetsCfg));
	memset(splitStats, 0, sizeof(struct SusamuneSplitStatsCfg));
	CfgReady = false;
	PbReady = false;
	HoverlessReady = false;
	ProgressReady = false;
	StagePlaylistReady = false;
	StageTargetReady = false;
	SplitStatsReady = false;

	if (!SusamuneCfgStorageAvailable())
	{
		// The launcher device was different from drive 0 and could not be
		// mounted. Zero magic advertises an unsupported backend to the mod.
		sync_after_write(cfg, sizeof(struct SusamuneCfg));
		sync_after_write(marioColors, sizeof(*marioColors));
		sync_after_write(fluddColors, sizeof(*fluddColors));
		sync_after_write(progress, sizeof(struct SusamuneProgressCfg));
		sync_after_write(playlists, sizeof(struct SusamuneStagePlaylistsCfg));
		sync_after_write(targets, sizeof(struct SusamuneStageTargetsCfg));
		sync_after_write(splitStats, sizeof(struct SusamuneSplitStatsCfg));
		return;
	}

	if (region == NULL)
	{
		// Not one of the supported discs, so there is no mod asking for
		// settings and no section of the ini that belongs to this run. Leaving
		// magic zeroed is what makes the mod (if any) report "no launcher".
		sync_after_write(cfg, sizeof(struct SusamuneCfg));
		sync_after_write(marioColors, sizeof(*marioColors));
		sync_after_write(fluddColors, sizeof(*fluddColors));
		sync_after_write(progress, sizeof(struct SusamuneProgressCfg));
		sync_after_write(playlists, sizeof(struct SusamuneStagePlaylistsCfg));
		sync_after_write(targets, sizeof(struct SusamuneStageTargetsCfg));
		sync_after_write(splitStats, sizeof(struct SusamuneSplitStatsCfg));
		CfgReady = false;
		return;
	}

	BuildSectionName(SettingsSection, SUSAMUNE_INI_SECTION_SETTINGS, region);
	BuildSectionName(BindsSection, SUSAMUNE_INI_SECTION_BINDS, region);
	BuildSectionName(InputDisplaySection, SUSAMUNE_INI_SECTION_INPUT_DISPLAY, region);
	BuildSectionName(MetadataDisplaySection, SUSAMUNE_INI_SECTION_METADATA_DISPLAY, region);
	BuildSectionName(QftDisplaySection, SUSAMUNE_INI_SECTION_QFT_DISPLAY, region);
	BuildSectionName(CreationSection, SUSAMUNE_INI_SECTION_CREATION, region);

	cfg->flags |= SUSAMUNE_CFG_FLAG_SETTINGS_TAIL;
	for (i = 0; i < SUSAMUNE_CFG_TOTAL_SETTINGS; i++)
		SusamuneCfgSetSetting(cfg, i, SUSAMUNE_CFG_UNSET);
	for (i = 0; i < SUSAMUNE_CFG_MAX_BINDS; i++)
		cfg->binds[i] = SUSAMUNE_CFG_BIND_UNSET;
	cfg->inputDisplay.magic          = SUSAMUNE_INPUT_CFG_MAGIC;
	cfg->inputDisplay.version        = SUSAMUNE_INPUT_CFG_VERSION;
	cfg->inputDisplay.x              = SUSAMUNE_INPUT_CFG_U16_UNSET;
	cfg->inputDisplay.y              = SUSAMUNE_INPUT_CFG_U16_UNSET;
	cfg->inputDisplay.startVisible   = SUSAMUNE_INPUT_CFG_U8_UNSET;
	cfg->inputDisplay.scale          = SUSAMUNE_INPUT_CFG_U8_UNSET;
	cfg->inputDisplay.bgR            = SUSAMUNE_INPUT_CFG_U8_UNSET;
	cfg->inputDisplay.bgG            = SUSAMUNE_INPUT_CFG_U8_UNSET;
	cfg->inputDisplay.bgB            = SUSAMUNE_INPUT_CFG_U8_UNSET;
	cfg->inputDisplay.bgA            = SUSAMUNE_INPUT_CFG_U8_UNSET;
	cfg->inputDisplay.brightness     = SUSAMUNE_INPUT_CFG_U8_UNSET;
	cfg->inputDisplay.valueMode      = SUSAMUNE_INPUT_CFG_U8_UNSET;
	cfg->inputDisplay.valueSource    = SUSAMUNE_INPUT_CFG_U8_UNSET;
	cfg->inputDisplay.valuePlacement = SUSAMUNE_INPUT_CFG_U8_UNSET;

	memset(&cfg->metadataDisplay, SUSAMUNE_METADATA_FORMAT_UNSET,
	       sizeof(cfg->metadataDisplay));
	cfg->metadataDisplay.magic        = SUSAMUNE_METADATA_CFG_MAGIC;
	cfg->metadataDisplay.version      = SUSAMUNE_METADATA_CFG_VERSION;
	cfg->metadataDisplay.x            = SUSAMUNE_INPUT_CFG_U16_UNSET;
	cfg->metadataDisplay.y            = SUSAMUNE_INPUT_CFG_U16_UNSET;
	cfg->metadataDisplay.fieldMask    = SUSAMUNE_INPUT_CFG_U16_UNSET;
	cfg->metadataDisplay.startVisible = SUSAMUNE_INPUT_CFG_U8_UNSET;
	cfg->metadataDisplay.scale        = SUSAMUNE_INPUT_CFG_U8_UNSET;
	cfg->metadataDisplay.labelMode    = SUSAMUNE_INPUT_CFG_U8_UNSET;

	cfg->qftDisplay.magic   = SUSAMUNE_QFT_DISPLAY_CFG_MAGIC;
	cfg->qftDisplay.version = SUSAMUNE_QFT_DISPLAY_CFG_VERSION;
	cfg->qftDisplay.present = 0;
	cfg->qftDisplay.slotPresent = 0;
	cfg->metadataStyle.magic = SUSAMUNE_METADATA_STYLE_MAGIC;
	cfg->metadataStyle.version = SUSAMUNE_METADATA_STYLE_VERSION;
	cfg->metadataStyle.present = 0;
	cfg->inputStyle.magic = SUSAMUNE_INPUT_STYLE_MAGIC;
	cfg->inputStyle.version = SUSAMUNE_INPUT_STYLE_VERSION;
	cfg->inputStyle.present = 0;
	InitCreationDefaults(&cfg->creation);
	InitWallkickStyleDefaults(&cfg->wallkickStyle);
	InitMovementStyleDefaults(&cfg->movementStyle);
	InitMarioColorsDefaults(marioColors);
	InitFluddColorsDefaults(fluddColors);
	memset(SUSAMUNE_IL_EPISODES_PHYS_PTR, 0, sizeof(struct SusamuneILEpisodesCfg));
	SUSAMUNE_IL_EPISODES_PHYS_PTR->magic = SUSAMUNE_IL_EPISODE_MAGIC;
	SUSAMUNE_IL_EPISODES_PHYS_PTR->version = SUSAMUNE_IL_EPISODE_VERSION;
	SUSAMUNE_IL_EPISODES_PHYS_PTR->count = SUSAMUNE_IL_EPISODE_COUNT;
	SusamunePracticeDisplayStyleInit(SUSAMUNE_PRACTICE_DISPLAY_STYLE_PHYS_PTR);
	SusamuneFinishBreakdownInit(SUSAMUNE_FINISH_BREAKDOWN_PHYS_PTR);
	MoonshineMenuPaletteInit(MOONSHINE_MENU_PALETTE_PHYS_PTR);
	MoonshineHudStylesInit(MOONSHINE_HUD_STYLES_PHYS);
	memset(SUSAMUNE_ONLINE_NAME_PHYS_PTR, 0, sizeof(struct SusamuneOnlineNameCfg));
	SUSAMUNE_ONLINE_NAME_PHYS_PTR->magic = SUSAMUNE_ONLINE_NAME_MAGIC;
	SUSAMUNE_ONLINE_NAME_PHYS_PTR->contactsAbi = 1;
	memset(SUSAMUNE_ONLINE_CONTACTS_PHYS_PTR, 0, sizeof(struct SusamuneOnlineContacts));
	SUSAMUNE_ONLINE_CONTACTS_PHYS_PTR->magic = SUSAMUNE_ONLINE_CONTACTS_MAGIC;

	cfg->magic     = SUSAMUNE_CFG_MAGIC;
	cfg->version   = SUSAMUNE_CFG_VERSION;
	cfg->count     = (u16)SETTING_KEY_COUNT;
	cfg->bindCount = (u16)BIND_KEY_COUNT;
	cfg->flags     = SUSAMUNE_CFG_FLAG_INPUT_DISPLAY |
	                 SUSAMUNE_CFG_FLAG_METADATA_DISPLAY |
	                 SUSAMUNE_CFG_FLAG_QFT_DISPLAY |
	                 SUSAMUNE_CFG_FLAG_METADATA_STYLE |
	                 SUSAMUNE_CFG_FLAG_INPUT_STYLE |
	                 SUSAMUNE_CFG_FLAG_CREATION |
	                 SUSAMUNE_CFG_FLAG_WALLKICK_STYLE |
	                 SUSAMUNE_CFG_FLAG_MOVEMENT_STYLE |
	                 SUSAMUNE_CFG_FLAG_NATIVE_TIMER_STYLE |
	                 SUSAMUNE_CFG_FLAG_MARIO_COLORS |
	                 SUSAMUNE_CFG_FLAG_FLUDD_COLORS |
	                 SUSAMUNE_CFG_FLAG_IL_EPISODES |
	                 SUSAMUNE_CFG_FLAG_PRACTICE_DISPLAY_STYLE | SUSAMUNE_CFG_FLAG_SETTINGS_TAIL |
	                 SUSAMUNE_FINISH_BREAKDOWN_FLAG | SUSAMUNE_ONLINE_NAME_FLAG | MOONSHINE_MENU_PALETTE_FLAG | MOONSHINE_HUD_STYLES_FLAG |
	                 SUSAMUNE_CFG_FLAG_STATE_POOL_EXPANSION |
	                 SUSAMUNE_CFG_FLAG_STATE_CODEC_RELOCATED |
	                 MOONSHINE_LAYOUT_CFG_FLAG;
	if (InitPbFiles(cfg, region))
		cfg->flags |= SUSAMUNE_CFG_FLAG_ILING_PBS |
		              SUSAMUNE_CFG_FLAG_ILING_PROFILES;
	InitHoverless(region);
	cfg->flags |= SUSAMUNE_HOVERLESS_FLAG;
	if (InitProgressFiles(progress))
		cfg->flags |= SUSAMUNE_CFG_FLAG_PROGRESS;
	if (InitStagePlaylistFiles(playlists))
		cfg->flags |= SUSAMUNE_CFG_FLAG_STAGE_PLAYLISTS;
	InitStageTargetFiles(targets, region);
	cfg->flags |= SUSAMUNE_CFG_FLAG_STAGE_TARGETS;
	InitSplitStatsFiles(splitStats);
	// Publish even a read-only snapshot so the UI can distinguish an unsafe
	// future/unreadable journal from a launcher with no backend.
	cfg->flags |= SUSAMUNE_CFG_FLAG_SPLIT_STATS_V9;

	settingsReadSafe = false;
	noConfig = false;
	ret = RecoverIniFile(SusamuneCfgIniPath());
	if (ret == FR_OK)
		ret = f_open_char(&f, SusamuneCfgIniPath(),
		                  FA_READ | FA_OPEN_EXISTING);
	if (ret == FR_OK)
	{
		fileSize = f_size(&f);
		if (fileSize >= SUSAMUNE_INI_BUF_SIZE)
		{
			closeRet = f_close(&f);
			ret = closeRet == FR_OK ? FR_NOT_ENOUGH_CORE : closeRet;
		}
		else
		{
			buf = (char*)malloca((u32)fileSize + 1, 32);
			if (buf == NULL)
			{
				closeRet = f_close(&f);
				ret = closeRet == FR_OK ? FR_NOT_ENOUGH_CORE : closeRet;
			}
			else
			{
				read = 0;
				ret = f_read(&f, buf, (u32)fileSize,
				             &read);
				closeRet = f_close(&f);
				if (ret == FR_OK && read == fileSize && closeRet == FR_OK &&
				    !memchr(buf, '\0', read))
				{
					buf[read] = '\0';
					ParseIni(buf, cfg);
					settingsReadSafe = true;
					noConfig = !SawSettingsSection;
				}
				else if (ret == FR_OK)
				{
					ret = closeRet != FR_OK ? closeRet :
					      read == fileSize ? FR_INT_ERR : FR_DISK_ERR;
				}
				free(buf);
			}
		}
	}
	else if (ret == FR_NO_FILE || ret == FR_NO_PATH)
	{
		settingsReadSafe = true;
		noConfig = true;
	}

	if (settingsReadSafe)
	{
		if (noConfig)
		{
			// Only a confirmed missing section may author defaults.
			cfg->flags |= SUSAMUNE_CFG_FLAG_NO_CONFIG;
			dbgprintf("Susamune: no " SUSAMUNE_INI_PATH
			          " section [%s], using defaults\r\n", SettingsSection);
		}
		else
		{
			dbgprintf("Susamune: loaded " SUSAMUNE_INI_PATH " [%s]\r\n",
			          SettingsSection);
		}
	}
	else
	{
		// Keep independent journals available, but make settings read-only for
		// this boot so defaults cannot replace a file we failed to read.
		cfg->flags |= SUSAMUNE_CFG_FLAG_SETTINGS_READ_ERROR;
		dbgprintf("Susamune: unsafe " SUSAMUNE_INI_PATH
		          " read (%d), settings disabled\r\n", ret);
	}

	sync_after_write(cfg, sizeof(struct SusamuneCfg));
	sync_after_write(marioColors, sizeof(*marioColors));
	sync_after_write(fluddColors, sizeof(*fluddColors));
	sync_after_write(SUSAMUNE_IL_EPISODES_PHYS_PTR, sizeof(struct SusamuneILEpisodesCfg));
	sync_after_write(SUSAMUNE_PRACTICE_DISPLAY_STYLE_PHYS_PTR, sizeof(struct SusamunePracticeDisplayStyleCfg));
	sync_after_write(SUSAMUNE_FINISH_BREAKDOWN_PHYS_PTR, sizeof(struct SusamuneFinishBreakdownCfg));
	sync_after_write(MOONSHINE_MENU_PALETTE_PHYS_PTR, sizeof(struct MoonshineMenuPalette));
	sync_after_write(MOONSHINE_HUD_STYLES_PHYS, sizeof(struct MoonshineHudStyles));
	sync_after_write(SUSAMUNE_ONLINE_NAME_PHYS_PTR, sizeof(struct SusamuneOnlineNameCfg));
	sync_after_write(SUSAMUNE_ONLINE_CONTACTS_PHYS_PTR, sizeof(struct SusamuneOnlineContacts));
	sync_after_write((void *)SUSAMUNE_CFG_SETTINGS_TAIL(cfg), SUSAMUNE_CFG_SETTINGS_TAIL_SIZE);
	sync_after_write(progress, sizeof(struct SusamuneProgressCfg));
	sync_after_write(playlists, sizeof(struct SusamuneStagePlaylistsCfg));
	sync_after_write(targets, sizeof(struct SusamuneStageTargetsCfg));
	sync_after_write(splitStats, sizeof(struct SusamuneSplitStatsCfg));

	CfgAckSeq = 0;
	CfgReady  = settingsReadSafe;
}

bool SusamuneCfgPending(void)
{
	struct SusamuneCfg *cfg = CfgBlock();

	if (!CfgReady)
		return false;

	// Line 0 only: the mod owns it, and reading just that keeps this cheap
	// enough to call every pass of the main loop.
	sync_before_read(cfg, 32);
	return cfg->saveSeq != CfgAckSeq;
}

void SusamuneCfgService(void)
{
	struct SusamuneCfg *cfg = CfgBlock();
	u32 seq;
	int ret;

	// Keep the independent PB payload out of this cache transaction.
	sync_before_read(cfg, 32);
	sync_before_read(cfg->values,
	                 sizeof(cfg->values) + sizeof(cfg->binds) +
	                 sizeof(cfg->inputDisplay) + sizeof(cfg->metadataDisplay));
	sync_before_read(&cfg->qftDisplay,
	                 sizeof(cfg->qftDisplay) + sizeof(cfg->metadataStyle) +
	                 sizeof(cfg->inputStyle) + sizeof(cfg->creation) +
	                 sizeof(cfg->wallkickStyle));
	sync_before_read(&cfg->movementStyle,
	                 sizeof(cfg->movementStyle) + sizeof(cfg->nativeTimerStyle));
	sync_before_read(MarioColorsBlock(), sizeof(struct SusamuneMarioColorsCfg));
	sync_before_read(FluddColorsBlock(), sizeof(struct SusamuneFluddColorsCfg));
	sync_before_read(SUSAMUNE_IL_EPISODES_PHYS_PTR, sizeof(struct SusamuneILEpisodesCfg));
	sync_before_read(SUSAMUNE_PRACTICE_DISPLAY_STYLE_PHYS_PTR, sizeof(struct SusamunePracticeDisplayStyleCfg));
	sync_before_read(SUSAMUNE_FINISH_BREAKDOWN_PHYS_PTR, sizeof(struct SusamuneFinishBreakdownCfg));
	sync_before_read(MOONSHINE_MENU_PALETTE_PHYS_PTR, sizeof(struct MoonshineMenuPalette));
	sync_before_read(MOONSHINE_HUD_STYLES_PHYS, sizeof(struct MoonshineHudStyles));
	sync_before_read(SUSAMUNE_ONLINE_NAME_PHYS_PTR, sizeof(struct SusamuneOnlineNameCfg));
	sync_before_read(SUSAMUNE_ONLINE_CONTACTS_PHYS_PTR, sizeof(struct SusamuneOnlineContacts));
	sync_before_read((void *)SUSAMUNE_CFG_SETTINGS_TAIL(cfg), SUSAMUNE_CFG_SETTINGS_TAIL_SIZE);
	seq = cfg->saveSeq;

	ret = WriteIniFile(cfg);
	if (ret != FR_OK)
		dbgprintf("Susamune: failed to write " SUSAMUNE_INI_PATH " (%d)\r\n", ret);

	cfg->status = (u32)ret;
	cfg->ackSeq = seq;
	CfgAckSeq   = seq;

	// Line 1 only. Flushing the whole struct would write our stale copy of
	// values[] back over whatever the mod has staged since (see the cache-line
	// ownership note in susamune_cfg.h).
	sync_after_write(&cfg->ackSeq, 32);
}

static bool PbSavePending(struct SusamuneILingProfilesCfg *profiles)
{
	if (!PbReady)
		return false;
	sync_before_read(profiles, 32);
	if (profiles->magic != SUSAMUNE_ILING_PROFILE_MAGIC ||
	    profiles->version != SUSAMUNE_ILING_PROFILE_VERSION)
		return false;
	return profiles->saveSeq != PbAckSeq;
}

static bool ProgressSavePending(struct SusamuneProgressCfg *progress)
{
	if (!ProgressReady)
		return false;
	sync_before_read(progress, 32);
	if (progress->magic != SUSAMUNE_PROGRESS_MAGIC ||
	    progress->version != SUSAMUNE_PROGRESS_VERSION ||
	    progress->achievementBytes != SUSAMUNE_PROGRESS_ACHIEVEMENT_BYTES ||
	    progress->statCount != SUSAMUNE_PROGRESS_STAT_COUNT ||
	    progress->regionCount != SUSAMUNE_PROGRESS_REGION_COUNT)
		return false;
	return progress->saveSeq != ProgressAckSeq;
}

static bool StagePlaylistSavePending(
	struct SusamuneStagePlaylistsCfg *playlists)
{
	if (!StagePlaylistReady)
		return false;
	sync_before_read(playlists, 32);
	if (playlists->magic != SUSAMUNE_STAGE_PLAYLIST_MAGIC ||
	    playlists->version != SUSAMUNE_STAGE_PLAYLIST_VERSION ||
	    playlists->slotCount != SUSAMUNE_STAGE_PLAYLIST_COUNT ||
	    playlists->capacity != SUSAMUNE_STAGE_PLAYLIST_CAPACITY ||
	    playlists->builtinCount != SUSAMUNE_STAGE_PLAYLIST_BUILTIN_COUNT ||
	    playlists->regionCount != SUSAMUNE_STAGE_PLAYLIST_REGION_COUNT ||
	    playlists->actionBytes != SUSAMUNE_STAGE_PLAYLIST_ACTION_BYTES ||
	    playlists->actionSchema != SUSAMUNE_STAGE_PLAYLIST_ACTION_SCHEMA)
		return false;
	return playlists->saveSeq != StagePlaylistAckSeq;
}

static bool StageTargetSavePending(struct SusamuneStageTargetsCfg *targets)
{
	if (!StageTargetReady)
		return false;
	sync_before_read(targets, 32);
	if (targets->magic != SUSAMUNE_STAGE_TARGET_MAGIC ||
	    targets->version != SUSAMUNE_STAGE_TARGET_VERSION ||
	    targets->slotCount != SUSAMUNE_STAGE_TARGET_SLOT_COUNT)
		return false;
	return targets->saveSeq != StageTargetAckSeq;
}

static bool SplitStatsSavePending(struct SusamuneSplitStatsCfg *stats)
{
	if (!SplitStatsReady)
		return false;
	sync_before_read(stats, 32);
	if (stats->magic != SUSAMUNE_SPLIT_STATS_MAGIC ||
	    stats->version != SUSAMUNE_SPLIT_STATS_VERSION ||
	    stats->routeCount != SUSAMUNE_SPLIT_STATS_ROUTE_COUNT ||
	    stats->segmentCount != SUSAMUNE_SPLIT_STATS_SEGMENT_COUNT ||
	    stats->regionCount != SUSAMUNE_SPLIT_STATS_REGION_COUNT ||
	    stats->profileCount != SUSAMUNE_SPLIT_STATS_PROFILE_COUNT ||
	    stats->headerReserved != 0 ||
	    stats->payloadBytes != sizeof(stats->payload) ||
	    stats->schemaHash != SUSAMUNE_SPLIT_STATS_SCHEMA_HASH)
		return false;
	return stats->saveSeq != SplitStatsAckSeq;
}

bool SusamunePbPending(void)
{
	struct SusamuneCfg *cfg = CfgBlock();
	struct SusamuneILingProfilesCfg *profiles = &cfg->ilingProfiles;
	struct SusamuneProgressCfg *progress = ProgressBlock();
	struct SusamuneStagePlaylistsCfg *playlists = StagePlaylistBlock();
	struct SusamuneStageTargetsCfg *targets = StageTargetBlock();
	struct SusamuneSplitStatsCfg *splitStats = SplitStatsBlock();
	return PbSavePending(profiles) || HoverlessPending() || ProgressSavePending(progress) ||
	       StagePlaylistSavePending(playlists) || StageTargetSavePending(targets) ||
	       SplitStatsSavePending(splitStats);
}

void SusamunePbService(void)
{
	struct SusamuneCfg *cfg = CfgBlock();
	struct SusamuneILingProfilesCfg *profiles = &cfg->ilingProfiles;
	struct SusamuneProgressCfg *progress = ProgressBlock();
	struct SusamuneStagePlaylistsCfg *playlists = StagePlaylistBlock();
	struct SusamuneStageTargetsCfg *targets = StageTargetBlock();
	struct SusamuneSplitStatsCfg *splitStats = SplitStatsBlock();
	u32 seq;
	int ret;

	// Binary journals share this main-loop service slot. Preserve PB priority;
	// progress and playlists follow on later idle passes when several ring.
	if (PbSavePending(profiles))
	{
		seq = profiles->saveSeq;
		sync_before_read(profiles->values,
		                 sizeof(profiles->values) + sizeof(profiles->customNames));

		ret = WritePbProfilesFile(profiles);
		if (ret != FR_OK)
			dbgprintf("Susamune: failed to write ILing PBs (%d)\r\n", ret);

		profiles->status = (u32)ret;
		profiles->ackSeq = seq;
		PbAckSeq = seq;
		sync_after_write(&profiles->ackSeq, 32);
		return;
	}

	if (HoverlessPending()) { ServiceHoverless(); return; }

	if (ProgressSavePending(progress))
	{
		seq = progress->saveSeq;
		sync_before_read(progress->achievements,
		                 sizeof(progress->achievements) +
		                 sizeof(progress->stats));
		ret = WriteProgressFile(progress);
		if (ret != FR_OK)
			dbgprintf("Susamune: failed to write progress (%d)\r\n", ret);

		progress->status = (u32)ret;
		progress->ackSeq = seq;
		ProgressAckSeq = seq;
		sync_after_write(&progress->ackSeq, 32);
		return;
	}

	if (StagePlaylistSavePending(playlists))
	{
		seq = playlists->saveSeq;
		sync_before_read(playlists->counts,
		                 sizeof(*playlists) - __builtin_offsetof(
		                     struct SusamuneStagePlaylistsCfg, counts));
		{
			struct SusamunePlaylistExtra *extra = SUSAMUNE_PLAYLIST_EXTRA_PHYS_PTR;
			sync_before_read(extra, sizeof(*extra));
			if (extra->operation == SUSAMUNE_PLAYLIST_EXTRA_READ) {
				ret = ReadStagePlaylistSplits(extra);
				sync_after_write(extra, sizeof(*extra));
			} else {
				ret = WriteStagePlaylistFile(playlists);
			}
		}
		if (ret != FR_OK)
			dbgprintf("Susamune: failed to write stage playlists (%d)\r\n", ret);

		playlists->status = (u32)ret;
		playlists->ackSeq = seq;
		StagePlaylistAckSeq = seq;
		sync_after_write(&playlists->ackSeq, 32);
		return;
	}

	if (StageTargetSavePending(targets))
	{
		seq = targets->saveSeq;
		sync_before_read(targets->targets, sizeof(targets->targets));
		ret = WriteStageTargetFile(targets);
		if (ret != FR_OK)
			dbgprintf("Susamune: failed to write stage targets (%d)\r\n", ret);

		targets->status = (u32)ret;
		targets->ackSeq = seq;
		StageTargetAckSeq = seq;
		sync_after_write(&targets->ackSeq, 32);
		return;
	}

	if (!SplitStatsSavePending(splitStats))
		return;
	seq = splitStats->saveSeq;
	sync_before_read(&splitStats->payload, sizeof(splitStats->payload) +
	                 sizeof(splitStats->reserved) +
	                 sizeof(splitStats->tailPad));
	ret = WriteSplitStatsFile(splitStats);
	if (ret != FR_OK)
		dbgprintf("Susamune: failed to write IL split stats (%d)\r\n", ret);

	splitStats->status = (u32)ret;
	splitStats->ackSeq = seq;
	SplitStatsAckSeq = seq;
	sync_after_write(&splitStats->ackSeq, 32);
}
