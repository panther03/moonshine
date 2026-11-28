#pragma once
#if MOONSHINE_GHOST_TRACE
void GhostTraceStorageInit(void);
void GhostTraceStorageShutdown(void);
int GhostTraceStoragePending(void);
void GhostTraceStorageService(void);
int GhostTraceBackgroundPending(void);
void GhostTraceBackgroundService(void);
#include "ff.h"
/* ARM-main only. The identity names the private, verified export from this boot. */
int GhostTraceUploadOpen(FIL *, unsigned nonce, unsigned run, unsigned profile, unsigned *adler);
void GhostTraceUploadRemove(unsigned nonce, unsigned run, unsigned profile);
#else
static inline void GhostTraceStorageInit(void) {}
static inline void GhostTraceStorageShutdown(void) {}
static inline int GhostTraceStoragePending(void) {return 0;}
static inline void GhostTraceStorageService(void) {}
static inline int GhostTraceBackgroundPending(void) {return 0;}
static inline void GhostTraceBackgroundService(void) {}
#endif

#if MOONSHINE_GHOST_TRACE && TIMEWARP_LIVE_RACING && MOONSHINE_LOADING_DIAGNOSTICS
/* ARM-main only, no FAT access; also runs while the DI worker is busy. */
void GhostTraceLoadingService(void);
#else
static inline void GhostTraceLoadingService(void) {}
#endif
