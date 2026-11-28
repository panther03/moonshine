#ifndef MOONSHINE_GHOST_TRACE_SHARE_FILE_H
#define MOONSHINE_GHOST_TRACE_SHARE_FILE_H
#include "ghost_recording_manifest.h"
#include "ghost_trace_checkpoint.h"

#define MS_TRACE_SHARE_RUN_MASK 0xc0000000u
#define MS_TRACE_SHARE_RUN_PREFIX 0x40000000u
#define MS_TRACE_SHARE_TIMING_TAG 0x4d535431u

struct MsTraceSharedFile {
    struct MsTraceFileIdentity file;
    unsigned nonce, run, flags, duration;
};

static inline int MsTraceReadSharedFile(struct MsTraceSharedFile *out, const unsigned char *header,
                                      const unsigned char *footer, unsigned bytes, unsigned game) {
    const unsigned nonce = MsTraceGet(header + 16), run = MsTraceGet(header + 20);
    const unsigned scene = MsTraceGet(header + 24), capabilities = MsTraceGet(header + 28);
    const unsigned flags = MsTraceGet(header + 36), chunks = MsTraceGet(footer + 8);
    if (bytes < 128 || bytes > MS_TRACE_FILE_LIMIT ||
        MsTraceGet(header) != MS_TRACE_MAGIC || MsTraceGet(header + 4) != 3 ||
        MsTraceGet(header + 8) != 64 || MsTraceGet(header + 12) != game || !nonce ||
        (run & MS_TRACE_SHARE_RUN_MASK) != MS_TRACE_SHARE_RUN_PREFIX || run == MS_TRACE_SHARE_RUN_PREFIX ||
        (scene >> 8) > SUSAMUNE_GHOST_ROUTE_AREA_MAX || (scene & 255u) > SUSAMUNE_GHOST_ROUTE_EPISODE_MAX ||
        !(capabilities & MS_TRACE_HAS_VISUAL) || (capabilities & 0xff000000u) ||
        MsTraceGet(header + 32) != MS_TRACE_BUFFER_BYTES || !MsTraceProvenanceValid(flags) ||
        MsTraceGet(header + 40) != MS_TRACE_PROVENANCE_TAG ||
        !MsTraceParentHeaderValid(header) || MsTraceGet(header + 44) ||
        MsTraceGet(header + 60) != MsTraceHash(2166136261u, header, 60) ||
        MsTraceGet(footer) != 0x444f4e45u || MsTraceGet(footer + 4) != run || !chunks ||
        chunks > (bytes - 96) / 32 || MsTraceGet(footer + 12) != bytes - 32 ||
        MsTraceGet(footer + 16) != capabilities)
        return 0;
    const unsigned timing = MsTraceGet(footer + 20), duration = MsTraceGet(footer + 24);
    if (MsTraceGet(footer + 28) || (timing && timing != MS_TRACE_SHARE_TIMING_TAG) ||
        (timing ? !duration || duration > SUSAMUNE_GHOST_QF_MAX : duration != 0))
        return 0;
    out->file.version = 3;
    out->file.game = game;
    out->file.scene = scene;
    out->file.capabilities = capabilities;
    out->file.bytes = bytes;
    out->file.chunks = chunks;
    out->file.headerHash = MsTraceGet(header + 60);
    out->file.footerHash = MsTraceHash(2166136261u, footer, 32);
    out->nonce = nonce;
    out->run = run;
    out->flags = flags;
    out->duration = duration;
    return 1;
}

/* PR79 carried display time only in the suggested filename. */
static inline unsigned MsTraceSharedLegacyDuration(const char *leaf) {
    const char *part = leaf, *end = leaf;
    unsigned long long minutes = 0;
    while (*end && *end != '[') {
        if (*end == '_') part = end + 1;
        ++end;
    }
    unsigned n = (unsigned)(end - part);
    if (*end != '[' || n < 4 || n > 12) return 0;
    while (n > 5) {
        if (*part < '0' || *part > '9') return 0;
        minutes = minutes * 10 + (*part++ - '0');
        --n;
    }
    unsigned remainder = 0;
    while (part < end) {
        if (*part < '0' || *part > '9') return 0;
        remainder = remainder * 10 + (*part++ - '0');
    }
    if (remainder >= 60000u) return 0;
    const unsigned long long qf = ((minutes * 60000u + remainder) * 120u + 1000u) / 1001u;
    return qf <= SUSAMUNE_GHOST_QF_MAX ? (unsigned)qf : 0;
}
#endif
