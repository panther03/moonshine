#pragma once
class TMario;
namespace WiiGhostRace { struct Controls; }
class TMarDirector;
struct SusamunePracticeInput;
namespace GhostWorldRuntime {
#if MOONSHINE_GHOST_TRACE
// Private replay diagnostics require both memory-card ports absent.
bool arm(unsigned fileBytes);
#if IS_EMULATOR
bool armSaved(const void *source, unsigned fileBytes);
#endif
bool armFile(unsigned nonce, unsigned run, unsigned region);
#if !IS_EMULATOR
// Storage is caller-owned uninitialized space for WiiGhostRace::Controls.
WiiGhostRace::Controls *borrowRaceControls(void *storage);
bool returnRaceControls();
#endif
unsigned startError();
bool ready();
bool startAt(int entry);
// Ordinary Watch takes its destination from the checked first stage record.
bool startRecorded();
// Only the pending playback-start warp may keep the replay owner.
bool permitsStartWarp(unsigned scene);
void prepareStartDeparture();
bool setSourceRunFlags(unsigned flags);
void stop();
bool takeOver();
void saveFailure();
bool busy();
bool temporarySettings();
bool active();
bool recordedFastText(unsigned scene);
bool viewingPaused();
bool viewingPause(bool step);
unsigned viewingSpeed(bool preset);
bool setViewingSpeed(unsigned percent, bool preset);
bool viewerWaiting();
bool inputState(SusamunePracticeInput &);
bool hooksActive();
bool wantsRenderFeedback();
bool wantsWaterFeedback();
bool wantsSpinFeedback();
void stageSetup(unsigned area, unsigned episode, unsigned generation);
void afterWorldDraw();
void beforeFrame();
void beginViewerFrame(bool modalOwnsInput);
void observeFrame();
void compactCadence();
unsigned controls();
bool beforeDirect(bool frozen, bool suppressed, unsigned directorState);
void afterDirect();
void drawHeldStage(TMarDirector *, unsigned priorState);
void movement(TMario *, unsigned cue);
void random(unsigned caller, unsigned result, unsigned seed);
unsigned renderFeedback(unsigned caller,unsigned nativeValue,unsigned seed);
unsigned waterFeedback(unsigned caller,unsigned nativeValue,unsigned seed);
void status(unsigned *out);
void visualStatus(unsigned *out);
#else
inline bool busy() { return false; }
inline void prepareStartDeparture() {}
inline bool temporarySettings() { return false; }
inline bool active() { return false; }
inline bool recordedFastText(unsigned) { return false; }
inline bool takeOver() { return false; }
inline bool viewingPaused() { return false; }
inline bool viewingPause(bool) { return false; }
inline unsigned viewingSpeed(bool) { return 100; }
inline bool setViewingSpeed(unsigned, bool) { return false; }
inline bool viewerWaiting() { return false; }
inline bool inputState(SusamunePracticeInput &) { return false; }
inline bool permitsStartWarp(unsigned){return false;}
inline bool hooksActive() { return false; }
inline bool wantsRenderFeedback(){return false;}
inline bool wantsWaterFeedback(){return false;}
inline bool wantsSpinFeedback(){return false;}
inline void stageSetup(unsigned, unsigned, unsigned) {}
inline void afterWorldDraw() {}
inline void beforeFrame() {}
inline void beginViewerFrame(bool) {}
inline void observeFrame() {}
inline void compactCadence() {}
inline unsigned controls() { return 0; }
inline bool beforeDirect(bool, bool, unsigned) { return true; }
inline void afterDirect() {}
inline void drawHeldStage(TMarDirector *, unsigned) {}
inline void movement(TMario *, unsigned) {}
inline void random(unsigned, unsigned, unsigned) {}
#endif
}
