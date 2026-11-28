#pragma once
namespace GhostTraceShare {
enum Result { IDLE, RUNNING, SAVED, FAILED, CANCELLED };
enum ProgressStage { PREPARING, COPYING, VERIFYING, FINISHING };
ProgressStage progress(unsigned &written,unsigned &total);
bool begin(const void *manifest, unsigned bytes);
bool beginUpload(const void *manifest, unsigned bytes);
bool takeUpload(unsigned &nonce, unsigned &run);
void cancelUpload();
Result poll();
bool busy();
void cancel();
}
