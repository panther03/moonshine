#include "susamune/ghost_comparison.hxx"

namespace GhostComparison {
namespace {
void rebase(Session &s, unsigned a, unsigned b) {
    s.anchor[0] = a;
    s.anchor[1] = b;
    const auto *tracks = s.pair->track;
    const int beginA = int(tracks[0].startQf) - int(a);
    const int beginB = int(tracks[1].startQf) - int(b);
    const int endA = int(tracks[0].endQf) - int(a);
    const int endB = int(tracks[1].endQf) - int(b);
    s.firstQf = beginA < beginB ? beginA : beginB;
    s.lastQf = endA > endB ? endA : endB;
    s.relativeQf = 0;
    s.cursor[0].segment = s.cursor[1].segment = ~0u;
}

void seek(Session &s, long long qf) {
    if (qf < s.firstQf) qf = s.firstQf;
    if (qf > s.lastQf) qf = s.lastQf;
    s.relativeQf = static_cast<int>(qf);
}
}

bool active(const Session &s) {
    return s.pair && s.generation && s.generation == s.pair->generation &&
        s.pair->phase == Handoff::READY;
}

bool begin(Session &s, const Handoff::Pair &pair, unsigned game) {
    if (active(s) || !Handoff::ready(pair, 0) || !game || pair.game != game) return false;
    s.pair = &pair;
    s.generation = pair.generation;
    rebase(s, pair.track[0].startQf, pair.track[1].startQf);
    return true;
}

void stop(Session &s) { s.pair = nullptr; }

bool step(Session &s, int deltaQf) {
    if (!active(s)) return false;
    seek(s, static_cast<long long>(s.relativeQf) + deltaQf);
    return true;
}

bool alignSplit(Session &s, unsigned primarySplit) {
    unsigned b;
    if (!active(s) || !Handoff::matchSplit(*s.pair, primarySplit, b)) return false;
    rebase(s, s.pair->track[0].splits[primarySplit].qf, b);
    return true;
}

bool alignElapsed(Session &s) {
    if (!active(s)) return false;
    const auto *tracks = s.pair->track;
    const auto elapsed = static_cast<long long>(s.anchor[0]) + s.relativeQf - tracks[0].startQf;
    rebase(s, tracks[0].startQf, tracks[1].startQf);
    seek(s, elapsed);
    return true;
}

bool target(const Session &s, Scene &out) {
    if (!active(s)) return false;
    const auto qf = static_cast<long long>(s.anchor[0]) + s.relativeQf;
    const auto *segments = s.pair->bank[0].segments;
    unsigned index = s.pair->track[0].segmentCount - 1;
    while (index && qf < segments[index].startQf) --index;
    const auto &route = segments[index];
    out = {{static_cast<unsigned short>(route.routeArea << 8 | route.routeEpisode),
            route.routeParentArea, route.routeFlags, route.routeVariant}, s.pair->game, index};
    return true;
}

bool sample(Session &s, unsigned runner, const Scene &loaded, Sample &out) {
    Scene desired;
    if (runner >= 2 || !target(s, desired) || loaded.game != desired.game ||
        loaded.segment != desired.segment || loaded.route.scene != desired.route.scene ||
        loaded.route.parent != desired.route.parent || loaded.route.flags != desired.route.flags ||
        loaded.route.variant != desired.route.variant) return false;
    const auto &bank = s.pair->bank[runner];
    const auto &track = s.pair->track[runner];
    if (desired.segment >= track.segmentCount) return false;
    const auto &segment = bank.segments[desired.segment];
    const auto qf = static_cast<long long>(s.anchor[runner]) + s.relativeQf;
    // A later segment owns a shared boundary, even if the background is still on the preceding segment.
    if (qf < segment.startQf || qf > segment.endQf ||
        (desired.segment + 1 < track.segmentCount && qf >= bank.segments[desired.segment + 1].startQf))
        return false;
    auto &cursor = s.cursor[runner];
    if (cursor.segment != desired.segment || cursor.qf > qf)
        cursor = {desired.segment, segment.firstSample, static_cast<int>(segment.startQf)};
    out = {&bank, &track, &cursor, desired.segment, static_cast<int>(qf)};
    return true;
}
}
