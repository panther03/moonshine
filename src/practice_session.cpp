#include "susamune/camera_path.hxx"
#include "susamune/practice_session.hxx"
#include "susamune/actions.hxx"
#include "susamune/addresses.hxx"
#include "susamune/binds.hxx"
#include "susamune/crash_report.hxx"
#include "susamune/features.hxx"
#include "susamune/ghost.hxx"
#include "susamune/ghost_storage.h"
#include "susamune/ghost_world_runtime.hxx"
#include "susamune/ghost_comparison_native.hxx"
#include "susamune/iling.hxx"
#include "susamune/japanese_ui.hxx"
#include "susamune/menu.hxx"
#include "susamune/model_editor_preview.hxx"
#include "susamune/records.hxx"
#include "susamune/retail_input.hxx"
#include "susamune/qft_timer.hxx"
#include "susamune/savestate.hxx"
#include "susamune/settings.hxx"
#include "susamune/state_storage.h"
#include "susamune/stage_loader.hxx"
#include "susamune/tas_tape_codec.hxx"
#include "susamune/warp_wheel.hxx"
#include "Dolphin/math.h"
#include "Dolphin/GX.h"
#include "Dolphin/MTX.h"
#include "Dolphin/PAD.h"
#include "Dolphin/mem.h"
#include "Dolphin/printf.h"
#include "Dolphin/string.h"
#include "SMS/Camera/PolarSubCamera.hxx"
#include "SMS/GC2D/PauseMenu2.hxx"
#include "SMS/Manager/FlagManager.hxx"
#include "SMS/System/Application.hxx"
#include "SMS/System/CardManager.hxx"
#include "SMS/System/MovieDirector.hxx"

#pragma clang section text=".foxtrot.text" rodata=".foxtrot.rodata" data=".foxtrot.data" bss=".foxtrot.bss"

extern SavestateManager *gSavestateMgr;
extern "C" f32 retailSquareRoot(f32) asm("sqrtf__3stdFf");
extern "C" void susamunePracticeHudParticles(JDrama::TViewObj *, u32, JDrama::TGraphics *);

namespace {

const u32 kPadRead = SUSAMUNE_MEM1_ADDR(0x80011bd8u, 0x802c8b9cu, 0x802c0c30u);
const u32 kStickMode = SUSAMUNE_MEM1_ADDR(0x80408ad0u, 0x8040cc10u, 0x80404370u);
const u32 kCameraPerform = SUSAMUNE_MEM1_ADDR(0x80352f70u, 0x80023004u, 0x800230bcu);
const u32 kCameraVtable = SUSAMUNE_MEM1_ADDR(0x803e4820u, 0x803acde8u, 0x803a5168u);
const u32 kTalkPerform = SUSAMUNE_MEM1_ADDR(0x802130a8u, 0x80151c88u, 0x80146aa4u);
const u32 kTalkVtable = SUSAMUNE_MEM1_ADDR(0x803d1118u, 0x803c03c8u, 0x803b7948u);
const u32 kHudEmitterVtable = SUSAMUNE_MEM1_ADDR(0x803b3908u, 0x803ded30u, 0x803d6510u);
const u32 kHudEmitterPerform = SUSAMUNE_MEM1_ADDR(0x800dc368u, 0x80288db8u, 0x80280b44u);
const u32 kDirectorMovement = SUSAMUNE_MEM1_ADDR(0x800eda30u, 0x8029a4acu, 0x80292344u);
const u32 kHitCheck = SUSAMUNE_MEM1_ADDR(0x801151f8u, 0x8021b900u, 0x80213854u);
const u32 kHitClear = SUSAMUNE_MEM1_ADDR(0x80114dd8u, 0x8021b4e0u, 0x80213434u);
const u32 kHitCheckCall = SUSAMUNE_MEM1_ADDR(0x800ed07cu, 0x80299af8u, 0x80291990u);
const u32 kHitClearCall = SUSAMUNE_MEM1_ADDR(0x800ed088u, 0x80299b04u, 0x8029199cu);
const u32 kChangeState = SUSAMUNE_MEM1_ADDR(0x800ec404u, 0x80298e80u, 0x80290d18u);
const u32 kChangeStateCall = SUSAMUNE_MEM1_ADDR(0x800ed290u, 0x80299d0cu, 0x80291ba4u);
const u32 kMaxFrames = SUSAMUNE_TAS_MAX_FRAMES;
const u32 kRawFrames = SUSAMUNE_TAS_RAW_FRAMES;
const u32 kCompactAt = 4000;

using Frame = TasTape::Frame;
static_assert(TasTape::kBytes == SUSAMUNE_PRACTICE_TAPE_SIZE, "TAS tape reservation changed");
Frame *const sFrames = reinterpret_cast<Frame *>(SUSAMUNE_PRACTICE_TAPE_PPC_BASE);
u8 *const sTape = reinterpret_cast<u8 *>(sFrames);
// A zero extent identifies the original raw layout.
__attribute__((section(".bss.practice_packed_tape"))) unsigned int sPackedTapeBytes;

bool tapeStorageReady() {
#if IS_EMULATOR
    return true;
#else
    volatile SusamuneGhostStorageMailbox *mailbox = SUSAMUNE_GHOST_STORAGE_PPC_PTR;
    DCInvalidateRange((void *)&mailbox->response, sizeof(mailbox->response));
    // The memory contract exists even when SD storage is unavailable.
    return mailbox->response.responseMagic == SUSAMUNE_GHOST_STORAGE_MAGIC &&
           mailbox->response.protocolVersion == SUSAMUNE_GHOST_STORAGE_VERSION;
#endif
}

struct PadHistory {
    u8 shared[80];
    u8 controls[80];
    u8 meaning[0x4c];
};
static_assert(sizeof(JUTGamePad::CButton) == 48 &&
              sizeof(JUTGamePad::CStick) == 16,
              "practice decoder layout");
static_assert(__builtin_offsetof(TMarioGamePad, _A4) == 0xa4 &&
              sizeof(TMarioGamePad) == 0xf0, "practice meaning layout");

PadHistory sBeforeRead;
PadHistory sStatePad;
enum SavedTakeFlags {
    SAVED_PAD = 1, SAVED_RNG = 2, SAVED_TAKE = 4,
    SAVED_RECORDING = 8, SAVED_PAUSED = 16,
};
const u32 kSavedTakeVersion = 2;
const u32 kPackedSavedTakeVersion = 3;

u32 packedSavedBytes(const PracticeSession::SavestateData &data) {
    return data.version == kPackedSavedTakeVersion ? (data.flags >> 16) * 4u : 0u;
}
PadHistory sModalPad;
bool sModalPadValid;
TMarioGamePad *sReadPad;
u32 sReadScene;
SusamunePracticeInput sPhysical;
SusamunePracticeInput sConsumed;
s8 sCameraSticks[4];
f32 sCameraMotion[5];
u32 sCameraTick;
bool sCameraTickValid;
bool sHaveRead;
bool sConsumedFrame;
bool sPadHookReady;
bool sCameraHookReady;
bool sTalkHookReady;
bool sMovementHookReady;
bool sCollisionHooksReady;
bool sStateHookReady;
bool sPaused;
bool sPausePending;
bool sBorrowedPause;
bool sStepQueued;
bool sStepping;
bool sFreeze;
bool sModal;
bool sAssisted;
bool sFreeCamera;
bool sCameraWaitButtons;
bool sCameraApplied;
bool sRecord;
bool sReplay;
bool sEditArmed;
s32 sDesyncFrame = -1;
bool sOwnLoad;
bool sFrameInjected;
u8 sLoadKind;
u8 sMenuAction;
u16 sLoadWait;
u32 sStageGeneration;
u32 sTapeSeed;
u32 sTapeSlot;
u32 sLoadSlot;
u32 sLoadGeneration;
u32 sCount;
u32 sCursor;
u32 sSteps;
u32 sSettingsHash;
u32 sTapeHash;
u32 sTapeStage;
u32 sTapeStart;
u32 sOriginKey[2];
SusamuneTasTransition sTransitions[32];
u32 sTransitionCount, sTransitionCursor, sStartScene;
u32 sTransitionFrom;
u8 sTransitionMode;
bool sTransitionSetup, sTransitionPaused;
bool sTakeAttached;
u32 sTakePosition;
u32 sEditRevision;
u32 sPendingReleases;
bool sOwnRestoreValid;
u16 sPriorButtons;
u16 sStripButtons;
u16 sStartRelease;
u16 sLoadHoldButtons;
bool sLoadHoldActive;
bool sLoadHoldPending;
#if !IS_EMULATOR
// Balance the console's two fixed spans without growing either reservation.
#pragma clang section bss=""
#endif
char sReplayFailure[64];
#if !IS_EMULATOR
#pragma clang section bss=".foxtrot.bss"
#endif
const char *sStatus = "Save a state before recording";

bool seedMatches(u32 slot, u32 generation) {
    if (!gSavestateMgr || slot >= SavestateManager::kSlotCount || !generation)
        return false;
    const SavestateManager::SlotInfo info = gSavestateMgr->slotInfo(slot);
    PracticeSession::SavestateData data;
    return info.valid && info.generation == generation &&
           gSavestateMgr->practiceData(slot, &data) && (data.flags & SAVED_PAD);
}

alignas(32) u32 sPadReadTail[2];
alignas(32) u32 sMovementTail[2];

struct CameraView {
    TVec3f position;
    TVec3f target;
    TVec3f up;
    f32 fovy;
};
CameraView sCameraSaved;
CameraView sCameraView;

bool sCameraUpdatePending __attribute__((section(".bss.practice_camera_update_pending")));
u8 sCameraRenderSaved[0x138];
static_assert(__builtin_offsetof(CPolarSubCamera, mWorldTranslation) == 0x124 &&
              __builtin_offsetof(CPolarSubCamera, mProjectionMatrix) == 0x16c &&
              __builtin_offsetof(CPolarSubCamera, mTRSMatrix) == 0x1ec &&
              __builtin_offsetof(CPolarSubCamera, mAngleYaw) == 0x258,
              "retail camera render offsets");
CPolarSubCamera *sCamera;
u32 sCameraGeneration;
f32 sYaw;
f32 sPitch;

bool mem1(const void *ptr, u32 size) {
    const u32 address = reinterpret_cast<u32>(ptr);
    return address >= 0x80003100u && address < 0x81800000u &&
           size <= 0x81800000u - address;
}

bool stageReady() {
    return RetailInput::stageDirector() == gpMarDirector && gpMarDirector &&
           gpMarDirector->_260 != 0 &&
           mem1(gpApplication.mGamePads[0], sizeof(TMarioGamePad)) &&
           mem1(gpMarioOriginal, sizeof(TMario));
}

bool inputAdvanced() {
    if (TMarDirector *stage = RetailInput::stageDirector()) return stage->_260 != 0;
    TMovieDirector *movie = RetailInput::movieDirector();
    return movie && (movie->mFlags & 1u);
}

bool normalStage() {
    return stageReady() && gpMarDirector->mCurState == TMarDirector::STATE_NORMAL;
}

bool controlStage() {
    return stageReady() &&
           (gpMarDirector->mCurState == TMarDirector::STATE_NORMAL ||
            gpMarDirector->mCurState == TMarDirector::STATE_PAUSE_MENU);
}

bool introStage() {
    return stageReady() &&
           gpMarDirector->mCurState <= TMarDirector::STATE_GAME_STARTING;
}

bool observerTransition() {
    return Ghost::observerLoading() || Ghost::observerCleanupPending();
}

bool actionableStage(bool secondaryTick = false) {
    if (!normalStage() || observerTransition()) return false;
    if (Ghost::observerActive()) return true;
    const TMarioGamePad *pad = gpApplication.mGamePads[0];
    const u16 flags = *reinterpret_cast<const u16 *>(
        reinterpret_cast<const u8 *>(pad) + 0xe2);
    // Secondary ticks decode the pad again and decrement its disabled counter.
    return (flags & 2u) && !(flags & 0x99u) && !pad->mState.mDisable &&
           static_cast<s32>(pad->_E8) <= (secondaryTick ? 1 : 0) &&
           gpMarDirector->mDemoState == 0 && !(gpMarioOriginal->mState & 0x1000u);
}

u32 currentSceneKey() {
    return RetailInput::sceneKey();
}

void message(const char *text) {
    sStatus = text;
    if (gMenu) gMenu->toast(text);
}

void invalidate() {
    sAssisted = true;
    gQFTTimer.markPracticeAssisted();
    ILing::invalidateForAssist();
    Records::invalidateAttempt();
    Ghost::invalidateForAssist();
}

bool activatePendingPause(bool secondaryTick = false) {
    if (!sPausePending || sModal || !actionableStage(secondaryTick)) return false;
    sPausePending = false;
    sPaused = true;
    sStepQueued = false;
    sFreeze = true;
    invalidate();
    if (sRecord || sReplay || !(sOriginKey[0] | sOriginKey[1]))
        message("Gameplay paused - press Step to advance");
    return true;
}

bool activatePendingLoadHold(bool secondaryTick = false) {
    if (!sLoadHoldPending || sModal || !actionableStage(secondaryTick)) return false;
    sLoadHoldPending = false;
    sLoadHoldActive = true;
    sFreeze = true;
    return true;
}

u32 hashBytes(u32 hash, const void *data, u32 count) {
    const u8 *bytes = static_cast<const u8 *>(data);
    for (u32 i = 0; i < count; ++i) hash = (hash ^ bytes[i]) * 16777619u;
    return hash;
}

u32 tapePrefixBytes(u32 frames) {
    return sPackedTapeBytes ? TasTape::prefixBytes(sTape, frames) : frames * sizeof(Frame);
}

bool tapeHash(u32 frames, u32 bytes, u32 &hash) {
    if (sPackedTapeBytes) {
        unsigned int logical;
        if (!TasTape::inspect(sTape, bytes, frames, &logical)) return false;
        hash = logical;
        return true;
    }
    hash = hashBytes(2166136261u, static_cast<const void *>(sFrames), bytes);
    return true;
}

bool tapeHashMatches(u32 frames, u32 expected) {
    u32 hash;
    return tapeHash(frames, tapePrefixBytes(frames), hash) && hash == expected;
}

Frame tapeFrame(u32 index) {
    return sPackedTapeBytes ? TasTape::frameAt(sTape, index) : sFrames[index];
}

void truncateTape(u32 count) {
    if (sPackedTapeBytes) sPackedTapeBytes = count ? tapePrefixBytes(count) : 0;
}

bool appendTapeFrame(u32 index, const Frame &frame) {
    if (!sPackedTapeBytes && index == kCompactAt)
        sPackedTapeBytes = TasTape::compact(sFrames, index);
    if (sPackedTapeBytes) return TasTape::append(sTape, index, sPackedTapeBytes, frame);
    if (index >= kRawFrames) return false;
    sFrames[index] = frame;
    return true;
}

bool validSavedTake(const PracticeSession::SavestateData &data) {
    if (data.version == kSavedTakeVersion) {
        if ((data.flags & ~31u) || data.frames > kRawFrames) return false;
    } else if (data.version != kPackedSavedTakeVersion ||
        (data.flags & (SAVED_PAD | SAVED_TAKE)) != (SAVED_PAD | SAVED_TAKE) ||
        (data.flags & 0xffe0u) || !data.frames ||
        !SusamuneTasPackedSizeValid(packedSavedBytes(data), data.frames)) return false;
    if ((data.releases & ~0x1fffffu) || !(data.stateKey[0] | data.stateKey[1]) ||
        data.transitionCount > SUSAMUNE_TAS_MAX_TRANSITIONS) return false;
    if (!(data.flags & SAVED_PAD))
        return !data.flags && !data.frames && !data.padHash && !data.releases &&
               !data.originKey[0] && !data.originKey[1] && !data.transitionCount && !data.transitionHash;
    if (data.flags & SAVED_TAKE)
        return (data.flags & SAVED_RNG) && (data.originKey[0] | data.originKey[1]);
    return !(data.flags & SAVED_RECORDING) && !data.frames &&
           !data.originKey[0] && !data.originKey[1] && !data.transitionCount && !data.transitionHash;
}

bool validSceneKey(u32 scene) {
    return ((scene >> 24) <= 0x3cu && ((scene >> 16) & 0xffu) <= 9u &&
            (scene & 0xffffu) <= 255u) || (scene >= 0xfe000000u && scene <= 0xfe000013u);
}

bool validTransitions(const SusamuneTasTransition *transitions, u32 count,
                      u32 frames, u32 startScene, u32 endScene) {
    if (count > 32 || frames > kMaxFrames || !validSceneKey(startScene) ||
        !validSceneKey(endScene) || (count && !transitions)) return false;
    u32 priorFrame = 0, scene = startScene;
    for (u32 i = 0; i < count; ++i) {
        const SusamuneTasTransition &entry = transitions[i];
        if (entry.flags || entry.frame <= priorFrame || entry.frame > frames ||
            entry.fromScene != scene || !validSceneKey(entry.toScene)) return false;
        priorFrame = entry.frame;
        scene = entry.toScene;
    }
    return scene == endScene;
}

u32 transitionsThrough(u32 frames) {
    u32 count = 0;
    while (count < sTransitionCount && sTransitions[count].frame <= frames) ++count;
    return count;
}

bool findTakeStart() {
    if (!gSavestateMgr || !(sOriginKey[0] | sOriginKey[1])) return false;
    for (u32 slot = 0; slot < SavestateManager::kSlotCount; ++slot) {
        PracticeSession::SavestateData data;
        if (!gSavestateMgr->practiceData(slot, &data) ||
            data.stateKey[0] != sOriginKey[0] || data.stateKey[1] != sOriginKey[1] ||
            !(data.flags & SAVED_RNG) || !(data.flags & SAVED_PAD)) continue;
        sTapeSlot = slot;
        sTapeSeed = gSavestateMgr->slotInfo(slot).generation;
        return sTapeSeed != 0;
    }
    return false;
}

bool replayPresentationSetting(SettingId id) {
    if (id >= SETTING_SYSTEM_MESSAGES && id < SETTING_COUNT) return true;
    if (id >= SETTING_FAVORITES_0 && id <= SETTING_FAVORITES_10) return true;
    if (id >= SETTING_FAVORITES_EXTRA_0 && id <= SETTING_FAVORITES_EXTRA_7) return true;
    switch (id) {
    case SETTING_RNG_FAVORITES:
    case SETTING_NATIVE_TIMER_X:
    case SETTING_NATIVE_TIMER_Y:
    case SETTING_NATIVE_TIMER_SCALE:
    case SETTING_FREE_CAMERA_SPEED:
    case SETTING_FREE_CAMERA_STRAFE_REVERSE:
    case SETTING_FREE_CAMERA_SENSITIVITY:
    case SETTING_FREE_CAMERA_SMOOTHING:
    case SETTING_FREE_CAMERA_HIDE_HUD:
    case SETTING_METADATA_HORIZONTAL:
    case SETTING_GHOST_INPUTS:
    case SETTING_TAS_BANNER:
    case SETTING_GB_SKIP_DISPLAY:
    case SETTING_JUMP_DISPLAY:
        return true;
    default:
        return false;
    }
}

u32 settingsHash() {
    u32 hash = 2166136261u;
    for (int i = 0; i < SETTING_COUNT; ++i) {
        const SettingId id = static_cast<SettingId>(i);
        // Keep new settings guarded until their consumers are audited.
        if (replayPresentationSetting(id)) continue;
        const u8 value = gSettings.get(id);
        hash = (hash ^ value) * 16777619u;
    }
    const f32 cadence = SMSGetVSyncTimesPerSec();
    hash = hashBytes(hash, &cadence, sizeof(cadence));
    return hashBytes(hash, reinterpret_cast<const void *>(kStickMode), 4);
}

u32 fingerprint() {
    if (!stageReady()) return 0;
    const TMario *mario = gpMarioOriginal;
    u32 hash = hashBytes(2166136261u, &mario->mTranslation, sizeof(TVec3f));
    hash = hashBytes(hash, &mario->mSpeed, sizeof(TVec3f));
    hash = hashBytes(hash, &mario->mState, sizeof(mario->mState));
    hash = hashBytes(hash, &mario->mSubState, sizeof(mario->mSubState));
    hash = hashBytes(hash, &mario->mSubStateTimer, sizeof(mario->mSubStateTimer));
    hash = hashBytes(hash, &mario->mHealth, sizeof(mario->mHealth));
    hash = hashBytes(hash, reinterpret_cast<const void *>(SUSAMUNE_ADDR_LIBC_RAND_SEED), 4);
    if (TFlagManager::smInstance) {
        const s32 coins = TFlagManager::smInstance->getFlag(0x40002);
        hash = hashBytes(hash, &coins, sizeof(coins));
    }
    return hash;
}

// Keep one copy of these snapshots: inlining duplicates their fixed-size
// copies across modal, pause, replay and state-load paths.
__attribute__((noinline)) void capturePad(PadHistory &out, TMarioGamePad *pad) {
    memcpy(out.shared, &JUTGamePad::mPadButton[0], 48);
    memcpy(out.shared + 48, &JUTGamePad::mPadMStick[0], 16);
    memcpy(out.shared + 64, &JUTGamePad::mPadSStick[0], 16);
    memcpy(out.controls, &pad->mButtons, sizeof(out.controls));
    memcpy(out.meaning, &pad->_A4, sizeof(out.meaning));
}

__attribute__((noinline)) void restorePad(const PadHistory &in, TMarioGamePad *pad) {
    memcpy(&JUTGamePad::mPadButton[0], in.shared, 48);
    memcpy(&JUTGamePad::mPadMStick[0], in.shared + 48, 16);
    memcpy(&JUTGamePad::mPadSStick[0], in.shared + 64, 16);
    memcpy(&pad->mButtons, in.controls, sizeof(in.controls));
    memcpy(&pad->_A4, in.meaning, sizeof(in.meaning));
}

// Retail buttons have twelve digital and eight stick-direction bits.
const u32 kDigitalButtons = 0x1f7fu;
const u32 kFrameFingerprintMask = 0x7fffffffu;
static_assert((kDigitalButtons & 0xe080u) == 0, "tape metadata button bits");

u32 packReleases(u32 buttons, bool analog) {
    return (buttons & 0x7fu) | ((buttons >> 1) & 0xf80u) |
           ((buttons >> 4) & 0xf000u) | ((buttons >> 8) & 0xf0000u) |
           (analog ? 0x100000u : 0);
}

u32 releaseButtons(u32 packed) {
    return (packed & 0x7fu) | ((packed & 0xf80u) << 1) |
           ((packed & 0xf000u) << 4) | ((packed & 0xf0000u) << 8);
}

u32 buttonMeanings(u32 buttons) {
    u32 meanings = 0;
    if (buttons & 0x1000u) meanings |= 1u;
    if (buttons & 0x100u) meanings |= 0x300a0u;
    if (buttons & 0x200u) meanings |= 0x50940u;
    if (buttons & 0x400u) meanings |= 0x200000u;
    if (buttons & 0x800u) meanings |= 0x4000u;
    if (buttons & 0x10u) meanings |= 0x1000u;
    if (buttons & 0x20u) meanings |= 0x400u;
    if (buttons & 0x40u) meanings |= 0xa000u;
    if (buttons & 0x08000008u) meanings |= 0x80002u;
    if (buttons & 0x04000004u) meanings |= 0x100004u;
    if (buttons & 0x01000001u) meanings |= 8u;
    if (buttons & 0x02000002u) meanings |= 0x10u;
    return meanings;
}

void applyReleases(TMarioGamePad *pad, u32 packed) {
    const u32 released = releaseButtons(packed);
    JUTGamePad::mPadButton[0].mInput &= ~released;
    pad->mButtons.mInput &= ~released;
    // A/B and D-pad/stick meanings can share a source; keep the held source.
    pad->mMeaning &= ~(buttonMeanings(released) & ~buttonMeanings(pad->mButtons.mInput));
    if (packed & 0x100000u) {
        pad->_DC &= ~1u;
        pad->mMeaning &= ~0x200u;
    }
    pad->mFrameMeaning = pad->_D8 = 0;
}

void retainPausedReleases(TMarioGamePad *pad) {
    const u32 held = pad->mButtons.mInput;
    const u16 analog = pad->_DC;
    restorePad(sBeforeRead, pad);
    const u32 released = packReleases(
        (pad->mButtons.mInput | JUTGamePad::mPadButton[0].mInput) & ~held,
        (pad->_DC & ~analog & 1u) != 0);
    applyReleases(pad, released);
    sPendingReleases |= released;
    capturePad(sBeforeRead, pad);
}

void writeFrame(Frame &frame, const SusamunePracticeInput &input, u32 hash, u32 releases) {
    frame.input = input;
    frame.input.error = static_cast<s8>(releases);
    frame.input.flags = static_cast<u8>(releases >> 8);
    frame.input.buttons = (input.buttons & kDigitalButtons) |
        ((releases >> 9) & 0x80u) | ((releases >> 4) & 0xe000u);
    // One diagnostic hash bit completes the lossless 21-bit release mask.
    frame.fingerprint = (hash & kFrameFingerprintMask) | ((releases & 0x100000u) << 11);
}

u32 frameReleases(const Frame &frame) {
    return static_cast<u8>(frame.input.error) | (static_cast<u32>(frame.input.flags) << 8) |
        ((frame.input.buttons & 0x80u) << 9) | ((frame.input.buttons & 0xe000u) << 4) |
        ((frame.fingerprint >> 11) & 0x100000u);
}

SusamunePracticeInput frameInput(const Frame &frame) {
    SusamunePracticeInput input = frame.input;
    input.buttons &= kDigitalButtons;
    input.error = 0;
    input.flags = 0;
    return input;
}

SusamunePracticeInput snapshot(const PADStatus &pad) {
    SusamunePracticeInput out;
    out.buttons = pad.mButton;
    out.stickX = static_cast<s8>(pad.mStickX);
    out.stickY = static_cast<s8>(pad.mStickY);
    out.substickX = static_cast<s8>(pad.mSubStickX);
    out.substickY = static_cast<s8>(pad.mSubStickY);
    out.triggerL = pad.mTriggerLeft;
    out.triggerR = pad.mTriggerRight;
    out.analogA = pad.mAnalogA;
    out.analogB = pad.mAnalogB;
    out.error = static_cast<s8>(pad.mCurError);
    out.flags = 0;
    return out;
}

void inject(const SusamunePracticeInput &input, TMarioGamePad *pad, u32 releases = 0) {
    restorePad(sBeforeRead, pad);
    if (releases) applyReleases(pad, releases);
    PADStatus raw = {};
    raw.mButton = input.buttons;
    raw.mStickX = static_cast<u8>(input.stickX);
    raw.mStickY = static_cast<u8>(input.stickY);
    raw.mSubStickX = static_cast<u8>(input.substickX);
    raw.mSubStickY = static_cast<u8>(input.substickY);
    raw.mTriggerLeft = input.triggerL;
    raw.mTriggerRight = input.triggerR;
    raw.mAnalogA = input.analogA;
    raw.mAnalogB = input.analogB;
    const JUTGamePad::EStickMode mode = static_cast<JUTGamePad::EStickMode>(
        *reinterpret_cast<const u32 *>(kStickMode));
    const u32 main = JUTGamePad::mPadMStick[0].update(
        input.stickX, input.stickY, mode,
        JUTGamePad::WhichStick_ControlStick);
    const u32 sub = JUTGamePad::mPadSStick[0].update(
        input.substickX, input.substickY, mode,
        JUTGamePad::WhichStick_CStick);
    JUTGamePad::mPadButton[0].update(&raw, (main << 24) | (sub << 16));
    pad->mButtons = JUTGamePad::mPadButton[0];
    pad->mControlStick = JUTGamePad::mPadMStick[0];
    pad->mCStick = JUTGamePad::mPadSStick[0];
}

void retainModalHistory() {
    if (!sHaveRead || sReadPad != gpApplication.mGamePads[0]) return;
    if (sModal && normalStage() && (sRecord || sTakeAttached)) {
        if (!sModalPadValid) sModalPad = sBeforeRead;
        PadHistory menuPad;
        capturePad(menuPad, sReadPad);
        sBeforeRead = sModalPad;
        retainPausedReleases(sReadPad);
        sModalPad = sBeforeRead;
        sModalPadValid = true;
        restorePad(menuPad, sReadPad);
    } else if (sModalPadValid && !sModal) {
        sBeforeRead = sModalPad;
        inject(sPhysical, sReadPad);
        sReadPad->updateMeaning();
        sConsumed = sPhysical;
        sModalPadValid = false;
    }
}


__attribute__((noinline)) void restoreCamera() {
    if (!sCameraApplied) return;
    if (sCameraGeneration == sStageGeneration && sCamera == gpCamera &&
        stageReady() && mem1(sCamera, sizeof(CPolarSubCamera))) {
        sCamera->mTranslation = sCameraSaved.position;
        sCamera->mTargetPos = sCameraSaved.target;
        sCamera->mUpVector = sCameraSaved.up;
        sCamera->mProjectionFovy = sCameraSaved.fovy;
        memcpy(reinterpret_cast<u8 *>(sCamera) + 0x124,
               sCameraRenderSaved, sizeof(sCameraRenderSaved));
    }
    sCameraApplied = false;
}

void readView(CameraView &out, CPolarSubCamera *camera) {
    out.position = camera->mTranslation;
    out.target = camera->mTargetPos;
    out.up = camera->mUpVector;
    out.fovy = camera->mProjectionFovy;
}

void applyCamera() {
    if (sCameraApplied || !sFreeCamera || sCamera != gpCamera ||
        sCameraGeneration != sStageGeneration || !stageReady()) return;
    readView(sCameraSaved, sCamera);
    memcpy(sCameraRenderSaved, reinterpret_cast<u8 *>(sCamera) + 0x124,
           sizeof(sCameraRenderSaved));
    sCamera->mTranslation = sCameraView.position;
    sCamera->mTargetPos = sCameraView.target;
    sCamera->mUpVector = sCameraView.up;
    sCamera->mProjectionFovy = sCameraView.fovy;
    sCamera->mWorldTranslation = sCameraView.position;
    *reinterpret_cast<TVec3f *>(reinterpret_cast<u8 *>(sCamera) + 0x148) =
        sCameraView.target;
    // Retail draw cues copy these cached matrices; they do not rebuild them.
    C_MTXPerspective(reinterpret_cast<f32 (*)[4]>(
                         reinterpret_cast<u8 *>(sCamera) + 0x16c),
                     sCameraView.fovy, sCamera->mProjectionAspect,
                     sCamera->mProjectionNear, sCamera->mProjectionFar);
    C_MTXLookAt(sCamera->mTRSMatrix,
                reinterpret_cast<const Vec *>(&sCameraView.position),
                reinterpret_cast<const Vec *>(&sCameraView.up),
                reinterpret_cast<const Vec *>(&sCameraView.target));
    sCamera->mAngleYaw = static_cast<s16>(static_cast<s32>(sYaw * 10430.37835f + 32768.0f));
    sCamera->mAnglePitch = static_cast<s16>(-sPitch * 10430.37835f);
    sCameraApplied = true;
}

#pragma clang section text=""
__attribute__((noinline)) void resetCameraMotion() {
    memset(sCameraMotion, 0, sizeof(sCameraMotion));
    sCameraTickValid = false;
    sCameraUpdatePending = false;
}

void smoothCameraGroup(f32 *value, const f32 *target, u32 count, f32 step) {
    f32 squared = 0.0f;
    for (u32 i = 0; i < count; ++i) {
        const f32 error = target[i] - value[i];
        squared += error * error;
    }
    if (squared == 0.0f) return;
    // Finite settling without restarting a tween when the stick jitters.
    const f32 amount = Clamp(step / retailSquareRoot(retailSquareRoot(squared)), 0.0f, 1.0f);
    f32 blend = amount * (2.0f - amount);
    if (blend > 0.99999f) blend = 1.0f;
    for (u32 i = 0; i < count; ++i) value[i] += (target[i] - value[i]) * blend;
}

bool smoothCameraInput(f32 *input) {
    const u8 choice = gSettings.get(SETTING_FREE_CAMERA_SMOOTHING);
    if (choice == 0 || choice > 15) {
        resetCameraMotion();
        return false;
    }
    const u32 now = OSGetTick();
    u32 elapsed = now - sCameraTick;
    if (!sCameraTickValid || elapsed > OS_TIMER_CLOCK / 4u) {
        resetCameraMotion();
        elapsed = 0;
    }
    sCameraTick = now;
    sCameraTickValid = true;
    const f32 step = static_cast<f32>(elapsed) /
        (static_cast<f32>(OS_TIMER_CLOCK) * (choice * 0.1f));
    smoothCameraGroup(sCameraMotion, input, 2, step);
    smoothCameraGroup(sCameraMotion + 2, input + 2, 2, step);
    smoothCameraGroup(sCameraMotion + 4, input + 4, 1, step);
    memcpy(input, sCameraMotion, sizeof(sCameraMotion));
    return true;
}
#pragma clang section text=".foxtrot.text"

void cameraStick(s8 rawX, s8 rawY, f32 &x, f32 &y) {
    const f32 length = retailSquareRoot(static_cast<f32>(rawX) * rawX +
                             static_cast<f32>(rawY) * rawY);
    x = y = 0.0f;
    if (length <= 12.0f) return;
    // A radial deadzone preserves shallow angles; easing changes only speed.
    const f32 amount = Clamp((length - 12.0f) / 68.0f, 0.0f, 1.0f);
    const f32 scale = amount * amount * (3.0f - 2.0f * amount) / length;
    x = rawX * scale;
    y = rawY * scale;
}

f32 cameraScale(SettingId id) {
    static const f32 scales[] = {0.25f, 0.5f, 1.0f, 2.0f, 4.0f};
    const u8 choice = gSettings.get(id);
    return scales[choice < 5 ? choice : 2];
}

f32 cameraSpeedScale() { return cameraScale(SETTING_FREE_CAMERA_SPEED); }

void stripControlInput(SusamunePracticeInput &input, u16 buttons) {
    input.buttons &= ~buttons;
    if (buttons & JUTGamePad::L) input.triggerL = 0;
    if (buttons & JUTGamePad::R) input.triggerR = 0;
    if (buttons & JUTGamePad::A) input.analogA = 0;
    if (buttons & JUTGamePad::B) input.analogB = 0;
}

void consumeControlInput() {
    stripControlInput(sConsumed, sStripButtons);
    u16 held = sPhysical.buttons;
    // Digital clicks release before the analog trigger has returned to rest.
    if (sPhysical.triggerL >= 30) held |= JUTGamePad::L;
    if (sPhysical.triggerR >= 30) held |= JUTGamePad::R;
    sStripButtons &= held;
}

#pragma clang section text=""
__attribute__((noinline)) bool cameraUpdateStage() {
    return controlStage() || (sCameraUpdatePending && sFreeze && stageReady() &&
        gpMarDirector->mCurState == TMarDirector::STATE_STAGE_EXIT_2);
}
#pragma clang section text=".foxtrot.text"

void updateCamera() {
    if (!sFreeCamera || sModal || !cameraUpdateStage() || sPhysical.error != 0) {
        resetCameraMotion();
        return;
    }
    if (sCameraWaitButtons) {
        if (sPhysical.buttons) { resetCameraMotion(); return; }
        sCameraWaitButtons = false;
    }
    f32 moveX, moveY, lookX, lookY;
    cameraStick(sCameraSticks[0], sCameraSticks[1], moveX, moveY);
    cameraStick(sCameraSticks[2], sCameraSticks[3], lookX, lookY);
    const f32 height = static_cast<int>(sPhysical.triggerR) - static_cast<int>(sPhysical.triggerL);
    f32 input[5] = {moveX, moveY, lookX, lookY, height / 255.0f};
    const bool smoothing = smoothCameraInput(input);
    const f32 turn = 0.035f * cameraScale(SETTING_FREE_CAMERA_SENSITIVITY);
    sYaw -= input[2] * turn;
    if (sYaw > 3.14159265f) sYaw -= 6.2831853f;
    if (sYaw < -3.14159265f) sYaw += 6.2831853f;
    sPitch += input[3] * turn;
    sPitch = Clamp(sPitch, -1.45f, 1.45f);
    const f32 forwardX = sinf(sYaw);
    const f32 forwardZ = cosf(sYaw);
    const f32 speed = cameraSpeedScale() *
                     ((sPhysical.buttons & JUTGamePad::X) ? 75.0f : 20.0f);
    const f32 advance = input[1] * speed;
    const f32 strafe = input[0] * speed *
        (gSettings.get(SETTING_FREE_CAMERA_STRAFE_REVERSE) ? -1.0f : 1.0f);
    // LookAt's screen-right is forward crossed with world-up.
    sCameraView.position.x += forwardX * advance - forwardZ * strafe;
    sCameraView.position.z += forwardZ * advance + forwardX * strafe;
    sCameraView.position.y += smoothing ? input[4] * speed : height * speed / 255.0f;
    sCameraView.position.x = Clamp(sCameraView.position.x, -1000000.0f, 1000000.0f);
    sCameraView.position.y = Clamp(sCameraView.position.y, -1000000.0f, 1000000.0f);
    sCameraView.position.z = Clamp(sCameraView.position.z, -1000000.0f, 1000000.0f);
    sCameraView.target.set(sCameraView.position.x + forwardX * cosf(sPitch) * 1000.0f,
                          sCameraView.position.y + sinf(sPitch) * 1000.0f,
                          sCameraView.position.z + forwardZ * cosf(sPitch) * 1000.0f);
    sCameraView.up.set(0.0f, 1.0f, 0.0f);
}

#pragma clang section text=""
__attribute__((noinline)) void scheduleCameraUpdate() {
    sCameraUpdatePending = sFreeCamera && !sModal && controlStage() &&
        sHaveRead && sPhysical.error == 0;
    if (!sCameraUpdatePending) resetCameraMotion();
}

__attribute__((noinline)) void prepareCameraUpdate(TMarDirector *director) {
    if (!sCameraUpdatePending || !director || !(director->mGameState & 0x4000u)) return;
    // The initial DRAW consumes last frame's viewCalc; advance only for the next one.
    if (director == gpMarDirector && stageReady() && sCamera == gpCamera &&
        sCameraGeneration == sStageGeneration) {
        // Some map actors swap matrices twice, reusing the bank GX is still reading.
        GXDrawDone();
        updateCamera();
    }
    sCameraUpdatePending = false;
}
#pragma clang section text=".foxtrot.text"

bool installEntry(u32 address, void *target, u32 *tail) {
    const u32 original = *reinterpret_cast<const u32 *>(address);
    // Only these position-independent first instructions can be relocated.
    if (original != 0x7c0802a6u && (original & 0xffff0000u) != 0x94210000u)
        return false;
    tail[0] = original;
    tail[1] = branchWord(reinterpret_cast<u32>(&tail[1]), address + 4);
    DCFlushRange(tail, 8);
    ICInvalidateRange(tail, 8);
    writeGameCode(address, branchWord(address, reinterpret_cast<u32>(target)));
    return true;
}

bool installCall(u32 address, u32 originalTarget, void *target) {
    if (*reinterpret_cast<const u32 *>(address) !=
        (branchWord(address, originalTarget) | 1u)) return false;
    writeGameCode(address, branchWord(address, reinterpret_cast<u32>(target)) | 1u);
    return true;
}

bool installVtableEntry(u32 *entry, u32 originalTarget, void *target) {
    if (*entry != originalTarget) return false;
    *entry = static_cast<u32>(reinterpret_cast<__UINTPTR_TYPE__>(target));
    DCFlushRange(entry, sizeof(*entry));
    return true;
}

void warnDesync(u32 frame) {
    if (sDesyncFrame >= 0) return;
    sDesyncFrame = static_cast<s32>(frame);
#if defined(SUSAMUNE_VERSION_JP)
    JapaneseUi::format(sReplayFailure, sizeof(sReplayFailure),
#else
    snprintf(sReplayFailure, sizeof(sReplayFailure),
#endif
             "TAS desync at frame %lu - playback continues", frame);
    message(sReplayFailure);
    CrashReport::note(SUSAMUNE_CRASH_EVENT_REPLAY, 3, frame);
}

void stopTape(const char *reason) {
    if (sRecord || sReplay || sLoadKind)
        CrashReport::note(SUSAMUNE_CRASH_EVENT_REPLAY, 0, sReplay ? sCursor : sCount);
    if (sRecord && !tapeHash(sCount, tapePrefixBytes(sCount), sTapeHash)) sTapeHash = 0;
    sRecord = false;
    sReplay = false;
    sEditArmed = false;
    sLoadKind = 0;
    sLoadWait = 0;
    sStartRelease = 0;
    sTransitionMode = 0;
    sTransitionSetup = false;
    if (reason) message(reason);
}

bool suspendForScene() {
    if (sTransitionMode) return true;
    const u32 scene = sTransitionCount ? sTransitions[sTransitionCount - 1].toScene : sStartScene;
    if (sReplay) {
        if (sTransitionCursor >= sTransitionCount) {
            const bool finished = sCursor == sCount;
            stopTape(finished ? "TAS finished at loading zone - take kept" :
                                "Replay stopped: unexpected loading zone - take kept");
            sTakeAttached = false;
            sPaused = !finished;
            if (!finished) sPausePending = true;
            return false;
        }
        if (sTransitions[sTransitionCursor].frame != sCursor) warnDesync(sCursor);
        sTransitionFrom = sTransitions[sTransitionCursor].fromScene;
    } else if (sRecord) {
        if (sTransitionCount == 32 || !sCount ||
            (sTransitionCount && sTransitions[sTransitionCount - 1].frame >= sCount)) {
            stopTape("TAS loading-zone limit reached - take kept");
            sTakeAttached = false;
            return false;
        }
        sTransitionFrom = scene;
    } else return false;
    sTransitionMode = sReplay ? 2 : 1;
    sTransitionPaused = sPaused || sStepping;
    sTransitionSetup = false;
    sTakeAttached = false;
    message("TAS waiting for the next area - recording kept");
    return true;
}

bool activateTimelineArrival() {
    if (!sTransitionMode || !sTransitionSetup || !sHaveRead) return false;
    const u32 scene = RetailInput::movieDirector() ? sReadScene : currentSceneKey();
    const u32 start = fingerprint();
    const bool replayEnd = sTransitionMode == 2 && sCursor == sCount;
    bool valid = validSceneKey(scene) && scene != sTransitionFrom &&
        settingsHash() == sSettingsHash;
    if (sTransitionMode == 2) {
        const SusamuneTasTransition &entry = sTransitions[sTransitionCursor];
        valid = valid && entry.fromScene == sTransitionFrom && entry.toScene == scene;
        if (valid) {
            if (entry.startFingerprint != start) warnDesync(sCursor);
            ++sTransitionCursor;
        }
    } else if (valid) {
        sTransitions[sTransitionCount++] = {
            static_cast<u16>(sCount), 0, sTransitionFrom, scene, start};
        ++sEditRevision;
    }
    if (!valid) {
        stopTape("Replay stopped: next area or settings differed - take kept");
        sTakeAttached = false;
        sPaused = false;
        sPausePending = true;
        return false;
    }
    sTransitionMode = 0;
    sTapeStage = sStageGeneration;
    sTakeAttached = true;
    sPausePending = sPausePending || sTransitionPaused;
    sPaused = false;
    if (replayEnd) {
        stopTape(sDesyncFrame >= 0 ? "TAS playback finished - desync warning" :
                                   "TAS playback finished at the new area - fingerprints matched");
        sPausePending = true;
    } else message(sDesyncFrame >= 0 ? sReplayFailure : "TAS continuing in the new area");
    invalidate();
    return true;
}

void queueTapeLoad(u8 kind, u32 slot, u32 generation) {
    stopTape(nullptr);
    sLoadSlot = slot;
    sLoadGeneration = generation;
    sLoadKind = kind;
    sPausePending = false;
    sStepQueued = false;
    sMenuAction = 0;
    const bool menu = gMenu && gMenu->shown();
    sStartRelease = menu ? static_cast<u16>(JUTGamePad::A) :
        gBinds.get(kind == 1 ? BIND_PRACTICE_RECORD : BIND_PRACTICE_REPLAY);
    sStartRelease &= sPhysical.buttons;
    message(menu ? (kind == 1 ? "Release A to reload and record" : "Release A to replay") :
                   "Release the shortcut buttons to begin");
}

} // namespace

extern "C" void susamunePracticeClampPad(PADStatus *pad) {
    // Camera angles need the raw axes before retail's separate axis deadzones.
    memcpy(sCameraSticks, &pad[0].mStickX, sizeof(sCameraSticks));
    PADClamp(pad);
}

extern "C" u32 susamunePracticeReadPad() {
    // Keep the existing helper's emission order within the frozen owner span.
    asm volatile ("" : : "X"(&restoreCamera));
    ModelEditorPreview::restoreAll();
    sHaveRead = RetailInput::context() != RetailInput::Unavailable;
    sReadPad = sHaveRead ? gpApplication.mGamePads[0] : nullptr;
    sReadScene = RetailInput::movieDirector() ? currentSceneKey() : 0;
    if (sReadPad) capturePad(sBeforeRead, sReadPad);
    const u32 result = reinterpret_cast<u32 (*)()>(sPadReadTail)();
    sPhysical = snapshot(JUTGamePad::mPadStatus[0]);
    sConsumed = sPhysical;
    sFrameInjected = false;
    const u16 pressed = static_cast<u16>(sPhysical.buttons & ~sPriorButtons);
    sPriorButtons = sPhysical.buttons;
    if ((sRecord || sReplay) && sPhysical.error != 0)
        stopTape("Controller disconnected - input stopped");
    if (sReplay && (pressed & (JUTGamePad::B | JUTGamePad::START))) {
        sStripButtons |= pressed & (JUTGamePad::B | JUTGamePad::START);
        sPaused = true;
        sPausePending = sStepQueued = false;
        stopTape("Input playback stopped - paused for editing");
        gBinds.suppressUntilRelease();
    }
    if (sTransitionMode && sReadPad) {
        sTransitionSetup = true;
        // Loading polls do not own edges; both modes begin with fresh history.
        const SusamunePracticeInput neutral = {};
        inject(neutral, sReadPad, 0x1fffffu);
        capturePad(sBeforeRead, sReadPad);
        sPendingReleases = 0;
        if (inputAdvanced()) activateTimelineArrival();
        inject(sPhysical, sReadPad);
    }
    if (sReplay && (!sTransitionMode || sTransitionSetup) && sReadPad && sCursor < sCount &&
        (!gMenu || !gMenu->shown()) && !WarpWheel::shown() &&
        !StageLoader::resultOwnsInput()) {
        const Frame frame = tapeFrame(sCursor);
        sConsumed = frameInput(frame);
        inject(sConsumed, sReadPad, frameReleases(frame));
        sFrameInjected = true;
    } else if (sFreeCamera && sReadPad &&
               (!gMenu || !gMenu->shown())) {
        SusamunePracticeInput neutral = {};
        inject(neutral, sReadPad);
        sConsumed = neutral;
    }
    return result;
}

extern "C" void susamunePracticeCameraPerform(CPolarSubCamera *camera,
                                               u32 cue, JDrama::TGraphics *graphics) {
    if (cue & 3u) ModelEditorPreview::restoreAll();
    if (sFreeCamera && camera == sCamera && (cue & 0x14u)) {
        if (cue & ~0x14u)
            reinterpret_cast<void (*)(CPolarSubCamera *, u32, JDrama::TGraphics *)>(
                kCameraPerform)(camera, cue & ~0x14u, graphics);
        applyCamera();
        cue &= 0x14u;
    }
    reinterpret_cast<void (*)(CPolarSubCamera *, u32, JDrama::TGraphics *)>(
        kCameraPerform)(camera, cue, graphics);
}

extern "C" void susamunePracticeTalkPerform(JDrama::TViewObj *talk,
                                             u32 cue, JDrama::TGraphics *graphics) {
    static_assert(__builtin_offsetof(TMarDirector, _11) == 0xb0,
                  "director talk owner offset changed");
    // Retail pause keeps both text update cues live; drawing must remain live.
    if (sFreeze && stageReady() &&
        reinterpret_cast<__UINTPTR_TYPE__>(talk) == gpMarDirector->_11)
        cue &= ~3u;
    reinterpret_cast<void (*)(JDrama::TViewObj *, u32, JDrama::TGraphics *)>(
        kTalkPerform)(talk, cue, graphics);
}

extern "C" void susamunePracticeMovement(TMarDirector *director) {
    ModelEditorPreview::restoreAll();
    reinterpret_cast<void (*)(TMarDirector *)>(sMovementTail)(director);
    prepareCameraUpdate(director);
}

extern "C" void susamunePracticeHitCheck(void *checker) {
    ModelEditorPreview::restoreAll();
    if (!sFreeze) reinterpret_cast<void (*)(void *)>(kHitCheck)(checker);
}

extern "C" void susamunePracticeHitClear(void *checker) {
    ModelEditorPreview::restoreAll();
    if (!sFreeze) reinterpret_cast<void (*)(void *)>(kHitClear)(checker);
}

extern "C" s32 susamunePracticeChangeState(TMarDirector *director) {
    if (sBorrowedPause) return TApplication::CONTEXT_DIRECT_MAIN_LOOP;
    const s32 result = reinterpret_cast<s32 (*)(TMarDirector *)>(kChangeState)(director);
    const bool secondaryTick = (director->mGameState & 0x4000u) == 0;
    bool pauseActivated = false;
    bool loadActivated = false;
    if (result <= TApplication::CONTEXT_DIRECT_MAIN_LOOP) {
        // A TAS input owns the whole director call, including the intro skip.
        if (!sRecord && !sReplay) pauseActivated = activatePendingPause(secondaryTick);
        loadActivated = activatePendingLoadHold(secondaryTick);
    }
    if (pauseActivated || loadActivated) {
        sReadPad = gpApplication.mGamePads[0];
        sHaveRead = true;
        // Keep nextStateInitialize's newly enabled pad flags across the hold.
        capturePad(sBeforeRead, sReadPad);
        gQFTTimer.beginPracticePause();
        // changeState can finish an intro between two ticks of this frame.
        director->mCurState = TMarDirector::STATE_STAGE_EXIT_2;
        sBorrowedPause = true;
        Ghost::frameControl(true, true);
    }
    return result;
}

#pragma clang section text=""

namespace PracticeSession {

bool captureSavestate(SavestateData &out,
                      StateCodec::ReadSpan (&spans)[kSavestateSpanCount],
                      bool forceRng, bool omitTake) {
    memset(&out, 0, sizeof(out));
    memset(spans, 0, sizeof(spans));
    out.version = kSavedTakeVersion;
    const u64 stamp = static_cast<u64>(OSGetTime());
    out.stateKey[0] = static_cast<u32>(stamp >> 32);
    out.stateKey[1] = static_cast<u32>(stamp);
    if (!(out.stateKey[0] | out.stateKey[1])) out.stateKey[1] = 1;
    if (!normalStage() || Ghost::observerStatsSuppressed()) return true;
    if (sModalPadValid) sStatePad = sModalPad;
    else capturePad(sStatePad, gpApplication.mGamePads[0]);
    out.flags = SAVED_PAD | ((forceRng || gSettings.getBool(SETTING_SAVE_RNG_STATE)) ? SAVED_RNG : 0) |
                (sPaused ? SAVED_PAUSED : 0);
    out.padHash = hashBytes(2166136261u, &sStatePad, sizeof(sStatePad));
    out.savedFingerprint = fingerprint();
    out.releases = sPendingReleases;
    spans[0] = {&sStatePad, sizeof(sStatePad)};
    if (!omitTake && sTakeAttached && (out.flags & SAVED_RNG) &&
        (sOriginKey[0] | sOriginKey[1]) && settingsHash() == sSettingsHash) {
        if (!atRecordedScene()) return false;
        if (!tapeStorageReady() || sCount > kMaxFrames || sTakePosition > sCount) return false;
        out.flags |= SAVED_TAKE | ((sRecord || sReplay) ? SAVED_RECORDING : 0);
        out.frames = sTakePosition;
        const u32 frameBytes = out.frames ? tapePrefixBytes(out.frames) : 0;
        out.settingsHash = sSettingsHash;
        out.startFingerprint = sTapeStart;
        out.frameHash = 2166136261u;
        if (out.frames && !tapeHash(out.frames, frameBytes, out.frameHash)) return false;
        if (out.frames && sPackedTapeBytes) {
            out.version = kPackedSavedTakeVersion;
            out.flags |= (frameBytes / 4u) << 16;
        }
        out.originKey[0] = sOriginKey[0];
        out.originKey[1] = sOriginKey[1];
        out.steps = sSteps;
        out.transitionCount = transitionsThrough(out.frames);
        out.transitionHash = hashBytes(2166136261u, sTransitions,
            out.transitionCount * sizeof(SusamuneTasTransition));
        spans[1] = {sFrames, frameBytes};
        spans[2] = {sTransitions, out.transitionCount * static_cast<u32>(sizeof(SusamuneTasTransition))};
    }
    return validSavedTake(out);
}

bool projectSavestateMatches(const SavestateData &data, const u32 (&startKey)[2],
                             u32 role, u32 frames) {
    if (role >= 3 || frames > kMaxFrames || !(startKey[0] | startKey[1]) ||
        (data.flags & (SAVED_PAD | SAVED_RNG)) != (SAVED_PAD | SAVED_RNG) ||
        data.frames != frames) return false;
    if (!role) return !frames && !(data.flags & SAVED_TAKE) &&
        data.stateKey[0] == startKey[0] && data.stateKey[1] == startKey[1];
    return (data.flags & SAVED_TAKE) && data.originKey[0] == startKey[0] &&
        data.originKey[1] == startKey[1];
}

bool captureTake(SusamuneTasTakeData &out, StateCodec::ReadSpan (&spans)[2]) {
    memset(&out, 0, sizeof(out));
    memset(spans, 0, sizeof(spans));
    if (!tapeStorageReady() || !(sOriginKey[0] | sOriginKey[1]) ||
        sCount > kMaxFrames || sTakePosition > sCount || sTransitionCount > 32) return false;
    const u32 endScene = sTransitionCount ? sTransitions[sTransitionCount - 1].toScene : sStartScene;
    if (!validTransitions(sTransitions, sTransitionCount, sCount, sStartScene, endScene)) return false;
    out.version = sPackedTapeBytes ? SUSAMUNE_TAS_PACKED_TAPE_VERSION : SUSAMUNE_TAS_TAPE_VERSION;
    out.reserved[0] = sPackedTapeBytes;
    out.frames = sCount;
    out.position = sTakePosition;
    out.settingsHash = sSettingsHash;
    out.startFingerprint = sTapeStart;
    const u32 frameBytes = SusamuneTasFrameBytes(&out);
    u32 frameHash;
    if (!tapeHash(out.frames, frameBytes, frameHash)) return false;
    out.frameHash = frameHash;
    out.transitionCount = sTransitionCount;
    out.transitionHash = hashBytes(2166136261u, sTransitions, sTransitionCount * sizeof(SusamuneTasTransition));
    out.startScene = sStartScene;
    out.endScene = endScene;
    out.originKey[0] = sOriginKey[0]; out.originKey[1] = sOriginKey[1];
    spans[0] = {sFrames, frameBytes};
    spans[1] = {sTransitions, sTransitionCount * static_cast<u32>(sizeof(SusamuneTasTransition))};
    return true;
}

bool restoreTake(const SusamuneTasTakeData &data, const void *frames, const void *transitions,
                 const SavestateData *loadedCheckpoint) {
    const auto *table = static_cast<const SusamuneTasTransition *>(transitions);
    if (!tapeStorageReady() || !SusamuneTasTakeValid(&data) ||
        (SusamuneTasFrameBytes(&data) && !frames) ||
        !validTransitions(table, data.transitionCount, data.frames, data.startScene, data.endScene) ||
        hashBytes(2166136261u, table, data.transitionCount * sizeof(SusamuneTasTransition)) != data.transitionHash)
        return false;
    const bool packed = data.version == SUSAMUNE_TAS_PACKED_TAPE_VERSION;
    const u32 frameBytes = SusamuneTasFrameBytes(&data);
    const u32 position = loadedCheckpoint ? loadedCheckpoint->frames : data.position;
    if (position > data.frames) return false;
    unsigned int hash, prefixHash = 0;
    if (packed) {
        if (!TasTape::inspect(static_cast<const u8 *>(frames), frameBytes, data.frames,
            &hash, position, loadedCheckpoint ? &prefixHash : nullptr)) return false;
    } else {
        hash = hashBytes(2166136261u, frames, frameBytes);
        if (loadedCheckpoint) prefixHash = hashBytes(2166136261u, frames, position * sizeof(Frame));
    }
    if (hash != data.frameHash) return false;
    u32 prefixCount = 0;
    if (loadedCheckpoint) {
        const SavestateData &saved = *loadedCheckpoint;
        if (!validSavedTake(saved) || !normalStage() ||
            (saved.flags & (SAVED_PAD | SAVED_RNG)) != (SAVED_PAD | SAVED_RNG) ||
            settingsHash() != data.settingsHash) return false;
        while (prefixCount < data.transitionCount && table[prefixCount].frame <= position) ++prefixCount;
        const u32 scene = prefixCount ? table[prefixCount - 1].toScene : data.startScene;
        if (scene != currentSceneKey()) return false;
        if (saved.flags & SAVED_TAKE) {
            if (saved.originKey[0] != data.originKey[0] || saved.originKey[1] != data.originKey[1] ||
                saved.settingsHash != data.settingsHash || saved.startFingerprint != data.startFingerprint ||
                saved.frameHash != prefixHash ||
                saved.transitionCount != prefixCount || saved.transitionHash !=
                    hashBytes(2166136261u, table, prefixCount * sizeof(SusamuneTasTransition))) return false;
        } else if (position || saved.stateKey[0] != data.originKey[0] ||
                   saved.stateKey[1] != data.originKey[1]) return false;
    }
    // Complete validation precedes replacement of an unsaved live take.
    stopTape(nullptr);
    if (frameBytes) memcpy(sFrames, frames, frameBytes);
    sPackedTapeBytes = packed ? frameBytes : 0;
    if (data.transitionCount) memcpy(sTransitions, table, data.transitionCount * sizeof(SusamuneTasTransition));
    sCount = data.frames;
    sCursor = sTakePosition = position;
    sTransitionCount = data.transitionCount;
    sTransitionCursor = loadedCheckpoint ? prefixCount : transitionsThrough(position);
    sTapeHash = data.frameHash;
    sSettingsHash = data.settingsHash;
    sTapeStart = data.startFingerprint;
    sStartScene = data.startScene;
    sOriginKey[0] = data.originKey[0]; sOriginKey[1] = data.originKey[1];
    sTakeAttached = loadedCheckpoint != nullptr;
    sTapeStage = sTakeAttached ? sStageGeneration : 0;
    sTapeSlot = SavestateManager::kSlotCount;
    sTapeSeed = 0;
    findTakeStart();
    sPaused = sTakeAttached;
    sEditArmed = sTakeAttached;
    sDesyncFrame = -1;
    if (loadedCheckpoint &&
        (fingerprint() != loadedCheckpoint->savedFingerprint ||
         (!(loadedCheckpoint->flags & SAVED_TAKE) && fingerprint() != data.startFingerprint)))
        warnDesync(position);
    ++sEditRevision;
    return true;
}

bool takeBelongsTo(const u32 (&key)[2]) {
    return (key[0] | key[1]) && sOriginKey[0] == key[0] && sOriginKey[1] == key[1];
}

bool savestateRestoreSpans(const SavestateData &data,
                          StateCodec::WriteSpan (&spans)[kSavestateSpanCount]) {
    memset(spans, 0, sizeof(spans));
    if (!validSavedTake(data) || ((data.flags & SAVED_TAKE) && !tapeStorageReady())) return false;
    if (data.flags & SAVED_PAD) spans[0] = {&sStatePad, sizeof(sStatePad)};
    if (data.frames) {
        const u32 packed = packedSavedBytes(data);
        spans[1] = {sFrames, packed ? packed : data.frames * static_cast<u32>(sizeof(Frame))};
    }
    if (data.transitionCount) spans[2] = {
        sTransitions, data.transitionCount * static_cast<u32>(sizeof(SusamuneTasTransition))};
    return true;
}

bool copySavestateBytes(void *destination, const void *, u32 size) {
    if (!sOwnLoad) return false;
    const __UINTPTR_TYPE__ address = reinterpret_cast<__UINTPTR_TYPE__>(destination);
    const __UINTPTR_TYPE__ begin = reinterpret_cast<__UINTPTR_TYPE__>(sFrames);
    const __UINTPTR_TYPE__ transitions = reinterpret_cast<__UINTPTR_TYPE__>(sTransitions);
    return (address >= begin && address - begin <= SUSAMUNE_PRACTICE_TAPE_SIZE &&
            size <= SUSAMUNE_PRACTICE_TAPE_SIZE - (address - begin)) ||
           (address >= transitions && address - transitions <= sizeof(sTransitions) &&
            size <= sizeof(sTransitions) - (address - transitions));
}

bool restoreSavestate(const SavestateData &data, u32 slot, u32 generation) {
    if (!validSavedTake(data)) __builtin_trap();
    const bool padValid = (data.flags & SAVED_PAD) && normalStage() &&
        hashBytes(2166136261u, &sStatePad, sizeof(sStatePad)) == data.padHash;
    if (padValid) {
        restorePad(sStatePad, gpApplication.mGamePads[0]);

    }
    sHaveRead = sFrameInjected = sConsumedFrame = false;
    sPendingReleases = padValid ? data.releases : 0;
    if ((data.flags & SAVED_PAD) && !padValid) {
        if (!sOwnLoad && (data.flags & SAVED_TAKE)) {
            // The input span has already been replaced by this restore.
            sRecord = false;
            sCount = sCursor = sTakePosition = sPackedTapeBytes = 0;
            sTransitionCount = sTransitionCursor = 0;
            sOriginKey[0] = sOriginKey[1] = 0;
        }
        stopTape(nullptr);
        sTakeAttached = false;
        sPaused = true;
        message("Savestate controller history is damaged - TAS stopped");
        return false;
    }
    if (sOwnLoad) {
        sOwnRestoreValid = padValid;
        return padValid;
    }
    if (!(data.flags & SAVED_TAKE)) {
        sTakeAttached = false;
        return true;
    }
    sCount = sCursor = sTransitionCount = sTransitionCursor = 0;
    sTapeSeed = sTapeHash = 0;
    sOriginKey[0] = sOriginKey[1] = 0;
    sTakeAttached = false;
    sPackedTapeBytes = packedSavedBytes(data);
    const u32 frameBytes = sPackedTapeBytes ? sPackedTapeBytes : data.frames * sizeof(Frame);
    u32 frameHash;
    if (!padValid ||
        !tapeHash(data.frames, frameBytes, frameHash) || frameHash != data.frameHash ||
        hashBytes(2166136261u, sTransitions, data.transitionCount * sizeof(SusamuneTasTransition)) != data.transitionHash ||
        !validTransitions(sTransitions, data.transitionCount, data.frames,
            data.transitionCount ? sTransitions[0].fromScene : currentSceneKey(), currentSceneKey())) {
        sPackedTapeBytes = 0;
        sPaused = true;
        message("TAS checkpoint inputs are damaged - recording stopped");
        return false;
    }
    ++sEditRevision;
    sCount = data.frames;
    sTransitionCount = sTransitionCursor = data.transitionCount;
    sStartScene = data.transitionCount ? sTransitions[0].fromScene : currentSceneKey();
    sTakePosition = data.frames;
    sTapeHash = data.frameHash;
    sSettingsHash = data.settingsHash;
    sTapeStart = data.startFingerprint;
    sOriginKey[0] = data.originKey[0];
    sOriginKey[1] = data.originKey[1];
    sTapeStage = sStageGeneration;
    sTapeSlot = SavestateManager::kSlotCount;
    findTakeStart();
    sSteps = data.steps;
    sPaused = sPaused || (data.flags & SAVED_PAUSED);
    sTakeAttached = true;
    if (settingsHash() != sSettingsHash) {
        sPaused = true;
        message("TAS saved; restore its gameplay settings to continue");
        return false;
    }
    sRecord = (data.flags & SAVED_RECORDING) && sCount < (sPackedTapeBytes ? kMaxFrames : kRawFrames);
    sEditArmed = !sRecord;
    sDesyncFrame = -1;
    sStripButtons |= gBinds.get(BIND_SAVESTATE_LOAD);
    message(sRecord ? "TAS checkpoint loaded - recording continues" : "TAS checkpoint loaded");
    if (fingerprint() != data.savedFingerprint) warnDesync(sTakePosition);
    gBinds.suppressUntilRelease();
    return true;
}

void init() {
    sPadHookReady = installEntry(kPadRead,
        reinterpret_cast<void *>(&susamunePracticeReadPad), sPadReadTail);
    sMovementHookReady = installEntry(kDirectorMovement,
        reinterpret_cast<void *>(&susamunePracticeMovement), sMovementTail);
    const bool checkReady = installCall(kHitCheckCall, kHitCheck,
        reinterpret_cast<void *>(&susamunePracticeHitCheck));
    const bool clearReady = installCall(kHitClearCall, kHitClear,
        reinterpret_cast<void *>(&susamunePracticeHitClear));
    sCollisionHooksReady = checkReady && clearReady;
    sStateHookReady = installCall(kChangeStateCall, kChangeState,
        reinterpret_cast<void *>(&susamunePracticeChangeState));
    sTalkHookReady = installVtableEntry(reinterpret_cast<u32 *>(kTalkVtable + 0x20u),
        kTalkPerform, reinterpret_cast<void *>(&susamunePracticeTalkPerform));
    installVtableEntry(reinterpret_cast<u32 *>(kHudEmitterVtable + 0x20u),
        kHudEmitterPerform, reinterpret_cast<void *>(&susamunePracticeHudParticles));
    u32 *table = reinterpret_cast<u32 *>(kCameraVtable);
    for (u32 i = 0; i < 32; ++i) {
        if (table[i] != kCameraPerform) continue;
        table[i] = reinterpret_cast<u32>(&ModelEditorPreview::perform);
        DCFlushRange(&table[i], sizeof(table[i]));
        sCameraHookReady = sMovementHookReady && installCall(kPadRead + 0x24,
            reinterpret_cast<u32>(PADClamp), reinterpret_cast<void *>(susamunePracticeClampPad));
        break;
    }
}

void beforeStageSetup() {
    resetCameraMotion();
    cancelLoadHold();
    sCameraWaitButtons = false;
    ModelEditorPreview::restoreAll();
    ++sStageGeneration;
    ++sEditRevision;
    sFreeCamera = false;
    sCamera = nullptr;
    sPaused = false;
    sBorrowedPause = false;
    sStepQueued = false;
    sMenuAction = 0;
    sFreeze = false;
    sAssisted = false;
    sModalPadValid = false;
    sPendingReleases = 0;
    sTakeAttached = false;
    if (!sTransitionMode) {
        sHaveRead = false;
        stopTape(nullptr);
        sStatus = (sOriginKey[0] | sOriginKey[1]) ? "TAS kept - return to its beginning or checkpoint" :
            sPausePending ? "Frame advance armed - waiting for Mario control" : "Save a state before recording";
    }
}

void afterStageSetup() {
    // PADRead already prepared this setup call's first input before updateMeaning.
    activateTimelineArrival();
}

// Charge the vacated camera prefix to preserve timer-called helper offsets.
__attribute__((naked, used)) static void practiceCameraTimerOffsetReserve() {
    asm volatile(".space 1124, 0");
}

void beforeDirect(bool modalOwnsInput) {
    ModelEditorPreview::restoreAll();
    sConsumedFrame = false;
    sStepping = false;
    if (sMenuAction == 4) sMenuAction = 3;
    if (sMenuAction == 3 && (!sFreeCamera || !nativePaused())) sMenuAction = 0;
    sModal = modalOwnsInput;
    if (sLoadHoldButtons && (sPhysical.error != 0 ||
        (sPhysical.buttons & sLoadHoldButtons) != sLoadHoldButtons))
        cancelLoadHold();
    const bool injectedBeforeDirect = sFrameInjected;
    activatePendingPause();
    activatePendingLoadHold();
    if (!controlStage()) {
        resetCameraMotion();
        if (!introStage()) cancelLoadHold();
        sPausePending = sPausePending || sPaused;
        sPaused = false;
        sStepQueued = false;
        sMenuAction = 0;
        sFreeze = false;
        sFreeCamera = false;
        sCameraWaitButtons = false;
    }
    if (sReplay && !sTransitionMode && sTransitionCursor < sTransitionCount &&
        sTransitions[sTransitionCursor].frame <= sCursor)
        warnDesync(sTransitions[sTransitionCursor].frame);
    if (sEditArmed && !atRecordedScene()) {
        sEditArmed = false;
        sPaused = true;
        message("Area timing differs - return to a checkpoint to edit");
    }
    if (assisted()) {
        ILing::invalidateForAssist();
        Records::invalidateAttempt();
        Ghost::invalidateForAssist();
    }
    if ((sRecord || sReplay || sEditArmed) && settingsHash() != sSettingsHash)
        stopTape("Settings changed - record again");
    if ((sRecord || sReplay || sEditArmed) && actionsFastForwardActive())
        stopTape("Input session stopped: fast-forward");
    if (sReplay && sModal) stopTape("Input playback stopped: menu opened");
    if (((injectedBeforeDirect && !sReplay) || (sModal && sFreeCamera)) &&
        sHaveRead && sReadPad == gpApplication.mGamePads[0]) {
        inject(sPhysical, sReadPad);
        sReadPad->updateMeaning();
        sConsumed = sPhysical;
        sFrameInjected = false;
    }
    if (!controlStage()) return;
    retainModalHistory();
    if (sMenuAction && !sModal && !(sPhysical.buttons & JUTGamePad::A)) {
        if (sMenuAction == 2) {
            sPaused = false;
            sStepQueued = false;
            message("Gameplay resumed");
            CrashReport::note(SUSAMUNE_CRASH_EVENT_PRACTICE, 0, sSteps);
        }
        if (sMenuAction == 3) {
            TPauseMenu2 *pause = gpMarDirector->mPauseMenu;
            if (nativePaused() && mem1(pause, sizeof(TPauseMenu2)) &&
                pause->mState == TPauseMenu2::MENU_OPEN)
                sMenuAction = 4;
        } else sMenuAction = 0;
    }
    if (!sLoadHoldActive && !sLoadKind && sPaused && normalStage() && !sModal && !sMenuAction && sStepQueued &&
        !actionsFastForwardActive()) {
        sStepping = true;
        sStepQueued = false;
        sMenuAction = 0;
    }
    if (sStripButtons && !sModal && sHaveRead &&
        sReadPad == gpApplication.mGamePads[0] && !sReplay) {
        consumeControlInput();
        inject(sConsumed, sReadPad);
        sReadPad->updateMeaning();
    }
    // Menu close can restore physical pad history after the early input hook.
    if (sFreeCamera && !sModal && !sReplay && sHaveRead &&
        sReadPad == gpApplication.mGamePads[0]) {
        SusamunePracticeInput neutral = {};
        // Let the retail pause menu close itself; never carry B into gameplay.
        if (resumingNativePause()) neutral.buttons = JUTGamePad::B;
        inject(neutral, sReadPad);
        sReadPad->updateMeaning();
        sConsumed = neutral;
    }
    sFreeze = (sPaused || sLoadKind || sLoadHoldActive) && !sStepping && normalStage();
    if (sFreeze && !sModal && sHaveRead && sReadPad == gpApplication.mGamePads[0]) {
        retainPausedReleases(sReadPad);
    }
    scheduleCameraUpdate();
}

__attribute__((section(".text.moonshine_anchor.freezeRequested")))
bool freezeRequested() { return sFreeze; }
bool ownsGameplayInput() { return sPaused || sFreeCamera || sReplay || sLoadKind != 0 || sLoadHoldActive; }

void afterDirect(s32 appState, bool retailAdvanced) {
    if (sMenuAction == 4) sMenuAction = retailAdvanced ? 0 : 3;
    gQFTTimer.endPracticePause();
    if (sBorrowedPause) {
        if (stageReady() && gpMarDirector->mCurState == TMarDirector::STATE_STAGE_EXIT_2)
            gpMarDirector->mCurState = TMarDirector::STATE_NORMAL;
        sBorrowedPause = false;
    }
    ModelEditorPreview::restoreAll();
    const bool leaving = appState == TApplication::CONTEXT_DIRECT_STAGE ||
                         appState == TApplication::CONTEXT_DIRECT_MOVIE;
    if (appState > TApplication::CONTEXT_DIRECT_MAIN_LOOP && !leaving) {
        cancelLoadHold();
        stopTape("TAS stopped outside gameplay - take kept");
        sTakeAttached = false;
        sFreeCamera = sPaused = sStepQueued = sFreeze = false;
        return;
    }
    if (!sHaveRead || !inputAdvanced()) return;
    if (sTransitionMode) activateTimelineArrival();
    sModal = sModal || WarpWheel::shown() || WarpWheel::promptPending();
    if (sReplay && sModal)
        stopTape("Input session ended: overlay opened");
    if (sFreeze && !sModal && sHaveRead && sReadPad == gpApplication.mGamePads[0]) {
        restorePad(sBeforeRead, sReadPad);
    }
    sConsumedFrame = sHaveRead && retailAdvanced && !sFreeze && !sModal &&
                     !actionsFastForwardActive();
    if (sStepping && sConsumedFrame) ++sSteps;
    if (!sConsumedFrame) {
        if (leaving && (sRecord || sReplay)) suspendForScene();
        return;
    }
    if (sConsumed.error != 0) {
        sConsumedFrame = false;
        if (sRecord || sReplay) stopTape("Controller disconnected - input stopped");
        return;
    }
    if (sEditArmed && sTakeAttached) {
        sEditArmed = false;
        sDesyncFrame = -1;
        sRecord = true;
        if (sCount != sTakePosition) {
            truncateTape(sTakePosition);
            sCount = sTakePosition;
            sTransitionCount = transitionsThrough(sTakePosition);
            sTransitionCursor = sTransitionCount;
            ++sEditRevision;
        }
    }
    if (sRecord) {
        Frame frame;
        writeFrame(frame, sConsumed, fingerprint(), sPendingReleases);
        if (!appendTapeFrame(sCount, frame)) {
            stopTape("Input recording full");
        } else {
            ++sCount;
            ++sEditRevision;
            sTakePosition = sCount;
            sTakeAttached = true;
            if (sCount == (sPackedTapeBytes ? kMaxFrames : kRawFrames))
                stopTape("Input recording full");
        }
    } else if (sReplay && sFrameInjected) {
        const u32 expected = tapeFrame(sCursor).fingerprint & kFrameFingerprintMask;
        ++sCursor;
        sTakePosition = sCursor;
        sTakeAttached = true;
        if ((fingerprint() & kFrameFingerprintMask) != expected) warnDesync(sCursor);
        if (sCursor == sCount && !leaving) {
            stopTape(sDesyncFrame >= 0 ? "Playback finished - desync warning" :
                                         "Playback finished - fingerprints matched");
            sPaused = true;
        }
    } else if (!sReplay) {
        sTakeAttached = false;
    }
    sPendingReleases = 0;
    // The portal-triggering input belongs to the old scene, before suspension.
    if (leaving && (sRecord || sReplay)) suspendForScene();
}

void afterDraw() {
    ModelEditorPreview::restoreAll();
    if (!sLoadKind) return;
    // Only the command press must release; gameplay buttons may remain held.
    sStartRelease &= sPhysical.buttons;
    if ((gMenu && gMenu->shown()) || WarpWheel::shown() || WarpWheel::promptPending() ||
        StageLoader::resultOwnsInput() || SavestateManager::diskBusy()) return;
    if (sPhysical.error != 0) {
        stopTape("Controller disconnected - input canceled");
        return;
    }
    if (sStartRelease) return;
    const u32 slot = sLoadSlot;
    const u32 generation = sLoadGeneration;
    if (!normalStage() || !seedMatches(slot, generation)) {
        stopTape("Save a new gameplay state first");
        return;
    }
    if (sLoadKind != 1 && settingsHash() != sSettingsHash) {
        stopTape("Settings changed since recording - record again");
        return;
    }
    if (gpCardManager && gpCardManager->getLastStatus() == CARD_ERROR_BUSY) {
        if (++sLoadWait >= 600) stopTape("Memory card busy - input canceled");
        return;
    }
    const u8 kind = sLoadKind;
    SavestateData seedData;
    if (!gSavestateMgr->practiceData(slot, &seedData)) {
        stopTape("TAS start state is unavailable");
        return;
    }
    const bool recordPaused = kind == 3 ||
        (kind == 1 && (sPaused || (seedData.flags & SAVED_PAUSED)));
    sOwnRestoreValid = false;
    sOwnLoad = true;
    const bool loaded = gSavestateMgr->loadSlot(slot, generation);
    sOwnLoad = false;
    sLoadKind = 0;
    sLoadWait = 0;
    if (!loaded) {
        stopTape("Couldn't load recording's savestate");
        return;
    }
    if (!sOwnRestoreValid) {
        stopTape(nullptr);
        sPaused = true;
        return;
    }
    sHaveRead = false;
    sPaused = recordPaused;
    sPausePending = false;
    sStepQueued = false;
    sMenuAction = 0;
    sStripButtons = 0;
    sStartRelease = 0;
    sPriorButtons = sPhysical.buttons;
    sFreeCamera = false;
    sCursor = 0;
    sTakePosition = 0;
    sDesyncFrame = -1;
    if (kind == 1) {
        ++sEditRevision;
        sCount = 0;
        sPackedTapeBytes = 0;
        sTransitionCount = sTransitionCursor = 0;
        sStartScene = currentSceneKey();
        sTapeHash = 0;
        sTapeSeed = generation;
        sTapeSlot = slot;
        sTapeStage = sStageGeneration;
        sOriginKey[0] = seedData.stateKey[0];
        sOriginKey[1] = seedData.stateKey[1];
        sTakeAttached = true;
        sTapeStart = fingerprint();
        sSettingsHash = settingsHash();
        sRecord = true;
        message("Recording inputs - Stop keeps this take");
    } else {
        sReplay = kind == 2;
        sEditArmed = kind == 3;
        sTransitionCursor = 0;
        sTakeAttached = true;
        sTapeStage = sStageGeneration;
        message(sReplay ? "TAS replay - B or Start stops" : "Beginning loaded - Step or Resume to edit");
        if (sReplay && fingerprint() != sTapeStart) warnDesync(0);
    }
    CrashReport::note(SUSAMUNE_CRASH_EVENT_REPLAY, kind, sCount);
    invalidate();
    gBinds.suppressUntilRelease();
}

void onSavestateSaved(u32 slot, u32 generation) {
    if (slot >= SavestateManager::kSlotCount || !generation) return;
    const bool replacedTake = sTapeSlot == slot && sTapeSeed &&
                              sTapeSeed != generation;
    const bool replacedRequest = sLoadKind && sLoadSlot == slot &&
                                 sLoadGeneration != generation;
    if (replacedRequest || (replacedTake && sReplay))
        stopTape("Recording's savestate replaced - input stopped");
    if (replacedTake) {
        sTapeSeed = 0;
        sTapeSlot = SavestateManager::kSlotCount;
    }
}

void onSavestateCleared(u32 slot, u32 generation) {
    if (slot >= SavestateManager::kSlotCount || !generation) return;
    const bool removedTake = sTapeSlot == slot && sTapeSeed == generation;
    const bool removedRequest = sLoadKind && sLoadSlot == slot &&
                                sLoadGeneration == generation;
    if (removedRequest || (removedTake && sReplay))
        stopTape("Recording's savestate cleared - input stopped");
    if (removedTake) {
        sTapeSeed = 0;
        sTapeSlot = SavestateManager::kSlotCount;
    }
}

void onSavestateLoaded() {
    resetCameraMotion();
    sModalPadValid = false;
    sPendingReleases = 0;
    const bool held = !sOwnLoad && sLoadHoldButtons && sPhysical.error == 0 &&
        (sPhysical.buttons & sLoadHoldButtons) == sLoadHoldButtons;
    sLoadHoldActive = held && controlStage();
    sLoadHoldPending = held && introStage();
    if (!sLoadHoldActive && !sLoadHoldPending) sLoadHoldButtons = 0;
    // An intro must finish enabling Mario before the previous pause can resume.
    if (sLoadHoldPending && sPaused) {
        sPausePending = true;
        sPaused = false;
    }
    sCameraWaitButtons = false;
    sMenuAction = 0;
    ModelEditorPreview::restoreAll();
    sCamera = nullptr;
    sFreeCamera = false;
    sStepQueued = false;
    sHaveRead = false;
    if (!sOwnLoad) {
        stopTape(nullptr);
        sTakeAttached = false;
    }
    invalidate();
}

void armLoadHold(u16 buttons) {
    sLoadHoldButtons = buttons;
    sLoadHoldActive = false;
    sLoadHoldPending = false;
}

void cancelLoadHold() {
    sLoadHoldButtons = 0;
    sLoadHoldActive = false;
    sLoadHoldPending = false;
}

bool holdingLoad() { return sLoadHoldActive; }

__attribute__((noinline, section(".text.practice_step_admission")))
static bool manualStepAvailable() {
    return !GhostWorldRuntime::active() && available();
}

bool requestPauseToggle(bool fromMenu) {
    if (GhostWorldRuntime::viewingPause(false) || GhostComparisonNative::pause(false)) {
        message(GhostWorldRuntime::viewingPaused() || GhostComparisonNative::paused() ? "Replay paused" : "Replay resumed");
        return true;
    }
    if (!manualStepAvailable() || !sCollisionHooksReady || !sStateHookReady) {
        message("Frame advance is unavailable");
        return false;
    }
    if (!fromMenu)
        sStripButtons |= gBinds.get(BIND_PRACTICE_PAUSE);
    if (sFreeCamera && nativePaused()) {
        TPauseMenu2 *pause = gpMarDirector->mPauseMenu;
        if (!mem1(pause, sizeof(TPauseMenu2)) || pause->mState > TPauseMenu2::MENU_OPEN)
            return false;
        sPaused = sPausePending = sStepQueued = false;
        sMenuAction = 3;
        message("Release A to resume gameplay");
        return true;
    }
    if (sPausePending) {
        sPausePending = false;
        message("Buffered frame pause canceled");
        return true;
    }
    if (!sPaused && !actionableStage()) {
        sPausePending = true;
        message("Frame advance armed - waiting for Mario control");
        return true;
    }
    if (sReplay) stopTape("Input playback stopped for frame advance");
    sMenuAction = 0;
    if (fromMenu && sPaused) {
        sMenuAction = 2;
        sStepQueued = false;
        message("Release A to resume gameplay");
        return true;
    }
    sPaused = !sPaused;
    sStepQueued = false;
    if (sPaused) invalidate();
    message(sPaused ? "Paused - hold your inputs, then press Step" : "Gameplay resumed");
    CrashReport::note(SUSAMUNE_CRASH_EVENT_PRACTICE, sPaused ? 1 : 0, sSteps);
    return true;
}

bool requestStep(bool fromMenu) {
    const bool wasViewingPaused = GhostWorldRuntime::viewingPaused() || GhostComparisonNative::paused();
    if (GhostWorldRuntime::viewingPause(true) || GhostComparisonNative::pause(true)) {
        if (!wasViewingPaused) message("Replay paused - press Step to advance");
        return true;
    }
    if (!manualStepAvailable() || !sCollisionHooksReady || !sStateHookReady) {
        message("Frame advance is unavailable");
        return false;
    }
    if (!fromMenu) sStripButtons |= gBinds.get(BIND_PRACTICE_STEP);
    if (!sPaused && !actionableStage()) {
        sPausePending = true;
        message("Frame advance armed - waiting for Mario control");
        return true;
    }
    if (!sPaused) {
        if (sReplay) stopTape(nullptr);
        sPausePending = false;
        sPaused = true;
        sStepQueued = false;
        sMenuAction = 0;
        invalidate();
        message("Gameplay paused - press Step again to advance");
        return true;
    }
    sStepQueued = true;
    sMenuAction = fromMenu ? 1 : 0;
    if (fromMenu) message("Release A to advance one frame");
    invalidate();
    return true;
}

// The protected timer still calls paused() at its original address.
__attribute__((naked, used)) static void practiceStepTimerOffsetReserve() {
    asm volatile(".space 40, 0");
}

void recenterCamera() {
    resetCameraMotion();
    ModelEditorPreview::restoreAll();
    if (!controlStage() || !mem1(gpCamera, sizeof(CPolarSubCamera))) return;
    sCamera = gpCamera;
    sCameraGeneration = sStageGeneration;
    readView(sCameraView, sCamera);
    sCameraView.position = sCamera->mWorldTranslation;
    sCameraView.target = *reinterpret_cast<const TVec3f *>(
        reinterpret_cast<const u8 *>(sCamera) + 0x148);
    const f32 dx = sCameraView.target.x - sCameraView.position.x;
    const f32 dy = sCameraView.target.y - sCameraView.position.y;
    const f32 dz = sCameraView.target.z - sCameraView.position.z;
    const Vec horizontal = {dx, 0.0f, dz};
    sYaw = atan2f(dx, dz);
    sPitch = atan2f(dy, PSVECMag(&horizontal));
}


#pragma clang section text="" rodata="" bss=""
namespace {
static_assert(sizeof(CameraPath::Path) <= SUSAMUNE_CAMERA_PATH_SIZE, "camera path scalar storage");
#define sCameraPath (*reinterpret_cast<CameraPath::Path *>(SUSAMUNE_CAMERA_PATH_PPC_BASE))
bool sPathReady;
u32 sPathTick, sPathGeneration;
bool sPathClock;
void syncCameraPath() {
    if (!sPathReady) { memset(&sCameraPath, 0, sizeof(sCameraPath)); sPathReady = true; }
    if (sPathGeneration != sStageGeneration) {
        sCameraPath.clear(); sPathClock = false; sPathGeneration = sStageGeneration;
    }
}
void applyCameraPathPose(const CameraPath::Pose &pose) {
    sCameraView.position.set(pose.x, pose.y, pose.z); sYaw = pose.yaw; sPitch = pose.pitch; sCameraView.fovy = pose.fov;
    sCameraView.target.set(pose.x + sinf(sYaw)*cosf(sPitch)*1000, pose.y + sinf(sPitch)*1000, pose.z + cosf(sYaw)*cosf(sPitch)*1000);
    sCameraView.up.set(0, 1, 0);
}
}

void cameraPathUpdate() {
    syncCameraPath();
    if (!sFreeCamera) sCameraPath.stop();
    if (!sCameraPath.playing || sModal || sCameraWaitButtons || !stageReady() || sCamera != gpCamera) { sPathClock = false; return; }
    if (sCameraApplied) return;
    const u32 now = OSGetTick();
    const float elapsed = sPathClock ? static_cast<float>(now - sPathTick) / static_cast<float>(OS_TIMER_CLOCK) : 0;
    sPathTick = now; sPathClock = true;
    CameraPath::Pose pose;
    if (sCameraPath.advance(elapsed < 0.25f ? elapsed : 0, pose)) applyCameraPathPose(pose);
}

void cameraPathValue(int row, char *out, unsigned size) {
    syncCameraPath();
    const auto &path = sCameraPath;
    if (row == 0) snprintf(out, size, "%u / 16", path.count);
    else if (row == 1) snprintf(out, size, "%s", path.playing ? "Stop" : "Play");
    else if (row == 2) snprintf(out, size, "%u / %u", path.count ? path.selected + 1 : 0, path.count);
    else if (row == 5) snprintf(out, size, "%.1f s", path.count ? path.frames[path.selected].halves * 0.5f : 3.0f);
    else if (row == 6) snprintf(out, size, "%s", path.linear ? "Linear" : "Smooth");
    else if (row == 7) snprintf(out, size, "%s", path.loop ? "On" : "Off");
    else if (size) out[0] = 0;
}

bool cameraPathAction(int row, int direction) {
    syncCameraPath();
    auto &path = sCameraPath;
    if (row == 9) { path.stop(); return false; }
    if (row == 6) { path.linear = !path.linear; return false; }
    if (row == 7) { path.loop = !path.loop; return false; }
    if (row == 2 && path.count) { path.selected = (path.selected + path.count + direction) % path.count; return false; }
    if (row == 5 && path.count) {
        int halves = path.frames[path.selected].halves + direction;
        path.frames[path.selected].halves = halves < 1 ? 1 : halves > 120 ? 120 : halves;
        return false;
    }
    if (row == 8) { path.erase(); message("Keyframe deleted"); return false; }
    if ((row == 1 && path.count < 2) || (row > 1 && !path.count)) {
        message("Add keyframes first"); return false;
    }
    if (row == 1 && path.playing) { path.stop(); message("Stopped"); return false; }
    if (!sFreeCamera && !requestFreeCameraToggle()) return false;
    if (!controlStage() || sCamera != gpCamera || sCameraGeneration != sStageGeneration) return false;
    CameraPath::Pose pose = {sCameraView.position.x, sCameraView.position.y, sCameraView.position.z, sYaw, sPitch, sCameraView.fovy};
    if (row == 0) {
        if (!path.add(pose)) { message("16 keyframes maximum"); return false; }
        message("Keyframe added"); return true;
    }
    if (row == 4) { path.stop(); path.frames[path.selected].pose = pose; message("Keyframe replaced"); return false; }
    if (row == 1) path.start(pose);
    else if (row == 3) { path.stop(); pose = path.frames[path.selected].pose; }
    else return false;
    resetCameraMotion(); sPathClock = false;
    applyCameraPathPose(pose);
    message(row == 1 ? "Playing" : "At keyframe");
    return true;
}

#pragma clang section text=".foxtrot.text" rodata=".foxtrot.rodata" bss=".foxtrot.bss"
bool requestFreeCameraToggle() {
    if (gBinds.wasPressed(BIND_FREE_CAMERA))
        sStripButtons |= gBinds.get(BIND_FREE_CAMERA);
    if (sFreeCamera) {
        resetCameraMotion();
        sCameraWaitButtons = false;
        ModelEditorPreview::restoreAll();
        sFreeCamera = false;
        message("Free camera off");
        CrashReport::note(SUSAMUNE_CRASH_EVENT_PRACTICE, 2, 0);
        return true;
    }
    if (!sCameraHookReady || !controlStage() || observerTransition() ||
        !mem1(gpCamera, sizeof(CPolarSubCamera))) {
        message("Free camera needs a loaded gameplay scene");
        return false;
    }
    if (!sPaused && normalStage() && !Ghost::observerActive()) {
        if (!available() || !sCollisionHooksReady) {
            message("Free camera couldn't pause gameplay");
            return false;
        }
        if (sReplay) stopTape(nullptr);
        sPausePending = false;
        sPaused = true;
        sStepQueued = false;
        sMenuAction = 0;
    }
    recenterCamera();
    sFreeCamera = true;
    sCameraWaitButtons = true;
    invalidate();
    message("Free camera: sticks move/look, L/R height, X boost");
    CrashReport::note(SUSAMUNE_CRASH_EVENT_PRACTICE, 2, 1);
    return true;
}

bool requestRecordFrom(u32 slot, u32 generation) {
    if (!tapeStorageReady() || !available() || !normalStage() ||
        !seedMatches(slot, generation) || Ghost::observerStatsSuppressed()) {
        message("TAS needs a ready gameplay scene");
        return false;
    }
    SavestateData seedData;
    if (!gSavestateMgr->practiceData(slot, &seedData) || !(seedData.flags & SAVED_RNG)) {
        message("This beginning does not contain RNG state");
        return false;
    }
    sPaused = true;
    queueTapeLoad(1, slot, generation);
    return true;
}

bool requestRecord() {
    const u32 slot = gSavestateMgr ? gSavestateMgr->activeSlot() : SavestateManager::kSlotCount;
    if (!gSettings.getBool(SETTING_SAVE_RNG_STATE)) {
        message("Turn on Save RNG state, then save a new state");
        return false;
    }
    const bool wasPaused = sPaused;
    const bool accepted = requestRecordFrom(slot, gSavestateMgr ? gSavestateMgr->slotInfo(slot).generation : 0);
    sPaused = wasPaused;
    return accepted;
}

static bool requestReview(bool beginning) {
    if (!tapeStorageReady()) {
        message("Input sessions need a matching launcher");
        return false;
    }
    if (!available() || !normalStage() || (!beginning && sCount == 0) ||
        !(sOriginKey[0] | sOriginKey[1]) || Ghost::observerStatsSuppressed()) {
        message("Record a take with this savestate first");
        return false;
    }
    if (!findTakeStart()) {
        message("Import this TAS's start state into a memory slot to replay");
        return false;
    }
    if (sRecord) stopTape(nullptr);
    if (settingsHash() != sSettingsHash) {
        message("Settings changed since recording - record again");
        return false;
    }
    if (!tapeHashMatches(sCount, sTapeHash)) {
        message("Input recording is damaged - record again");
        return false;
    }
    if (currentSceneKey() != sStartScene ||
        !validTransitions(sTransitions, sTransitionCount, sCount, sStartScene,
            sTransitionCount ? sTransitions[sTransitionCount - 1].toScene : sStartScene)) {
        message("Return to this TAS's beginning area before replaying");
        return false;
    }
    if (beginning) sPaused = true;
    queueTapeLoad(beginning ? 3 : 2, sTapeSlot, sTapeSeed);
    return true;
}

bool requestPlayback() { return requestReview(false); }
bool requestBeginning() { return requestReview(true); }
void pauseForCheckpoint() {
    if (sReplay) stopTape(nullptr);
    if (!sRecord && sTakeAttached && sTapeStage == sStageGeneration && atRecordedScene()) sEditArmed = true;
    sPaused = true;
    sPausePending = sStepQueued = false;
    sMenuAction = 0;
    invalidate();
}
void pauseEditing() {
    stopTape(nullptr);
    pauseForCheckpoint();
}
bool attachedTo(const u32 (&key)[2]) {
    return sTakeAttached && sTapeStage == sStageGeneration &&
        sOriginKey[0] == key[0] && sOriginKey[1] == key[1];
}
bool atRecordedScene() {
    const u32 count = transitionsThrough(sTakePosition);
    return currentSceneKey() == (count ? sTransitions[count - 1].toScene : sStartScene);
}
bool checkpointReady() {
    return normalStage() && sTakeAttached && sTapeStage == sStageGeneration &&
        atRecordedScene() &&
        settingsHash() == sSettingsHash && (sPaused || sRecord || sReplay || sEditArmed) &&
        !Ghost::observerStatsSuppressed();
}
bool projectAvailable() {
    return available() && tapeStorageReady() && normalStage() && !Ghost::observerStatsSuppressed();
}
u32 editRevision() { return sEditRevision; }
__attribute__((section(".foxtrot.text.takePosition")))
u32 takePosition() { return sTakePosition; }

bool requestContinue() {
    if (!available() || !normalStage() || !sTakeAttached || !tapeStorageReady() ||
        Ghost::observerStatsSuppressed() || sTakePosition >= (sPackedTapeBytes ? kMaxFrames : kRawFrames) ||
        sTakePosition > sCount) {
        message("Load a TAS checkpoint before continuing");
        return false;
    }
    if (!atRecordedScene()) {
        message("Area timing differs - return to a checkpoint to edit");
        return false;
    }
    if (settingsHash() != sSettingsHash) {
        message("Restore this TAS's gameplay settings to continue");
        return false;
    }
    if (sRecord || sReplay) stopTape(nullptr);
    if (!tapeHashMatches(sCount, sTapeHash)) {
        message("Input recording is damaged - load a checkpoint");
        return false;
    }
    if (sCount != sTakePosition) ++sEditRevision;
    truncateTape(sTakePosition);
    sCount = sTakePosition;
    sTransitionCount = transitionsThrough(sTakePosition);
    sTransitionCursor = sTransitionCount;
    if (!tapeHash(sCount, tapePrefixBytes(sCount), sTapeHash)) return false;
    sRecord = true;
    sEditArmed = false;
    sDesyncFrame = -1;
    sPaused = true;
    sPausePending = sStepQueued = false;
    if (gMenu && gMenu->shown()) sStripButtons |= JUTGamePad::A;
    invalidate();
    message("TAS editing resumed - Step or Resume when ready");
    return true;
}

void stripShortcutButtons(u16 buttons) {
    sStripButtons |= buttons;
    if (sLoadKind) sStartRelease = buttons & sPhysical.buttons;
}

void requestStop() {
    if (sReplay) {
        sPaused = true;
        sPausePending = sStepQueued = false;
    }
    if (gBinds.wasPressed(BIND_PRACTICE_STOP))
        sStripButtons |= gBinds.get(BIND_PRACTICE_STOP);
    stopTape("Input session stopped");
    gBinds.suppressUntilRelease();
}

void releaseForDeparture() {
    resetCameraMotion();
    sModalPadValid = false;
    sPendingReleases = 0;
    cancelLoadHold();
    sPausePending = false;
    sCameraWaitButtons = false;
    const bool restoreInput = sFrameInjected || sPaused || sFreeCamera || sFreeze;
    ModelEditorPreview::restoreAll();
    if (sRecord || sReplay || sLoadKind)
        stopTape("Input session ended: warp requested");
    sTakeAttached = false;
    if (restoreInput && sHaveRead && sReadPad == gpApplication.mGamePads[0]) {
        inject(sPhysical, sReadPad);
        sReadPad->updateMeaning();
    }
    sPaused = false;
    sFreeCamera = false;
    sStepQueued = false;
    sStepping = false;
    sFreeze = false;
    sConsumedFrame = false;
    sHaveRead = false;
    sFrameInjected = false;
    sMenuAction = 0;
    sStripButtons = 0;
}

__attribute__((section(".text.moonshine_anchor.paused")))
bool paused() { return sPaused || sLoadHoldActive; }
bool manualPaused() { return sPaused; }
bool nativePaused() { return stageReady() && gpMarDirector->mCurState == TMarDirector::STATE_PAUSE_MENU; }
bool resumingNativePause() { return sMenuAction == 4 && nativePaused(); }
bool pausePending() { return sPausePending; }
bool freeCamera() { return sFreeCamera; }
bool hideHud() {
    return sFreeCamera && controlStage() &&
           gSettings.getBool(SETTING_FREE_CAMERA_HIDE_HUD);
}
bool recording() { return sRecord; }
bool replaying() { return sReplay; }
__attribute__((section(".foxtrot.text.desyncFrame")))
s32 desyncFrame() { return sDesyncFrame; }
bool starting() { return sLoadKind != 0; }
__attribute__((section(".text.moonshine_anchor.assisted")))
bool assisted() { return sAssisted; }
// Keep diagnostic query bodies discardable when all runtime callers inline.
__attribute__((section(".foxtrot.text.practiceAvailable")))
bool available() { return sPadHookReady && sTalkHookReady; }
__attribute__((section(".foxtrot.text.stepCount")))
u32 stepCount() { return sSteps; }
u32 recordedFrames() { return sCount; }
__attribute__((section(".foxtrot.text.replayFrame")))
u32 replayFrame() { return sCursor; }
u32 capacityFrames() { return sPackedTapeBytes ? kMaxFrames : kRawFrames; }
const char *status() { return sStatus; }

bool consumedInput(SusamunePracticeInput *out) {
    if (!out || !sConsumedFrame) return false;
    *out = sConsumed;
    return true;
}

void draw(Menu *menu) {
    if (!menu || menu->shown() || menu->hasToast() ||
        (!sPausePending && !sFreeCamera && !sRecord && !sReplay && !sLoadKind)) return;
    const bool banner = gSettings.get(SETTING_TAS_BANNER) != 0;
    const s32 desync = sReplay ? desyncFrame() : -1;
    char text[96];
    if (!banner && !sPausePending && !sFreeCamera) {
        if (desync < 0) return;
        snprintf(text, sizeof(text), "DESYNC f%ld", desync);
        menu->fillBox(42, 410, 160, 20, JUtility::TColor(8, 17, 31, 225));
        menu->drawText(text, 50, 413, 13, 13, JUtility::TColor(255, 195, 85, 255));
        return;
    }
    if (sPausePending) snprintf(text, sizeof(text), "FRAME ADVANCE ARMED - waiting for Mario control");
    else if (banner && sRecord) snprintf(text, sizeof(text), "INPUT REC  %lu / %lu", sCount, capacityFrames());
    else if (banner && sReplay) {
        if (desync >= 0) snprintf(text, sizeof(text), "INPUT PLAY  %lu / %lu  DESYNC f%ld", sCursor, sCount, desync);
        else snprintf(text, sizeof(text), "INPUT PLAY  %lu / %lu", sCursor, sCount);
    }
    else if (sFreeCamera) snprintf(text, sizeof(text), "CAMERA ON  %s  %.2fx  X boost",
                                  paused() || !normalStage() ? "PAUSED" : "LIVE", cameraSpeedScale());
    else snprintf(text, sizeof(text), sStartRelease ?
        "INPUT SESSION - release the command buttons" : "INPUT SESSION - waiting to load state");
    menu->fillBox(42, 388, 556, 40, JUtility::TColor(8, 17, 31, 225));
    menu->drawText(text, 50, 394, 16, 16, JUtility::TColor(130, 225, 255, 255));
    menu->drawText(sFreeCamera ? "Turn camera Off to step with A or other Mario inputs" :
                   sRecord ? "Save TAS keeps your project. Checkpoints let you retry." :
                   sReplay ? "B or Start stops playback." :
                   "Other gameplay buttons can stay held. Stop cancels this request.", 50, 413, 12, 12,
                   JUtility::TColor(235, 235, 235, 255));
}

} // namespace PracticeSession

// Keep the timer-facing owner and its existing globals in their original order.
#pragma clang section text="" rodata="" data="" bss=""

#include "SMS/MarioUtil/MathUtil.hxx"

namespace {
u16 sPhysicalPressed, sSpeedPresses, sSpeedPriorButtons;
u8 sRaisedTriggerL, sRaisedTriggerR, sSpeedPriorTriggerL, sSpeedPriorTriggerR;
u8 sSpeedTriggerL, sSpeedTriggerR, sSpeedPhase, sSpeedChoice;

struct SpeedStickHistory {
    TMario *owner;
    s16 *retail;
    s16 samples[60];
    u16 facing;
    u8 count, limit;
} sSpeedStick;

static_assert(__builtin_offsetof(TMario, _530) == 0x530 &&
              __builtin_offsetof(TMario, _534) == 0x534 &&
              __builtin_offsetof(TMario, _536) == 0x536 &&
              __builtin_offsetof(TMario, _A0) == 0xa0 &&
              __builtin_offsetof(TMario, _368) == 0x368 &&
              __builtin_offsetof(TMarioGamePad, _A8) == 0xa8 &&
              __builtin_offsetof(TMarioGamePad, _AC) == 0xac,
              "retail stick history and compensated controller layout");

void updateSpeedStickHistory(bool held) {
    TMario *mario = gpMarioOriginal;
    // A TAS stores simulation samples only. Do not introduce unrecorded history.
    if (sRecord || sReplay || Ghost::observerActive() ||
        !mem1(mario, sizeof(TMario)) || mario->mController != sReadPad ||
        !mem1(gpCamera, sizeof(CPolarSubCamera)) || static_cast<s16>(mario->_A0) > 0) {
        sSpeedStick.owner = nullptr;
        return;
    }
    s16 *retail = reinterpret_cast<s16 *>(mario->_530);
    const s16 limit = mario->mControllerParams.mStickRotateTime.get();
    if (!mem1(retail, sizeof(sSpeedStick.samples)) || limit < 2 || limit >= 60 ||
        mario->_534 >= limit) {
        sSpeedStick.owner = nullptr;
        return;
    }
    if (sSpeedStick.owner != mario || sSpeedStick.retail != retail ||
        sSpeedStick.limit != limit) {
        sSpeedStick.owner = nullptr;
        if (!held) return;
        sSpeedStick.owner = mario;
        sSpeedStick.retail = retail;
        sSpeedStick.limit = limit;
        sSpeedStick.count = mario->_534;
        sSpeedStick.facing = mario->_536;
        for (u32 i = 0; i < sSpeedStick.count; ++i) sSpeedStick.samples[i] = retail[i];
    }
    if (!held) {
        for (u32 i = 0; i < sSpeedStick.count; ++i) retail[i] = sSpeedStick.samples[i];
        mario->_534 = sSpeedStick.count;
        mario->_536 = sSpeedStick.facing;
        sSpeedStick.owner = nullptr;
        return;
    }

    // updateMeaning already applied retail camera modes and neutral-key scaling.
    const f32 stickX = sReadPad->_A8, stickY = sReadPad->_AC;
    if (!(stickX >= -1.0f && stickX <= 1.0f && stickY >= -1.0f && stickY <= 1.0f)) {
        sSpeedStick.owner = nullptr;
        return;
    }
    s16 x = static_cast<s16>(128.0f * stickX);
    s16 y = static_cast<s16>(128.0f * stickY);
    if (mario->_368 > 0.0f) {
        const s16 sinkTime = mario->mGraffitoParams.mSinkTime.get();
        if (sinkTime <= 0) { sSpeedStick.owner = nullptr; return; }
        const f32 minimum = mario->mGraffitoParams.mSinkMoveMin.get();
        const f32 scale = (mario->mGraffitoParams.mSinkMoveMax.get() - minimum) *
                         (1.0f - mario->_368 / sinkTime) + minimum;
        if (!(scale >= 0.0f && scale <= 1.0f)) { sSpeedStick.owner = nullptr; return; }
        x = static_cast<s16>(x * scale);
        y = static_cast<s16>(y * scale);
    }
    x = x < -7 ? x + 6 : x > 7 ? x - 6 : 0;
    y = y < -7 ? y + 6 : y > 7 ? y - 6 : 0;
    if (!x && !y) { sSpeedStick.count = 0; return; }
    if (!sSpeedStick.count) sSpeedStick.facing = mario->mAngle.y;
    sSpeedStick.samples[sSpeedStick.count++] = matan(-static_cast<f32>(y), x) + gpCamera->mAngleYaw;
    if (sSpeedStick.count >= limit) {
        --sSpeedStick.count;
        for (u32 i = 0; i < sSpeedStick.count; ++i)
            sSpeedStick.samples[i] = sSpeedStick.samples[i + 1];
    }
}
}

namespace PracticeSession {

void resetGameplaySpeed() {
    sSpeedPhase = sSpeedChoice = 0;
    sSpeedPresses = 0;
    sSpeedTriggerL = sSpeedTriggerR = 0;
    sSpeedStick.owner = nullptr;
}

void prepareGameplaySpeed() {
    sPhysicalPressed = sPhysical.buttons & ~sSpeedPriorButtons;
    sRaisedTriggerL = sPhysical.triggerL > sSpeedPriorTriggerL ? sPhysical.triggerL : 0;
    sRaisedTriggerR = sPhysical.triggerR > sSpeedPriorTriggerR ? sPhysical.triggerR : 0;
    sSpeedPriorButtons = sPhysical.buttons;
    sSpeedPriorTriggerL = sPhysical.triggerL;
    sSpeedPriorTriggerR = sPhysical.triggerR;
    if (!sHaveRead || sPhysical.error) {
        resetGameplaySpeed();
        sPhysicalPressed = 0;
        sRaisedTriggerL = sRaisedTriggerR = 0;
    }
}

void applyGameplaySpeed() {
    const u8 percent = gSettings.get(SETTING_GAMEPLAY_SPEED);
    if (!percent || percent >= 100 || sModal || sFreeze || sStepping ||
        sFreeCamera || !PracticeSession::available() || !sCollisionHooksReady ||
        !sStateHookReady || !actionableStage() ||
        actionsFastForwardActive() || !sHaveRead ||
        sReadPad != gpApplication.mGamePads[0] || sConsumed.error) {
        resetGameplaySpeed();
        return;
    }
    if (!sAssisted) invalidate();
    if (sSpeedChoice != percent) {
        resetGameplaySpeed();
        sSpeedChoice = percent;
        sSpeedPhase = 100 - percent;
    }
    const u32 phase = sSpeedPhase + percent;
    sSpeedPhase = phase >= 100 ? phase - 100 : phase;
    updateSpeedStickHistory(phase < 100);
    if (phase < 100) {
        sFreeze = true;
        if (!sReplay) {
            sSpeedPresses |= sPhysicalPressed & sConsumed.buttons;
            if (sRaisedTriggerL > sSpeedTriggerL) sSpeedTriggerL = sRaisedTriggerL;
            if (sRaisedTriggerR > sSpeedTriggerR) sSpeedTriggerR = sRaisedTriggerR;
        }
        // beforeDirect already handled other holds; this hold was just created.
        retainPausedReleases(sReadPad);
    } else if (!sReplay && (sSpeedPresses || sSpeedTriggerL || sSpeedTriggerR)) {
        sConsumed.buttons |= sSpeedPresses;
        if (sSpeedTriggerL > sConsumed.triggerL) sConsumed.triggerL = sSpeedTriggerL;
        if (sSpeedTriggerR > sConsumed.triggerR) sConsumed.triggerR = sSpeedTriggerR;
        inject(sConsumed, sReadPad);
        sReadPad->updateMeaning();
        sSpeedPresses = 0;
        sSpeedTriggerL = sSpeedTriggerR = 0;
    }
}

} // namespace PracticeSession

// TAS seek extension: keep every original mixed-section function above intact.
namespace {
struct SeekState {
    PracticeSession::SeekOutcome phase;
    u32 slot, generation, key[2], target, position, frameHash, transitionHash, wait;
    u16 release;
} sSeek;

TMarDirector *sFrozenDirector;
s32 sFrozenTickBudget;
bool sReplayHold;
static_assert(__builtin_offsetof(TMarDirector, mTickBudget) == 0x54,
              "retail simulation phase offset");

const char kSeekLoading[] = "Seeking: restoring a matching checkpoint...";
const char kSeekPlaying[] = "Seeking through recorded inputs - B cancels";
const char kSeekArrived[] = "Frame reached. Choose Continue to edit from here.";
const char kSeekCanceled[] = "Seek canceled. Recorded inputs were kept.";
const char kSeekInvalid[] = "No matching checkpoint in this area before that frame.";
const char kSeekChanged[] = "Seek stopped: checkpoint, inputs or settings changed.";
const char kSeekLoadFailed[] = "Seek could not restore its checkpoint. Take kept.";
const char kSeekDiverged[] = "Seek stopped at a desync. Return to a matching checkpoint.";
const char kSeekUnavailable[] = "This frame cannot be paused safely. Choose a gameplay frame.";
const char kSeekTimedOut[] = "Seek stopped waiting for gameplay. Recorded inputs were kept.";

bool seekTapeValid() {
    return tapeStorageReady() && sCount <= kMaxFrames &&
        (sOriginKey[0] | sOriginKey[1]) && settingsHash() == sSettingsHash &&
        (sRecord || tapeHashMatches(sCount, sTapeHash)) &&
        validTransitions(sTransitions, sTransitionCount, sCount, sStartScene,
            sTransitionCount ? sTransitions[sTransitionCount - 1].toScene : sStartScene);
}

bool sPreparedSeekLoad;
void finishSeek(PracticeSession::SeekOutcome outcome, const char *text, bool attached) {
    if (sPreparedSeekLoad) SavestateManager::cancelPreparedLoad();
    sPreparedSeekLoad = false;
    stopTape(nullptr);
    sSeek.phase = outcome;
    sSeek.position = sTakePosition;
    sTakeAttached = attached && normalStage() && sDesyncFrame < 0 &&
        PracticeSession::atRecordedScene();
    sEditArmed = false;
    sPaused = normalStage();
    sPausePending = !sPaused;
    sStepQueued = sStepping = false;
    sFreeze = sPaused;
    sMenuAction = 0;
    gBinds.suppressUntilRelease();
    message(text);
}
}

namespace PracticeSession {
void beginFrozenDirector(bool frozen) {
    // Match recorded practice side effects without changing the live pause mode.
    sReplayHold = frozen && !sFreeze && (GhostWorldRuntime::controls() & 4u);
    if (sReplayHold) sFreeze = true;
    sFrozenDirector = frozen && normalStage() ? gpMarDirector : nullptr;
    if (sFrozenDirector) sFrozenTickBudget = sFrozenDirector->mTickBudget;
}

void drawReplayHold() {
    const bool wasFrozen = sFreeze;
    const bool wasBorrowed = sBorrowedPause;
    sFreeze = sBorrowedPause = true;
    gpMarDirector->TMarDirector::direct();
    sBorrowedPause = wasBorrowed;
    sFreeze = wasFrozen;
}

void endFrozenDirector() {
    // PAL's fractional tick budget otherwise advances while movement is held.
    if (sFrozenDirector && sFrozenDirector == gpMarDirector && normalStage())
        sFrozenDirector->mTickBudget = sFrozenTickBudget;
    sFrozenDirector = nullptr;
    if (sReplayHold) sFreeze = false;
    sReplayHold = false;
}

bool attemptLabelVisible() {
    if (!stageReady()) return false;
    const u32 state = gpMarDirector->mCurState;
    return state >= TMarDirector::STATE_GAME_STARTING &&
        state != TMarDirector::STATE_STAGE_EXIT && state != TMarDirector::STATE_STAGE_EXIT_2;
}

bool seekBusy() { return sSeek.phase == SEEK_LOADING || sSeek.phase == SEEK_PLAYING; }
SeekOutcome seekOutcome() { return sSeek.phase; }
u32 seekTarget() { return sSeek.target; }
u32 seekPosition() { return seekBusy() && sSeek.phase == SEEK_PLAYING ? sTakePosition : sSeek.position; }

bool seekAnchorValid(u32 slot, u32 generation, u32 target) {
    SavestateData saved;
    if (!gSavestateMgr || slot >= SavestateManager::kSlotCount || !generation ||
        target > sCount || !seekTapeValid() ||
        gSavestateMgr->slotInfo(slot).generation != generation ||
        !gSavestateMgr->practiceData(slot, &saved) || !validSavedTake(saved) ||
        (saved.flags & (SAVED_PAD | SAVED_RNG)) != (SAVED_PAD | SAVED_RNG) ||
        saved.frames > target ||
        gSavestateMgr->slotSceneKey(slot) != currentSceneKey()) return false;
    const u32 prefix = transitionsThrough(saved.frames);
    if (currentSceneKey() != (prefix ? sTransitions[prefix - 1].toScene : sStartScene)) return false;
    if (!(saved.flags & SAVED_TAKE))
        return !saved.frames && saved.stateKey[0] == sOriginKey[0] &&
            saved.stateKey[1] == sOriginKey[1] && saved.savedFingerprint == sTapeStart;
    const bool atArrival = prefix && sTransitions[prefix - 1].frame == saved.frames;
    const u32 expected = atArrival ? sTransitions[prefix - 1].startFingerprint :
        saved.frames ? tapeFrame(saved.frames - 1).fingerprint : sTapeStart;
    const u32 mask = atArrival || !saved.frames ? 0xffffffffu : kFrameFingerprintMask;
    // Equal frame numbers do not establish that a checkpoint belongs to this branch.
    return (saved.savedFingerprint & mask) == (expected & mask) &&
        saved.originKey[0] == sOriginKey[0] && saved.originKey[1] == sOriginKey[1] &&
        saved.settingsHash == sSettingsHash && saved.startFingerprint == sTapeStart &&
        tapeHashMatches(saved.frames, saved.frameHash) &&
        saved.transitionCount == prefix && saved.transitionHash ==
            hashBytes(2166136261u, sTransitions, prefix * sizeof(SusamuneTasTransition));
}

bool requestSeek(u32 slot, u32 generation, u32 target) {
    if (seekBusy() || starting() || !projectAvailable() || SavestateManager::diskBusy() ||
        !gSavestateMgr || gSavestateMgr->loadPending() ||
        !seekAnchorValid(slot, generation, target)) {
        message(kSeekInvalid); return false;
    }
    SavestateData saved;
    if (!gSavestateMgr->practiceData(slot, &saved)) return false;
    stopTape(nullptr);
    cancelLoadHold();
    ModelEditorPreview::restoreAll();
    sFreeCamera = false;
    sPaused = sFreeze = true;
    sPausePending = sStepQueued = sStepping = false;
    sMenuAction = 0;
    sSeek = {SEEK_LOADING, slot, generation, {saved.stateKey[0], saved.stateKey[1]},
        target, sTakePosition, sTapeHash,
        hashBytes(2166136261u, sTransitions, sTransitionCount * sizeof(SusamuneTasTransition)),
        0, static_cast<u16>(sPhysical.buttons & (JUTGamePad::A | JUTGamePad::B | JUTGamePad::START))};
    message(kSeekLoading);
    return true;
}

void cancelSeek() {
    if (seekBusy()) finishSeek(SEEK_CANCELED, kSeekCanceled, sTakeAttached);
}

void seekBeforeDirect() {
    if (!seekBusy()) return;
    if (sPhysical.error || Ghost::observerStatsSuppressed() || settingsHash() != sSettingsHash) {
        finishSeek(SEEK_FAILED, kSeekChanged, false); return;
    }
    if (sSeek.phase == SEEK_LOADING) {
        sPaused = sFreeze = normalStage();
        sStepQueued = sStepping = false;
        return;
    }
    if (sDesyncFrame >= 0) {
        finishSeek(SEEK_FAILED, kSeekDiverged, false); return;
    }
    if (sModal || WarpWheel::shown() || WarpWheel::promptPending() ||
        StageLoader::resultOwnsInput() || (!sReplay && sCursor < sSeek.target)) {
        finishSeek(SEEK_CANCELED, kSeekCanceled, sTakeAttached); return;
    }
    // Arrival can happen in PADRead while a recorded loading-zone boundary completes.
    if (sCursor >= sSeek.target && !sTransitionMode) seekAfterDirect();
}

void seekAfterDirect() {
    if (sSeek.phase != SEEK_PLAYING) return;
    if (sDesyncFrame >= 0) {
        finishSeek(SEEK_FAILED, kSeekDiverged, false); return;
    }
    if (sCursor == sSeek.target && !sTransitionMode) {
        if (normalStage() && sTakeAttached && atRecordedScene())
            finishSeek(SEEK_ARRIVED, kSeekArrived, true);
        else finishSeek(SEEK_FAILED, kSeekUnavailable, false);
        return;
    }
    if (!sReplay || sCursor > sSeek.target) {
        finishSeek(SEEK_FAILED, kSeekChanged, false); return;
    }
    if (sSeek.position == sTakePosition) {
        if (++sSeek.wait >= 3600) finishSeek(SEEK_FAILED, kSeekTimedOut, false);
    } else {
        sSeek.position = sTakePosition;
        sSeek.wait = 0;
    }
}

void seekAfterDraw() {
    if (sSeek.phase != SEEK_LOADING) return;
    sSeek.release &= sPhysical.buttons;
    if (sSeek.release || (gMenu && gMenu->shown()) || SavestateManager::diskBusy() ||
        (gpCardManager && gpCardManager->getLastStatus() == CARD_ERROR_BUSY)) {
        if (++sSeek.wait >= 600) finishSeek(SEEK_FAILED, kSeekTimedOut, sTakeAttached);
        return;
    }
    SavestateData saved;
    if (!normalStage() || !seekAnchorValid(sSeek.slot, sSeek.generation, sSeek.target) ||
        !gSavestateMgr->practiceData(sSeek.slot, &saved) ||
        saved.stateKey[0] != sSeek.key[0] || saved.stateKey[1] != sSeek.key[1] ||
        sTapeHash != sSeek.frameHash || hashBytes(2166136261u, sTransitions,
            sTransitionCount * sizeof(SusamuneTasTransition)) != sSeek.transitionHash) {
        finishSeek(SEEK_FAILED, kSeekChanged, false); return;
    }
    const int prepared = gSavestateMgr->prepareSlotLoad(sSeek.slot, sSeek.generation);
    if (prepared == 0) {
        sPreparedSeekLoad = true;
        if (++sSeek.wait >= 600) finishSeek(SEEK_FAILED, kSeekTimedOut, sTakeAttached);
        return;
    }
    if (prepared < 0) { finishSeek(SEEK_FAILED, kSeekLoadFailed, false); return; }
    sPreparedSeekLoad = false;
    // The ordinary owned restore skips tape/transition writes but restores pad history.
    sOwnRestoreValid = false;
    sOwnLoad = true;
    const bool loaded = gSavestateMgr->loadSlot(sSeek.slot, sSeek.generation);
    sOwnLoad = false;
    if (!loaded || !sOwnRestoreValid) {
        finishSeek(SEEK_FAILED, kSeekLoadFailed, false); return;
    }
    sHaveRead = sFrameInjected = sConsumedFrame = false;
    sCursor = sTakePosition = saved.frames;
    sTransitionCursor = transitionsThrough(saved.frames);
    sTransitionMode = 0;
    sTransitionSetup = false;
    sTapeStage = sStageGeneration;
    sTakeAttached = true;
    sEditArmed = sRecord = sPaused = sFreeze = false;
    sPausePending = sStepQueued = sStepping = false;
    sStripButtons = sStartRelease = 0;
    sPriorButtons = sPhysical.buttons;
    sDesyncFrame = -1;
    sSeek.phase = SEEK_PLAYING;
    sSeek.position = saved.frames;
    sSeek.wait = 0;
    sReplay = true;
    invalidate();
    gBinds.suppressUntilRelease();
    if (fingerprint() != saved.savedFingerprint) {
        warnDesync(saved.frames);
        finishSeek(SEEK_FAILED, kSeekDiverged, false); return;
    }
    message(kSeekPlaying);
    if (sCursor == sSeek.target) seekAfterDirect();
}
} // namespace PracticeSession

namespace PracticeSession {
__attribute__((section(".text.practice_recorded_input")))
bool recordedInput(u32 index, SusamunePracticeInput *out) {
    if (!out || sCount > kMaxFrames || index >= sCount || !tapeStorageReady()) return false;
    *out = frameInput(tapeFrame(index));
    return true;
}
}

namespace ModelEditorPreview {
__attribute__((section(".text.model_preview_restore_practice")))
void restorePracticeCamera() { ::restoreCamera(); }
}

namespace PracticeSession {
// This wrapper leaves the timer-facing legacy section and its entrypoints fixed.
void afterDrawWithGhosts() {
    static bool prepared;
    if (!sLoadKind) {
        if (prepared) SavestateManager::cancelPreparedLoad();
        prepared = false;
        afterDraw();
        return;
    }
    if ((sStartRelease & sPhysical.buttons) || (gMenu && gMenu->shown()) ||
        WarpWheel::shown() || WarpWheel::promptPending() || StageLoader::resultOwnsInput() ||
        SavestateManager::diskBusy() ||
        (gpCardManager && gpCardManager->getLastStatus() == CARD_ERROR_BUSY)) {
        afterDraw();
        return;
    }
    if (sPhysical.error || !normalStage() || !seedMatches(sLoadSlot, sLoadGeneration) ||
        (sLoadKind != 1 && settingsHash() != sSettingsHash)) {
        if (prepared) SavestateManager::cancelPreparedLoad();
        prepared = false;
        afterDraw();
        return;
    }
    const int ready = gSavestateMgr->prepareSlotLoad(sLoadSlot, sLoadGeneration);
    if (ready == 0) {
        prepared = true;
        ModelEditorPreview::restoreAll();
        if (++sLoadWait < 600) return;
    }
    if (ready <= 0) {
        ModelEditorPreview::restoreAll();
        if (prepared) SavestateManager::cancelPreparedLoad();
        prepared = false;
        stopTape("Ghost checkpoint could not be prepared");
        return;
    }
    prepared = false;
    afterDraw();
}
}

#pragma clang section text="" rodata="" data="" bss=""
namespace PracticeSession {
bool replayModeHistory(unsigned short &flags,short &stickTimer,int &disabledFrames) {
    if(!sHaveRead||!sReadPad||sReadPad!=gpApplication.mGamePads[0]||sReadScene||
       !RetailInput::stageDirector())return false;
    memcpy(&flags,sBeforeRead.meaning+0x3e,2);
    memcpy(&stickTimer,sBeforeRead.meaning+0x40,2);
    memcpy(&disabledFrames,sBeforeRead.meaning+0x44,4);
    return true;
}
}
