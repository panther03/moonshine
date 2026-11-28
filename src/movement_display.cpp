#include "susamune/movement_display.hxx"

#include "Dolphin/printf.h"
#include "JSystem/JUtility/JUTGamePad.hxx"
#include "SMS/Player/Mario.hxx"
#include "susamune/creation_extras.hxx"
#include "susamune/japanese_ui.hxx"
#include "susamune/menu.hxx"
#include "susamune/packed_text.hxx"
#include "susamune/settings.hxx"

namespace MovementDisplay {
namespace {

enum PopupKind {
    POPUP_NONE,
    POPUP_ROLLOUT,
    POPUP_DUST,
    POPUP_SWIM_JUMP,
};

const int kPopupFrames = 15;
const char kRolloutNames[] = "1f\0" "2f\0" "3f\0" "4f\0" "5f";

TMario *sMario;
u32 sStateBefore;
u8 sGroundFrames;
u8 sRolloutFrames;
u8 sPopupResult;
u8 sPopupFrames;
u8 sPopupKind;
u8 sPendingResult;
u8 sPendingKind;
bool sGroundTracking;
bool sRolloutTracking;
bool sGroundDry;
u8 sSwimDepthFrames;

bool rolloutEnabled() {
    return gSettings.getBool(SETTING_ROLLOUT_DISPLAY);
}

bool dustEnabled() {
    return gSettings.getBool(SETTING_DUST_DISPLAY);
}

void resetTracking(bool clearPopup) {
    sMario = gpMarioOriginal;
    sStateBefore = sMario ? sMario->mState : 0;
    sGroundFrames = 0;
    sRolloutFrames = 0;
    sGroundTracking = false;
    sRolloutTracking = false;
    sGroundDry = false;
    sSwimDepthFrames = 0;
    if (clearPopup) {
        sPopupResult = 0;
        sPopupFrames = 0;
        sPopupKind = POPUP_NONE;
        sPendingResult = 0;
        sPendingKind = POPUP_NONE;
    }
}

void showPopup(u8 kind, u8 result) {
    if (sPopupFrames && sPopupKind != kind) {
        sPendingKind = kind;
        sPendingResult = result;
        return;
    }
    sPopupKind = kind;
    sPopupResult = result;
    sPopupFrames = kPopupFrames;
}

void tickPopup() {
    if (!sPopupFrames || --sPopupFrames) return;
    sPopupKind = sPendingKind;
    sPopupResult = sPendingResult;
    sPendingKind = POPUP_NONE;
    sPendingResult = 0;
    if (sPopupKind != POPUP_NONE) sPopupFrames = kPopupFrames;
}

void finishRollout() {
    if (!sRolloutTracking) return;
    sRolloutTracking = false;
    if (rolloutEnabled() && sRolloutFrames)
        showPopup(POPUP_ROLLOUT, sRolloutFrames);
}

bool rawAHeld() {
    return (JUTGamePad::mPadStatus[0].mButton & JUTGamePad::A) != 0;
}

bool isWaterSlide(const TMario *mario) {
    // Retail marks a dive slide as the water variant after the first state
    // tick, even when Mario has already left the water and the floor is dry.
    if (mario->mState == TMario::STATE_DIVESLIDE &&
        (mario->mSubState == 1 || mario->mAttributes.mLeftRecentWater))
        return true;
    if (mario->mAttributes.mIsWater ||
        mario->mAttributes.mIsShallowWater) {
        return true;
    }
    const TBGCheckData *floor = mario->mFloorTriangle;
    // Retail includes both wet stage collision and FLUDD's model-water plane.
    return floor && floor->isWaterSlip();
}

}  // namespace

void onStageSetup() { resetTracking(true); }

void onSavestateLoaded() { resetTracking(true); }

void beforeDirect(bool active) {
    tickPopup();
    const bool swimEnabled = gSettings.overlayEnabled(SETTING_SWIM_DISPLAY);
    if (!rolloutEnabled() && !dustEnabled() && !swimEnabled) {
        resetTracking(true);
        return;
    }
    if (!active || !gpMarioOriginal) return;
    if (gpMarioOriginal != sMario) resetTracking(true);
    if (swimEnabled && (sMario->mState & TMario::STATE_WATERBORN) &&
        sMario->mTranslation.y > sMario->mWaterHeight - sMario->mSwimParams.mCanJumpDepth.get()) {
        if (sSwimDepthFrames != 255) ++sSwimDepthFrames;
    } else {
        sSwimDepthFrames = 0;
    }

    if (sGroundTracking && sMario->mState == TMario::STATE_DIVESLIDE &&
        sGroundFrames < 7) {
        sGroundFrames++;
        if (isWaterSlide(sMario)) sGroundDry = false;
    }

    if (sRolloutTracking) {
        if (sMario->mState != TMario::STATE_DIVEJUMP || !rawAHeld()) {
            finishRollout();
        } else if (sRolloutFrames < 5) {
            sRolloutFrames++;
            if (sRolloutFrames == 5) finishRollout();
        }
    }
    sStateBefore = sMario->mState;
}

void afterDirect(bool active) {
    if (!active || !gpMarioOriginal) return;
    if (gpMarioOriginal != sMario) resetTracking(true);

    const u32 state = sMario->mState;
    const u32 previous = sMario->mPrevState;
    // Retail's ordinary A exit uses STATE_JUMP even with FLUDD equipped. A nozzle-assisted exit has its own action.
    if (state == TMario::STATE_JUMP && sStateBefore != state && (previous & TMario::STATE_WATERBORN) &&
        gSettings.overlayEnabled(SETTING_SWIM_DISPLAY)) {
        // Mario may have reached eligible depth during this same director update.
        showPopup(POPUP_SWIM_JUMP, sSwimDepthFrames ? sSwimDepthFrames : 1);
        sSwimDepthFrames = 0;
    }
    if (!rolloutEnabled() && !dustEnabled()) return;
    const bool landed = sStateBefore != TMario::STATE_DIVESLIDE &&
                        previous == TMario::STATE_DIVE &&
                        state == TMario::STATE_DIVESLIDE;
    if (landed) {
        sGroundFrames = 0;
        sGroundTracking = true;
        sGroundDry = !isWaterSlide(sMario);
    } else if (sGroundTracking && state == TMario::STATE_DIVESLIDE &&
               isWaterSlide(sMario)) {
        sGroundDry = false;
    }

    const bool rollout = sStateBefore != TMario::STATE_DIVEJUMP &&
                         previous == TMario::STATE_DIVESLIDE &&
                         state == TMario::STATE_DIVEJUMP;
    if (rollout) {
        const bool landedThisDirect = sStateBefore == TMario::STATE_DIVE;
        const bool dryLanding = landedThisDirect ? !isWaterSlide(sMario)
                                                  : sGroundDry;
        if (dustEnabled() && dryLanding &&
            (sGroundTracking || landedThisDirect)) {
            const u8 frames = landedThisDirect ? 1 : sGroundFrames;
            const u8 result = frames > 6 ? 7 : frames;
            showPopup(POPUP_DUST, result);
        }
        sGroundTracking = false;
        sGroundDry = false;
        if (rolloutEnabled()) {
            sRolloutFrames = 1;
            sRolloutTracking = true;
        }
    } else if (sGroundTracking && state != TMario::STATE_DIVESLIDE) {
        sGroundTracking = false;
        sGroundDry = false;
    }

    if (sRolloutTracking && state != TMario::STATE_DIVEJUMP) {
        finishRollout();
    }
}

void draw(Menu *menu) {
    if (!menu || !sPopupFrames || !sPopupResult) return;
    const char *text = nullptr;
    char swim[24];
    if (sPopupKind == POPUP_ROLLOUT && rolloutEnabled()) {
        text = PackedText::at(kRolloutNames, sPopupResult - 1);
    } else if (sPopupKind == POPUP_DUST && dustEnabled()) {
        text = wallkickDisplayLabel(sPopupResult - 1);
    } else if (sPopupKind == POPUP_SWIM_JUMP && gSettings.overlayEnabled(SETTING_SWIM_DISPLAY)) {
#if defined(SUSAMUNE_VERSION_JP)
        JapaneseUi::format(swim, sizeof(swim), "Swim %uf", unsigned(sPopupResult - 1));
#else
        snprintf(swim, sizeof(swim), "Swim %uf", unsigned(sPopupResult - 1));
#endif
        text = swim;
    }
    if (!text) return;
    if (sPopupKind == POPUP_ROLLOUT)
        gCreationExtras.drawRolloutDisplay(menu, text, sPopupResult - 1);
    else if (sPopupKind == POPUP_DUST)
        gCreationExtras.drawDustDisplay(menu, text, sPopupResult - 1);
    else
        gCreationExtras.drawSwimDisplay(menu, text, sPopupResult - 1);
}

}  // namespace MovementDisplay
