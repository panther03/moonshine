#ifndef _SUSAMUNE_EMULATOR_PERSISTENCE_HXX
#define _SUSAMUNE_EMULATOR_PERSISTENCE_HXX

#include <Dolphin/types.h>

#include "susamune/susamune_cfg.h"

namespace EmulatorPersistence {

enum InitResult {
    INIT_WAITING,
    INIT_READY,
    INIT_UNAVAILABLE,
};

enum SaveResult {
    SAVE_PENDING,
    SAVE_OK,
    SAVE_ERROR,
};

// Called from onUpdate after Sunshine has constructed its slot-A manager.
InitResult init();

// Called after the game director each frame. A queued write waits until the
// game's card worker has been observed idle across two director passes.
void service();

// The returned configuration stays locked until unlock() or commit().
SusamuneCfg *lock();
void unlock();
u32 commit();

struct Progress {
    u8 achievements[SUSAMUNE_PROGRESS_ACHIEVEMENT_BYTES];
    u32 stats[SUSAMUNE_PROGRESS_REGION_COUNT][SUSAMUNE_PROGRESS_STAT_COUNT];
};

// Shares the settings journal; updating progress does not stage live settings.
Progress *lockProgress();
u32 commitProgress();

SaveResult poll(u32 ticket, u32 *error);
bool needsInitialSave();
u32 initError();

}  // namespace EmulatorPersistence

#endif  // _SUSAMUNE_EMULATOR_PERSISTENCE_HXX
