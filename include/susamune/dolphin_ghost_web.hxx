#ifndef SUSAMUNE_DOLPHIN_GHOST_WEB_HXX
#define SUSAMUNE_DOLPHIN_GHOST_WEB_HXX
#include "ghost_service.h"
#include "ghost_storage.h"
namespace DolphinGhostWeb {
enum { TRACE_TOO_LARGE = -38, TRACE_ARENA_BUSY = -39 };
bool begin(const GhostServiceQuery &);
bool download(const GhostServiceEntry &);
bool sanitizeSlot(const SusamuneGhostSlotInfo &,SusamuneGhostSlotInfo *,bool);
void update();
unsigned phase();
int take(GhostServicePage *);
void close();
}
#endif
