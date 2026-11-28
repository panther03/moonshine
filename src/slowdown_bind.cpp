#include "susamune/slowdown_bind.hxx"
#include "susamune/ghost_world_runtime.hxx"
#include "susamune/ghost_comparison_native.hxx"
#include "susamune/binds.hxx"
#include "susamune/settings.hxx"
#include "susamune/practice_session.hxx"
#include "susamune/menu.hxx"
#include "Dolphin/printf.h"

namespace { const char kSlowdownToggleFormat[] = "Gameplay speed: %u pct"; }
namespace SlowdownBind {
void update(bool allowed) {
    if (!allowed || !gBinds.wasPressed(BIND_SLOWDOWN_TOGGLE)) return;
    const bool comparing = GhostComparisonNative::displaying();
    const bool watching = GhostWorldRuntime::active();
    const unsigned current = comparing ? GhostComparisonNative::speed(false) :
        watching ? GhostWorldRuntime::viewingSpeed(false) : gSettings.get(SETTING_GAMEPLAY_SPEED);
    const unsigned preset = comparing ? GhostComparisonNative::speed(true) :
        watching ? GhostWorldRuntime::viewingSpeed(true) : gSettings.get(SETTING_SLOWDOWN_PRESET);
    const unsigned value = current && current < 100 ? 0 : (preset < 100 ? preset : 50);
    if (comparing) {
        if (!GhostComparisonNative::setSpeed(value ? value : 100, false)) return;
    } else if (watching) {
        if (!GhostWorldRuntime::setViewingSpeed(value ? value : 100, false)) return;
    } else {
        gSettings.set(SETTING_GAMEPLAY_SPEED, value);
        PracticeSession::resetGameplaySpeed();
    }
    if (gMenu) {
        char message[32];
        snprintf(message, sizeof(message), kSlowdownToggleFormat, value ? value : 100);
        gMenu->toast(message);
    }
}
}
