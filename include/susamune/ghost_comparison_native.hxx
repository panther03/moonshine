#pragma once
#include "Dolphin/MTX.h"
#include "susamune/ghost_comparison_load.hxx"
#include "susamune/ghost_comparison_render.hxx"

namespace GhostComparisonNative {
namespace Loader = GhostComparisonLoad;
struct View {
    Loader::Handoff::Pair pair;
    GhostComparison::Session clock;
    GhostComparison::Scene loaded;
    unsigned buttons, nextSplit, loadingFrames, warpGeneration;
    int lastRawQf;
    u8 speed, speedPhase, preset;
    bool sceneReady, warpQueued, paused, step;
};

// The menu/storage adapter must retain these objects until the job has
// retired or the viewer stops. Descriptor bytes are copied on begin.
bool begin(Loader::Load &, View &, Loader::Source a, Loader::Source b, void *transfer);
Loader::Result poll(Loader::Load &, bool leaseCurrent = true);
void stop(); // Cancel and drain an outstanding load through poll().
bool loading();
bool displaying();
unsigned introPlan();
bool fastIntro();
bool skipIntro(unsigned scene, unsigned directorTick);
// Caller settles real scene changes and supplies only elapsed viewer QFs.
bool target(GhostComparison::Scene &);
bool present(const GhostComparison::Scene &scene, bool settled, int deltaQf);
bool alignSplit(unsigned);
bool alignElapsed();
bool visual(unsigned runner, Ghost::VisualState &);
bool cameraFocus(Vec &center, f32 &separationSquared);
bool paused();
bool pause(bool step);
unsigned speed(bool preset);
bool setSpeed(unsigned percent, bool preset);
bool holdFrame();
bool stopShortcut(unsigned buttons);
void departed();
void tick(const GhostComparison::Route &, bool settled, int rawQf, bool frozen, unsigned buttons);
}

namespace Ghost {
bool comparisonBanks(GhostComparisonLoad::Projection::Storage (&)[2]);
void comparisonBanksPublished();
}
