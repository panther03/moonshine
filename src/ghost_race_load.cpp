#include "susamune/ghost_race_load.hxx"

#if MOONSHINE_GHOST_TRACE && (!IS_EMULATOR || TIMEWARP_LIVE_RACING)
#include "susamune/ghost.hxx"
#include "susamune/ghost_memory.hxx"
#include "susamune/ghost_recording_manifest.h"
#include "JSystem/JKernel/JKRHeap.hxx"
#include "susamune/ghost_recording.hxx"
#include "susamune/ghost_recording_native.hxx"
#include "susamune/ghost_trace.hxx"
#include "susamune/ghost_trace_flat.hxx"
#include "susamune/ghost_world_runtime.hxx"
#include "susamune/state_save_probe.hxx"
#include "susamune/transfer_layout.h"
#include "susamune/warp_wheel.hxx"
#if IS_EMULATOR
#include "susamune/dolphin_ghost_race.hxx"
#include "susamune/dolphin_trace.hxx"
#else
#include "susamune/wii_ghost_race.hxx"
#endif

namespace GhostRaceLoad {
namespace {
namespace P = GhostTraceRaceProjection;
#if IS_EMULATOR
namespace Backend = DolphinGhostRace;
constexpr unsigned kStageBytes = SUSAMUNE_GHOST_FILE_TRANSFER_SIZE;
#else
namespace Backend = WiiGhostRace;
constexpr unsigned kStageBytes = SUSAMUNE_TRANSFER_STAGE_SIZE;
#endif
constexpr unsigned kWaitForWriter = 120;
struct alignas(32) Staging {
    Backend::Job job;
    unsigned waits;
    bool started, imported, cancelled;
    SusamuneGhostPoseSample poses[SUSAMUNE_GHOST_MAX_SAMPLE_COUNT];
    SusamuneGhostSegment segments[SUSAMUNE_GHOST_V4_MAX_SEGMENTS];
#if IS_EMULATOR
    alignas(32) unsigned char chunk[MS_TRACE_BUFFER_BYTES];
    alignas(32) unsigned char packed[0x4000];
#endif
};
static_assert(MS_RECORDING_MANIFEST_BYTES % alignof(Staging) == 0, "race staging alignment");
static_assert(MS_RECORDING_MANIFEST_BYTES + sizeof(Staging) <= kStageBytes,
              "race projection escapes owned transfer staging");
Staging *work;
const unsigned char *descriptor() {
    return reinterpret_cast<const unsigned char *>(work) - MS_RECORDING_MANIFEST_BYTES;
}
unsigned game() { return *reinterpret_cast<volatile const unsigned *>(0x80000000u); }
Result finish(Result result) {
    work = nullptr;
    return result;
}

bool sourceFitsPlatform() {
#if IS_EMULATOR
    return MsRecordingWord(descriptor() + 224) <= DolphinTrace::kImageCapacity;
#else
    return true;
#endif
}

Result startBackend() {
    if (!sourceFitsPlatform()) return TOO_LONG;
    if (GhostTraceFlat::active() || GhostRecordingNative::fileBusy() ||
        GhostRecordingNative::watchWaiting() || GhostWorldRuntime::busy() ||
        StateSaveProbe::enabled() || GhostTrace::continuationPending() ||
        GhostTrace::recording()) return PENDING;
    const P::Storage output = {work->poses, work->segments,
        SUSAMUNE_GHOST_MAX_SAMPLE_COUNT, SUSAMUNE_GHOST_V4_MAX_SEGMENTS};
#if IS_EMULATOR
    const Backend::Scratch scratch = {work->chunk, work->packed, sizeof(work->chunk), sizeof(work->packed)};
    if (!work->job.begin(descriptor(), MS_RECORDING_MANIFEST_BYTES, game(), LevelWarp::parentArea, output, scratch, work->imported))
        return work->job.error() == Backend::IMAGE_BUSY ? PENDING : FAILED;
#else
    alignas(Backend::Controls) unsigned char storage[sizeof(Backend::Controls)];
    auto *controls = GhostWorldRuntime::borrowRaceControls(storage);
    if (!controls) return PENDING;
    if (!work->job.begin(descriptor(), MS_RECORDING_MANIFEST_BYTES, game(), LevelWarp::parentArea, output, *controls, work->imported)) {
        GhostWorldRuntime::returnRaceControls();
        return FAILED;
    }
#endif
    work->started = true;
    return PENDING;
}
}

bool begin(void *payload, unsigned bytes, bool imported) {
    if (work || !payload || bytes != MS_RECORDING_MANIFEST_BYTES ||
        reinterpret_cast<__UINTPTR_TYPE__>(payload) & (alignof(Staging) - 1u) ||
        !GhostMemory::ready() || !GhostRecording::enabled() ||
        Ghost::observerPreparing() || Ghost::observerStatsSuppressed() ||
        GhostWorldRuntime::busy() || GhostTraceFlat::active() ||
        GhostTrace::continuationPending() || StateSaveProbe::enabled()) return false;
    const auto *manifest = static_cast<const unsigned char *>(payload);
    if (!P::validManifest(manifest, bytes, game())) return false;
    work = reinterpret_cast<Staging *>(static_cast<unsigned char *>(payload) + bytes);
    new (work) Staging;
    work->waits = 0;
    work->started = work->cancelled = false;
    work->imported = imported;
    if (sourceFitsPlatform()) {
        Ghost::prepareStreamDeparture(true);
        GhostRecording::cancelArmed();
    }
    return true;
}

Result poll() {
    if (!work) return FAILED;
    if (!work->started) {
        if (work->cancelled) return finish(CANCELLED);
        if (++work->waits > kWaitForWriter) return finish(FAILED);
        const auto next = startBackend();
        if (next != PENDING) return finish(next);
        if (!work->started) return PENDING;
    }
    const auto phase = work->job.poll();
    if (phase != Backend::READY && phase != Backend::FAILED && phase != Backend::CANCELLED) return PENDING;
#if !IS_EMULATOR
    if (!GhostWorldRuntime::returnRaceControls()) return PENDING;
#endif
    if (work->cancelled || phase == Backend::CANCELLED) return finish(CANCELLED);
    if (phase != Backend::READY) {
        const bool tooLong = work->job.error() == Backend::PROJECTION_ERROR && (work->job.detail() == P::TOO_LONG || work->job.detail() == P::TOO_COMPLEX);
        return finish(tooLong ? TOO_LONG : FAILED);
    }
    P::Track track;
    const bool loaded = work->job.result(track) &&
        Ghost::pinProjectedRace(track, descriptor(), MS_RECORDING_MANIFEST_BYTES, work->imported);
    return finish(loaded ? LOADED : FAILED);
}

void cancel() {
    if (!work) return;
    work->cancelled = true;
    if (work->started) work->job.cancel();
}

bool active() { return work != nullptr; }

}
#else
namespace GhostRaceLoad {
bool begin(void *,unsigned,bool) { return false; }
Result poll() { return FAILED; }
void cancel() {}
bool active() { return false; }
}
#endif
