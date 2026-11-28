#ifndef GHOST_SERVICE_NATIVE_H
#define GHOST_SERVICE_NATIVE_H
#include "susamune/ghost_service.h"
/* Called only while the existing GHOST transfer lease is held. No worker does FAT IO. */
int GhostServiceStart(void *stage, unsigned stageSize, const char *region,
    unsigned unixTime, const struct GhostServiceEntry *download, void *session);
struct GhostAccount;
int GhostServiceAction(void *stage, unsigned stageSize, unsigned unixTime,
    unsigned action, unsigned uploadBytes, struct GhostAccount *, void *session,
    const struct GhostServiceUpload *upload);
int GhostServiceCheckTraceUpload(void *stage, unsigned stageSize, unsigned unixTime, void *session);
int GhostServiceUploadTrace(void *stage, unsigned stageSize, unsigned unixTime, unsigned bytes,
    struct GhostAccount *, void *session, const struct GhostServiceUpload *, const unsigned char hash[32]);
unsigned GhostServiceWriteBuffer(void **data);
void GhostServiceWriteAck(unsigned bytes);
/* Session storage outlives the transfer lease. Forget only after Release. */
void GhostServiceForget(void);
unsigned GhostServiceProgress(void);
unsigned GhostServiceUploadBytes(unsigned *finished);
unsigned GhostServiceMainDelay(void);
const struct GhostServiceTrace *GhostServiceTrace(unsigned index);
void GhostServiceCancel(void);
int GhostServicePoll(unsigned *bytes);
unsigned GhostServiceRead(void **data);
void GhostServiceReadAck(unsigned bytes);
void GhostServiceRelease(void);
int GhostServiceShutdown(void);
#endif
