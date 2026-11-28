#pragma once

#if defined(__powerpc__)
#include "Dolphin/OS.h"
#endif

class GhostRaceWorkBudget {
public:
    static constexpr unsigned eventLimit = 512;

#if defined(__powerpc__)
    bool expired() const { return OSGetTick() - mStart >= mLimit; }

private:
    OSTick mStart = OSGetTick();
    OSTick mLimit = (OS_TIMER_CLOCK / 2000u) * 3u;
#else
    bool expired() const { return false; }
#endif
};
