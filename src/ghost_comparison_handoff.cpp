#include "susamune/ghost_comparison_handoff.hxx"
#include "susamune/ghost_recording_manifest.h"
#include "susamune/susamune_cfg.h"

namespace GhostComparisonHandoff {
namespace {
struct Span {
    const void *base;
    unsigned bytes;
};
bool intersects(Span a, Span b) {
    const auto first = reinterpret_cast<__UINTPTR_TYPE__>(a.base);
    const auto second = reinterpret_cast<__UINTPTR_TYPE__>(b.base);
    return first <= second ? second - first < a.bytes : first - second < b.bytes;
}
bool separate(Span a, Span b) {
    const auto first = reinterpret_cast<__UINTPTR_TYPE__>(a.base);
    const auto second = reinterpret_cast<__UINTPTR_TYPE__>(b.base);
    return first && second && a.bytes && b.bytes && a.bytes - 1 <= ~first &&
        b.bytes - 1 <= ~second && !intersects(a, b);
}
Span poses(const Projection::Storage &s) {
    return {s.poses, s.poseCapacity * unsigned(sizeof(*s.poses))};
}
Span segments(const Projection::Storage &s) {
    return {s.segments, s.segmentCapacity * unsigned(sizeof(*s.segments))};
}
bool sameRoute(const SusamuneGhostSegment &a, const SusamuneGhostSegment &b) {
    return a.routeArea == b.routeArea && a.routeEpisode == b.routeEpisode &&
        a.routeVariant == b.routeVariant && a.routeParentArea == b.routeParentArea &&
        a.routeFlags == b.routeFlags;
}
unsigned segmentAt(const SusamuneGhostSegment *segments, unsigned count, unsigned qf) {
    for (unsigned i = count; i; --i) {
        const auto &segment = segments[i - 1];
        if (qf >= segment.startQf) return qf <= segment.endQf ? i - 1 : count;
    }
    return count;
}
}

bool begin(Pair &p, const Projection::Storage &primary, const Projection::Storage &secondary) {
    if (p.phase != EMPTY || p.generation == ~0u) return false;
    const Projection::Storage *storage[] = {&primary, &secondary};
    for (const auto *bank : storage) {
        if (bank->poseCapacity < 2 || bank->poseCapacity > SUSAMUNE_GHOST_MAX_SAMPLE_COUNT ||
            !bank->segmentCapacity || bank->segmentCapacity > SUSAMUNE_GHOST_V4_MAX_SEGMENTS)
            return false;
    }
    const Span banks[] = {poses(primary), segments(primary), poses(secondary), segments(secondary)};
    for (unsigned i = 0; i < 4; ++i) {
        if (!separate(banks[i], {&p, sizeof(p)})) return false;
        for (unsigned j = 0; j < i; ++j) {
            if (!separate(banks[i], banks[j])) return false;
        }
    }
    p.bank[0] = primary;
    p.bank[1] = secondary;
    ++p.generation;
    p.game = 0;
    p.phase = PRIMARY;
    return true;
}

bool accept(Pair &p, const Projection::Track &source, const void *manifest,
            unsigned bytes, unsigned game) {
    if (p.phase != PRIMARY && p.phase != SECONDARY) return false;
    const unsigned runner = p.phase == SECONDARY;
    const auto &bank = p.bank[runner];
    const auto *m = static_cast<const unsigned char *>(manifest);
    if (!m || bytes != MS_RECORDING_MANIFEST_BYTES ||
        !Projection::validManifest(m, bytes, game) ||
        source.poseCount < 2 || source.poseCount > bank.poseCapacity ||
        !source.segmentCount || source.segmentCount > bank.segmentCapacity ||
        source.attachmentCount > SUSAMUNE_GHOST_V4_ATTACHMENT_DESCRIPTOR_COUNT)
        return false;
    const unsigned nonce = MsRecordingWord(m + 16), run = MsRecordingWord(m + 20);
    if (runner && (p.game != game || (p.track[0].nonce == nonce && p.track[0].run == run) ||
                   p.track[0].segmentCount != source.segmentCount)) return false;
    const Span input[] = {
        {source.poses, source.poseCount * unsigned(sizeof(*source.poses))},
        {source.segments, source.segmentCount * unsigned(sizeof(*source.segments))},
        {source.attachments, source.attachmentCount * unsigned(sizeof(*source.attachments))},
        {m, bytes}
    };
    const Span output[] = {poses(p.bank[0]), segments(p.bank[0]), poses(p.bank[1]),
                           segments(p.bank[1]), {&p, sizeof(p)}};
    for (unsigned i = 0; i < 4; ++i) {
        if (i == 2 && !input[i].bytes) continue;
        for (unsigned j = 0; j < 5; ++j) {
            if (i < 2 && j == 2 * runner + i && input[i].base == output[j].base) continue;
            if (!separate(input[i], output[j])) return false;
        }
    }
    if (runner) {
        for (unsigned i = 0; i < source.segmentCount; ++i) {
            if (!sameRoute(p.bank[0].segments[i], source.segments[i])) return false;
        }
    }
    auto &info = p.track[runner];
    info = {};
    info.nonce = nonce;
    info.run = run;
    info.startQf = MsRecordingWord(m + 56);
    info.endQf = MsRecordingWord(m + 60);
    info.runFlags = MsRecordingWord(m + 28);
    info.poseCount = source.poseCount;
    info.segmentCount = source.segmentCount;
    info.profile = m[38];
    info.region = m[37];
    info.splitCount = m[190];
    info.attachmentCount = source.attachmentCount;
    for (unsigned i = 0; i < info.splitCount; ++i) {
        info.splits[i] = {MsRecordingWord(m + 192 + 4 * i), MsRecordingWord(m + 184),
                           static_cast<unsigned short>(MsRecordingHalf(m + 188)),
                           static_cast<unsigned char>(i), 0};
    }
    if (bank.poses != source.poses) __builtin_memcpy(bank.poses, source.poses, input[0].bytes);
    if (bank.segments != source.segments) __builtin_memcpy(bank.segments, source.segments, input[1].bytes);
    if (info.attachmentCount)
        __builtin_memcpy(info.attachments, source.attachments, input[2].bytes);
    p.game = game;
    p.phase = runner ? READY : SECONDARY;
    return true;
}

bool lendSecondaryTail(Pair &p, unsigned total) {
    if (p.phase != SECONDARY ||
        p.bank[1].poses != p.bank[0].poses + p.bank[0].poseCapacity ||
        total < p.track[0].poseCount || total > 2 * SUSAMUNE_GHOST_MAX_SAMPLE_COUNT)
        return false;
    auto a = p.bank[0], b = p.bank[1];
    a.poseCapacity = p.track[0].poseCount;
    b.poses = a.poses + a.poseCapacity;
    b.poseCapacity = total - a.poseCapacity;
    if (b.poseCapacity > SUSAMUNE_GHOST_MAX_SAMPLE_COUNT) b.poseCapacity = SUSAMUNE_GHOST_MAX_SAMPLE_COUNT;
    if (b.poseCapacity < 2 || !separate(poses(b), segments(a)) || !separate(poses(b), segments(b)) ||
        !separate(poses(b), {&p, sizeof(p)}))
        return false;
    p.bank[0] = a;
    p.bank[1] = b;
    return true;
}

bool publish(Pair &destination, const Projection::Storage &a, const Projection::Storage &b,
             const Pair &checked) {
    if (destination.phase != EMPTY || destination.generation == ~0u || !ready(checked, 0) ||
        !separate({&checked, sizeof(checked)}, {&destination, sizeof(destination)})) return false;
    Pair published{};
    if (!begin(published, a, b)) return false;
    const Span output[] = {poses(a), segments(a), poses(b), segments(b), {&destination, sizeof(destination)}};
    for (unsigned runner = 0; runner < 2; ++runner) {
        const auto &in = checked.bank[runner];
        const auto &out = published.bank[runner];
        const auto &info = checked.track[runner];
        if (info.poseCount > out.poseCapacity || info.segmentCount > out.segmentCapacity) return false;
        for (const auto &span : output) {
            if (!separate(poses(in), span) || !separate(segments(in), span)) return false;
            if (span.base != &destination && !separate({&checked, sizeof(checked)}, span)) return false;
        }
        if (!separate({&destination, sizeof(destination)}, poses(out)) ||
            !separate({&destination, sizeof(destination)}, segments(out))) return false;
    }
    for (unsigned runner = 0; runner < 2; ++runner) {
        const auto &in = checked.bank[runner];
        const auto &out = published.bank[runner];
        const auto &info = checked.track[runner];
        __builtin_memcpy(out.poses, in.poses, info.poseCount * sizeof(*in.poses));
        __builtin_memcpy(out.segments, in.segments, info.segmentCount * sizeof(*in.segments));
        published.track[runner] = info;
    }
    published.game = checked.game;
    published.generation = destination.generation + 1;
    published.phase = READY;
    destination = published;
    return true;
}

const Metadata *ready(const Pair &p, unsigned runner) {
    return p.phase == READY && runner < 2 ? &p.track[runner] : nullptr;
}

void reset(Pair &p) { p.phase = EMPTY; }

bool matchSplit(const Pair &p, unsigned primarySplit, unsigned &secondaryQf) {
    if (p.phase != READY || primarySplit >= p.track[0].splitCount) return false;
    const auto &primary = p.track[0];
    const auto &secondary = p.track[1];
    const auto &a = primary.splits[primarySplit];
    const unsigned scene = segmentAt(p.bank[0].segments, primary.segmentCount, a.qf);
    if (a.schema != SUSAMUNE_SPLIT_STATS_SCHEMA_HASH || scene >= primary.segmentCount) return false;
    for (unsigned i = 0; i < secondary.splitCount; ++i) {
        const auto &b = secondary.splits[i];
        if (a.schema == b.schema && a.route == b.route && a.endpoint == b.endpoint &&
            scene == segmentAt(p.bank[1].segments, secondary.segmentCount, b.qf)) {
            secondaryQf = b.qf;
            return true;
        }
    }
    return false;
}
}
