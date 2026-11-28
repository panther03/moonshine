#include "susamune/ghost_comparison_load.hxx"
#include "susamune/ghost_recording_manifest.h"

namespace GhostComparisonLoad {
namespace {
struct alignas(32) Work {
    unsigned char descriptor[2][MS_RECORDING_MANIFEST_BYTES];
    Handoff::Pair checked;
    SusamuneGhostSegment segments[2][SUSAMUNE_GHOST_V4_MAX_SEGMENTS];
    unsigned game, runner, waits;
    bool imported[2], started, cancelSent;
};
unsigned minimum(unsigned a, unsigned b) { return a < b ? a : b; }
unsigned round32(unsigned n) { return (n + 31) & ~31u; }
Work &work(Load &load) { return *static_cast<Work *>(load.owner); }
void *job(Load &load) { return static_cast<unsigned char *>(load.owner) + sizeof(Work); }
Result finish(Load &load, Result result) {
    load.owner = nullptr;
    return result;
}
bool overlaps(const void *span, unsigned bytes, const void *p, unsigned size) {
    const auto a = reinterpret_cast<__UINTPTR_TYPE__>(span);
    const auto b = reinterpret_cast<__UINTPTR_TYPE__>(p);
    return a <= b ? b - a < bytes : a - b < size;
}
}

bool begin(Load &load, const Control &control, Source a, Source b, unsigned game,
           void *stage, unsigned size, unsigned fixedBackendBytes) {
    if (load.owner || !control.published || !control.canPublish || !control.readyToRead ||
        !control.begin || !control.poll || !control.cancel || !stage ||
        reinterpret_cast<__UINTPTR_TYPE__>(stage) & 31u || size > kTransferBytes ||
        !fixedBackendBytes || fixedBackendBytes > size || size < sizeof(Work) + round32(fixedBackendBytes) + 4 * sizeof(SusamuneGhostPoseSample) ||
        overlaps(stage, size, &load, sizeof(load)) || overlaps(stage, size, &control, sizeof(control)) ||
        overlaps(stage, size, control.published, sizeof(*control.published)) ||
        !Projection::validManifest(a.manifest, 256, game) ||
        !Projection::validManifest(b.manifest, 256, game))
        return false;
    // No descriptor may be overwritten by the placement header on the first write.
    unsigned char descriptors[2][MS_RECORDING_MANIFEST_BYTES];
    __builtin_memcpy(descriptors[0], a.manifest, sizeof(descriptors[0]));
    __builtin_memcpy(descriptors[1], b.manifest, sizeof(descriptors[1]));
    if (MsRecordingWord(descriptors[0] + 16) == MsRecordingWord(descriptors[1] + 16) &&
        MsRecordingWord(descriptors[0] + 20) == MsRecordingWord(descriptors[1] + 20)) return false;
    Projection::Storage banks[2];
    if (!control.canPublish(banks)) return false;
    for (const auto &bank : banks) {
        if (bank.poseCapacity > SUSAMUNE_GHOST_MAX_SAMPLE_COUNT ||
            bank.segmentCapacity > SUSAMUNE_GHOST_V4_MAX_SEGMENTS ||
            overlaps(stage, size, bank.poses, bank.poseCapacity * sizeof(*bank.poses)) ||
            overlaps(stage, size, bank.segments, bank.segmentCapacity * sizeof(*bank.segments)))
            return false;
    }
    auto &w = *static_cast<Work *>(stage);
    __builtin_memset(&w, 0, sizeof(w));
    __builtin_memcpy(w.descriptor, descriptors, sizeof(descriptors));
    w.game = game;
    w.imported[0] = a.imported;
    w.imported[1] = b.imported;
    const unsigned fixed = sizeof(w) + round32(fixedBackendBytes);
    const unsigned total = minimum((size - fixed) / sizeof(SusamuneGhostPoseSample),
                                   2 * SUSAMUNE_GHOST_MAX_SAMPLE_COUNT);
    auto *poses = reinterpret_cast<SusamuneGhostPoseSample *>(static_cast<unsigned char *>(stage) + fixed);
    const auto first = minimum(total - 2, SUSAMUNE_GHOST_MAX_SAMPLE_COUNT);
    if (!Handoff::begin(w.checked, {poses, w.segments[0], first, SUSAMUNE_GHOST_V4_MAX_SEGMENTS},
            {poses + first, w.segments[1], minimum(total - first, SUSAMUNE_GHOST_MAX_SAMPLE_COUNT),
             SUSAMUNE_GHOST_V4_MAX_SEGMENTS})) return false;
    load = {stage, total, control, false};
    return true;
}

bool active(const Load &load) { return load.owner; }

Result poll(Load &load, bool leaseCurrent) {
    if (!active(load)) return IDLE;
    if (!leaseCurrent) {
        load.cancelled = true;
        return PENDING;
    }
    auto &w = work(load);
    const auto &c = load.control;
    Projection::Track track{};
    if (!w.started) {
        if (load.cancelled) return finish(load, CANCELLED);
        if (++w.waits > 120) return finish(load, OWNERSHIP);
        if (!c.readyToRead()) return PENDING;
        const auto result = c.begin(job(load), {w.descriptor[w.runner], w.imported[w.runner]},
                                    w.game, w.checked.bank[w.runner]);
        if (result == WORK_WAIT) return PENDING;
        if (result != WORK_RUNNING) return finish(load, result == WORK_SIZE ? CAPACITY : SOURCE);
        w.started = true;
        return PENDING;
    }
    if (load.cancelled && !w.cancelSent) {
        w.cancelSent = true;
        c.cancel(job(load));
    }
    const auto result = c.poll(job(load), track);
    if (result == WORK_RUNNING || result == WORK_WAIT) return PENDING;
    w.started = false;
    if (load.cancelled) return finish(load, CANCELLED);
    if (result != WORK_DONE) return finish(load, result == WORK_SIZE ? CAPACITY : SOURCE);
    if (!Handoff::accept(w.checked, track, w.descriptor[w.runner], MS_RECORDING_MANIFEST_BYTES, w.game))
        return finish(load, SOURCE);
    if (!w.runner) {
        if (!Handoff::lendSecondaryTail(w.checked, load.capacity)) return finish(load, CAPACITY);
        w.runner = 1;
        w.waits = 0;
        return PENDING;
    }
    Projection::Storage banks[2];
    if (!c.canPublish(banks) || !Handoff::publish(*c.published, banks[0], banks[1], w.checked))
        return finish(load, OWNERSHIP);
    return finish(load, LOADED);
}

void cancel(Load &load) {
    if (active(load)) load.cancelled = true;
}
}
