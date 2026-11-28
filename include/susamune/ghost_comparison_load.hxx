#pragma once
#include "susamune/ghost_comparison_handoff.hxx"

namespace GhostComparisonLoad {
namespace Handoff = GhostComparisonHandoff;
namespace Projection = Handoff::Projection;

enum Result { IDLE, PENDING, LOADED, CANCELLED, SOURCE, CAPACITY, OWNERSHIP };
enum Progress { WORK_WAIT, WORK_RUNNING, WORK_DONE, WORK_FAILED, WORK_SIZE };

struct Source {
    const void *manifest;
    bool imported;
};
struct Control {
    // This metadata may live in the renderer's reserved workspace, never in the transfer lease.
    Handoff::Pair *published;
    bool (*canPublish)(Projection::Storage (&banks)[2]);
    bool (*readyToRead)();
    Progress (*begin)(void *job, const Source &, unsigned game, const Projection::Storage &);
    Progress (*poll)(void *job, Projection::Track &);
    void (*cancel)(void *job);
};
struct Load {
    void *owner;
    unsigned capacity;
    Control control;
    bool cancelled;
};
constexpr unsigned kTransferBytes = 0x13e000u;

// The job is the same placement-constructed scratch as one-ghost Race. The
// caller owns that job and the transfer span until poll returns a final result.
// Source manifests are copied on begin and may expire immediately.
bool begin(Load &, const Control &, Source a, Source b, unsigned game,
           void *stage, unsigned stageBytes, unsigned fixedBackendBytes);
Result poll(Load &, bool leaseCurrent = true);
void cancel(Load &);
bool active(const Load &);
}
