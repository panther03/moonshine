#pragma once
namespace GhostRecordingNative {
void poll();
void prepareWatch(bool two);
#if IS_EMULATOR && MOONSHINE_GHOST_TRACE && !MOONSHINE_GHOST_TRACE_CONTROL
void selectDolphinImport(bool imported);
#endif
void cancelWatch();
bool watchReady();
bool watchWaiting();
bool startWatch();
bool fileBusy();
}
