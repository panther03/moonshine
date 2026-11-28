#ifndef _SUSAMUNE_ILING_HXX
#define _SUSAMUNE_ILING_HXX

#include <Dolphin/types.h>

#include "susamune/assist.hxx"

class Menu;
struct SusamuneILEpisodesCfg;
namespace LevelWarp {
struct Dest;
}

namespace ILing {

void init();
// Dolphin's CARD backend becomes available after init(), during the boot
// state. Console persistence is already loaded by init().
void onPersistenceReady();
int count();
int activeEntry();
// Observation only: profile, entry+1 (0 unspecified), flags, start, assists, rejection.
// Flags: running1, ready2, awaiting4, eligible8, secret16, child32, otherStart64, PB-on128.
// Start is area<<24 | episode<<16 | gameInt3; inactive attempt fields are zero.
void captureTraceContext(unsigned words[6]);
// Starting scene only: the public catalogue cannot distinguish IL objectives.
u32 ghostBrowseFilter(int entry);
const char *label(int entry);
const char *shortLabel(int entry);
bool canChooseEpisode(int entry);
bool choosesPlazaState(int entry);
const char *plazaStateName(int choice);
int selectedEpisode(int entry);
void setEpisode(int entry, int episode);
int startChoiceCount(int entry);
int startChoice(int entry);
const char *startChoiceName(int entry, int choice);
void setStartChoice(int entry, int choice);
// Zero preserves the legacy playlist identity.
u32 selectedStartKey(int entry);
void resetEpisodeChoices();
void adoptEpisodes(const volatile SusamuneILEpisodesCfg *cfg);
void stageEpisodes(volatile SusamuneILEpisodesCfg *cfg);
// All IL catalogue entries, including bonus and 100-coin Shines, may streak.
bool streakEntrySelectable(int entry);
// A Streaking finish may be any Shine collected from the selected start scene.
bool sameEpisodeShine(int selectedEntry, int completedEntry);
s32 pbQf(int entry);
// Stable across catalogue reorderings; shared by PBs and per-level targets.
int persistentSlot(int entry);
enum OnlinePool : u8 {
    ONLINE_POOL_ANY_PERCENT,
    ONLINE_POOL_ALL,
    ONLINE_POOL_NON_ANY_PERCENT,
    ONLINE_POOL_COUNT,
};
// Catalogue identity, independent of episode choices and PB profile.
bool onlinePoolContains(int entry, unsigned pool);
int onlineDefaultEpisode(int entry);
void formatTime(s32 qf, char *out, u32 size,
                const char *format = "%d:%02d.%03d");
// Available only on Any% and only after every route IL has a PB.
bool anyPercentTheoryQf(s32 *out);
int pbProfile();
const char *pbProfileName(int profile);
bool pbProfileNameEditable(int profile);
void cyclePbProfile(int direction);
void setPbProfileName(int profile, const char *name);
int jumpGroup(int entry, int direction);
bool beginsGroup(int entry);
const char *groupName(int entry);
// Menus project appended routes into their courses without changing saved ids.
int menuEntryAt(int position);
int menuPositionOf(int entry);
int jumpMenuGroup(int position, int direction);
bool beginsMenuGroup(int position);
const char *menuGroupName(int position);
// Parent episode retained by the active IL attempt, or -1 when it does not
// describe `parentArea`. Direct internal starts use this for full restart.
int activeParentEpisode(u8 parentArea);
// True when the current route deliberately entered a normally-main internal
// area from its parent and Full Restart must return to that parent.
bool forceParentFullRestart(u8 parentArea);
// Pinna 1 deliberately uses retail Exit Area during both movie skips.
bool preserveRetailExitArea();
// Copy the exact selected start when its retail death would return to Plaza.
// Internal scenes and other retail special retries stay untouched.
bool copySessionDeathRetryDest(int entry, LevelWarp::Dest *out);

bool start(int entry);
#if TIMEWARP_LIVE_RACING
// Use the agreed route without changing the user's saved episode choice.
bool startOnline(int entry, int episode);
#endif
bool start(int entry, u32 approvedDiscardToken);
bool copyWarpDiscardName(int entry, char *out, u32 size, u32 *outToken);
// A course warp can be cancelled by its final ghost-ownership check after the
// selected attempt was armed but before the director began leaving.
void cancelWarpStart();
void commitWarpStart();
void cancelPendingWarp();
void clearPB(int entry);
void update();
// A Shine contact can precede the timer/result publication by a few frames.
bool resultPendingForDeparture();
// A restored TAS recorder may finish without rearming IL records or splits.
enum SavestateGhostEndpoint : u8 {
    SAVED_GHOST_END_NONE,
    SAVED_GHOST_END_TRANSITION,
    SAVED_GHOST_END_PLANT,
    SAVED_GHOST_END_DEATH,
};
u8 savestateGhostEndpoint();
void updateSavestateGhostEndpoint(u8 endpoint);
// Called at LevelWarp's transition tail, after the old director is finished
// but before the destination director is constructed.
void onWarpTail();
// Drop Watch's assisted attempt before the cleanup stage arms normal play.
void resetAfterObserver();
void onDeparture();
void beforeStageSetup();
void onStageSetup();
// Live Plaza progression, rather than a second persistent mod setting.
const char *sirenaPineappleLabel();
void toggleSirenaPineapple();
struct SavestateData { u32 words[16]; };
void captureSavestate(SavestateData &out);
void restoreSavestate(const SavestateData &saved);
void onSavestateSaved();
void onSavestateLoaded();
// Revoke PB, Records and challenge credit without changing the QFT clock.
void invalidateForAssist(u8 reasons = Assist::OTHER);
u8 rejectionCause();
const char *rejectionText(u8 cause);
bool achievementChimeBlocked();

// PB result banner, drawn through Menu's shared no-allocation renderer.
void draw(Menu *menu);
void drawRecentPreview(Menu *menu);

}  // namespace ILing

#endif  // _SUSAMUNE_ILING_HXX
