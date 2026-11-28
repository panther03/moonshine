#include "susamune/dolphin_storage_api.hxx"
#include "susamune/dolphin_trace_file.h"
#include "susamune/dolphin_web_api.h"
#include "susamune/ghost_trace_share_file.h"
extern "C" {
#include "../../../launcher/kernel/GhostServiceAccount.h"
#include <string.h>
extern const DolphinHttpsApi moonshine_https_api;
void MoonshineNativeInit(void);
}
namespace {
const char kFile[]="ms_delfino_link";
struct Record {
    unsigned magic,version,generation,linked;
    GhostAccountSecret secret;
    unsigned char reserved[64],digest[32];
};
static_assert(sizeof(Record)==256,"Account journal layout");
enum Phase {IDLE,LOAD0,LOAD1,READY,GHOST,CAPABILITIES,TRACE,HASH_SOURCE,PORTABLE,HASH_BODY,
    HTTP,CREATE,BLANK,WRITE,VERIFY,REMOVE,DONE};
struct Work {
    const DolphinStorageHost *host;
    GhostAccount account;GhostAccountWork protocol;GhostAccountFlow flow;
    Record banks[2],next,check;
    char body[16384];
    SusamuneGhostStorageRequest request;SusamuneGhostStorageResponse response;
    u32 ticket,bytes;unsigned bank,action,generation;
    unsigned char manifest[MS_RECORDING_MANIFEST_BYTES],digest[32],*trace;
    br_sha256_context hash;
    unsigned offset, chunks, portableRun, lastFrame, uploadSent;
    Phase phase;int result,afterSave;
    bool loaded,exists,corrupt,cancellingUpload;
};
Work &s=*reinterpret_cast<Work *>(DOLPHIN_ACCOUNT_WORK_BASE);
static_assert(sizeof(Work)<=DOLPHIN_ACCOUNT_WORK_SIZE,"Account work exceeds library gap");
bool initialized;
void *payload(){return reinterpret_cast<void *>(SUSAMUNE_DOLPHIN_GHOST_FILE_TRANSFER_PPC_BASE);}
bool zero(const void *data,unsigned n){const auto *p=static_cast<const unsigned char *>(data);while(n--)if(*p++)return false;return true;}
void digest(Record *r){moonshine_https_api.sha256(r,224,r->digest);}
bool valid(const Record &r){
    if(r.magic!=0x4d414331u || r.version!=1 || !r.generation || r.linked>1 || !zero(r.reserved,sizeof(r.reserved)))return false;
    if(r.linked?!GhostAccountSecretValid(&r.secret):!zero(&r.secret,sizeof(r.secret)))return false;
    unsigned char hash[32];moonshine_https_api.sha256(&r,224,hash);return !memcmp(hash,r.digest,32);
}
void finish(int result){
    s.response={};auto &r=s.response;r.responseMagic=SUSAMUNE_GHOST_STORAGE_MAGIC;
    r.protocolVersion=SUSAMUNE_GHOST_STORAGE_VERSION;r.flags=SUSAMUNE_GHOST_RESPONSE_READY;
    r.ackSeq=s.request.requestSeq;r.profile=s.request.profile;r.slot=s.request.slot;r.status=result;
    if(!result && s.request.command==SUSAMUNE_GHOST_CMD_WEB_ACCOUNT){
        GhostAccountInfo(&s.account,s.host->seconds(),static_cast<GhostServiceAccountInfo *>(payload()));
        r.payloadSize=sizeof(GhostServiceAccountInfo);
    }
    memset(s.protocol.body,0,sizeof(s.protocol.body));memset(s.protocol.headers,0,sizeof(s.protocol.headers));
    memset(s.body,0,sizeof(s.body));memset(&s.next,0,sizeof(s.next));memset(&s.check,0,sizeof(s.check));
    if(s.trace){s.host->traceUploadRelease();s.trace=nullptr;}
    s.phase=DONE;
}
void storageError(){
    // A failed write may already be durable: never retry an old refresh token.
    memset(&s.account,0,sizeof(s.account));s.corrupt=true;finish(SUSAMUNE_GHOST_STATUS_IO(1));
}
void decideJournal(){
    bool a=valid(s.banks[0]),b=valid(s.banks[1]);
    if(a && b){
        s.bank=s.banks[1].generation>s.banks[0].generation?1:0;
        s.corrupt=s.banks[s.bank].generation-s.banks[1-s.bank].generation!=1;
    }else if(a || b){
        s.bank=b?1:0;s.corrupt=s.banks[s.bank].generation!=1 || !zero(&s.banks[1-s.bank],sizeof(Record));
    }else s.corrupt=true;
    if(!s.corrupt){s.generation=s.banks[s.bank].generation;s.account.secret=s.banks[s.bank].secret;}
    memset(s.banks,0,sizeof(s.banks));s.loaded=true;s.phase=READY;
}
void save(const GhostAccountSecret *secret,int after){
    if(s.generation==0xffffffffu){storageError();return;}
    s.next={};s.next.magic=0x4d414331u;s.next.version=1;s.next.generation=s.generation+1;
    if(secret && GhostAccountSecretValid(secret)){s.next.secret=*secret;s.next.linked=1;}
    digest(&s.next);s.afterSave=after;s.phase=s.exists?WRITE:CREATE;
}
void http(){
    const auto &r=s.protocol.request;DolphinHttpsRequest request={r.method,r.headers,r.body,r.bytes};
    if(!s.host->httpBegin(s.protocol.path,&request,s.body,sizeof(s.body))){finish(GHOST_SERVICE_NETWORK);return;}
    s.phase=HTTP;
}
void advance(int result){
    s.result=result;
    if(s.account.changed){s.account.changed=0;save(&s.account.secret,result==1?1:0);return;}
    if(result==1)http();else finish(result);
}
void start(){
    int result=s.trace
        ? GhostAccountBeginHashed(&s.account,&s.protocol,&s.flow,s.action,s.host->seconds(),
                                  s.trace,s.bytes,GHOST_SERVICE_FORMAT_MSGT,s.digest,nullptr)
        : GhostAccountBegin(&s.account,&s.protocol,&s.flow,s.action,s.host->seconds(),payload(),s.bytes);
    if(s.action==GHOST_ACCOUNT_UPLOAD && result==1)s.account.changed=0;
    advance(result);
}
void ready(){
    if(s.corrupt){if(s.action==GHOST_ACCOUNT_UNLINK)s.phase=REMOVE;else finish(SUSAMUNE_GHOST_STATUS_INVALID_FILE);return;}
    if(s.action==GHOST_ACCOUNT_UPLOAD){
        if(!GhostAccountSecretValid(&s.account.secret)){finish(GHOST_SERVICE_LINK_REQUIRED);return;}
        auto request=s.request;request.command=SUSAMUNE_GHOST_CMD_LOAD;request.payloadSize=0;
        if(!s.host->ghostBegin(request)){finish(SUSAMUNE_GHOST_STATUS_STORAGE_UNAVAILABLE);return;}
        s.phase=GHOST;return;
    }
    if(s.action==GHOST_ACCOUNT_UNLINK && GhostAccountSecretValid(&s.account.secret))save(nullptr,2);
    else start();
}
void traceBegin() {
    if(!s.host->traceUploadBegin || !s.host->traceUploadPoll || !s.host->traceUploadRelease) {
        finish(SUSAMUNE_GHOST_STATUS_STORAGE_UNAVAILABLE);return;
    }
    memcpy(s.manifest,payload(),sizeof(s.manifest));
    s.bytes=MsRecordingWord(s.manifest+224);
    if(s.bytes>DOLPHIN_HTTPS_PUT_MAX_BYTES){finish(SUSAMUNE_GHOST_STATUS_PAYLOAD_TOO_LARGE);return;}
    if(!MsRecordingManifestValid(s.manifest,sizeof(s.manifest),MsRecordingWord(s.manifest+32),s.request.profile) ||
       !MsDolphinTraceCardBytes(s.bytes)){finish(SUSAMUNE_GHOST_STATUS_INVALID_FILE);return;}
    if((MsRecordingWord(s.manifest+20)&MS_TRACE_SHARE_RUN_MASK)==MS_TRACE_SHARE_RUN_PREFIX) {
        finish(SUSAMUNE_GHOST_STATUS_INVALID_REQUEST);return;
    }
    if(!s.host->httpBegin(GHOST_SERVICE_API "/capabilities",nullptr,s.body,sizeof(s.body))) {
        finish(GHOST_SERVICE_NETWORK);return;
    }
    s.phase=CAPABILITIES;
}
bool readTraceChunk() {
    const unsigned end=s.bytes-32;
    if(s.offset>end || end-s.offset<32)return false;
    auto *chunk=s.trace+s.offset;
    unsigned raw=MsTraceGet(chunk+8),codec=MsTraceGet(chunk+24);
    if(MsTraceGet(chunk)!=MsRecordingWord(s.manifest+20) || MsTraceGet(chunk+4)!=s.chunks+1 ||
       !raw || raw>MS_TRACE_BUFFER_BYTES ||
       MsTraceGet(chunk+16)<s.lastFrame || MsTraceGet(chunk+20)<MsTraceGet(chunk+16) ||
       codec>1 || MsTraceGet(chunk+28)!=(codec?MS_TRACE_PACK_BLOCK:0))return false;
    unsigned cursor=s.offset+32;
    if(!codec) {
        if(raw>end-cursor)return false;
        cursor+=raw;
    } else while(raw) {
        if(end-cursor<8)return false;
        const unsigned length=MsTraceGet(s.trace+cursor);
        const unsigned block=MsTraceGet(s.trace+cursor+4),stored=block&0x7fffffffu;
        if(!length || length>MS_TRACE_PACK_BLOCK || length>raw || !stored ||
           (block&0x80000000u?stored>=length:stored!=length) || stored>end-cursor-8)return false;
        raw-=length;cursor+=8+stored;
    }
    MsTracePut(chunk,s.portableRun);
    s.offset=cursor;s.lastFrame=MsTraceGet(chunk+20);++s.chunks;
    return true;
}
void beginHash(Phase phase) {
    br_sha256_init(&s.hash);s.offset=0;s.phase=phase;
}
bool hashTrace() {
    const unsigned remain=s.bytes-s.offset;
    const unsigned bytes=remain<0x10000u?remain:0x10000u;
    br_sha256_update(&s.hash,s.trace+s.offset,bytes);s.offset+=bytes;
    if(s.offset!=s.bytes)return false;
    br_sha256_out(&s.hash,s.digest);return true;
}
void preparePortable() {
    const unsigned nonce=MsTraceGet(s.digest),run=MsTraceGet(s.digest+4)&~MS_TRACE_SHARE_RUN_MASK;
    s.portableRun=MS_TRACE_SHARE_RUN_PREFIX|(run?run:1);
    MsTracePut(s.trace+16,nonce?nonce:1);
    MsTracePut(s.trace+20,s.portableRun);
    MsTracePut(s.trace+36,MsRecordingWord(s.manifest+28)&MS_TRACE_PROVENANCE_MASK);
    MsTracePut(s.trace+40,MS_TRACE_PROVENANCE_TAG);
    MsTracePut(s.trace+60,MsTraceHash(2166136261u,s.trace,60));
    s.offset=64;s.chunks=s.lastFrame=0;s.phase=PORTABLE;
}
void pollTrace() {
    const auto result=s.host->traceUploadPoll();
    if(result==DolphinTraceArchive::PENDING)return;
    if(result!=DolphinTraceArchive::READY){finish(SUSAMUNE_GHOST_STATUS_INVALID_FILE);return;}
    auto *footer=s.trace+s.bytes-32;
    const unsigned duration=MsRecordingWord(s.manifest+64);
    const unsigned flags=MsRecordingWord(s.manifest+28)&MS_TRACE_PROVENANCE_MASK;
    if(!MsDolphinTraceMatches(s.manifest,s.trace,footer) ||
       !MsTraceProvenanceValid(flags) || MsTraceGet(s.trace+36)!=flags) {
        finish(SUSAMUNE_GHOST_STATUS_INVALID_FILE);return;
    }
    static const char domain[]="Moonshine shared MSGT";
    unsigned char qf[4];MsTracePut(qf,duration);
    beginHash(HASH_SOURCE);
    br_sha256_update(&s.hash,domain,sizeof(domain));
    br_sha256_update(&s.hash,qf,sizeof(qf));
}
void pollPortable() {
    const unsigned count=MsRecordingWord(s.manifest+228);
    for(unsigned i=0;i<32 && s.chunks<count;++i) {
        if(!readTraceChunk()){finish(SUSAMUNE_GHOST_STATUS_INVALID_FILE);return;}
    }
    if(s.chunks!=count)return;
    if(s.offset!=s.bytes-32){finish(SUSAMUNE_GHOST_STATUS_INVALID_FILE);return;}
    auto *footer=s.trace+s.offset;
    MsTracePut(footer+4,s.portableRun);
    MsTracePut(footer+20,MS_TRACE_SHARE_TIMING_TAG);
    MsTracePut(footer+24,MsRecordingWord(s.manifest+64));
    MsTracePut(footer+28,0);
    beginHash(HASH_BODY);
}
bool cancelUpload(const SusamuneGhostStorageRequest &r) {
    // Once the account journal starts rotating its token, finish that transaction.
    if(!initialized || s.phase<LOAD0 || s.phase>HASH_BODY ||
       s.request.command!=SUSAMUNE_GHOST_CMD_WEB_UPLOAD || r.command!=s.request.command ||
       r.requestMagic!=SUSAMUNE_GHOST_STORAGE_MAGIC ||
       r.protocolVersion!=SUSAMUNE_GHOST_STORAGE_VERSION || r.reserved || r.payloadSize ||
       r.expectedGeneration || r.requestSeq!=s.request.requestSeq ||
       r.profile!=s.request.profile || r.slot!=s.request.slot) return false;
    s.cancellingUpload=true;
    return true;
}
void drainCancelledUpload() {
    if(s.phase==GHOST) {
        s.host->ghostUpdate();SusamuneGhostStorageResponse ignored;
        if(!s.host->ghostTake(&ignored))return;
    } else if(s.phase==CAPABILITIES) {
        s.host->httpUpdate();DolphinHttpsInfo ignored{};
        if(s.host->httpTake(&ignored)==1)return;
    } else if(s.phase==TRACE) {
        if(s.host->traceUploadPoll()==DolphinTraceArchive::PENDING)return;
    } else if(s.ticket) {
        DolphinFiles::Result ignored;
        if(!s.host->fileTake(s.ticket,&ignored))return;
        s.ticket=0;
    }
    finish(GHOST_SERVICE_CANCELLED);
}
bool begin(const SusamuneGhostStorageRequest &r,const DolphinStorageHost *host){
    if(r.flags==SUSAMUNE_GHOST_REQUEST_CANCEL_UPLOAD)return cancelUpload(r);
    MoonshineNativeInit();
    if(!initialized){memset(&s,0,sizeof(s));initialized=true;}
    if(s.phase!=IDLE || !host)return false;
    s.host=host;s.request=r;s.bytes=s.uploadSent=0;s.result=0;s.protocol={};s.account.changed=0;s.cancellingUpload=false;
    s.protocol.json=reinterpret_cast<GhostJson *>(DOLPHIN_WEB_JSON_BASE);
    s.protocol.response=s.body;s.protocol.capacity=sizeof(s.body);s.protocol.clientName="Moonshine Dolphin";
    if(r.requestMagic!=SUSAMUNE_GHOST_STORAGE_MAGIC || r.protocolVersion!=SUSAMUNE_GHOST_STORAGE_VERSION || r.flags || r.reserved){finish(SUSAMUNE_GHOST_STATUS_INVALID_REQUEST);return true;}
    if(r.command==SUSAMUNE_GHOST_CMD_WEB_ACCOUNT){
        if(r.profile!=SUSAMUNE_GHOST_IMPORTED_PROFILE || r.slot>GHOST_ACCOUNT_UNLINK || r.payloadSize){finish(SUSAMUNE_GHOST_STATUS_INVALID_REQUEST);return true;}
        s.action=r.slot;
    }else if(r.command==SUSAMUNE_GHOST_CMD_WEB_UPLOAD){
        if(!SusamuneGhostPersonalProfile(r.profile) || r.payloadSize!=sizeof(GhostServiceUpload)){finish(SUSAMUNE_GHOST_STATUS_INVALID_REQUEST);return true;}
        memcpy(&s.protocol.upload,payload(),sizeof(GhostServiceUpload));
        if(!GhostServiceDescriptionValid(s.protocol.upload.description)){finish(GHOST_SERVICE_UPLOAD_REJECTED);return true;}
        s.action=GHOST_ACCOUNT_UPLOAD;
    }else{finish(SUSAMUNE_GHOST_STATUS_INVALID_REQUEST);return true;}
    s.phase=s.loaded?READY:LOAD0;return true;
}
void update(){
    if(!initialized || s.phase==IDLE || s.phase==DONE)return;
    if(s.cancellingUpload){drainCancelledUpload();return;}
    if(s.phase==READY){ready();return;}
    if(s.phase==GHOST){
        s.host->ghostUpdate();SusamuneGhostStorageResponse r;
        if(!s.host->ghostTake(&r))return;
        if(r.status){finish(r.status);return;}
        if(r.payloadSize==MS_RECORDING_MANIFEST_BYTES &&
           MsRecordingWord(static_cast<const unsigned char *>(payload()))==MS_RECORDING_MANIFEST_MAGIC){traceBegin();return;}
        s.bytes=r.payloadSize;save(nullptr,2);return;
    }
    if(s.phase==CAPABILITIES){
        s.host->httpUpdate();DolphinHttpsInfo info={};const int result=s.host->httpTake(&info);
        if(result==1)return;
        if(result){finish(result);return;}
        if(info.httpStatus!=200){
            finish(info.httpStatus==429?GHOST_SERVICE_RATE_LIMIT:
                info.httpStatus>=500?GHOST_SERVICE_UNAVAILABLE:GHOST_SERVICE_RESPONSE);
            return;
        }
        if(info.used>sizeof(s.body) || !GhostServiceMsgtUploadSupported(s.protocol.json,s.body,info.used)) {
            finish(GHOST_SERVICE_MSGT_UNSUPPORTED);return;
        }
        s.trace=s.host->traceUploadBegin(s.manifest,s.bytes);
        if(!s.trace){finish(SUSAMUNE_GHOST_STATUS_STORAGE_UNAVAILABLE);return;}
        s.phase=TRACE;return;
    }
    if(s.phase==TRACE){pollTrace();return;}
    if(s.phase==HASH_SOURCE){if(hashTrace())preparePortable();return;}
    if(s.phase==PORTABLE){pollPortable();return;}
    if(s.phase==HASH_BODY){if(hashTrace())save(nullptr,2);return;}
    if(s.phase==HTTP){
        s.host->httpUpdate();DolphinHttpsInfo info={};int result=s.host->httpTake(&info);
        if(s.action==GHOST_ACCOUNT_UPLOAD && !strcmp(s.protocol.request.method,"PUT")) {
            if(result==1 && info.used<=s.bytes)s.uploadSent=info.used;
            else if(!result)s.uploadSent=s.bytes;
        }
        if(result!=1)advance(GhostAccountNext(&s.account,&s.protocol,&s.flow,result,info.used,info.httpStatus));
        return;
    }
    if(!s.ticket){
        if(s.phase==LOAD0 || s.phase==LOAD1){unsigned bank=s.phase==LOAD1;s.ticket=s.host->read(kFile,&s.banks[bank],256,bank*8192);}
        else if(s.phase==CREATE)s.ticket=s.host->create(kFile,16384);
        else if(s.phase==BLANK){s.check={};s.ticket=s.host->write(kFile,&s.check,256,8192);}
        else if(s.phase==WRITE)s.ticket=s.host->write(kFile,&s.next,256,(1-s.bank)*8192);
        else if(s.phase==VERIFY)s.ticket=s.host->read(kFile,&s.check,256,(1-s.bank)*8192);
        else if(s.phase==REMOVE)s.ticket=s.host->remove(kFile);
        return;
    }
    DolphinFiles::Result r;if(!s.host->fileTake(s.ticket,&r))return;s.ticket=0;
    if(s.phase==LOAD0 && r.error==-4){s.loaded=true;s.exists=false;s.bank=1;s.phase=READY;return;}
    if(r.error){storageError();return;}
    if(s.phase==LOAD0){s.exists=true;s.phase=LOAD1;return;}
    if(s.phase==LOAD1){decideJournal();return;}
    if(s.phase==REMOVE){memset(&s.account,0,sizeof(s.account));s.corrupt=s.exists=false;s.generation=0;s.bank=1;finish(0);return;}
    if(s.phase==CREATE){s.exists=true;s.phase=BLANK;return;}
    if(s.phase==BLANK){s.phase=WRITE;return;}
    if(s.phase==WRITE){s.phase=VERIFY;return;}
    if(s.phase==VERIFY){
        if(memcmp(&s.next,&s.check,sizeof(Record)) || !valid(s.check)){storageError();return;}
        s.bank=1-s.bank;s.generation=s.next.generation;
        if(s.afterSave==2)start();else if(s.afterSave==1)http();else finish(s.result);
    }
}
bool take(SusamuneGhostStorageResponse *out){
    if(!initialized || !out)return false;
    if(s.phase!=DONE) {
        if(s.phase!=IDLE && s.action==GHOST_ACCOUNT_UPLOAD && !s.cancellingUpload) {
            *out={};
            out->responseMagic=SUSAMUNE_GHOST_STORAGE_MAGIC;
            out->protocolVersion=SUSAMUNE_GHOST_STORAGE_VERSION;
            out->flags=SUSAMUNE_GHOST_RESPONSE_BUSY;
            out->status=static_cast<int>(s.request.requestSeq);
            if(s.phase==HASH_BODY) {
                out->generation=GHOST_WEB_VALIDATE;
                out->payloadSize=s.offset;
                out->slot=s.bytes;
            } else if(s.phase==HTTP && !strcmp(s.protocol.request.method,"PUT")) {
                out->generation=GHOST_WEB_UPLOAD;
                out->payloadSize=s.uploadSent;
                out->slot=s.bytes;
            } else if(s.bytes && s.uploadSent==s.bytes) {
                out->generation=GHOST_WEB_PUBLISH;
                out->payloadSize=out->slot=s.bytes;
            }
        }
        return false;
    }
    *out=s.response;s.phase=IDLE;return true;
}
}
namespace NativeStorage {
bool libraryBegin(const SusamuneGhostStorageRequest &,const DolphinStorageHost *,unsigned);
bool libraryImport(const GhostServiceEntry &, const void *, unsigned, const DolphinStorageHost *,unsigned);
}
__attribute__((section(".storageapi"),used)) const DolphinStorageApi moonshine_storage_api={
    DOLPHIN_STORAGE_API_MAGIC,DOLPHIN_STORAGE_API_VERSION,sizeof(DolphinStorageApi),begin,update,take,
    NativeStorage::libraryBegin,DolphinGhostLibrary::update,DolphinGhostLibrary::take,
    NativeStorage::libraryImport,DolphinGhostLibrary::cancelTraceImport
};
