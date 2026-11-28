#ifndef MOONSHINE_DOLPHIN_TRACE_ARCHIVE_HXX
#define MOONSHINE_DOLPHIN_TRACE_ARCHIVE_HXX

namespace DolphinTraceArchive {
enum Result { PENDING, READY, FAILED };

// The caller keeps the destination leased until poll() returns READY or FAILED.
bool begin(const void *manifest, void *destination, unsigned capacity);
bool beginImported(const void *manifest, void *destination, unsigned capacity);
Result poll();
void cancel();
bool busy();
}
#endif
