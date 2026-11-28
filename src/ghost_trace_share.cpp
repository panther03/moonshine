#include "susamune/ghost_trace_share.hxx"
#include "susamune/ghost_trace_flat.hxx"
#include "susamune/ghost_trace.hxx"
#include "susamune/ghost_trace_share_file.h"

namespace GhostTraceShare {
namespace {
#if MOONSHINE_GHOST_TRACE && !IS_EMULATOR
unsigned sequence,uploadNonce,uploadRun;
bool uploading,cancellingUpload,discardingUpload;
#endif
bool pending;
bool beginExport(const void *raw,unsigned bytes,bool upload) {
#if MOONSHINE_GHOST_TRACE && !IS_EMULATOR
    if(!raw||bytes!=MS_RECORDING_MANIFEST_BYTES||pending||GhostTraceFlat::active()||sequence==~MS_TRACE_SHARE_RUN_MASK)return false;
    const auto *p=static_cast<const unsigned char*>(raw);
    const unsigned game=MsRecordingWord(p+32),profile=p[38];
    if(!MsRecordingManifestValid(p,bytes,game,profile))return false;
    unsigned nonce=0;if(!GhostTrace::backendIdentity(nonce))return false;
    const GhostTraceIo::File source={MsRecordingWord(p+16),MsRecordingWord(p+20),unsigned(p[37])+1};
    const GhostTraceIo::File target={nonce,MS_TRACE_SHARE_RUN_PREFIX|++sequence,source.region};
    if(!GhostTraceFlat::configureNativeAndBegin(source,target,game,
        (upload?MS_TRACE_EXPORT_UPLOAD:MS_TRACE_EXPORT_PUBLIC)|MS_TRACE_EXPORT_NAMED|
        (profile<<MS_TRACE_EXPORT_PROFILE_SHIFT)))return false;
    auto *name=GhostTraceFlat::nativeTask()->exportName;
    MsTracePut(name,MS_TRACE_EXPORT_NAME_MAGIC);MsTracePut(name+4,p[44]);MsTracePut(name+8,p[45]);
    MsTracePut(name+12,p[46]);MsTracePut(name+16,MsRecordingWord(p+48));MsTracePut(name+20,MsRecordingWord(p+64));
    MsTracePut(name+24,0);MsTracePut(name+28,MsTraceHash(2166136261u,name,28));
    uploading=upload;cancellingUpload=discardingUpload=false;uploadNonce=uploadRun=0;
    pending=true;return true;
#else
    (void)raw;(void)bytes;(void)upload;return false;
#endif
}
}
bool begin(const void *raw,unsigned bytes){return beginExport(raw,bytes,false);}
bool beginUpload(const void *raw,unsigned bytes){return beginExport(raw,bytes,true);}
bool takeUpload(unsigned &nonce,unsigned &run){
#if MOONSHINE_GHOST_TRACE && !IS_EMULATOR
    if(!uploadRun||cancellingUpload)return false;
    nonce=uploadNonce;run=uploadRun;uploadNonce=uploadRun=0;return true;
#else
    (void)nonce;(void)run;return false;
#endif
}
void cancelUpload() {
#if MOONSHINE_GHOST_TRACE && !IS_EMULATOR
    if(!uploading||cancellingUpload||(!pending&&!uploadRun))return;
    cancellingUpload=pending=true;
    auto *task=GhostTraceFlat::nativeTask();
    // Once the commit has started, let its receipt retire before removing the private file.
    if(task&&task->phase<GhostTraceFlat::COMMIT_WAIT)GhostTraceFlat::cancel(*task);
#endif
}
Result poll() {
    if(!pending)return IDLE;
    auto *task=GhostTraceFlat::nativeTask();
    if(!task){pending=false;return FAILED;}
#if MOONSHINE_GHOST_TRACE && !IS_EMULATOR
    if(discardingUpload){
        const auto phase=GhostTraceExportIo::poll(*task->output);
        if(phase==GhostTraceExportIo::WAITING)return RUNNING;
        discardingUpload=pending=false;
        return phase==GhostTraceExportIo::CLOSED?CANCELLED:FAILED;
    }
#endif
    GhostTraceFlat::poll(*task,4);
    const auto result=GhostTraceFlat::status(*task);
    if(result.pending)return RUNNING;
    const bool saved=result.published;
    if(!GhostTraceFlat::close(*task))return RUNNING;
#if MOONSHINE_GHOST_TRACE && !IS_EMULATOR
    if(cancellingUpload){
        uploadNonce=uploadRun=0;
        if(saved){
            discardingUpload=GhostTraceExportIo::discardUpload(*task->output,
                task->target.nonce,task->target.run,task->game);
            if(discardingUpload)return RUNNING;
            pending=false;return FAILED;
        }
        pending=false;
        return result.error==GhostTraceFlat::CANCELED&&!result.cleanupError?CANCELLED:FAILED;
    }
    if(saved&&uploading){uploadNonce=task->target.nonce;uploadRun=task->target.run;}
#endif
    pending=false;return saved?SAVED:FAILED;
}
ProgressStage progress(unsigned &written,unsigned &total) {
    written=total=0;
    if(!pending)return PREPARING;
    const auto *task=GhostTraceFlat::nativeTask();
    if(!task)return PREPARING;
    total=task->totalBytes;
    written=task->output?task->output->bytes:0;
    if(task->phase>=GhostTraceFlat::UNPIN)return FINISHING;
    if(task->phase==GhostTraceFlat::COMMIT_WAIT)return VERIFYING;
    return task->phase>=GhostTraceFlat::NEXT_CHUNK?COPYING:PREPARING;
}
bool busy(){return pending;}
void cancel(){if(pending)if(auto *task=GhostTraceFlat::nativeTask())GhostTraceFlat::cancel(*task);}
}
