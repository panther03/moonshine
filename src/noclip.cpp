#include "susamune/noclip.hxx"
#include "susamune/binds.hxx"
#include "susamune/ghost.hxx"
#include "susamune/ghost_model.hxx"
#include "susamune/ghost_recording.hxx"
#include "susamune/iling.hxx"
#include "susamune/live_race.hxx"
#include "susamune/menu.hxx"
#include "susamune/practice_session.hxx"
#include "susamune/qft_timer.hxx"
#include "susamune/raw_prompt_input.hxx"
#include "susamune/records.hxx"
#include "susamune/retail_input.hxx"
#include "susamune/savestate.hxx"
#include "susamune/stage_loader.hxx"
#include "Dolphin/math.h"
#include "SMS/Camera/PolarSubCamera.hxx"
#include "SMS/Map/Map.hxx"
#include "SMS/Player/Mario.hxx"
#include "SMS/System/Application.hxx"
#include "SMS/System/MarDirector.hxx"

extern SavestateManager *gSavestateMgr;

namespace Noclip {
namespace {
TMarDirector *sDirector;
TMario *sMario;
CPolarSubCamera *sCamera;
TVec3f sOrigin;
f32 sViewOrigin[3];
RawPromptInput sInput;
bool sExiting;
constexpr u16 kExitButtons = JUTGamePad::A | JUTGamePad::B;

void message(const char *text) {
    if (gMenu) gMenu->toast(text);
}

bool positionValid(const TVec3f &p) {
    constexpr f32 limit = 100000.0f;
    return p.x > -limit && p.x < limit && p.y > -limit &&
           p.y < limit && p.z > -limit && p.z < limit;
}

void moveTo(const TVec3f &position) {
    if (auto *camera = gpCamera) {
        const Vec delta = {position.x - sMario->mTranslation.x,
                           position.y - sMario->mTranslation.y,
                           position.z - sMario->mTranslation.z};
        camera->addMoveCameraAndMario(delta);
        if (camera == sCamera) {
            // Draw-only camera passes reuse the view matrix while Noclip freezes updates.
            const TVec3f travel = position - sOrigin;
            for (unsigned i = 0; i < 3; ++i) {
                auto &row = camera->mTRSMatrix[i];
                row[3] = sViewOrigin[i] - (row[0] * travel.x + row[1] * travel.y + row[2] * travel.z);
            }
        }
    }
    sMario->mTranslation = position;
    GhostModel::refreshPlayerAfterTakeover();
}

__attribute__((noinline))
bool land() {
    TVec3f position = sMario->mTranslation;
    if (!positionValid(position) || !gpMap->isInArea(position.x, position.z)) return false;
    const TBGCheckData *floor = nullptr;
    const f32 floorY = gpMap->checkGroundIgnoreWaterSurface(
        position.x, position.y + 24.0f, position.z, &floor);
    if (!floor || floor->isIllegalData() || floor->mType == 0x600 || floor->mType == 0x800 ||
        !(floorY > -100000.0f && floorY <= position.y + 24.0f))
        return false;

    if (position.y < floorY) position.y = floorY;
    const TBGCheckData *roof = nullptr;
    const f32 roofY = gpMap->checkRoof(position.x, position.y, position.z, &roof);
    if ((roof && !roof->isIllegalData() && roofY < position.y + 100.0f) ||
        gpMap->isTouchedOneWall(position.x, position.y + 20.0f, position.z, 40.0f) ||
        gpMap->isTouchedOneWall(position.x, position.y + 80.0f, position.z, 40.0f))
        return false;

    moveTo(position);
    sMario->mLastPosition = sMario->mLastPos = position;
    const bool grounded = position.y <= floorY + 2.0f;
    if (grounded) sMario->mLastGroundedPos = position;
    sMario->mSpeed.set(0.0f, 0.0f, 0.0f);
    sMario->mPrevSpeed = sMario->mSpeed;
    sMario->mForwardSpeed = 0.0f;
    sMario->mFloorBelow = floorY;
    sMario->mFloorTriangle = floor;
    sMario->mWallTriangle = sMario->mRoofTriangle = gpMap->getIllegalCheckData();
    sMario->changePlayerStatus(grounded ? TMario::STATE_IDLE : TMario::STATE_FALL, 0, false);
    sMario->setAnimation(grounded ? TMario::ANIMATION_IDLE : TMario::ANIMATION_FALL, 1.0f);
    return true;
}

int stick(unsigned char sample) {
    const int axis = static_cast<signed char>(sample);
    return axis > 18 ? axis - 18 : axis < -18 ? axis + 18 : 0;
}
}

bool active() { return sDirector != nullptr; }

void reset() {
    sDirector = nullptr;
    sMario = nullptr;
    sCamera = nullptr;
    sExiting = false;
}

bool enter() {
    if (active()) return true;
    TMarDirector *director = RetailInput::stageDirector();
    TMario *mario = gpMarioOriginal;
    if (!director || director != gpMarDirector || !director->_260 ||
        director->mCurState != TMarDirector::STATE_NORMAL || director->mDemoState ||
        !gpMap || !mario || !mario->mController || mario->mController->mState.mDisable ||
        mario->mHolder || mario->mHeldObject || mario->onYoshi() ||
        (mario->mState & 0x1000u) || !positionValid(mario->mTranslation)) {
        message("Noclip needs normal gameplay");
        return false;
    }
    if (StageLoader::active() || Ghost::observerStatsSuppressed() ||
        SavestateManager::diskBusy() || (gSavestateMgr && gSavestateMgr->loadPending()) ||
#if TIMEWARP_LIVE_RACING
        LiveRace::status().active ||
#endif
        PracticeSession::ownsGameplayInput() || PracticeSession::pausePending() ||
        PracticeSession::recording() || GhostTrace::continuationPending()) {
        message("Noclip unavailable in this mode");
        return false;
    }
    GhostRecording::cancelActive();
    if (GhostRecording::capturing()) return false;
    Ghost::invalidateForAssist();
    ILing::invalidateForAssist();
    Records::invalidateAttempt();
    gQFTTimer.markPracticeAssisted();
    sOrigin = mario->mTranslation;
    sCamera = gpCamera;
    if (sCamera) {
        for (unsigned i = 0; i < 3; ++i) sViewOrigin[i] = sCamera->mTRSMatrix[i][3];
    }
    sMario = mario;
    sDirector = director;
    sInput.begin(kExitButtons);
    message("Stick move / L-R height / A resume / B back");
    return true;
}

bool beforeDirect(TMarDirector *director, bool modal) {
    if (!active()) return false;
    if (director != sDirector || !director->_260 || gpMarioOriginal != sMario ||
        director->mCurState != TMarDirector::STATE_NORMAL || !gpMap) {
        reset();
        return false;
    }
    const PADStatus &pad = JUTGamePad::mPadStatus[0];
    if (pad.mCurError) return true;
    if (sExiting) {
        if (!(pad.mButton & kExitButtons)) reset();
        return true;
    }
    if (modal) return true;
    const u16 pressed = sInput.update();
    if (pressed & JUTGamePad::B) {
        moveTo(sOrigin);
        sExiting = true;
        message("Noclip canceled");
        return true;
    }
    if (pressed & JUTGamePad::A) {
        sExiting = land();
        if (!sExiting) message("Move Mario into clear space first");
        return true;
    }
    const int x = stick(pad.mStickX);
    const int y = pad.mTriggerRight - pad.mTriggerLeft;
    const int z = stick(pad.mStickY);
    if (!(x || y || z)) return true;
    const f32 angle = (gpCamera ? gpCamera->mAngleYaw : sMario->mAngle.y) * 0.00009587379924f;
    const f32 c = cosf(angle), s = sinf(angle);
    const f32 speed = pad.mButton & JUTGamePad::X ? 2.0f : 0.6f;
    const TVec3f &p = sMario->mTranslation;
    const TVec3f next(p.x + (x * c - z * s) * speed,
                     p.y + y * 0.25f * speed,
                     p.z - (x * s + z * c) * speed);
    if (positionValid(next)) moveTo(next);
    return true;
}
}
