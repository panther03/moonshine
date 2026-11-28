#pragma once
#include "susamune/ghost_format.h"
#include "susamune/ghost_trace_decode.hxx"

namespace GhostTraceRaceProjection {

// In-memory comparison segment metadata. Race and saved legacy segments keep their original layout.
enum : unsigned { kIntroRecorded=1u<<31, kIntroFast=1u<<30, kIntroTickMask=kIntroFast-1 };

enum Error { NONE, ARGUMENT, REGION, ROUTE, CLOCK, TOO_LONG, TOO_COMPLEX,
             NO_POSES, SOURCE_INCOMPLETE, CONTINUATION };

struct Source {
    unsigned game, targetGame;
    unsigned startQf, endQf;
    unsigned char (*parentArea)(unsigned char);
    bool relativeClock = false;
};

struct Storage {
    SusamuneGhostPoseSample *poses;
    SusamuneGhostSegment *segments;
    unsigned poseCapacity, segmentCapacity;
    bool comparisonTiming = false;
};

struct Track {
    const SusamuneGhostPoseSample *poses;
    const SusamuneGhostSegment *segments;
    const SusamuneGhostAttachmentDescriptor *attachments;
    unsigned poseCount, segmentCount, attachmentCount;
};

struct Builder {
    Source source;
    Storage storage;
    GhostTraceDecode::Visual pending;
    SusamuneGhostAttachmentDescriptor attachments[SUSAMUNE_GHOST_V4_ATTACHMENT_DESCRIPTOR_COUNT];
    unsigned poseCount, segmentCount, attachmentCount;
    unsigned generation, scene, attempt, lastQf, firstQf;
    unsigned intro, directorTick;
    bool introFrame, introFast, firstSegment;
    int variant;
    unsigned char parent;
    Error error;
    bool active, ready, havePending, haveClock, segmentOpen;
};

// Supply unpublished, exclusive buffers. Only result() exposes a finished track.
// Feed events from the checked MSGT decoder in source order. The cache keeps
// every distinct visible QF at V4 pose precision and never downsamples to fit.
// Input displays and FLUDD observations have no place in this pose-only cache.
// Admission to either saved-race source uses the same checked descriptor.
bool validManifest(const void *, unsigned bytes, unsigned game);
bool begin(Builder &, const Source &, const Storage &);
bool feed(Builder &, const GhostTraceDecode::Event &);
// sourceComplete is true only after the checked reader accepts source EOF.
bool finish(Builder &, bool sourceComplete);
bool result(const Builder &, Track &out);

}
