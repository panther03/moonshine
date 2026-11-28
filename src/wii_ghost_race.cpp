#include "susamune/wii_ghost_race.hxx"

#if MOONSHINE_GHOST_TRACE && !IS_EMULATOR
#include "susamune/ghost_race_work_budget.hxx"
#include "susamune/ghost_recording_manifest.h"

namespace WiiGhostRace {
namespace {
namespace L = GhostTraceLogical;
namespace D = GhostTraceDecode;
namespace P = GhostTraceRaceProjection;
using Address = GhostArena::Address;
constexpr unsigned kReadBudget = 4;
constexpr unsigned kProjectionCapabilities = MS_TRACE_HAS_STAGE_START | MS_TRACE_HAS_VISUAL;

struct Range { const void *data; unsigned bytes; };
bool separate(Range a, Range b) {
    const auto x = reinterpret_cast<Address>(a.data);
    const auto y = reinterpret_cast<Address>(b.data);
    return x && y && a.bytes && b.bytes && a.bytes <= ~x && b.bytes <= ~y &&
           !GhostArena::overlaps(x, a.bytes, y, b.bytes);
}

bool outside(Range span, const Controls &control, Range manifest) {
    const auto &arena = *control.transport.arena;
    const Range reserved[] = {
        {&control.logical, sizeof(control.logical)}, {&control.plan, sizeof(control.plan)},
        {&control.maps, sizeof(control.maps)}, {&control.physical, sizeof(control.physical)},
        {&control.transport, sizeof(control.transport)}, {&arena, sizeof(arena)},
        {const_cast<const MsTraceBranchMailbox *>(control.maps.hooks.mailbox), sizeof(MsTraceBranchMailbox)},
        {const_cast<const MsTraceLookup *>(control.maps.hooks.result), sizeof(MsTraceLookup)}, manifest};
    for (const auto &area : reserved) if (!separate(span, area)) return false;
    for (unsigned i = 0; i < arena.banks; ++i)
        if (!separate(span, {arena.bank[i].data, arena.bank[i].bytes})) return false;
    return true;
}

bool same(const MsTraceFileIdentity &found, const MsTraceFileIdentity &expected) {
    // The manifest binds the exact header and footer. The reader validates their layout and chunks.
    return found.game == expected.game && found.capabilities == expected.capabilities &&
           found.bytes == expected.bytes && found.chunks == expected.chunks &&
           found.headerHash == expected.headerHash && found.footerHash == expected.footerHash;
}
}

bool Job::begin(const void *manifest, unsigned bytes, unsigned targetGame,
                unsigned char (*parentArea)(unsigned char), const P::Storage &storage,
                const Controls &control, bool imported) {
    if (source) return false;
    const auto *descriptor = static_cast<const unsigned char *>(manifest);
    if (!P::validManifest(descriptor, bytes, targetGame) ||
        storage.poseCapacity > SUSAMUNE_GHOST_MAX_SAMPLE_COUNT ||
        storage.segmentCapacity > SUSAMUNE_GHOST_V4_MAX_SEGMENTS ||
        !control.transport.arena || !GhostArena::configured(*control.transport.arena)) {
        retire(FAILED, INVALID_REQUEST);
        return false;
    }
    const Range input = {descriptor, bytes};
    if (!outside({this, sizeof(*this)}, control, input) ||
        !outside({storage.poses, storage.poseCapacity * unsigned(sizeof(*storage.poses))}, control, input) ||
        !outside({storage.segments, storage.segmentCapacity * unsigned(sizeof(*storage.segments))}, control, input) ||
        !P::begin(projection, {targetGame, targetGame, imported ? 0u : MsRecordingWord(descriptor + 56),
                              imported ? SUSAMUNE_GHOST_QF_MAX : MsRecordingWord(descriptor + 60),
                              parentArea, imported}, storage)) {
        retire(FAILED, INVALID_REQUEST);
        return false;
    }

    const auto prior = L::status(control.logical);
    if ((prior.phase != L::CLOSED && prior.phase != L::FAILED) || prior.pending || prior.borrowed ||
        control.maps.phase != GhostTraceBranchIo::IDLE || control.physical.transport) {
        retire(FAILED, SOURCE_BUSY);
        return false;
    }
    const GhostTraceIo::File file = {MsRecordingWord(descriptor + 16),
        MsRecordingWord(descriptor + 20), unsigned(descriptor[37]) + 1};
    expected = {0, targetGame, 0, MsRecordingWord(descriptor + 24), MsRecordingWord(descriptor + 224),
                MsRecordingWord(descriptor + 228), MsRecordingWord(descriptor + 232),
                MsRecordingWord(descriptor + 236)};
    sourceFlags = MsRecordingWord(descriptor + 28);
    // The pose projector refuses continuations. A single resolved file is sufficient.
    const L::Plan plan = {&control.plan, 1, nullptr, 0, 0};
    if (!L::open(control.logical, plan, control.maps, control.physical, control.transport, 0,
                file, targetGame, kProjectionCapabilities)) {
        retire(FAILED, SOURCE_BUSY);
        return false;
    }
    source = &control.logical;
    ticket = failureDetail = 0;
    failure = NONE;
    identityChecked = false;
    current = READING;
    return true;
}

Phase Job::retire(Phase next, Error reason, unsigned detail) {
    terminal = next;
    failure = reason;
    failureDetail = detail;
    if (next != READY) projection = {};
    if (!source) return current = next;
    current = RETIRING;
    return drain();
}

Phase Job::drain() {
    if (ticket) {
        if (!L::releaseEvent(*source, ticket)) return RETIRING;
        ticket = 0;
    }
    if (!L::close(*source)) {
        L::poll(*source, kReadBudget);
        return RETIRING;
    }
    source = nullptr;
    return current = terminal;
}

Phase Job::poll() {
    if (current == RETIRING) return drain();
    if (current != READING) return current;

    const GhostRaceWorkBudget budget;
    const auto phase = L::poll(*source, kReadBudget);
    if (phase == L::FAILED) {
        const auto info = L::status(*source);
        if (info.error == L::CAPACITY && info.segments == 1)
            return retire(FAILED, PROJECTION_ERROR, P::CONTINUATION);
        return retire(FAILED, BAD_SOURCE, info.error);
    }
    if (!identityChecked && source->plan.count) {
        if (!same(source->plan.segments[0].identity, expected)) return retire(FAILED, BAD_SOURCE, L::IDENTITY);
        identityChecked = true;
    }

    if (budget.expired()) return current;
    for (unsigned i = 0; i < budget.eventLimit; ++i) {
        D::Event event;
        unsigned nextTicket = 0;
        const auto state = L::nextEvent(*source, event, nextTicket);
        if (state == L::WAIT) return current;
        if (state == L::END) {
            if (!identityChecked || (L::runFlags(*source) & ~sourceFlags))
                return retire(FAILED, BAD_SOURCE, L::IDENTITY);
            if (!P::finish(projection, true)) return retire(FAILED, PROJECTION_ERROR, projection.error);
            return retire(READY);
        }
        if (state != L::EVENT && state != L::BOUNDARY)
            return retire(FAILED, BAD_SOURCE, L::status(*source).error);
        ticket = nextTicket;
        const bool accepted = P::feed(projection, event);
        if (!L::releaseEvent(*source, ticket)) return retire(FAILED, BAD_SOURCE);
        ticket = 0;
        if (!accepted) return retire(FAILED, PROJECTION_ERROR, projection.error);
        if ((i & 31u) == 31u && budget.expired()) return current;
    }
    return current;
}

void Job::cancel() {
    if (current == READING || (current == RETIRING && terminal == READY)) retire(CANCELLED);
}

bool Job::result(P::Track &out) const {
    out = {};
    return current == READY && P::result(projection, out);
}

}
#endif
