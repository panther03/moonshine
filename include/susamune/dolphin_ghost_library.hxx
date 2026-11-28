#ifndef SUSAMUNE_DOLPHIN_GHOST_LIBRARY_HXX
#define SUSAMUNE_DOLPHIN_GHOST_LIBRARY_HXX
#include "ghost_storage.h"
#include "ghost_service.h"
namespace DolphinGhostLibrary {
bool ready();
bool begin(const SusamuneGhostStorageRequest &);
bool beginTraceImport(const GhostServiceEntry &, const void *, unsigned);
void cancelTraceImport();
void update();
bool take(SusamuneGhostStorageResponse *);
}
#endif
