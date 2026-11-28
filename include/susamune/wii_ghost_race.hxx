#pragma once
#include "susamune/ghost_trace_logical.hxx"
#include "susamune/ghost_trace_race_projection.hxx"

#if MOONSHINE_GHOST_TRACE && !IS_EMULATOR
namespace WiiGhostRace {

enum Phase { IDLE, READING, RETIRING, READY, FAILED, CANCELLED };
enum Error { NONE, INVALID_REQUEST, SOURCE_BUSY, BAD_SOURCE, PROJECTION_ERROR };

struct Controls {
    GhostTraceLogical::Stream &logical;
    GhostTraceLogical::Segment &plan;
    GhostTraceBranchIo::Client &maps;
    GhostTraceStream::Stream &physical;
    GhostTraceIo::Transport &transport;
};

class Job {
public:
    Job() = default;
    Job(const Job &) = delete;
    Job &operator=(const Job &) = delete;

    // The caller lends the existing configured trace controls and exclusive
    // unpublished buffers. Keep their leases until poll() reaches a terminal phase.
    bool begin(const void *manifest, unsigned bytes, unsigned targetGame,
               unsigned char (*parentArea)(unsigned char),
               const GhostTraceRaceProjection::Storage &, const Controls &, bool imported = false);
    Phase poll();
    void cancel();
    Phase phase() const { return current; }
    Error error() const { return failure; }
    unsigned detail() const { return failureDetail; }
    bool result(GhostTraceRaceProjection::Track &) const;

private:
    GhostTraceLogical::Stream *source = nullptr;
    GhostTraceRaceProjection::Builder projection{};
    MsTraceFileIdentity expected{};
    unsigned sourceFlags = 0, ticket = 0;
    Phase current = IDLE, terminal = IDLE;
    Error failure = NONE;
    unsigned failureDetail = 0;
    bool identityChecked = false;

    Phase retire(Phase, Error = NONE, unsigned detail = 0);
    Phase drain();
};

}
#endif
