#pragma once
class TMarDirector;

namespace Noclip {
bool enter();
// Owns the pad and keeps gameplay paused until the exit button is released.
bool beforeDirect(TMarDirector *, bool modal);
bool active();
void reset();
}
