#pragma once
#include "susamune/ghost_comparison_handoff.hxx"

namespace GhostComparison {
namespace Handoff = GhostComparisonHandoff;

struct Route {
    unsigned short scene;
    unsigned char parent, flags;
    int variant;
};

struct Scene {
    Route route;
    unsigned game;
    unsigned segment;
};

struct Cursor {
    unsigned segment;
    unsigned long pose;
    long qf;
};

struct Session {
    const Handoff::Pair *pair;
    unsigned generation, anchor[2];
    int relativeQf, firstQf, lastQf;
    Cursor cursor[2];
};

struct Sample {
    const Handoff::Projection::Storage *bank;
    const Handoff::Metadata *metadata;
    Cursor *cursor;
    unsigned segment;
    int qf;
};

// Zero-initialize once. Both banks remain borrowed until the renderer is stopped.
bool begin(Session &, const Handoff::Pair &, unsigned game);
void stop(Session &);
bool active(const Session &);
bool step(Session &, int deltaQf);
bool alignSplit(Session &, unsigned primarySplit);
bool alignElapsed(Session &);
// The primary route owns the common background, including gaps between poses.
bool target(const Session &, Scene &out);
// The requested scene must be fully loaded. Each runner may be absent independently.
bool sample(Session &, unsigned runner, const Scene &loaded, Sample &out);
}
