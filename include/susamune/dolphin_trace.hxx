#pragma once

struct MsTraceBranch;
namespace DolphinTrace {
// Dolphin exposes the physical expansion only after the 32 MiB override.
constexpr unsigned kImageBase = 0x81860000u;
constexpr unsigned kImageCapacity = 0x7a0000u;

#if MOONSHINE_GHOST_TRACE && IS_EMULATOR
bool init();
// Returns 0 while the frame worker copies checked blocks, 1 when complete, or -1 on error.
int forkImage(const MsTraceBranch &branch);
bool completionHashes(unsigned run, unsigned &chunks, unsigned &headerHash, unsigned &footerHash);
void service(unsigned blocks);
const void *readCompleted(unsigned nonce, unsigned run, unsigned bytes);
void releaseCompleted(unsigned nonce, unsigned run, bool saved);
bool discard(unsigned nonce, unsigned run);
void *acquireReplay(unsigned bytes);
void releaseReplay();
void *acquireUpload(unsigned bytes);
void releaseUpload();
#else
inline const void *readCompleted(unsigned, unsigned, unsigned) { return nullptr; }
inline void releaseCompleted(unsigned, unsigned, bool) {}
#endif
}
