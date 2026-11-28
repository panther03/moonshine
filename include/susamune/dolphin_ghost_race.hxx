#pragma once
#include "susamune/ghost_trace_race_projection.hxx"
#include "susamune/ghost_trace_reader.hxx"

#if IS_EMULATOR && MOONSHINE_GHOST_TRACE
namespace DolphinGhostRace {

enum Phase { IDLE, READING, PROJECTING, CANCELING, READY, FAILED, CANCELLED };
enum Error { NONE, INVALID_REQUEST, IMAGE_BUSY, ARCHIVE_ERROR, BAD_SOURCE, PROJECTION_ERROR };

struct Scratch {
    void *chunk;
    void *packed;
    unsigned chunkBytes, packedBytes;
};

class Job {
public:
    Job() = default;
    Job(const Job &) = delete;
    Job &operator=(const Job &) = delete;

    // The caller owns the scratch lease and unpublished pose buffers through retirement.
    bool begin(const void *manifest, unsigned bytes, unsigned targetGame,
               unsigned char (*parentArea)(unsigned char),
               const GhostTraceRaceProjection::Storage &, const Scratch &, bool imported = false);
    Phase poll();
    void cancel();
    Phase phase() const { return current; }
    Error error() const { return failure; }
    unsigned detail() const { return failureDetail; }
    // Attachments borrow this job until the next begin(). Pose data remains caller-owned.
    bool result(GhostTraceRaceProjection::Track &) const;

private:
    GhostTraceReader::Reader reader{};
    GhostTraceDecode::Decoder decoder{};
    GhostTraceRaceProjection::Builder projection{};
    unsigned char *image = nullptr;
    unsigned imageBytes = 0;
    unsigned sourceFlags = 0;
    Phase current = IDLE;
    Error failure = NONE;
    unsigned failureDetail = 0;
    bool decoderReady = false, chunkOpen = false;

    Phase retire(Phase, Error = NONE, unsigned detail = 0);
    Phase project();
};

}
#endif
