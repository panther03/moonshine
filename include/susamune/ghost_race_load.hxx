#pragma once

namespace GhostRaceLoad {

enum Result { PENDING, LOADED, FAILED, CANCELLED, TOO_LONG };

// descriptorAndScratch is the 32-byte-aligned, still-owned response staging.
// Its first descriptorBytes remain immutable until poll returns a terminal result.
bool begin(void *descriptorAndScratch, unsigned descriptorBytes, bool imported);
Result poll();
void cancel();
bool active();

}
