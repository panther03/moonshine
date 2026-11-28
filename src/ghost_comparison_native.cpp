#include "JSystem/JUtility/JUTGamePad.hxx"
#include "susamune/ghost_comparison_native.hxx"
#if MOONSHINE_GHOST_TRACE && (!IS_EMULATOR || TIMEWARP_LIVE_RACING)
#include "susamune/ghost_recording_manifest.h"
#include "susamune/ghost_recording.hxx"
#include "susamune/ghost_recording_native.hxx"
#include "susamune/ghost_trace.hxx"
#include "susamune/ghost_trace_flat.hxx"
#include "susamune/ghost_stage_context.hxx"
#include "susamune/ghost_world_runtime.hxx"
#include "susamune/ghost_memory.hxx"
#include "susamune/state_save_probe.hxx"
#include "susamune/transfer_layout.h"
#include "susamune/warp_wheel.hxx"
#include "susamune/settings.hxx"
#include "susamune/replay_camera.hxx"
#include "JSystem/JKernel/JKRHeap.hxx"
#if IS_EMULATOR
#include "susamune/dolphin_ghost_race.hxx"
#include "susamune/dolphin_trace.hxx"
#else
#include "susamune/wii_ghost_race.hxx"
#endif

namespace GhostComparisonNative {
namespace {
namespace C = GhostComparison;
namespace P = Loader::Projection;
#if IS_EMULATOR
namespace Backend = DolphinGhostRace;
constexpr unsigned kTransfer = SUSAMUNE_DOLPHIN_GHOST_FILE_TRANSFER_PPC_BASE;
constexpr unsigned kStageBytes = SUSAMUNE_GHOST_FILE_TRANSFER_SIZE;
#else
namespace Backend = WiiGhostRace;
constexpr unsigned kTransfer = SUSAMUNE_TRANSFER_STAGE_PPC_BASE;
constexpr unsigned kStageBytes = SUSAMUNE_TRANSFER_STAGE_SIZE;
#endif
static_assert(kStageBytes == Loader::kTransferBytes, "comparison workspace must match transfer lease");
struct alignas(32) NativeWork {
    Backend::Job reader;
#if IS_EMULATOR
    alignas(32) unsigned char chunk[MS_TRACE_BUFFER_BYTES];
    alignas(32) unsigned char packed[0x4000];
#endif
};
Loader::Load *load;
View *view;

unsigned game() { return *reinterpret_cast<volatile const unsigned *>(0x80000000u); }
bool readReady() {
    return !GhostTrace::recording() && !GhostRecordingNative::fileBusy() &&
        !GhostRecordingNative::watchWaiting() && !GhostWorldRuntime::busy() &&
        !GhostTraceFlat::active() && !GhostTrace::continuationPending() &&
        !StateSaveProbe::enabled();
}
Loader::Progress readBegin(void *raw, const Loader::Source &source, unsigned game,
                           const P::Storage &output) {
    auto &work = *new (raw) NativeWork;
    auto timed = output;
    timed.comparisonTiming = true;
#if IS_EMULATOR
    if (MsRecordingWord(static_cast<const unsigned char *>(source.manifest) + 224) > DolphinTrace::kImageCapacity)
        return Loader::WORK_SIZE;
    const Backend::Scratch scratch = {work.chunk, work.packed, sizeof(work.chunk), sizeof(work.packed)};
    if (!work.reader.begin(source.manifest, 256, game, LevelWarp::parentArea, timed, scratch))
        return work.reader.error() == Backend::IMAGE_BUSY ? Loader::WORK_WAIT : Loader::WORK_FAILED;
#else
    alignas(Backend::Controls) unsigned char storage[sizeof(Backend::Controls)];
    auto *controls = GhostWorldRuntime::borrowRaceControls(storage);
    if (!controls) return Loader::WORK_WAIT;
    if (!work.reader.begin(source.manifest, 256, game, LevelWarp::parentArea, timed, *controls)) {
        GhostWorldRuntime::returnRaceControls();
        return Loader::WORK_FAILED;
    }
#endif
    return Loader::WORK_RUNNING;
}
Loader::Progress readPoll(void *raw, P::Track &track) {
    auto &reader = static_cast<NativeWork *>(raw)->reader;
    const auto phase = reader.poll();
    if (phase != Backend::READY && phase != Backend::FAILED && phase != Backend::CANCELLED)
        return Loader::WORK_RUNNING;
#if !IS_EMULATOR
    if (!GhostWorldRuntime::returnRaceControls()) return Loader::WORK_RUNNING;
#endif
    if (phase == Backend::READY && reader.result(track)) return Loader::WORK_DONE;
    if (reader.error() == Backend::PROJECTION_ERROR &&
        (reader.detail() == P::TOO_LONG || reader.detail() == P::TOO_COMPLEX))
        return Loader::WORK_SIZE;
    return Loader::WORK_FAILED;
}
void cancelRead(void *raw) { static_cast<NativeWork *>(raw)->reader.cancel(); }

bool equal(const C::Scene &a, const C::Scene &b) {
    return a.game == b.game && a.segment == b.segment && a.route.scene == b.route.scene &&
        a.route.parent == b.route.parent && a.route.flags == b.route.flags && a.route.variant == b.route.variant;
}
}
bool begin(Loader::Load &pending, View &viewer, Loader::Source a, Loader::Source b,
           void *transfer) {
    if (load || view || a.imported || b.imported || viewer.pair.phase != Loader::Handoff::EMPTY ||
        reinterpret_cast<__UINTPTR_TYPE__>(transfer) != kTransfer ||
        !GhostMemory::ready() || !GhostRecording::enabled() || GhostWorldRuntime::busy() ||
        GhostTraceFlat::active() || GhostTrace::continuationPending() || StateSaveProbe::enabled())
        return false;
#if IS_EMULATOR
    if (!a.manifest || !b.manifest ||
        MsRecordingWord(static_cast<const unsigned char *>(a.manifest) + 224) > DolphinTrace::kImageCapacity ||
        MsRecordingWord(static_cast<const unsigned char *>(b.manifest) + 224) > DolphinTrace::kImageCapacity)
        return false;
#endif
    const Loader::Control operations{&viewer.pair, Ghost::comparisonBanks, readReady,
        readBegin, readPoll, cancelRead};
    if (!Loader::begin(pending, operations, a, b, game(), transfer, kStageBytes, sizeof(NativeWork))) return false;
    load = &pending;
    view = &viewer;
    C::stop(view->clock);
    view->sceneReady = false;
    view->loaded.segment = ~0u;
    view->buttons = JUTGamePad::mPadStatus[0].mButton;
    view->warpQueued = view->paused = view->step = false;
    view->speed = 100;
    view->speedPhase = view->preset = 0;
    view->loadingFrames = view->nextSplit = 0;
    Ghost::prepareStreamDeparture(true);
    GhostRecording::cancelArmed();
    return true;
}

Loader::Result poll(Loader::Load &pending, bool leaseCurrent) {
    if (load != &pending) return Loader::IDLE;
    const auto status = Loader::poll(pending, leaseCurrent);
    if (status == Loader::PENDING) return status;
    load = nullptr;
    if (status == Loader::LOADED) {
        Ghost::comparisonBanksPublished();
        C::begin(view->clock, view->pair, view->pair.game);
        return status;
    }
    view = nullptr;
    return status;
}

void stop() {
    if (load) { Loader::cancel(*load); return; }
    if (view) {
        ReplayCamera::stop();
        C::Scene pending;
        if (view->warpQueued && target(pending))
            LevelWarp::cancelUnstartedWatchWarp(static_cast<u8>(pending.route.scene >> 8),
                static_cast<u8>(pending.route.scene), static_cast<u8>(pending.route.variant));
        C::stop(view->clock);
        Loader::Handoff::reset(view->pair);
        view = nullptr;
    }
}
unsigned introPlan() {
    C::Scene scene;
    return target(scene) ? view->pair.bank[0].segments[scene.segment].reserved0 : 0u;
}
bool fastIntro() {
    const auto plan = introPlan();
    return !(plan & P::kIntroRecorded) || (plan & P::kIntroFast);
}
bool skipIntro(unsigned scene, unsigned tick) {
    C::Scene want;
    if (!target(want) || scene != want.route.scene || !view->warpQueued ||
        view->warpGeneration == GhostStageContext::generation()) return false;
    const auto plan = view->pair.bank[0].segments[want.segment].reserved0;
    const auto edge = plan & P::kIntroTickMask;
    return (plan & P::kIntroRecorded) && !(plan & P::kIntroFast) && edge && tick + 1u >= edge;
}
bool loading() { return load; }
bool displaying() { return view && C::active(view->clock); }
bool target(C::Scene &out) { return displaying() && C::target(view->clock, out); }
bool present(const C::Scene &scene, bool settled, int deltaQf) {
    C::Scene want;
    if (!target(want)) return false;
    view->sceneReady = settled && equal(scene, want);
    if (!view->sceneReady) return false;
    view->loaded = scene;
    return C::step(view->clock, deltaQf);
}
bool alignSplit(unsigned split) { return displaying() && C::alignSplit(view->clock, split); }
bool alignElapsed() { return displaying() && C::alignElapsed(view->clock); }
bool visual(unsigned runner, Ghost::VisualState &out) {
    C::Sample pose;
    if (!displaying() || !view->sceneReady || !C::sample(view->clock, runner, view->loaded, pose)) return false;
    GhostVisualProvider::Frame frame;
    if (!Ghost::renderComparedPose(pose, frame)) return false;
    frame.visual.recordingToken = view->pair.generation;
    out = frame.visual;
    return true;
}
bool cameraFocus(Vec &center, f32 &separationSquared) {
    Ghost::VisualState a, b;
    const bool first = visual(0, a);
    const bool second = visual(1, b);
    if (!first && !second) return false;
    const auto &left = first ? a : b;
    const auto &right = second ? b : a;
    center = {(left.x + right.x) * 0.5f, (left.y + right.y) * 0.5f,
              (left.z + right.z) * 0.5f};
    const f32 x = left.x - right.x, y = left.y - right.y, z = left.z - right.z;
    separationSquared = x * x + y * y + z * z;
    return true;
}
void tick(const C::Route &route, bool settled, int rawQf, bool frozen, unsigned buttons) {
    if (!displaying()) return;
    const unsigned edges = buttons & ~view->buttons;
    view->buttons = buttons;
    if (!view->warpQueued && (edges & JUTGamePad::Z)) alignElapsed();
    if (!view->warpQueued && (edges & JUTGamePad::R)) {
        for (unsigned count = 0; count < SUSAMUNE_GHOST_SPLIT_MAX_COUNT; ++count) {
            const unsigned index = view->nextSplit;
            view->nextSplit = (index + 1) % SUSAMUNE_GHOST_SPLIT_MAX_COUNT;
            if (alignSplit(index)) break;
        }
    }
    C::Scene want;
    if (!target(want)) return;
    const C::Scene live = {route, game(), want.segment};
    const auto &entry = view->pair.bank[0].segments[want.segment];
    const bool timed = (entry.reserved0 & P::kIntroRecorded) != 0;
    const bool fresh = !timed || view->loaded.segment == want.segment ||
        (view->warpQueued && view->warpGeneration != GhostStageContext::generation());
    if (!settled || !fresh || !equal(live, want)) {
        view->sceneReady = false;
        if (view->loadingFrames++ > 600) {
            stop();
            return;
        }
        if (!view->warpQueued && LevelWarp::readyForOnlineRace()) {
            const auto variant = static_cast<unsigned char>(want.route.variant);
            const LevelWarp::Dest dest{static_cast<u8>(want.route.scene >> 8),
                                       static_cast<u8>(want.route.scene), variant};
            const LevelWarp::Dest origin = want.route.parent == SUSAMUNE_GHOST_ROUTE_PARENT_NONE
                ? dest : LevelWarp::Dest{want.route.parent, variant, variant};
            view->warpGeneration = GhostStageContext::generation();
            view->warpQueued = true;
            LevelWarp::warpFrom(origin, dest);
        }
        return;
    }
    int delta = view->sceneReady && !frozen && rawQf >= view->lastRawQf
        ? rawQf - view->lastRawQf : 0;
    if (timed && !view->sceneReady) {
        const long long age = (long long)rawQf - entry.reserved1;
        if (age < 0) return;
        const long long position = (long long)entry.startQf + age - view->clock.anchor[0];
        if (position > view->clock.relativeQf && position <= view->clock.lastQf)
            delta = static_cast<int>(position - view->clock.relativeQf);
    }
    if (!frozen && view->sceneReady && view->step) {
        delta = 4;
        view->step = false;
    }
    view->lastRawQf = rawQf;
    view->loadingFrames = 0;
    view->warpQueued = false;
    present(live, true, buttons & JUTGamePad::DPAD_LEFT ? -delta : delta);
}

bool paused() { return displaying() && view->paused; }

bool pause(bool step) {
    if (!displaying()) return false;
    view->step = step && view->paused;
    view->paused = step || !view->paused;
    return true;
}

unsigned speed(bool preset) {
    if (!preset) return displaying() ? view->speed : 100;
    if (displaying() && view->preset) return view->preset;
    const unsigned userPreset = gSettings.get(SETTING_SLOWDOWN_PRESET);
    return userPreset ? userPreset : 50;
}

bool setSpeed(unsigned percent, bool preset) {
    if (!displaying() || percent < 1 || percent > 100) return false;
    if (preset) view->preset = percent;
    else {
        view->speed = percent;
        view->speedPhase = 100 - percent;
    }
    return true;
}

bool holdFrame() {
    if (!displaying() || !view->sceneReady) return false;
    if (view->paused) return !view->step;
    const unsigned phase = view->speedPhase + view->speed;
    view->speedPhase = phase >= 100 ? phase - 100 : phase;
    return phase < 100;
}

bool stopShortcut(unsigned buttons) {
    constexpr unsigned chord = JUTGamePad::B | JUTGamePad::START;
    if (!displaying() || (buttons & chord) != chord || (view->buttons & chord) == chord)
        return false;
    stop();
    return true;
}

void departed() {
    if (displaying() && view->sceneReady && !view->warpQueued) stop();
}

}
#else
namespace GhostComparisonNative {
bool begin(Loader::Load &, View &, Loader::Source, Loader::Source, void *) { return false; }
Loader::Result poll(Loader::Load &, bool) { return Loader::IDLE; }
void stop() {}
bool loading() { return false; }
bool displaying() { return false; }
unsigned introPlan() { return 0; }
bool fastIntro() { return false; }
bool skipIntro(unsigned, unsigned) { return false; }
bool target(GhostComparison::Scene &) { return false; }
bool present(const GhostComparison::Scene &, bool, int) { return false; }
bool alignSplit(unsigned) { return false; }
bool alignElapsed() { return false; }
bool visual(unsigned, Ghost::VisualState &) { return false; }
bool cameraFocus(Vec &, f32 &) { return false; }
bool paused() { return false; }
bool pause(bool) { return false; }
unsigned speed(bool) { return 100; }
bool setSpeed(unsigned, bool) { return false; }
bool holdFrame() { return false; }
bool stopShortcut(unsigned) { return false; }
void departed() {}
void tick(const GhostComparison::Route &, bool, int, bool, unsigned) {}
}
#endif
