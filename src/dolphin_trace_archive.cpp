#include "susamune/dolphin_trace_archive.hxx"

#if IS_EMULATOR && MOONSHINE_GHOST_TRACE
#include "susamune/dolphin_files.hxx"
#include "susamune/dolphin_trace_file.h"

namespace DolphinTraceArchive {
namespace {
enum Stage { MANIFEST, BODY, CONFIRM };
constexpr unsigned kReadOffset = MS_TRACE_CONTROL_PPC + 0x3c00u;
constexpr unsigned kReadBytes = 0x400u;
struct Read {
    unsigned char manifest[MS_RECORDING_MANIFEST_BYTES];
    unsigned char observed[MS_RECORDING_MANIFEST_BYTES];
    char name[MS_DOLPHIN_TRACE_NAME_BYTES];
    unsigned char *destination;
    unsigned bytes;
    u32 ticket;
    Stage stage;
    bool canceled;
};
static_assert(kReadOffset >= MS_TRACE_CONTROL_PPC + MS_TRACE_NATIVE_OFFSET + MS_TRACE_NATIVE_BYTES &&
              kReadOffset + kReadBytes <= MS_TRACE_CONTROL_PPC + MS_TRACE_PPC_OFFSET,
              "Dolphin archive read overlaps trace state");
static_assert(sizeof(Read) <= kReadBytes, "Dolphin archive read exceeds its control window");
Read &job = *reinterpret_cast<Read *>(kReadOffset);
bool active;

bool separate(const void *a, unsigned aBytes, const void *b, unsigned bBytes) {
    auto x = reinterpret_cast<__UINTPTR_TYPE__>(a);
    auto y = reinterpret_cast<__UINTPTR_TYPE__>(b);
    return aBytes <= ~x && bBytes <= ~y && (x + aBytes <= y || y + bBytes <= x);
}

Result finish(Result outcome) {
    active = false;
    job.destination = nullptr;
    return outcome;
}
}

static bool beginArchive(const void *manifest, void *destination, unsigned capacity, bool imported) {
    if (active || !DolphinFiles::available() || !manifest || !destination ||
        !separate(&job, sizeof(job), manifest, MS_RECORDING_MANIFEST_BYTES)) return false;
    const auto *expected = static_cast<const unsigned char *>(manifest);
    const unsigned game = MsRecordingWord(expected + 32);
    const unsigned bytes = MsRecordingWord(expected + 224);
    if (!MsDolphinTraceCardBytes(bytes) || bytes > capacity ||
        !separate(manifest, MS_RECORDING_MANIFEST_BYTES, destination, bytes) ||
        !separate(&job, sizeof(job), destination, bytes) ||
        !MsRecordingManifestValid(expected, MS_RECORDING_MANIFEST_BYTES, game, expected[38]) ||
        !(imported ? MsDolphinTraceImportedName(job.name, MsRecordingWord(expected + 16), MsRecordingWord(expected + 20))
                   : MsDolphinTraceName(job.name, expected[38],
                                       MsRecordingWord(expected + 16), MsRecordingWord(expected + 20)))) return false;
    __builtin_memcpy(job.manifest, expected, MS_RECORDING_MANIFEST_BYTES);
    job.destination = static_cast<unsigned char *>(destination);
    job.bytes = bytes;
    job.ticket = 0;
    job.stage = MANIFEST;
    job.canceled = false;
    active = true;
    return true;
}

bool begin(const void *manifest, void *destination, unsigned capacity) {
    return beginArchive(manifest, destination, capacity, false);
}

bool beginImported(const void *manifest, void *destination, unsigned capacity) {
    return beginArchive(manifest, destination, capacity, true);
}

Result poll() {
    if (!active) return FAILED;
    const bool readingBody = job.stage == BODY;
    const unsigned length = readingBody ? job.bytes : MS_RECORDING_MANIFEST_BYTES;
    if (!job.ticket) {
        if (job.canceled || !DolphinFiles::available()) return finish(FAILED);
        job.ticket = readingBody
            ? DolphinFiles::read(job.name, job.destination, length, MS_DOLPHIN_TRACE_PAYLOAD_OFFSET)
            : DolphinFiles::read(job.name, job.observed, length);
        return PENDING;
    }

    DolphinFiles::Result receipt;
    if (!DolphinFiles::take(job.ticket, &receipt)) return PENDING;
    job.ticket = 0;
    if (job.canceled || receipt.error || receipt.bytes != length) return finish(FAILED);

    if (readingBody) {
        const auto *footer = job.destination + job.bytes - 32;
        if (!MsDolphinTraceMatches(job.manifest, job.destination, footer)) return finish(FAILED);
        job.stage = CONFIRM;
    } else {
        if (__builtin_memcmp(job.manifest, job.observed, MS_RECORDING_MANIFEST_BYTES)) return finish(FAILED);
        if (job.stage == CONFIRM) return finish(READY);
        job.stage = BODY;
    }
    return PENDING;
}

void cancel() { if (active) job.canceled = true; }
bool busy() { return active; }
}
#endif
