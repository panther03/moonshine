#ifndef MOONSHINE_DOLPHIN_TRACE_FILE_H
#define MOONSHINE_DOLPHIN_TRACE_FILE_H
#include "ghost_recording_manifest.h"
#include "ghost_trace_compression.h"
#include "ghost_provenance.h"

#define MS_DOLPHIN_TRACE_NAME_BYTES 23u
#define MS_DOLPHIN_TRACE_PAYLOAD_OFFSET MS_RECORDING_MANIFEST_BYTES
#define MS_DOLPHIN_TRACE_CARD_BLOCK 0x2000u
#define MS_DOLPHIN_TRACE_MAX_BYTES (2043u * MS_DOLPHIN_TRACE_CARD_BLOCK - MS_DOLPHIN_TRACE_PAYLOAD_OFFSET)

static inline int MsDolphinTraceName(char *out, unsigned profile, unsigned nonce, unsigned run) {
    static const char digits[] = "0123456789abcdef";
    if (!out || !SusamuneGhostPersonalProfile(profile) || !nonce || !run) return 0;
    out[0] = 'm';
    out[1] = 's';
    out[2] = '_';
    out[3] = 'p';
    out[4] = (char)('0' + profile);
    out[5] = '_';
    for (unsigned i = 0; i < 8; ++i) {
        unsigned shift = 28 - 4 * i;
        out[6 + i] = digits[(nonce >> shift) & 15];
        out[14 + i] = digits[(run >> shift) & 15];
    }
    out[22] = 0;
    return 1;
}

static inline int MsDolphinTraceImportedName(char *out, unsigned nonce, unsigned run) {
    if (!MsDolphinTraceName(out, 0, nonce, run)) return 0;
    out[3] = 'i';
    out[4] = 'm';
    return 1;
}

static inline int MsDolphinTraceParseName(const char *name, unsigned *profile, unsigned *nonce, unsigned *run) {
    if (!name || !profile || !nonce || !run || name[0] != 'm' || name[1] != 's' ||
        name[2] != '_' || name[3] != 'p' || name[4] < '0' || name[4] > '9' ||
        !SusamuneGhostPersonalProfile((unsigned)(name[4] - '0')) || name[5] != '_') return 0;
    unsigned ids[2] = {0, 0};
    for (unsigned i = 0; i < 16; ++i) {
        unsigned c = (unsigned char)name[6 + i];
        if (c >= '0' && c <= '9') c -= '0';
        else if (c >= 'a' && c <= 'f') c -= 'a' - 10;
        else return 0;
        ids[i / 8] = (ids[i / 8] << 4) | c;
    }
    if (name[22] || !ids[0] || !ids[1]) return 0;
    *profile = (unsigned)(name[4] - '0');
    *nonce = ids[0];
    *run = ids[1];
    return 1;
}

static inline unsigned MsDolphinTraceCardBytes(unsigned bodyBytes) {
    if (bodyBytes < 128 || bodyBytes > MS_DOLPHIN_TRACE_MAX_BYTES) return 0;
    return (MS_DOLPHIN_TRACE_PAYLOAD_OFFSET + bodyBytes + MS_DOLPHIN_TRACE_CARD_BLOCK - 1) &
        ~(MS_DOLPHIN_TRACE_CARD_BLOCK - 1);
}

// The body must be self-contained. The replay reader still checks every chunk.
static inline int MsDolphinTraceMatches(const unsigned char *manifest,
                                       const unsigned char *header,
                                       const unsigned char *footer) {
    if (!manifest || !header || !footer) return 0;
    const unsigned game = MsRecordingWord(manifest + 32);
    const unsigned bytes = MsRecordingWord(manifest + 224);
    const unsigned chunks = MsRecordingWord(manifest + 228);
    const unsigned run = MsRecordingWord(manifest + 20);
    const unsigned capabilities = MsRecordingWord(manifest + 24);
    if (!MsDolphinTraceCardBytes(bytes) || chunks > (bytes - 96) / 32 ||
        !MsRecordingManifestValid(manifest, MS_RECORDING_MANIFEST_BYTES, game, manifest[38])) return 0;

    const unsigned scene = MsRecordingWord(header + 24);
    const unsigned flags = MsRecordingWord(header + 36);
    const unsigned tag = MsRecordingWord(header + 40);
    const unsigned hash = MsRecordingWord(header + 60);
    return MsRecordingWord(header) == MS_TRACE_MAGIC &&
        MsRecordingWord(header + 4) == MS_TRACE_FILE_VERSION &&
        MsRecordingWord(header + 8) == 64 && MsRecordingWord(header + 12) == game &&
        MsRecordingWord(header + 16) == MsRecordingWord(manifest + 16) &&
        MsRecordingWord(header + 20) == run &&
        (scene >> 8) <= SUSAMUNE_GHOST_ROUTE_AREA_MAX &&
        (scene & 255u) <= SUSAMUNE_GHOST_ROUTE_EPISODE_MAX &&
        MsRecordingWord(header + 28) == capabilities &&
        MsRecordingWord(header + 32) == MS_TRACE_BUFFER_BYTES &&
        MsTraceProvenanceValid(flags) && !(flags & ~MsRecordingWord(manifest + 28)) &&
        (tag == MS_TRACE_PROVENANCE_TAG || (!flags && !tag)) &&
        !MsRecordingWord(header + 44) && !MsRecordingWord(header + 48) &&
        !MsRecordingWord(header + 52) && !MsRecordingWord(header + 56) &&
        hash == MsRecordingWord(manifest + 232) && hash == MsTraceHash(2166136261u, header, 60) &&
        MsRecordingWord(footer) == 0x444f4e45u && MsRecordingWord(footer + 4) == run &&
        MsRecordingWord(footer + 8) == chunks && MsRecordingWord(footer + 12) == bytes - 32 &&
        MsRecordingWord(footer + 16) == capabilities &&
        MsTraceHash(2166136261u, footer, 32) == MsRecordingWord(manifest + 236);
}
#endif
