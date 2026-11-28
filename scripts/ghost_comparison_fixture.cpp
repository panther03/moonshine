#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#undef NULL
#include "susamune/ghost_comparison_handoff.hxx"
#include "susamune/ghost_comparison.hxx"
#include "susamune/ghost_comparison_render.hxx"
#include "susamune/ghost_comparison_load.hxx"
#include "susamune/ghost_recording_manifest.h"
#include "susamune/ghost_trace.h"
#include "susamune/susamune_cfg.h"

using namespace GhostComparisonHandoff;
constexpr unsigned game = SUSAMUNE_GHOST_GAME_ID_JP;
void testNativeRewind(const Pair &);
void testNativeControls(const Pair &);
void testNativeFocus(const Pair &);

void manifest(unsigned char *m, unsigned nonce, unsigned start, unsigned splitQf,
              unsigned schema, unsigned course) {
    memset(m, 0, MS_RECORDING_MANIFEST_BYTES);
    MsRecordingPut(m, MS_RECORDING_MANIFEST_MAGIC);
    m[5] = m[6] = 1;
    MsRecordingPut(m + 8, MS_RECORDING_MANIFEST_BYTES);
    MsRecordingPut(m + 16, nonce);
    MsRecordingPut(m + 20, 1);
    MsRecordingPut(m + 24, MS_TRACE_HAS_STAGE_START | MS_TRACE_HAS_VISUAL);
    MsRecordingPut(m + 32, game);
    m[39] = MS_RECORDING_MODE;
    m[40] = MS_RECORDING_CODEC;
    m[43] = 4;
    m[44] = 6;
    m[45] = 3;
    m[46] = 255;
    MsRecordingPut(m + 48, 3);
    MsRecordingPut(m + 52, 0xffffffffu);
    MsRecordingPut(m + 56, start);
    MsRecordingPut(m + 60, start + 100);
    MsRecordingPut(m + 64, 100);
    MsRecordingPut(m + 68, 2);
    MsRecordingPut(m + 84, nonce);
    MsRecordingPut(m + 88, 1);
    m[93] = 1;
    m[95] = SUSAMUNE_GHOST_CHECKSUM_CRC32;
    m[120] = 'S';
    if (splitQf) {
        MsRecordingPut(m + 184, schema);
        m[189] = course;
        m[190] = 1;
        MsRecordingPut(m + 192, splitQf);
    }
    MsRecordingPut(m + 224, 768);
    MsRecordingPut(m + 228, 1);
    MsRecordingPut(m + 240, 1);
    MsRecordingPut(m + 12, MsRecordingCrc(m));
}

namespace LoadTest {
namespace L = GhostComparisonLoad;
alignas(32) unsigned char stage[L::kTransferBytes + 32];
SusamuneGhostPoseSample destination[2][SUSAMUNE_GHOST_MAX_SAMPLE_COUNT];
SusamuneGhostSegment segments[2][SUSAMUNE_GHOST_V4_MAX_SEGMENTS];
Pair result{};
unsigned required[2], calls, retiring, activeReaders, peakReaders, starts[2];
bool failSecond, pbProtected, canRead;

struct Reader {
    Projection::Storage output;
    unsigned count, role, polls;
    bool cancelled;
};
bool banks(Projection::Storage (&out)[2]) {
    out[0] = {destination[0], segments[0], SUSAMUNE_GHOST_MAX_SAMPLE_COUNT, SUSAMUNE_GHOST_V4_MAX_SEGMENTS};
    out[1] = {destination[1], segments[1], SUSAMUNE_GHOST_MAX_SAMPLE_COUNT, SUSAMUNE_GHOST_V4_MAX_SEGMENTS};
    return !pbProtected;
}
bool ready() { return canRead; }
L::Progress start(void *job, const L::Source &file, unsigned gameId, const Projection::Storage &output) {
    assert(gameId == game && !activeReaders);
    const unsigned role = calls++;
    assert(role < 2 && file.imported == (role == 1));
    assert(Projection::validManifest(file.manifest, 256, game));
    starts[role] = output.poseCapacity;
    if (required[role] > output.poseCapacity) return L::WORK_SIZE;
    peakReaders = ++activeReaders;
    *static_cast<Reader *>(job) = {output, required[role], role, 0, false};
    return L::WORK_RUNNING;
}
L::Progress poll(void *pointer, Projection::Track &out) {
    auto &job = *static_cast<Reader *>(pointer);
    if (++job.polls != 3) return L::WORK_RUNNING;
    --activeReaders;
    if (job.cancelled) return L::WORK_FAILED;
    if (job.role && failSecond) return L::WORK_FAILED;
    memset(job.output.poses, 0, job.count * sizeof(*job.output.poses));
    job.output.poses[0].x[2] = job.role ? 19 : 11;
    job.output.segments[0] = {0, job.count, 240, 300, 3, 6, 3, 255, 0, 0, 0};
    out = {job.output.poses, job.output.segments, nullptr, job.count, 1, 0};
    return L::WORK_DONE;
}
void cancel(void *job) {
    ++retiring;
    static_cast<Reader *>(job)->cancelled = true;
}
L::Control callbacks{&result, banks, ready, start, poll, cancel};

void clear() {
    assert(!activeReaders);
    calls = retiring = peakReaders = 0;
    starts[0] = starts[1] = 0;
    failSecond = pbProtected = false;
    canRead = true;
    reset(result);
    destination[0][0].x[2] = 101;
    destination[1][0].x[2] = 102;
    memset(stage + L::kTransferBytes, 0x6e, 32);
}
void intact() {
    assert(!GhostComparisonHandoff::ready(result, 0));
    assert(destination[0][0].x[2] == 101 && destination[1][0].x[2] == 102);
}
L::Result finish(L::Load &load) {
    for (unsigned i = 0; i < 130; ++i) {
        const auto status = L::poll(load);
        if (status != L::PENDING) {
            assert(!L::active(load) && !activeReaders);
            for (unsigned j = L::kTransferBytes; j < sizeof(stage); ++j) assert(stage[j] == 0x6e);
            return status;
        }
    }
    assert(false);
    return L::PENDING;
}

void verify() {
    L::Load load{};
    unsigned char a[256], b[256];
    manifest(a, 81, 220, 250, SUSAMUNE_SPLIT_STATS_SCHEMA_HASH, 43);
    manifest(b, 82, 220, 0, 0, 0);
    auto begin = [&](unsigned fixed) { return L::begin(load, callbacks, {a, false}, {b, true}, game,
                                                       stage, L::kTransferBytes, fixed); };
    const auto hashA = MsTraceHash(2166136261u, a, sizeof(a));
    const auto hashB = MsTraceHash(2166136261u, b, sizeof(b));
    constexpr unsigned max = SUSAMUNE_GHOST_MAX_SAMPLE_COUNT;
    clear();
    required[0] = required[1] = max;
    assert(!L::begin(load, callbacks, {a, false}, {b, true}, game, stage, L::kTransferBytes + 1, 2048));
    assert(begin(2048));
    assert(L::poll(load) == L::PENDING);
    for (unsigned i = 0; i < 3; ++i) assert(L::poll(load) == L::PENDING);
    assert(calls == 1 && activeReaders == 0);
    intact();
    assert(finish(load) == L::LOADED && calls == 2 && peakReaders == 1);
    assert(starts[0] == max && starts[1] == max);
    assert(destination[0][0].x[2] == 11 && destination[1][0].x[2] == 19);
    GhostComparison::Session visual{};
    GhostComparison::Scene scene{};
    GhostComparison::Sample projection{};
    GhostVisualProvider::Frame frame{};
    assert(GhostComparison::begin(visual, result, game));
    assert(GhostComparison::step(visual, 20) && GhostComparison::target(visual, scene));
    assert(GhostComparison::sample(visual, 1, scene, projection));
    assert(Ghost::renderComparedPose(projection, frame) && frame.visual.visible);

    clear();
    assert(!GhostComparison::active(visual));
    required[0] = required[1] = 2;
    failSecond = true;
    assert(begin(0x85000) && finish(load) == L::SOURCE);
    intact();

    clear();
    assert(begin(0x85000));
    for (unsigned i = 0; i < 5; ++i) assert(L::poll(load) == L::PENDING);
    assert(calls == 2 && activeReaders == 1);
    void *const originalWork = load.owner;
    load.owner = reinterpret_cast<void *>(1);
    L::cancel(load);
    L::cancel(load);
    assert(!retiring && L::poll(load, false) == L::PENDING && !retiring);
    assert(L::active(load) && activeReaders == 1);
    load.owner = originalWork;
    assert(L::poll(load) == L::PENDING && retiring == 1 && L::active(load));
    assert(finish(load) == L::CANCELLED);
    intact();

    clear();
    pbProtected = true;
    assert(!begin(0x85000));
    pbProtected = false;
    assert(begin(0x85000));
    pbProtected = true;
    assert(finish(load) == L::OWNERSHIP);
    intact();

    clear();
    required[0] = required[1] = max;
    assert(begin(0x85000) && finish(load) == L::CAPACITY);
    assert(0 < starts[1] && starts[1] < max);
    intact();
    clear();
    required[0] = 2;
    assert(begin(0x85000) && finish(load) == L::LOADED);
    assert(starts[1] == max);
    assert(MsTraceHash(2166136261u, a, sizeof(a)) == hashA);
    assert(MsTraceHash(2166136261u, b, sizeof(b)) == hashB);
    puts("Compare loader: preserves target on failure, drains file 2, rechecks PB, respects platform span, and renders committed runner 2");
}
}


int main() {
    Pair p{};
    SusamuneGhostPoseSample a[4]{}, b[4]{}, scratch[4]{};
    SusamuneGhostSegment x[2]{}, y[2]{}, route[2]{};
    SusamuneGhostAttachmentDescriptor attachment[1]{};
    unsigned char m[256];
    unsigned split = 0;
    Projection::Storage banks[] = {{a, x, 4, 2}, {b, y, 4, 2}};
    Projection::Track checked{scratch, route, attachment, 4, 2, 1};
    route[0] = {0, 2, 40, 70, 3, 6, 3, 255, 0, 0, 0};
    route[1] = {2, 2, 80, 140, 3, 7, 2, 6, 1, 0, 0};
    scratch[0].deltaQf = 3;
    scratch[1].deltaQf = 30;
    scratch[1].x[2] = 64;
    scratch[3].deltaQf = 60;
    const auto hash = MsTraceHash(2166136261u, reinterpret_cast<const unsigned char *>(scratch), sizeof(scratch));
    assert(!begin(p, banks[0], banks[0]));
    assert(!begin(p, banks[0], {b, x, 4, 2}));
    assert(begin(p, banks[0], banks[1]));
    assert(!begin(p, banks[0], banks[1]));
    manifest(m, 1, 40, 90, SUSAMUNE_SPLIT_STATS_SCHEMA_HASH, 43);
    assert(!accept(p, checked, m, sizeof(m), SUSAMUNE_GHOST_GAME_ID_PAL));
    assert(!accept(p, {b, route, attachment, 4, 2, 1}, m, sizeof(m), game));
    m[120] ^= 1;
    assert(!accept(p, checked, m, sizeof(m), game));
    m[120] ^= 1;
    assert(accept(p, checked, m, sizeof(m), game));
    assert(!ready(p, 0) && !ready(p, 1));
    assert(!accept(p, checked, m, sizeof(m), game));
    manifest(m, 2, 60, 115, SUSAMUNE_SPLIT_STATS_SCHEMA_HASH, 43);
    MsRecordingPut(m + 32, SUSAMUNE_GHOST_GAME_ID_PAL);
    m[37] = SUSAMUNE_GHOST_REGION_PAL;
    MsRecordingPut(m + 12, MsRecordingCrc(m));
    assert(Projection::validManifest(m, sizeof(m), SUSAMUNE_GHOST_GAME_ID_PAL));
    assert(!accept(p, checked, m, sizeof(m), SUSAMUNE_GHOST_GAME_ID_PAL));

    manifest(m, 2, 60, 115, SUSAMUNE_SPLIT_STATS_SCHEMA_HASH, 43);
    const auto secondManifestHash = MsTraceHash(2166136261u, m, sizeof(m));
    route[0].routeEpisode = 4;
    assert(!accept(p, checked, m, sizeof(m), game));
    route[0].routeEpisode = 3;
    route[0].startQf += 20;
    route[0].endQf += 20;
    route[1].startQf += 20;
    route[1].endQf += 20;
    scratch[0].deltaQf = 7;
    scratch[1].x[2] = 128;
    assert(accept(p, checked, m, sizeof(m), game));
    assert(ready(p, 0) && ready(p, 1) && !ready(p, 2));
    Pair alias{};
    assert(!publish(alias, banks[0], banks[1], p));
    assert(!ready(alias, 0));
    assert(a[0].deltaQf == 3 && b[0].deltaQf == 7 && scratch[0].deltaQf == 7);
    assert(secondManifestHash == MsTraceHash(2166136261u, m, sizeof(m)));
    assert(matchSplit(p, 0, split) && split == 115);
    assert(!matchSplit(p, 1, split));
    namespace C = GhostComparison;
    C::Session comparison{};
    C::Scene scene{};
    C::Sample first{}, second{};
    assert(!C::begin(comparison, p, SUSAMUNE_GHOST_GAME_ID_PAL));
    assert(C::begin(comparison, p, game) && C::target(comparison, scene));
    assert(scene.segment == 0 && scene.route.scene == 0x0603);
    assert(C::sample(comparison, 0, scene, first) && first.qf == 40);
    assert(C::sample(comparison, 1, scene, second) && second.qf == 60);
    assert(first.cursor != second.cursor && first.bank != second.bank);
    assert(C::step(comparison, 15));
    GhostVisualProvider::Frame frameA{}, frameB{};
    assert(C::sample(comparison, 0, scene, first) && Ghost::renderComparedPose(first, frameA));
    assert(C::sample(comparison, 1, scene, second) && Ghost::renderComparedPose(second, frameB));
    assert(frameA.visual.visible && !frameA.hasInput && frameA.visual.visualQf == 55);
    assert(frameB.visual.visible && !frameB.hasInput && frameB.visual.visualQf == 75);
    assert(frameA.visual.x == 32.0f / SUSAMUNE_GHOST_POSITION_SCALE);
    assert(frameB.visual.x == 64.0f / SUSAMUNE_GHOST_POSITION_SCALE);
    assert(C::step(comparison, 20) && C::target(comparison, scene));
    assert(scene.segment == 0 && !C::sample(comparison, 0, scene, first) && !C::sample(comparison, 1, scene, second));
    const auto oldScene = scene;
    assert(C::alignSplit(comparison, 0) && C::target(comparison, scene));
    assert(scene.segment == 1 && scene.route.scene == 0x0702);
    assert(!C::sample(comparison, 0, oldScene, first));
    auto wrongScene = scene;
    ++wrongScene.route.variant;
    assert(!C::sample(comparison, 0, wrongScene, first));
    assert(C::sample(comparison, 0, scene, first) && first.qf == 90);
    assert(C::sample(comparison, 1, scene, second) && second.qf == 115);
    assert(first.cursor->pose == 2 && second.cursor->pose == 2);
    assert(C::step(comparison, -24) && C::target(comparison, scene) && scene.segment == 0);
    assert(C::sample(comparison, 0, scene, first) && first.qf == 66);
    assert(!C::sample(comparison, 1, scene, second));
    assert(C::step(comparison, 24) && C::target(comparison, scene) && scene.segment == 1);
    assert(C::step(comparison, 20));
    assert(C::sample(comparison, 0, scene, first) && first.qf == 110);
    first.cursor->qf = first.qf;
    first.cursor->pose = 3;
    assert(C::step(comparison, -18) && C::sample(comparison, 0, scene, first));
    assert(first.qf == 92 && first.cursor->pose == 2);
    assert(C::alignElapsed(comparison) && C::sample(comparison, 1, scene, second) && second.qf == 112);
    assert(C::step(comparison, INT_MIN) && C::target(comparison, scene) && scene.segment == 0);
    assert(C::sample(comparison, 0, scene, first) && first.qf == 40);
    assert(C::step(comparison, INT_MAX) && C::target(comparison, scene) && scene.segment == 1);
    assert(C::sample(comparison, 0, scene, first) && first.qf == 140);
    testNativeRewind(p);
    testNativeControls(p);
    testNativeFocus(p);
    scratch[0].deltaQf = 3;
    scratch[1].x[2] = 64;
    assert(hash == MsTraceHash(2166136261u, reinterpret_cast<const unsigned char *>(scratch), sizeof(scratch)));
    reset(p);
    assert(!ready(p, 0) && !ready(p, 1));
    assert(!C::active(comparison) && !C::target(comparison, scene));

    assert(begin(p, banks[1], banks[0]));
    manifest(m, 3, 60, 100, SUSAMUNE_SPLIT_STATS_SCHEMA_HASH, 43);
    assert(accept(p, checked, m, sizeof(m), game));
    reset(p);
    assert(!ready(p, 0) && !ready(p, 1));
    assert(begin(p, banks[0], banks[1]));
    manifest(m, 4, 60, 100, SUSAMUNE_SPLIT_STATS_SCHEMA_HASH, 43);
    assert(accept(p, checked, m, sizeof(m), game));
    manifest(m, 5, 60, 0, 0, 0);
    assert(accept(p, checked, m, sizeof(m), game));
    assert(ready(p, 1)->splitCount == 0 && !matchSplit(p, 0, split));
    assert(!C::active(comparison) && !C::sample(comparison, 0, scene, first));
    assert(C::begin(comparison, p, game) && !C::alignSplit(comparison, 0));
    assert(C::target(comparison, scene));
    assert(C::sample(comparison, 1, scene, second) && second.qf == 60);
    C::stop(comparison);
    assert(!C::active(comparison) && ready(p, 1));
    reset(p);
    assert(begin(p, banks[0], banks[1]));
    manifest(m, 6, 60, 100, SUSAMUNE_SPLIT_STATS_SCHEMA_HASH, 43);
    assert(accept(p, checked, m, sizeof(m), game));
    manifest(m, 7, 60, 100, SUSAMUNE_SPLIT_STATS_SCHEMA_HASH + 1, 43);
    assert(accept(p, checked, m, sizeof(m), game));
    assert(!matchSplit(p, 0, split));
    reset(p);
    assert(begin(p, banks[0], banks[1]));
    manifest(m, 8, 60, 100, SUSAMUNE_SPLIT_STATS_SCHEMA_HASH, 43);
    assert(accept(p, checked, m, sizeof(m), game));
    manifest(m, 9, 60, 85, SUSAMUNE_SPLIT_STATS_SCHEMA_HASH, 43);
    assert(accept(p, checked, m, sizeof(m), game));
    assert(!matchSplit(p, 0, split));
    puts("Watch 2: distinct banks, serial commit, split/elapsed clocks, reverse seek, scene gating and clean reset passed");
    LoadTest::verify();
}
