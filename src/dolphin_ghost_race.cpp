#include "susamune/dolphin_ghost_race.hxx"

#if IS_EMULATOR && MOONSHINE_GHOST_TRACE
#include "susamune/dolphin_trace.hxx"
#include "susamune/dolphin_trace_archive.hxx"
#include "susamune/dolphin_trace_file.h"
#include "susamune/ghost_race_work_budget.hxx"
#include "susamune/ghost_trace.h"

namespace DolphinGhostRace {
namespace {
namespace R = GhostTraceReader;
namespace D = GhostTraceDecode;
namespace P = GhostTraceRaceProjection;
constexpr unsigned kReadBudget = 8;
constexpr unsigned kProjectionCapabilities = MS_TRACE_HAS_STAGE_START | MS_TRACE_HAS_VISUAL;

struct Range { const void *data; unsigned bytes; };

bool distinct(const Range *ranges, unsigned count) {
    using Address = __UINTPTR_TYPE__;
    for (unsigned i = 0; i < count; ++i) {
        const auto begin = reinterpret_cast<Address>(ranges[i].data);
        if (!begin || !ranges[i].bytes || ranges[i].bytes > ~begin) return false;
        for (unsigned j = 0; j < i; ++j) {
            const auto other = reinterpret_cast<Address>(ranges[j].data);
            if (begin < other + ranges[j].bytes && other < begin + ranges[i].bytes) return false;
        }
    }
    return true;
}
}

bool Job::begin(const void *manifest, unsigned bytes, unsigned targetGame,
                unsigned char (*parentArea)(unsigned char),
                const P::Storage &storage, const Scratch &scratch, bool imported) {
    if (current == READING || current == PROJECTING || current == CANCELING) return false;
    const auto *descriptor = static_cast<const unsigned char *>(manifest);
    if (!P::validManifest(descriptor, bytes, targetGame)) {
        retire(FAILED, INVALID_REQUEST);
        return false;
    }
    imageBytes = MsRecordingWord(descriptor + 224);
    if (imageBytes > DolphinTrace::kImageCapacity || !MsDolphinTraceCardBytes(imageBytes) ||
        storage.poseCapacity > SUSAMUNE_GHOST_MAX_SAMPLE_COUNT ||
        storage.segmentCapacity > SUSAMUNE_GHOST_V4_MAX_SEGMENTS) {
        retire(FAILED, INVALID_REQUEST);
        return false;
    }
    Range ranges[] = {{this, sizeof(*this)}, {descriptor, bytes},
        {storage.poses, storage.poseCapacity * unsigned(sizeof(*storage.poses))},
        {storage.segments, storage.segmentCapacity * unsigned(sizeof(*storage.segments))},
        {scratch.chunk, scratch.chunkBytes}, {scratch.packed, scratch.packedBytes}, {nullptr, imageBytes}};
    if (!distinct(ranges, 6) ||
        !P::begin(projection, {targetGame, targetGame, imported ? 0u : MsRecordingWord(descriptor + 56),
                              imported ? SUSAMUNE_GHOST_QF_MAX : MsRecordingWord(descriptor + 60),
                              parentArea, imported}, storage) ||
        !R::begin(reader, imageBytes, scratch.chunk, scratch.chunkBytes, scratch.packed, scratch.packedBytes)) {
        retire(FAILED, INVALID_REQUEST);
        return false;
    }
    if (DolphinTraceArchive::busy() ||
        !(image = static_cast<unsigned char *>(DolphinTrace::acquireReplay(imageBytes)))) {
        retire(FAILED, IMAGE_BUSY);
        return false;
    }
    ranges[6].data = image;
    if (!distinct(ranges, 7) ||
        !(imported ? DolphinTraceArchive::beginImported(descriptor, image, imageBytes)
                   : DolphinTraceArchive::begin(descriptor, image, imageBytes))) {
        retire(FAILED, ARCHIVE_ERROR);
        return false;
    }
    sourceFlags = MsRecordingWord(descriptor + 28);
    decoderReady = chunkOpen = false;
    failure = NONE;
    failureDetail = 0;
    current = READING;
    return true;
}

Phase Job::retire(Phase next, Error reason, unsigned detail) {
    if (image) DolphinTrace::releaseReplay();
    image = nullptr;
    imageBytes = 0;
    if (next != READY) projection = {};
    current = next;
    failure = reason;
    failureDetail = detail;
    return current;
}

Phase Job::project() {
    const GhostRaceWorkBudget budget;
    unsigned reads = 0, events = 0;
    while (reads < kReadBudget && events < budget.eventLimit) {
        if (chunkOpen) {
            D::Event event;
            const auto status = D::next(decoder, event);
            if (status == D::FAILED) return retire(FAILED, BAD_SOURCE, decoder.error);
            if (status == D::EVENT) {
                ++events;
                if (!P::feed(projection, event)) return retire(FAILED, PROJECTION_ERROR, projection.error);
                if (!(events & 31u) && budget.expired()) return current;
                continue;
            }
            chunkOpen = false;
            if (!R::releaseChunk(reader)) return retire(FAILED, BAD_SOURCE, reader.error);
        }

        switch (R::status(reader)) {
        case R::FAILED:
            return retire(FAILED, BAD_SOURCE, reader.error);
        case R::COMPLETE:
            if (decoder.runFlags & ~sourceFlags) return retire(FAILED, BAD_SOURCE, decoder.runFlags);
            if (!P::finish(projection, true)) return retire(FAILED, PROJECTION_ERROR, projection.error);
            return retire(READY);
        case R::CHUNK_READY:
            if (!decoderReady) {
                if (!R::sameRegion(reader, projection.source.game) ||
                    !D::begin(decoder, reader.version, reader.game, reader.capabilities, kProjectionCapabilities))
                    return retire(FAILED, BAD_SOURCE, decoder.error);
                decoderReady = true;
            }
            if (!D::pushChunk(decoder, reader.output, reader.chunkBytes))
                return retire(FAILED, BAD_SOURCE, decoder.error);
            chunkOpen = true;
            break;
        case R::NEED_DATA:
            R::Read request;
            if (!R::nextRead(reader, request) || request.offset > imageBytes || request.bytes > imageBytes - request.offset)
                return retire(FAILED, BAD_SOURCE, reader.error);
            __builtin_memcpy(request.destination, image + request.offset, request.bytes);
            ++reads;
            if (!R::acceptRead(reader, request.bytes)) return retire(FAILED, BAD_SOURCE, reader.error);
            if (budget.expired()) return current;
            break;
        }
    }
    return current;
}

Phase Job::poll() {
    if (current == READING || current == CANCELING) {
        const auto status = DolphinTraceArchive::poll();
        if (status == DolphinTraceArchive::PENDING) return current;
        if (current == CANCELING) return retire(CANCELLED);
        if (status != DolphinTraceArchive::READY) return retire(FAILED, ARCHIVE_ERROR);
        current = PROJECTING;
        return current;
    }
    return current == PROJECTING ? project() : current;
}

void Job::cancel() {
    if (current == READING) {
        DolphinTraceArchive::cancel();
        current = CANCELING;
    } else if (current == PROJECTING) retire(CANCELLED);
}

bool Job::result(P::Track &out) const {
    out = {};
    return current == READY && P::result(projection, out);
}

}
#endif
