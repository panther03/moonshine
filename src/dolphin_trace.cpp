#include "susamune/dolphin_trace.hxx"
#if MOONSHINE_GHOST_TRACE && IS_EMULATOR
#include "susamune/ghost_recording_lifecycle.hxx"
#include "susamune/ghost_trace_compression.h"
#include "susamune/ghost_trace_export.h"
#include "susamune/ghost_trace_prepare.h"
#include "susamune/ghost_trace_producer.hxx"
#include "susamune/ghost_trace_continuation.h"
#include "Dolphin/mem.h"
#include "Dolphin/OS.h"

namespace DolphinTrace {
int compressBlock(void *, const unsigned char *, unsigned, unsigned char *);

namespace {
constexpr unsigned kSlotCount = GhostRecordingLifecycle::kDrafts + GhostCheckpoints::kSlots;
constexpr unsigned kNoSlot = kSlotCount;
constexpr unsigned kHashSeed = 2166136261u;
constexpr unsigned kScratch = MS_TRACE_UPPER_PPC + MS_TRACE_PACK_WORK_PHYS - MOONSHINE_GHOST_UPPER_PHYS_BASE;
static_assert(kImageBase >= SUSAMUNE_DOLPHIN_GHOST_MODEL_PPC_BASE + SUSAMUNE_DOLPHIN_GHOST_MODEL_SPAN &&
              kImageBase + kImageCapacity == 0x82000000u, "Dolphin trace images must stay above retail MEM1");
static_assert(MS_TRACE_PACK_BOUND <= MS_TRACE_EXPORT_BUFFER_BYTES, "trace compression output scratch too small");

struct Image {
    unsigned run, offset, bytes;
    bool complete, retired;
    unsigned inheritedChunks;
};
struct Writer {
    Image images[kSlotCount];
    unsigned active, saveRun, game, replayBytes, uploadBytes;
    MsTraceRequest started;
    MsTraceChunk chunk;
    unsigned progress, checksum, chunkOffset;
    struct ForkCopy {
        MsTraceBranch branch;
        unsigned at,chunks,chunkStart,rawLeft;
        int status;
    } fork;
};
static_assert(sizeof(Writer) <= 0xe00u, "Dolphin writer must end before the branch grant");
Writer &w = *reinterpret_cast<Writer *>(MS_TRACE_CONTROL_PPC + MS_TRACE_ARM_OFFSET);
MsTraceMailbox &box = *reinterpret_cast<MsTraceMailbox *>(MS_TRACE_CONTROL_PPC);
MsTracePrepareMailbox &prepare = *reinterpret_cast<MsTracePrepareMailbox *>(MS_TRACE_PREPARE_PPC);
MsTraceFenceInfo &fence = *reinterpret_cast<MsTraceFenceInfo *>(MS_TRACE_CONTROL_PPC + MS_TRACE_FENCE_INFO_OFFSET);
unsigned char *const arena = reinterpret_cast<unsigned char *>(kImageBase);

bool imageMapped() {
#if defined(__powerpc__)
    unsigned upper, lower;
    __asm__ volatile("mfspr %0,540\n mfspr %1,541" : "=r"(upper), "=r"(lower));
    // The model loader widens DBAT2 after the trace mailbox is initialized.
    return upper == 0x810001ffu && lower == 0x01000002u;
#else
    return true;
#endif
}

Image *find(unsigned run) {
    for (auto &image : w.images) if (run && image.run == run) return &image;
    return nullptr;
}
unsigned compact(bool moveImages=true) {
    unsigned used = 0;
    unsigned done = 0;
    for (Image &image : w.images) {
        if (image.retired && image.run != w.saveRun &&
            !GhostTrace::checkpointSourceOwned(box.response.nonce, image.run)) image = {};
    }
    for (unsigned count = 0; count < kSlotCount; ++count) {
        unsigned next = kNoSlot;
        for (unsigned i = 0; i < kSlotCount; ++i) {
            if ((done & (1u << i)) || !w.images[i].run) continue;
            if (next == kNoSlot || w.images[i].offset < w.images[next].offset) next = i;
        }
        if (next == kNoSlot) break;
        Image &image = w.images[next];
        // CARD may still read a completed range between frames.
        if (moveImages && !w.saveRun && !w.replayBytes && image.offset != used) {
            memmove(arena + used, arena + image.offset, image.bytes);
            image.offset = used;
        }
        used = image.offset + image.bytes;
        done |= 1u << next;
    }
    return used;
}
void finishRequest(unsigned sequence, unsigned phase, unsigned error) {
    box.response.ackRequest = sequence;
    box.response.phase = phase;
    box.response.error = error;
}
void fail(unsigned sequence, unsigned error) {
    if (w.active < kSlotCount) w.images[w.active] = {};
    w.active = kNoSlot;
    w.chunk = {};
    finishRequest(sequence, MS_TRACE_FAILED, error);
}
bool append(const void *data, unsigned bytes) {
    Image &image = w.images[w.active];
    if (bytes > kImageCapacity - w.uploadBytes - image.offset - image.bytes) return false;
    memcpy(arena + image.offset + image.bytes, data, bytes);
    image.bytes += bytes;
    box.response.bytes = image.bytes;
    return true;
}
void start(const MsTraceRequest &request) {
    if (w.active != kNoSlot) {
        finishRequest(request.sequence, MS_TRACE_RECORDING, MS_TRACE_BUSY);
        return;
    }
    if (!imageMapped() || w.replayBytes || find(request.run) || request.scene > 0xffffu || request.capabilities >> 24) {
        fail(request.sequence, MS_TRACE_NO_STORAGE);
        return;
    }
    const unsigned used = compact(!GhostTrace::continuationPending());
    for (unsigned i = 0; i < kSlotCount; ++i) {
        if (!w.images[i].run && kImageCapacity - w.uploadBytes - used >= 96) {
            w.active = i;
            w.images[i] = {request.run, used, 0, false};
            break;
        }
    }
    w.started = request;
    box.response.bytes = box.response.ackChunk = 0;
    box.metrics = {};
    if (w.active == kNoSlot) {
        fail(request.sequence, MS_TRACE_LIMIT);
        return;
    }
    unsigned char header[64] = {};
    const unsigned fields[] = {MS_TRACE_MAGIC, MS_TRACE_FILE_VERSION, 64, w.game,
        request.nonce, request.run, request.scene, request.capabilities, MS_TRACE_BUFFER_BYTES};
    for (unsigned i = 0; i < sizeof(fields) / sizeof(fields[0]); ++i) MsTracePut(header + 4 * i, fields[i]);
    MsTracePut(header + 60, MsTraceHash(kHashSeed, header, 60));
    append(header, sizeof(header));
    if (prepare.response.phase == MS_PREP_READY && prepare.response.run == request.run)
        prepare.response.phase = MS_PREP_CONSUMED;
    finishRequest(request.sequence, MS_TRACE_RECORDING, 0);
}
void maintainPreparation() {
    const MsTracePrepareRequest &request = prepare.request;
    MsTracePrepareResponse &response = prepare.response;
    if (!request.sequence || request.sequence == response.ack) return;
    response.ack = request.sequence;
    response.run = request.run;
    response.ownerSequence = request.sequence;
    response.status = 0;
    if (request.magic != MS_TRACE_PREPARE_MAGIC || request.version != MS_TRACE_PREPARE_VERSION ||
        request.bootNonce != box.response.nonce) {
        response.status = MS_PREP_PROTOCOL;
        response.phase = MS_PREP_FAILED;
        return;
    }
    switch (request.operation) {
    case MS_PREP_HELLO: response.phase = MS_PREP_IDLE; break;
    case MS_PREP_FILE: response.phase = MS_PREP_READY; break;
    case MS_PREP_CANCEL: response.phase = MS_PREP_CANCELED; break;
    default: response.status = MS_PREP_PROTOCOL; response.phase = MS_PREP_FAILED; break;
    }
}
bool openChunk(unsigned index, unsigned sequence) {
    const MsTraceChunk &candidate = box.chunks[index];
    if (candidate.sequence != sequence) return false;
    if (candidate.run != w.started.run || !candidate.bytes || candidate.bytes > MS_TRACE_BUFFER_BYTES ||
        candidate.firstFrame > candidate.lastFrame || candidate.reserved[0] || candidate.reserved[1]) {
        fail(box.request.sequence, MS_TRACE_PROTOCOL);
        return false;
    }
    unsigned char chunkHeader[32];
    w.chunkOffset = w.images[w.active].bytes;
    const unsigned header[] = {candidate.run, candidate.sequence + w.images[w.active].inheritedChunks, candidate.bytes, candidate.checksum,
        candidate.firstFrame, candidate.lastFrame, 1, MS_TRACE_PACK_BLOCK};
    for (unsigned i = 0; i < 8; ++i) MsTracePut(chunkHeader + i * 4, header[i]);
    if (!append(chunkHeader, sizeof(chunkHeader))) {
        fail(box.request.sequence, MS_TRACE_LIMIT);
        return false;
    }
    w.chunk = candidate;
    w.progress = 0;
    w.checksum = kHashSeed;
    return true;
}
bool writeBlock(unsigned index) {
    const auto *source = reinterpret_cast<const unsigned char *>(index ? MS_TRACE_BUFFER1_PPC : MS_TRACE_BUFFER0_PPC) + w.progress;
    unsigned bytes = w.chunk.bytes - w.progress;
    if (bytes > MS_TRACE_PACK_BLOCK) bytes = MS_TRACE_PACK_BLOCK;
    auto *packed = reinterpret_cast<unsigned char *>(MS_TRACE_EXPORT_BUFFER_PPC);
    const int compressed = compressBlock(reinterpret_cast<void *>(kScratch), source, bytes, packed);
    const bool usePacked = compressed > 0 && static_cast<unsigned>(compressed) < bytes;
    const unsigned stored = usePacked ? static_cast<unsigned>(compressed) : bytes;
    unsigned char blockHeader[8];
    MsTracePut(blockHeader, bytes);
    MsTracePut(blockHeader + 4, stored | (usePacked ? 0x80000000u : 0));
    if (!append(blockHeader, sizeof(blockHeader)) || !append(usePacked ? packed : source, stored)) {
        fail(box.request.sequence, MS_TRACE_LIMIT);
        return false;
    }
    w.checksum = MsTraceHash(w.checksum, source, bytes);
    w.progress += bytes;
    ++box.metrics.reserved[3];
    if (w.progress == w.chunk.bytes) {
        if (w.checksum != w.chunk.checksum) {
            fail(box.request.sequence, MS_TRACE_PROTOCOL);
            return false;
        }
        box.response.ackChunk = w.chunk.sequence;
        w.chunk = {};
    }
    return true;
}
void keep(const MsTraceRequest &request) {
    unsigned char footer[32] = {};
    const unsigned fields[] = {0x444f4e45u, request.run, box.response.ackChunk + w.images[w.active].inheritedChunks,
        box.response.bytes, w.started.capabilities, 0, 0, box.metrics.reserved[3]};
    for (unsigned i = 0; i < 8; ++i) MsTracePut(footer + i * 4, fields[i]);
    if (!append(footer, sizeof(footer))) {
        fail(request.sequence, MS_TRACE_LIMIT);
        return;
    }
    w.images[w.active].complete = true;
    w.images[w.active].retired = GhostTrace::continuationPending();
    w.active = kNoSlot;
    finishRequest(request.sequence, MS_TRACE_SAVED, 0);
}
}

bool init() {
    if (*reinterpret_cast<volatile const unsigned *>(0x80000028u) != 0x02000000u ||
        *reinterpret_cast<volatile const unsigned *>(0x800000f0u) != 0x01800000u) return false;
    const u64 time = __OSGetSystemTime();
    const unsigned nonce = static_cast<unsigned>(time ^ (time >> 32)) | 1u;
    w = {};
    w.active = kNoSlot;
    w.game = *reinterpret_cast<volatile const unsigned *>(0x80000000u);
    box = {};
    box.response = {MS_TRACE_MAGIC, MS_TRACE_VERSION, nonce, 0, MS_TRACE_IDLE, 0, 0, 0};
    prepare = {};
    prepare.response = {MS_TRACE_PREPARE_MAGIC, MS_TRACE_PREPARE_VERSION, nonce, 0, MS_PREP_IDLE, 0, 0, 0};
    return true;
}

namespace {int copyForkBlock(unsigned byteBudget);}
void service(unsigned blocks) {
    if (box.response.magic != MS_TRACE_MAGIC) return;
    maintainPreparation();
    const MsTraceRequest request = box.request;
    const bool pending = request.sequence && request.sequence != box.response.ackRequest;
    if(w.fork.branch.run) {
        if(pending && (request.operation==MS_TRACE_DISCARD||request.operation==MS_TRACE_RELEASE||
                         request.operation==MS_TRACE_RETIRE))w.fork={};
        else {
            // Compression can make a source block just a few hundred bytes.
            // Spend this frame's budget on stored bytes, including both headers.
            unsigned bytesLeft = MS_TRACE_PACK_BLOCK + 40;
            for (unsigned i = 0; i < blocks && i < 8 && bytesLeft && !w.fork.status; ++i) {
                const unsigned before = w.fork.at;
                w.fork.status = copyForkBlock(bytesLeft);
                const unsigned copied = w.fork.at - before;
                if (!copied) break;
                bytesLeft -= copied;
            }
            return;
        }
    }
    if (pending) {
        if (request.magic != MS_TRACE_MAGIC || request.version != MS_TRACE_VERSION ||
            request.nonce != box.response.nonce || !request.run) {
            fail(request.sequence, MS_TRACE_PROTOCOL);
            return;
        }
        switch (request.operation) {
        case MS_TRACE_START: start(request); return;
        case MS_TRACE_RETAIN:
            if (w.active >= kSlotCount || request.run != w.started.run) {
                fail(request.sequence, MS_TRACE_BAD_SOURCE);
                return;
            }
            // An in-progress chunk after the last checkpoint is disposable.
            if (w.chunk.sequence) {
                w.images[w.active].bytes = box.response.bytes = w.chunkOffset;
                w.chunk = {};
            }
            keep(request);
            if (Image *image = find(request.run)) image->retired = true;
            return;
        case MS_TRACE_DISCARD: case MS_TRACE_RETIRE: case MS_TRACE_RELEASE:
            if (w.active < kSlotCount) w.images[w.active] = {};
            w.active = kNoSlot;
            w.chunk = {};
            finishRequest(request.sequence, MS_TRACE_DISCARDED, 0);
            return;
        case MS_TRACE_FENCE:
        case MS_TRACE_KEEP:
            if (w.active == kNoSlot || request.run != w.started.run || request.scene < box.response.ackChunk) {
                fail(request.sequence, MS_TRACE_PROTOCOL);
                return;
            }
            break;
        default: fail(request.sequence, MS_TRACE_PROTOCOL); return;
        }
    }
    if (w.active == kNoSlot) return;
    for (unsigned i = 0; i < blocks; ++i) {
        if (pending && box.response.ackChunk == request.scene) break;
        const unsigned sequence = box.response.ackChunk + 1;
        const unsigned bank = (sequence - 1) & 1u;
        if (!w.chunk.sequence && !openChunk(bank, sequence)) break;
        if (!writeBlock(bank)) return;
    }
    if (!pending || box.response.ackChunk != request.scene) return;
    if (request.operation == MS_TRACE_KEEP) {
        keep(request);
        return;
    }
    const Image &image = w.images[w.active];
    if (!request.scene || w.chunkOffset < 64 || w.chunkOffset + 32 > image.bytes) {
        fail(request.sequence, MS_TRACE_BAD_SOURCE);
        return;
    }
    const unsigned char *header = arena + image.offset;
    const unsigned char *chunk = header + w.chunkOffset;
    fence = {request.sequence, image.bytes, w.chunkOffset, MsTraceGet(chunk + 8),
             MsTraceGet(chunk + 12), MsTraceGet(header + 60), {0, 0}};
    DCStoreRange(&fence, sizeof(fence));
    finishRequest(request.sequence, MS_TRACE_RECORDING, 0);
}

const void *readCompleted(unsigned nonce, unsigned run, unsigned bytes) {
    if (nonce != box.response.nonce || w.saveRun) return nullptr;
    Image *image = find(run);
    if (!image || !image->complete || image->bytes != bytes) return nullptr;
    w.saveRun = run;
    return arena + image->offset;
}
void releaseCompleted(unsigned nonce, unsigned run, bool saved) {
    if (!run || nonce != box.response.nonce || run != w.saveRun) return;
    w.saveRun = 0;
    if (saved) discard(nonce, run);
}
bool discard(unsigned nonce, unsigned run) {
    if (nonce != box.response.nonce || run == w.saveRun) return false;
    if (Image *image = find(run)) {
        if (!image->complete) return false;
        if (GhostTrace::checkpointSourceOwned(nonce, run)) image->retired = true;
        else *image = {};
    }
    return true;
}
// CARD files contain the complete replay, so copy only the committed prefix into the new take.
namespace {
int copyForkBlock(unsigned byteBudget) {
    auto &f=w.fork;
    const MsTraceBranch &branch=f.branch;
    const Image *parent=find(branch.parent.run);
    if(!parent||!parent->complete||w.active>=kSlotCount)return -1;
    Image &child=w.images[w.active];
    const unsigned end=branch.fence.fileBytes;
    if(child.run!=branch.run||child.bytes!=64||parent->bytes<96||end>parent->bytes-32||
       child.offset<parent->offset+parent->bytes||end>kImageCapacity-w.uploadBytes-child.offset)return -1;
    const auto *source=arena+parent->offset;
    auto *target=arena+child.offset;
    if(!f.rawLeft){
        if(byteBudget<32)return 0;
        if(f.at>=end||end-f.at<32)return -1;
        const auto *chunk=source+f.at;
        f.rawLeft=MsTraceGet(chunk+8);
        if(MsTraceGet(chunk)!=parent->run||MsTraceGet(chunk+4)!=++f.chunks||!f.rawLeft||
           f.rawLeft>MS_TRACE_BUFFER_BYTES||MsTraceGet(chunk+24)!=1||MsTraceGet(chunk+28)!=MS_TRACE_PACK_BLOCK)return -1;
        f.chunkStart=f.at;
        memcpy(target+f.at,chunk,32);MsTracePut(target+f.at,child.run);f.at+=32;byteBudget-=32;
    }
    if(end-f.at<8)return -1;
    const unsigned n=MsTraceGet(source+f.at),encoded=MsTraceGet(source+f.at+4),bytes=encoded&0x7fffffffu;
    if(!n||n>f.rawLeft||n>MS_TRACE_PACK_BLOCK||!bytes||bytes>n||(!(encoded>>31)&&bytes!=n)||
       bytes>end-f.at-8)return -1;
    if(8+bytes>byteBudget)return 0;
    memcpy(target+f.at,source+f.at,8+bytes);f.rawLeft-=n;f.at+=8+bytes;
    if(f.at!=end)return 0;
    const auto *chunk=source+f.chunkStart;
    if(f.rawLeft||f.chunkStart!=branch.fence.chunkOffset||f.chunks!=parent->inheritedChunks+branch.parent.chunk||
       MsTraceGet(chunk+8)!=branch.parent.recordBytes||MsTraceGet(chunk+12)!=branch.parent.checksum)return -1;
    memcpy(target,source,64);MsTracePut(target+20,child.run);
    MsTracePut(target+36,MsTraceGet(source+36)|MS_TRACE_CONTINUATION_RUN_FLAGS);
    MsTracePut(target+40,MS_TRACE_PROVENANCE_TAG);MsTracePut(target+60,MsTraceHash(kHashSeed,target,60));
    child.bytes=box.response.bytes=end;child.inheritedChunks=f.chunks;
    return 1;
}
}
int forkImage(const MsTraceBranch &branch) {
    auto &f=w.fork;
    if(f.branch.run){
        if(memcmp(&f.branch,&branch,sizeof(branch)))return -1;
        const int result=f.status;if(result)f={};return result;
    }
    if(!MsTraceBranchValid(&branch,MS_TRACE_BRANCH_FORK)||w.active>=kSlotCount||
       branch.nonce!=box.response.nonce||branch.parent.nonce!=branch.nonce||
       branch.game!=w.game||branch.capabilities!=w.started.capabilities)return -1;
    const Image *parent=find(branch.parent.run);
    if(!parent||!parent->complete||parent->bytes<96||MsTraceGet(arena+parent->offset+60)!=branch.fence.headerHash)return -1;
    f.branch=branch;f.at=64;return 0;
}

bool completionHashes(unsigned run, unsigned &chunks, unsigned &headerHash, unsigned &footerHash) {
    const Image *image = find(run);
    if (!image || !image->complete || image->bytes < 96) return false;
    const unsigned char *header = arena + image->offset;
    const unsigned char *footer = header + image->bytes - 32;
    chunks = MsTraceGet(footer + 8);
    headerHash = MsTraceGet(header + 60);
    footerHash = MsTraceHash(kHashSeed, footer, 32);
    return true;
}

void *acquireReplay(unsigned bytes) {
    if (w.active != kNoSlot || w.replayBytes || w.uploadBytes || !bytes || !imageMapped()) return nullptr;
    const unsigned used = compact();
    if (bytes > kImageCapacity - used) return nullptr;
    w.replayBytes = bytes;
    return arena + used;
}
void releaseReplay() { w.replayBytes = 0; }

void *acquireUpload(unsigned bytes) {
    if (w.fork.branch.run || w.replayBytes || w.uploadBytes || !bytes || !imageMapped() || bytes > kImageCapacity - compact()) return nullptr;
    // Recording can continue growing below this fixed upper range.
    w.uploadBytes = bytes;
    return arena + kImageCapacity - bytes;
}

void releaseUpload() { w.uploadBytes = 0; }
}
#endif
