#include "susamune/ghost_trace_race_projection.hxx"
#include "susamune/ghost_trace_initial_flags.hxx"
#include "susamune/ghost_arena.hxx"
#include "susamune/ghost_simulation.hxx"
#include "susamune/ghost_recording_manifest.h"
#include "susamune/ghost_trace.h"

namespace GhostTraceRaceProjection {
namespace {
namespace D = GhostTraceDecode;

bool fail(Builder &b, Error error) {
    b.error = error;
    b.active = false;
    return false;
}

bool overlap(const void *a, unsigned aBytes, const void *b, unsigned bBytes) {
    return GhostArena::overlaps(reinterpret_cast<GhostArena::Address>(a), aBytes,
                               reinterpret_cast<GhostArena::Address>(b), bBytes);
}

void write24(unsigned char *out, unsigned value) {
    out[0] = static_cast<unsigned char>(value >> 16);
    out[1] = static_cast<unsigned char>(value >> 8);
    out[2] = static_cast<unsigned char>(value);
}

bool position(unsigned char *out, float value) {
    unsigned bits;
    __builtin_memcpy(&bits, &value, sizeof(bits));
    if ((bits & 0x7fffffffu) > 0x49742400u) return false;
    const int fixed = static_cast<int>(value * SUSAMUNE_GHOST_POSITION_SCALE);
    write24(out, static_cast<unsigned>(fixed));
    return true;
}

unsigned heldIndex(Builder &b, unsigned id, unsigned name) {
    if (!id && !name) return 0;
    SusamuneGhostAttachmentDescriptor candidate = {{
        static_cast<unsigned char>(id >> 24), static_cast<unsigned char>(id >> 16),
        static_cast<unsigned char>(id >> 8), static_cast<unsigned char>(id)
    }, {static_cast<unsigned char>(name >> 8), static_cast<unsigned char>(name)}};
    for (unsigned i = 0; i < b.attachmentCount; ++i) {
        if (!__builtin_memcmp(&b.attachments[i], &candidate, sizeof(candidate))) return i + 1;
    }
    if (b.attachmentCount == SUSAMUNE_GHOST_V4_ATTACHMENT_DESCRIPTOR_COUNT)
        return SUSAMUNE_GHOST_V4_HELD_UNKNOWN;
    b.attachments[b.attachmentCount++] = candidate;
    return b.attachmentCount;
}

bool flushPose(Builder &b) {
    if (!b.havePending) return true;
    if (b.poseCount == b.storage.poseCapacity) return fail(b, TOO_LONG);
    if (!b.segmentOpen && b.segmentCount == b.storage.segmentCapacity) return fail(b, TOO_COMPLEX);

    const D::Visual &v = b.pending;
    const unsigned qf = static_cast<unsigned>(v.qf);
    const unsigned delta = b.segmentOpen ? qf - b.storage.segments[b.segmentCount - 1].endQf : 0;
    if (delta > 65535u) return fail(b, CLOCK);
    SusamuneGhostPoseSample pose{};
    if (!position(pose.x, v.x) || !position(pose.y, v.y) || !position(pose.z, v.z) ||
        v.animationId > SUSAMUNE_GHOST_ANIMATION_ID_MAX ||
        v.animationPhase > SUSAMUNE_GHOST_ANIMATION_PHASE_MAX ||
        v.yoshi > SUSAMUNE_GHOST_V4_YOSHI_UNKNOWN) return fail(b, ARGUMENT);
    const unsigned held = heldIndex(b, v.heldObjectId, v.heldNameKey);
    if (held == SUSAMUNE_GHOST_V4_HELD_UNKNOWN) return fail(b, TOO_COMPLEX);
    pose.yaw = v.yaw;
    pose.deltaQf = static_cast<unsigned short>(delta);
    const unsigned phase = (unsigned(v.animationPhase) * SUSAMUNE_GHOST_V4_ANIMATION_PHASE_MAX +
                            SUSAMUNE_GHOST_ANIMATION_PHASE_MAX / 2) /
                           SUSAMUNE_GHOST_ANIMATION_PHASE_MAX;
    write24(pose.animation, (unsigned(v.animationId) << 15) |
            (phase << SUSAMUNE_GHOST_V4_ANIMATION_PHASE_SHIFT) |
            (unsigned(v.yoshi) << SUSAMUNE_GHOST_V4_YOSHI_SHIFT) | held);

    if (!b.segmentOpen) {
        const auto area = static_cast<unsigned char>(b.scene >> 8);
        const auto episode = static_cast<unsigned char>(b.scene);
        const auto flags = static_cast<unsigned char>(b.parent == SUSAMUNE_GHOST_ROUTE_PARENT_NONE
            ? 0 : SUSAMUNE_GHOST_ROUTE_INTERNAL_SCENE);
        b.storage.segments[b.segmentCount++] = {b.poseCount, 0, qf, qf, b.variant,
                                               area, episode, b.parent, flags, b.firstSegment ? b.intro : 0u,
                                               b.firstSegment && b.intro ? v.directorTick : 0u};
        b.firstSegment = false;
        b.segmentOpen = true;
    }
    auto &segment = b.storage.segments[b.segmentCount - 1];
    segment.endQf = qf;
    ++segment.sampleCount;
    b.storage.poses[b.poseCount++] = pose;
    b.havePending = false;
    return true;
}

bool closeSegment(Builder &b) {
    if (!flushPose(b)) return false;
    b.segmentOpen = false;
    return true;
}

bool stage(Builder &b, const D::StageStart &event) {
    if (!event.generation || event.generation <= b.generation || event.game != b.source.game ||
        event.current.area > SUSAMUNE_GHOST_ROUTE_AREA_MAX ||
        event.current.episode > SUSAMUNE_GHOST_ROUTE_EPISODE_MAX ||
        event.scene != ((unsigned(event.current.area) << 8) | event.current.episode))
        return fail(b, ROUTE);
    if (!closeSegment(b)) return false;
    b.generation = event.generation;
    b.intro = 0;
    b.introFrame = false;
    b.firstSegment = true;
    b.scene = event.scene;
    b.parent = b.source.parentArea(event.current.area);
    if (b.parent != SUSAMUNE_GHOST_ROUTE_PARENT_NONE && b.parent > SUSAMUNE_GHOST_ROUTE_AREA_MAX)
        return fail(b, ROUTE);
    b.variant = -1;
    if (event.flags & 1u) GhostTraceInitialFlags::parentEpisode(
        b.variant, event.flagBytes, GhostTraceInitialFlags::kImageBytes);
    return true;
}

bool visual(Builder &b, const D::Visual &v) {
    constexpr unsigned pose = 1, clock = 2;
    if (!(v.flags & clock) || !(v.flags & pose) || !v.visible || v.qf < 0)
        return closeSegment(b);
    if (!b.generation || v.generation != b.generation || v.scene != b.scene || b.variant < 0)
        return fail(b, ROUTE);
    const auto rawQf = static_cast<unsigned>(v.qf);
    if (b.haveClock && (v.attempt != b.attempt || rawQf < b.lastQf)) return fail(b, CLOCK);
    if (!b.haveClock) b.firstQf = rawQf;
    const unsigned qf = b.source.relativeClock ? rawQf - b.firstQf : rawQf;
    b.attempt = v.attempt;
    b.lastQf = rawQf;
    b.haveClock = true;
    if (qf < b.source.startQf || qf > b.source.endQf) return closeSegment(b);

    // At one QF, use the final observation; never discard a distinct timed pose.
    if (b.havePending && qf != static_cast<unsigned>(b.pending.qf) && !flushPose(b)) return false;
    b.pending = v;
    b.pending.qf = qf;
    b.havePending = true;
    return true;
}

} // namespace

bool validManifest(const void *manifest, unsigned bytes, unsigned game) {
    const auto *p = static_cast<const unsigned char *>(manifest);
    constexpr unsigned capabilities = MS_TRACE_HAS_STAGE_START | MS_TRACE_HAS_VISUAL;
    return p && bytes == MS_RECORDING_MANIFEST_BYTES &&
           MsRecordingManifestValid(p, bytes, game, p[38]) &&
           (MsRecordingWord(p + 24) & capabilities) == capabilities;
}

bool begin(Builder &b, const Source &source, const Storage &storage) {
    const Source checkedSource = source;
    const Storage checkedStorage = storage;
    b = {};
    if (checkedSource.game != checkedSource.targetGame ||
        (checkedSource.game != SUSAMUNE_GHOST_GAME_ID_JP &&
         checkedSource.game != SUSAMUNE_GHOST_GAME_ID_US &&
         checkedSource.game != SUSAMUNE_GHOST_GAME_ID_PAL)) return fail(b, REGION);
    if (!checkedSource.parentArea ||
        checkedSource.endQf <= checkedSource.startQf ||
        checkedSource.endQf > SUSAMUNE_GHOST_QF_MAX ||
        !checkedStorage.poses || !checkedStorage.segments ||
        checkedStorage.poseCapacity < SUSAMUNE_GHOST_MIN_SAMPLE_COUNT ||
        checkedStorage.poseCapacity > SUSAMUNE_GHOST_MAX_SAMPLE_COUNT ||
        !checkedStorage.segmentCapacity ||
        checkedStorage.segmentCapacity > SUSAMUNE_GHOST_V4_MAX_SEGMENTS) return fail(b, ARGUMENT);
    const unsigned posesBytes = checkedStorage.poseCapacity * sizeof(*checkedStorage.poses);
    const unsigned segmentsBytes = checkedStorage.segmentCapacity * sizeof(*checkedStorage.segments);
    if (overlap(checkedStorage.poses, posesBytes, checkedStorage.segments, segmentsBytes) ||
        overlap(checkedStorage.poses, posesBytes, &b, sizeof(b)) ||
        overlap(checkedStorage.segments, segmentsBytes, &b, sizeof(b))) return fail(b, ARGUMENT);
    b.source = checkedSource;
    b.storage = checkedStorage;
    b.active = true;
    return true;
}

bool feed(Builder &b, const D::Event &event) {
    if (!b.active) return false;
    if (event.type == D::STAGE_START) return stage(b, event.stage);
    if (event.type == D::VISUAL) {
        b.directorTick = event.visual.directorTick;
        return visual(b, event.visual);
    }
    if (b.storage.comparisonTiming) {
        if (event.type == D::SESSION) b.introFast = event.settings[GhostSimulation::STAGE_INTRO_SKIP] != 0;
        if (event.type == D::FRAME) b.introFrame = b.generation && event.frameData.scene == b.scene &&
            event.frameData.directorState == 1 && (event.frameData.flags & 2u);
        if (event.type == D::INPUT && b.introFrame && (event.input.flags & D::kFrameInput) &&
            !(event.input.flags & D::kInputFrozen) && (event.input.valid & 1u)) {
            b.intro |= kIntroRecorded | (b.introFast ? kIntroFast : 0u);
            if (!(b.intro & kIntroTickMask) && (event.input.pad.enabledFrameMeaning & 0x61u) &&
                b.directorTick < kIntroTickMask) b.intro |= b.directorTick + 1u;
        }
    }
    if (event.type == D::CONTINUATION) return fail(b, CONTINUATION);
    return true;
}

bool finish(Builder &b, bool sourceComplete) {
    if (!b.active) return false;
    if (!sourceComplete) return fail(b, SOURCE_INCOMPLETE);
    if (!flushPose(b)) return false;
    if (b.poseCount < SUSAMUNE_GHOST_MIN_SAMPLE_COUNT) return fail(b, NO_POSES);
    b.active = false;
    b.ready = true;
    return true;
}

bool result(const Builder &b, Track &out) {
    out = {};
    if (!b.ready) return false;
    out = {b.storage.poses, b.storage.segments, b.attachments,
           b.poseCount, b.segmentCount, b.attachmentCount};
    return true;
}

}
