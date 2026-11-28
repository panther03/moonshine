#pragma once
#include "susamune/ghost_trace_race_projection.hxx"

namespace GhostComparisonHandoff {
namespace Projection = GhostTraceRaceProjection;
enum Phase { EMPTY, PRIMARY, SECONDARY, READY };

struct Metadata {
    unsigned nonce, run, startQf, endQf, runFlags, poseCount, segmentCount;
    unsigned char profile, region, splitCount, attachmentCount;
    SusamuneGhostSplitSample splits[SUSAMUNE_GHOST_SPLIT_MAX_COUNT];
    SusamuneGhostAttachmentDescriptor attachments[SUSAMUNE_GHOST_V4_ATTACHMENT_DESCRIPTOR_COUNT];
};

struct Pair {
    Projection::Storage bank[2];
    Metadata track[2];
    unsigned generation, game;
    Phase phase;
};

// Both banks must already be reserved by the observer, with the writer stopped.
bool begin(Pair &, const Projection::Storage &primary, const Projection::Storage &secondary);
// Feed one projector receipt at a time after the checked reader retires.
bool accept(Pair &, const Projection::Track &, const void *manifest, unsigned bytes, unsigned game);
bool lendSecondaryTail(Pair &, unsigned totalPoseCapacity);
bool publish(Pair &, const Projection::Storage &primary, const Projection::Storage &secondary,
             const Pair &checked);
const Metadata *ready(const Pair &, unsigned runner);
void reset(Pair &); // The owning observer must retire any pending storage job first.
bool matchSplit(const Pair &, unsigned primarySplit, unsigned &secondaryQf);
}
