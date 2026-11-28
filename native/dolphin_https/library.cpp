#include "susamune/dolphin_ghost_library.hxx"
#if IS_EMULATOR && TIMEWARP_LIVE_RACING
extern "C" {
#include <string.h>
}
#include "susamune/dolphin_files.hxx"
#include "susamune/dolphin_entropy.hxx"
#include "susamune/dolphin_storage_api.hxx"
#include "susamune/dolphin_trace_file.h"
#include "susamune/dolphin_web_api.h"
#include "susamune/dolphin_trace.hxx"
#include "susamune/ghost_trace_share_file.h"
namespace NativeStorage { extern unsigned region; extern const DolphinStorageHost *host; }
namespace Ghost { bool inspectFile(const void *,u32,SusamuneGhostFileHeader *); }
namespace DolphinGhostLibrary {
namespace {
enum Phase {IDLE,LIST,SCAN,READ,REMOVE,CREATE,BLANK,BODY,COMMIT,VERIFY,CLEANUP,DONE};
struct Work {
    DolphinFiles::Entry files[127];SusamuneGhostCatalogPage page;
    SusamuneGhostStorageRequest request;SusamuneGhostStorageResponse response;
    SusamuneGhostFileHeader header,check;char file[32],leaf[SUSAMUNE_GHOST_IMPORT_LEAF_SIZE];
    const unsigned char *trace;
    decltype(DolphinStorageHost::traceSaveDone) releaseTrace;
    u32 ticket,count,scan,bytes;Phase phase;bool created,traceImport,cancelImport;
};
Work &s=*reinterpret_cast<Work *>(DOLPHIN_LIBRARY_WORK_BASE);
static_assert(sizeof(Work)<=0x8000u,"Native ghost library work overflow");
bool initialized;
void *payload(){return reinterpret_cast<void *>(SUSAMUNE_DOLPHIN_GHOST_FILE_TRANSFER_PPC_BASE);}
const unsigned char *manifest(){return reinterpret_cast<const unsigned char *>(&s.header);}
bool streamed(){return MsRecordingWord(manifest())==MS_RECORDING_MANIFEST_MAGIC;}
unsigned gameId(){
    constexpr unsigned games[]={SUSAMUNE_GHOST_GAME_ID_JP,SUSAMUNE_GHOST_GAME_ID_US,SUSAMUNE_GHOST_GAME_ID_PAL};
    return NativeStorage::region>=1 && NativeStorage::region<=3 ? games[NativeStorage::region-1] : 0;
}
unsigned generation(){
    const unsigned raw=streamed()?MsRecordingWord(manifest()+12):s.header.fileChecksum;
    return raw?raw:1;
}
void finish(int error) {
    auto &r=s.response;r={};r.responseMagic=SUSAMUNE_GHOST_STORAGE_MAGIC;
    r.protocolVersion=SUSAMUNE_GHOST_STORAGE_VERSION;r.flags=SUSAMUNE_GHOST_RESPONSE_READY;
    r.ackSeq=s.request.requestSeq;r.status=error;r.profile=s.request.profile;r.slot=s.request.slot;
    if(!error && (s.request.command==SUSAMUNE_GHOST_CMD_LIST || s.request.command==SUSAMUNE_GHOST_CMD_IMPORT_SCAN)){
        memcpy(payload(),&s.page,sizeof(s.page));r.payloadSize=sizeof(s.page);r.slot=0;r.slotCount=s.page.count;
    }else if(!error){r.generation=generation();
        if(s.request.command==SUSAMUNE_GHOST_CMD_LOAD)r.payloadSize=s.bytes;
        if(s.request.command==SUSAMUNE_GHOST_CMD_SAVE)r.slot=0;
    }
    s.phase=DONE;
}
bool imported(){return s.request.profile==SUSAMUNE_GHOST_IMPORTED_PROFILE;}
bool nameMatches(const char *name) {
    if(imported())return !memcmp(name,"ms_import_",10) || !memcmp(name,"ms_im_",6);
    return !memcmp(name,"ms_p",4) && name[4]=='0'+s.request.profile && name[5]=='_';
}
bool leafName() {
    u32 n=0;while(n<sizeof(s.leaf) && s.leaf[n])++n;
    const bool trace=n>5 && !memcmp(s.leaf+n-5,".msgt",5);
    const unsigned suffix=trace?5:9;
    if(n<=suffix || n-suffix>=sizeof(s.file) || (!trace && memcmp(s.leaf+n-suffix,".smsghost",suffix)))return false;
    memset(s.file,0,sizeof(s.file));memcpy(s.file,s.leaf,n-suffix);
    if(!nameMatches(s.file) || trace!=!memcmp(s.file,"ms_im_",6))return false;
    for(u32 i=0;i<n-suffix;++i)if(!((s.file[i]>='a'&&s.file[i]<='z') || (s.file[i]>='0'&&s.file[i]<='9') || s.file[i]=='_'))return false;
    return true;
}
bool describeTrace(SusamuneGhostSlotInfo &info) {
    const auto *p=manifest();
    const unsigned profile=imported()?0:s.request.profile;
    if(!MsRecordingManifestValid(p,MS_RECORDING_MANIFEST_BYTES,gameId(),profile))return false;
    const u32 capacity=MsDolphinTraceCardBytes(MsRecordingWord(p+224));
    char name[MS_DOLPHIN_TRACE_NAME_BYTES];
    if(!capacity || capacity!=s.files[s.scan].bytes ||
        !(imported()?MsDolphinTraceImportedName(name,MsRecordingWord(p+16),MsRecordingWord(p+20))
                    :MsDolphinTraceName(name,profile,MsRecordingWord(p+16),MsRecordingWord(p+20))) ||
        strcmp(name,s.file))return false;
    info={};
    info.generation=generation();
    info.payloadSize=MS_RECORDING_MANIFEST_BYTES;
    info.gameId=MsRecordingWord(p+32);
    info.sampleCount=MsRecordingWord(p+68);
    info.durationQf=MsRecordingWord(p+64);
    info.resultQf=MsRecordingWord(p+52);
    info.requiredFeatures=MsRecordingWord(p+24);
    info.runFlags=MsRecordingWord(p+28);
    info.routeVariant=static_cast<s32>(MsRecordingWord(p+48));
    info.flags=SUSAMUNE_GHOST_SLOT_PRESENT|SUSAMUNE_GHOST_SLOT_STREAMED|
        (imported()?SUSAMUNE_GHOST_SLOT_IMPORTED:0);
    info.sampleIntervalQf=MsRecordingHalf(p+42);
    info.routeArea=p[44];
    info.routeEpisode=p[45];
    info.routeParentArea=p[46];
    info.routeFlags=p[47];
    info.recordingMode=p[39];
    info.sampleCodec=p[40];
    info.discRevision=p[36];
    info.region=p[37];
    info.authorLength=p[92];
    info.nameLength=p[93];
    info.canonicalVersion=MS_RECORDING_CATALOG_VERSION;
    memcpy(info.author,p+96,sizeof(info.author));
    memcpy(info.name,p+120,sizeof(info.name));
    return true;
}
bool describe(SusamuneGhostSlotInfo *info) {
    if(streamed())return describeTrace(*info);
    const auto *api=reinterpret_cast<const DolphinWebApi *>(DOLPHIN_WEB_API_BASE);
    if(api->magic!=DOLPHIN_WEB_API_MAGIC || api->version!=DOLPHIN_WEB_API_VERSION || api->apiBytes!=sizeof(*api))return false;
    const u32 address=reinterpret_cast<u32>(api->describe);
    if(address&3 || address<DOLPHIN_WEB_API_BASE+sizeof(*api) || address>=DOLPHIN_HTTPS_IMAGE_BASE+DOLPHIN_HTTPS_IMAGE_CAPACITY)return false;
    if(s.header.fileSize<256 || s.header.fileSize>s.files[s.scan].bytes || s.header.fileSize>SUSAMUNE_GHOST_MAX_FILE_SIZE)return false;
    if(!api->describe(&s.header,s.header.fileSize,s.request.profile,NativeStorage::region,imported(),info))return false;
    if(!info->generation)info->generation=1;return true;
}
void ioError(int error) {
    const int code=error==-7?SUSAMUNE_GHOST_STATUS_SLOT_OCCUPIED:
        error==-8 || error==-9 || error==-11?SUSAMUNE_GHOST_STATUS_QUOTA_EXCEEDED:SUSAMUNE_GHOST_STATUS_IO(1);
    if(s.created){s.response.status=code;s.phase=CLEANUP;}else finish(code);
}
void beginTraceSave(const void *data){
    const auto *p=static_cast<const unsigned char *>(data);
    if(imported() || !MsRecordingManifestValid(p,s.request.payloadSize,gameId(),s.request.profile) ||
        !MsDolphinTraceName(s.file,s.request.profile,MsRecordingWord(p+16),MsRecordingWord(p+20))){
        finish(SUSAMUNE_GHOST_STATUS_INVALID_FILE);
        return;
    }
    const unsigned bytes=MsRecordingWord(p+224);
    if(!MsDolphinTraceCardBytes(bytes)){finish(SUSAMUNE_GHOST_STATUS_PAYLOAD_TOO_LARGE);return;}
    const auto *host=NativeStorage::host;
    if(!host || !host->traceForSave || !host->traceSaveDone){
        finish(SUSAMUNE_GHOST_STATUS_STORAGE_UNAVAILABLE);
        return;
    }
    memcpy(&s.header,p,sizeof(s.header));
    s.trace=static_cast<const unsigned char *>(host->traceForSave(MsRecordingWord(p+16),MsRecordingWord(p+20),bytes));
    if(!s.trace){finish(SUSAMUNE_GHOST_STATUS_INVALID_FILE);return;}
    s.releaseTrace=host->traceSaveDone;
    if(!MsDolphinTraceMatches(manifest(),s.trace,s.trace+bytes-32)){
        finish(SUSAMUNE_GHOST_STATUS_INVALID_FILE);
        return;
    }
    s.bytes=MS_DOLPHIN_TRACE_PAYLOAD_OFFSET+bytes;
    s.phase=CREATE;
}
}
bool ready(){return DolphinFiles::available();}
bool begin(const SusamuneGhostStorageRequest &request) {
    if(!initialized){memset(&s,0,sizeof(s));initialized=true;}
    if(!ready() || s.phase!=IDLE)return false;
    memset(&s,0,sizeof(s));s.request=request;
    if(request.requestMagic!=SUSAMUNE_GHOST_STORAGE_MAGIC || request.protocolVersion!=SUSAMUNE_GHOST_STORAGE_VERSION ||
        (!imported() && !SusamuneGhostPersonalProfile(request.profile))){finish(SUSAMUNE_GHOST_STATUS_INVALID_REQUEST);return true;}
    if(request.command==SUSAMUNE_GHOST_CMD_SAVE){
        if(request.slot!=SUSAMUNE_GHOST_SLOT_AUTO){finish(SUSAMUNE_GHOST_STATUS_INVALID_SLOT);return true;}
        if(request.payloadSize>=4 && MsRecordingWord(static_cast<const unsigned char *>(payload()))==MS_RECORDING_MANIFEST_MAGIC){
            beginTraceSave(payload());
            return true;
        }
        if(!Ghost::inspectFile(payload(),request.payloadSize,&s.header) ||
            (!imported() && s.header.sourceProfile!=request.profile)){finish(SUSAMUNE_GHOST_STATUS_INVALID_FILE);return true;}
        static const char hex[]="0123456789abcdef";
        if(imported()){
            const auto *api=DolphinHttps::api();
            if(!api){finish(SUSAMUNE_GHOST_STATUS_STORAGE_UNAVAILABLE);return true;}
            u8 digest[32];api->sha256(payload(),request.payloadSize,digest);
            memcpy(s.file,"ms_import_",10);
            for(u32 i=0;i<8;++i){s.file[10+i*2]=hex[digest[i]>>4];s.file[11+i*2]=hex[digest[i]&15];}
        }else{
            memcpy(s.file,"ms_p0_",6);s.file[4]='0'+request.profile;
            const u32 id[2]={s.header.ghostIdHi,s.header.ghostIdLo};
            for(u32 n=0;n<16;++n)s.file[6+n]=hex[(id[n/8]>>(28-(n%8)*4))&15];
        }
        s.bytes=request.payloadSize;s.phase=CREATE;return true;
    }
    if(request.command==SUSAMUNE_GHOST_CMD_LOAD || request.command==SUSAMUNE_GHOST_CMD_DELETE){
        if(imported()){
            if(request.payloadSize!=sizeof(s.leaf)){finish(SUSAMUNE_GHOST_STATUS_INVALID_REQUEST);return true;}
            memcpy(s.leaf,payload(),sizeof(s.leaf));
            if(!leafName()){finish(SUSAMUNE_GHOST_STATUS_INVALID_REQUEST);return true;}
        }
    }else if(request.command!=SUSAMUNE_GHOST_CMD_LIST && request.command!=SUSAMUNE_GHOST_CMD_IMPORT_SCAN){finish(SUSAMUNE_GHOST_STATUS_INVALID_REQUEST);return true;}
    s.phase=LIST;return true;
}
bool beginTraceImport(const GhostServiceEntry &entry,const void *body,unsigned bytes) {
    if(!initialized){memset(&s,0,sizeof(s));initialized=true;}
    if(!ready() || s.phase!=IDLE)return false;
    memset(&s,0,sizeof(s));
    s.request.command=SUSAMUNE_GHOST_CMD_SAVE;s.request.requestSeq=1;
    s.request.profile=SUSAMUNE_GHOST_IMPORTED_PROFILE;s.request.slot=SUSAMUNE_GHOST_SLOT_AUTO;
    const auto *data=static_cast<const unsigned char *>(body);
    if(!data || bytes!=entry.bytes || !MsDolphinTraceCardBytes(bytes) || bytes>DolphinTrace::kImageCapacity ||
       entry.resultQf!=SUSAMUNE_GHOST_RESULT_QF_NONE){
        finish(SUSAMUNE_GHOST_STATUS_INVALID_FILE);return true;
    }
#if defined(__powerpc__)
    if(reinterpret_cast<__UINTPTR_TYPE__>(data)!=DolphinTrace::kImageBase+DolphinTrace::kImageCapacity-bytes){
        finish(SUSAMUNE_GHOST_STATUS_INVALID_FILE);return true;
    }
#endif
    const auto *api=DolphinHttps::api();
    if(!api){finish(SUSAMUNE_GHOST_STATUS_STORAGE_UNAVAILABLE);return true;}
    unsigned char digest[32];api->sha256(data,bytes,digest);
    if(memcmp(digest,entry.sha256,sizeof(digest))){finish(GHOST_SERVICE_HASH);return true;}
    MsTraceSharedFile trace={};
    constexpr unsigned required=MS_TRACE_HAS_SESSION|MS_TRACE_HAS_FRAME|MS_TRACE_HAS_INPUT|
        MS_TRACE_HAS_RNG_CALLS|MS_TRACE_HAS_STAGE_START|MS_TRACE_HAS_FRAME_INPUT;
    if(!MsTraceReadSharedFile(&trace,data,data+bytes-32,bytes,gameId()) ||
       !trace.duration || trace.duration!=entry.durationQf || (trace.file.capabilities&required)!=required ||
       !MsDolphinTraceImportedName(s.file,trace.nonce,trace.run)){
        finish(SUSAMUNE_GHOST_STATUS_INVALID_FILE);return true;
    }
    unsigned char *m=reinterpret_cast<unsigned char *>(&s.header);
    MsRecordingPut(m,MS_RECORDING_MANIFEST_MAGIC);m[5]=1;m[6]=1;
    MsRecordingPut(m+8,MS_RECORDING_MANIFEST_BYTES);
    MsRecordingPut(m+16,trace.nonce);MsRecordingPut(m+20,trace.run);
    MsRecordingPut(m+24,trace.file.capabilities);MsRecordingPut(m+28,trace.flags);MsRecordingPut(m+32,gameId());
    m[37]=NativeStorage::region-1;m[39]=MS_RECORDING_MODE;m[40]=MS_RECORDING_CODEC;
    m[43]=SUSAMUNE_GHOST_TRANSFORM_INTERVAL_QF;m[44]=trace.file.scene>>8;m[45]=trace.file.scene;
    m[46]=SUSAMUNE_GHOST_ROUTE_PARENT_NONE;
    MsRecordingPut(m+48,0xffffffffu);MsRecordingPut(m+52,SUSAMUNE_GHOST_RESULT_QF_NONE);
    MsRecordingPut(m+60,trace.duration);MsRecordingPut(m+64,trace.duration);MsRecordingPut(m+68,trace.file.chunks);
    MsRecordingPut(m+84,trace.nonce);MsRecordingPut(m+88,trace.run);m[95]=SUSAMUNE_GHOST_CHECKSUM_CRC32;
    for(unsigned i=0;i<48 && entry.title[i];++i){
        const unsigned char c=entry.title[i];
        m[120+i]=c>=32 && c<=126 && c!='/' && c!=92 ? c : ' ';
        ++m[93];
    }
    if(!m[93]){memcpy(m+120,"Delfino ghost",13);m[93]=13;}
    MsRecordingPut(m+224,bytes);MsRecordingPut(m+228,trace.file.chunks);
    MsRecordingPut(m+232,trace.file.headerHash);MsRecordingPut(m+236,trace.file.footerHash);
    MsRecordingPut(m+240,trace.run);MsRecordingPut(m+12,MsRecordingCrc(m));
    if(!MsDolphinTraceMatches(m,data,data+bytes-32)){finish(SUSAMUNE_GHOST_STATUS_INVALID_FILE);return true;}
    s.trace=data;s.bytes=MS_DOLPHIN_TRACE_PAYLOAD_OFFSET+bytes;s.traceImport=true;s.phase=CREATE;
    return true;
}
void cancelTraceImport(){if(initialized && s.traceImport && s.phase!=IDLE && s.phase!=DONE)s.cancelImport=true;}
static void cancelImportAfterIo(){
    if(!s.created){finish(GHOST_SERVICE_CANCELLED);return;}
    s.response.status=GHOST_SERVICE_CANCELLED;s.phase=CLEANUP;
}
void update() {
    if(!initialized || s.phase==IDLE || s.phase==DONE)return;
    if(s.cancelImport && !s.ticket && s.phase!=CLEANUP)cancelImportAfterIo();
    if(s.phase==DONE)return;
    if(s.phase==SCAN && !s.ticket){
        while(s.scan<s.count && !nameMatches(s.files[s.scan].name))++s.scan;
        if(s.scan==s.count){
            if(s.request.command==SUSAMUNE_GHOST_CMD_LIST || s.request.command==SUSAMUNE_GHOST_CMD_IMPORT_SCAN)finish(0);
            else finish(SUSAMUNE_GHOST_STATUS_NOT_FOUND);
            return;
        }
        if(s.request.command==SUSAMUNE_GHOST_CMD_LOAD || s.request.command==SUSAMUNE_GHOST_CMD_DELETE){
            if(imported()?memcmp(s.file,s.files[s.scan].name,32)!=0:s.files[s.scan].index!=s.request.slot){++s.scan;return;}
        }
        memcpy(s.file,s.files[s.scan].name,32);
    }
    if(!s.ticket){
        if(s.phase==LIST)s.ticket=DolphinFiles::list(s.files,127);
        else if(s.phase==SCAN)s.ticket=DolphinFiles::read(s.file,&s.header,256);
        else if(s.phase==READ)s.ticket=DolphinFiles::read(s.file,payload(),s.bytes);
        else if(s.phase==REMOVE || s.phase==CLEANUP)s.ticket=DolphinFiles::remove(s.file);
        else if(s.phase==CREATE)s.ticket=DolphinFiles::create(s.file,(s.bytes+8191)&~8191u);
        else if(s.phase==BLANK){memset(&s.check,0,256);s.ticket=DolphinFiles::write(s.file,&s.check,256);}
        else if(s.phase==BODY){
            const auto *data=s.trace?s.trace:static_cast<const u8 *>(payload())+sizeof(s.header);
            s.ticket=DolphinFiles::write(s.file,data,s.bytes-sizeof(s.header),sizeof(s.header));
        }
        else if(s.phase==COMMIT)s.ticket=DolphinFiles::write(s.file,&s.header,256);
        else if(s.phase==VERIFY)s.ticket=DolphinFiles::read(s.file,&s.check,256);
        return;
    }
    DolphinFiles::Result result;if(!DolphinFiles::take(s.ticket,&result))return;s.ticket=0;
    if(s.phase==CLEANUP){finish(s.response.status);return;}
    if(s.cancelImport){
        if(!result.error && s.phase==CREATE)s.created=true;
        cancelImportAfterIo();return;
    }
    if(result.error){ioError(result.error);return;}
    const unsigned rounded=(s.bytes+8191)&~8191u;
    if ((s.phase==LIST && result.bytes>127) ||
        (s.phase==CREATE && result.bytes!=rounded) ||
        ((s.phase==SCAN || s.phase==BLANK || s.phase==COMMIT || s.phase==VERIFY) && result.bytes!=sizeof(s.header)) ||
        (s.phase==BODY && result.bytes!=s.bytes-sizeof(s.header)) ||
        (s.phase==READ && result.bytes!=s.bytes)){
        if(s.phase==CREATE)s.created=true;
        ioError(-5);
        return;
    }
    if(s.phase==LIST){
        s.count=result.bytes;s.phase=SCAN;s.page.magic=SUSAMUNE_GHOST_CATALOG_PAGE_MAGIC;
        s.page.version=SUSAMUNE_GHOST_CATALOG_PAGE_VERSION;s.page.first=s.request.slot;return;
    }
    if(s.phase==SCAN){
        SusamuneGhostSlotInfo info;
        if(!describe(&info)){
            if(s.request.command==SUSAMUNE_GHOST_CMD_LOAD || s.request.command==SUSAMUNE_GHOST_CMD_DELETE)finish(SUSAMUNE_GHOST_STATUS_INVALID_FILE);
            else ++s.scan;
            return;
        }
        if(s.request.command==SUSAMUNE_GHOST_CMD_LOAD || s.request.command==SUSAMUNE_GHOST_CMD_DELETE){
            if(info.generation!=s.request.expectedGeneration){finish(SUSAMUNE_GHOST_STATUS_SLOT_UNSAFE);return;}
            if(s.request.command==SUSAMUNE_GHOST_CMD_LOAD && streamed()){
                s.bytes=MS_RECORDING_MANIFEST_BYTES;
                memcpy(payload(),manifest(),s.bytes);
                finish(0);
            }else{
                s.bytes=streamed()?MS_RECORDING_MANIFEST_BYTES:s.header.fileSize;
                s.phase=s.request.command==SUSAMUNE_GHOST_CMD_LOAD?READ:REMOVE;
            }
            return;
        }
        auto &page=s.page;const u32 row=page.totalCount++;
        u64 duration=(u64(page.totalDurationQfHi)<<32)|page.totalDurationQfLo;duration+=info.durationQf;
        page.totalDurationQfHi=u32(duration>>32);page.totalDurationQfLo=u32(duration);
        if(row>=page.first && page.count<SUSAMUNE_GHOST_CATALOG_PAGE_ENTRIES){
            auto &entry=page.entries[page.count++];entry.id=s.files[s.scan].index;entry.info=info;
            if(imported()){
                u32 n=0;while(n<31 && s.file[n]){entry.leaf[n]=s.file[n];++n;}
                if(streamed())memcpy(entry.leaf+n,".msgt",6);
                else memcpy(entry.leaf+n,".smsghost",10);
            }
        }
        ++s.scan;return;
    }
    if(s.phase==READ){
        if(!Ghost::inspectFile(payload(),s.bytes,&s.check) || s.check.fileChecksum!=s.header.fileChecksum){finish(SUSAMUNE_GHOST_STATUS_INVALID_FILE);return;}
        finish(0);return;
    }
    if(s.phase==REMOVE){finish(0);return;}
    if(s.phase==CREATE){s.created=true;s.phase=BLANK;}
    else if(s.phase==BLANK)s.phase=BODY;
    else if(s.phase==BODY)s.phase=COMMIT;
    else if(s.phase==COMMIT)s.phase=VERIFY;
    else if(s.phase==VERIFY){
        if(memcmp(&s.header,&s.check,256))ioError(-5);else finish(0);
    }
}
bool take(SusamuneGhostStorageResponse *out) {
    if(!initialized || s.phase!=DONE || !out)return false;
    *out=s.response;
    if(s.releaseTrace){
        const auto release=s.releaseTrace;
        s.releaseTrace=nullptr;
        s.trace=nullptr;
        release(MsRecordingWord(manifest()+16),MsRecordingWord(manifest()+20),!s.response.status);
    }
    s.phase=IDLE;
    return true;
}
}
#endif
