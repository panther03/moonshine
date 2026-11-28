"""Drive the production PPC client through stale receipts and cancellation."""
import ctypes as C
from pathlib import Path
import re
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
PREAMBLE = r'''
#include "susamune/state_storage.hxx"
#include "susamune/tas_tape_codec.hxx"
#include "susamune/state_export_plan.h"
#include "susamune/state_pool_memory.h"
#include "susamune/transfer_lease.hxx"
#include "susamune/transfer_publication.h"
#include "susamune/transfer_layout.h"
extern "C" void *memcpy(void *d,const void *s,size_t n) {u8 *a=(u8*)d;const u8*b=(const u8*)s;while(n--)*a++=*b++;return d;}
extern "C" void *memset(void *d,int c,size_t n) {u8*a=(u8*)d;while(n--)*a++=(u8)c;return d;}
extern "C" int memcmp(const void*a,const void*b,size_t n){for(size_t i=0;i<n;++i)if(((const u8*)a)[i]!=((const u8*)b)[i])return ((const u8*)a)[i]-((const u8*)b)[i];return 0;}
static TWLeaseControl testTransfer;
#define SUSAMUNE_TRANSFER_CLIENT_WIRE (&testTransfer)
static bool OSDisableInterrupts(){return true;}
static void OSRestoreInterrupts(bool){}
static SusamuneStateStorageMailbox testMailbox;
static u8 testPool[SUSAMUNE_STATE_POOL_SIZE], testStaging[SUSAMUNE_STATE_STAGING_SIZE];
static u8 testExtra[SUSAMUNE_STATE_POOL_EXTRA_SIZE];static bool expanded,relocated;
static StatePoolMemory statePoolMemory() {StatePoolMemory m={{testPool,testExtra},{relocated?SUSAMUNE_STATE_POOL_SIZE:SUSAMUNE_STATE_POOL_LEGACY_SIZE,
 expanded?SUSAMUNE_STATE_POOL_EXTRA_SIZE:0}};return m;}
static u8 thirdBank[SUSAMUNE_TRANSFER_POOL_THIRD_SIZE],fourthBank[SUSAMUNE_TRANSFER_POOL_FOURTH_SIZE];
static u8 fifthBank[SUSAMUNE_TRANSFER_POOL_FIFTH_SIZE];
static bool statePoolSharedMemory(StatePoolMemory &m){if(!TransferLease::sharedMap()||!expanded)return false;
 m.banks[2]=thirdBank;m.sizes[2]=sizeof(thirdBank);m.banks[3]=fourthBank;m.sizes[3]=sizeof(fourthBank);
 m.banks[4]=fifthBank;m.sizes[4]=sizeof(fifthBank);return true;}
struct CacheCall {const void *address;u32 size;};
static CacheCall flushed[32],invalidated[32]; static u32 flushCount,invalidateCount;
static u8 physical[192],expected[128];static bool watch,requestSawFlushed;
static void DCFlushRange(void *p,u32 n) {
 if(flushCount<32)flushed[flushCount++]={p,n};
 if(!watch)return;
 StatePoolMemory memory=statePoolMemory();
 for(u32 i=0;i<sizeof(physical);++i){StatePoolMemorySpan span;
  StatePoolMemorySpanAt(&memory,SUSAMUNE_STATE_POOL_SIZE-96+i,1,&span);
  __UINTPTR_TYPE__ a=(__UINTPTR_TYPE__)span.data,b=(__UINTPTR_TYPE__)p;
  if(a>=b && a-b<n)physical[i]=*span.data;}
 if(p==&testMailbox.request){requestSawFlushed=true;
  for(u32 i=0;i<sizeof(physical);++i)
   if(physical[i]!=(i>=32 && i<160?expected[i-32]:0xA5))requestSawFlushed=false;}
}
static void DCInvalidateRange(void *p,u32 n) {if(invalidateCount<32)invalidated[invalidateCount++]={p,n};}
static u64 OSGetTime() {return 0x123456789ABCULL;}
'''
EXPORTS = r'''
extern "C" {
__declspec(dllexport) void reset(u32 pending) {
 TransferLease::sPpc={};TransferLease::sControl={};TransferLease::sPublisher={};
 TransferLease::sMode=TransferLease::UNINITIALIZED;TransferLease::sOwner=0;TransferLease::sShared=false;
 testTransfer={};StateStorage::sTransferToken={};StateStorage::sTransferBorrow={};
 StateStorage::sTransferPhase=StateStorage::TRANSFER_NONE;
 StateStorage::sSharedBackend=StateStorage::sTransferFailed=StateStorage::sResultTaken=false;
 StateStorage::sResultReady=StateStorage::sKeepOwner=StateStorage::sAbandoned=false;
 StateStorage::sResultGeneration=0;StateStorage::sPending={};
 watch=requestSawFlushed=false;
 memset(&testMailbox,0,sizeof(testMailbox));
 testMailbox.response.magic=SUSAMUNE_STATE_STORAGE_MAGIC;
 testMailbox.response.version=SUSAMUNE_STATE_STORAGE_VERSION;
 testMailbox.response.available=1;testMailbox.response.configId=123;
 testMailbox.request.seq=pending;flushCount=invalidateCount=0;expanded=false;relocated=true;
 StateStorage::init();
}
__declspec(dllexport) u32 beginImport(u32 size,u32 offset) {return StateStorage::startImport(7,999,size,offset);}
__declspec(dllexport) u32 beginWindow(u32 packed,u32 offset,u32 size,u32 crc) {return StateStorage::startWindow(7,crc,packed,offset,size);}
__declspec(dllexport) u32 prepareWindow(u32 packed) {
 auto &h=testMailbox.header;memset(&h,0,sizeof(h));h.magic=SUSAMUNE_STATE_ARCHIVE_MAGIC;h.version=1;
 h.headerSize=sizeof(h);h.metadataSize=8;h.packedSize=packed;h.rawSize=packed*2;h.gameId=0x474D5345;
 h.buildCrc=12;h.snapshotVersion=15;h.configId=123;h.metadataCrc=SusamuneStateCrc(testMailbox.metadata,8);
 h.headerCrc=SusamuneStateHeaderCrc(&h);return h.headerCrc;
}
__declspec(dllexport) u32 poolSize(void) {return SUSAMUNE_STATE_POOL_SIZE;}
__declspec(dllexport) u32 stagingSize(void) {return SUSAMUNE_STATE_STAGING_SIZE;}
__declspec(dllexport) u32 version(void) {return SUSAMUNE_STATE_STORAGE_VERSION;}
__declspec(dllexport) u32 setVersion(u32 version) {
 testMailbox.response.version=version;StateStorage::init();return StateStorage::available();}
__declspec(dllexport) u32 legacyLayout(void) {
 relocated=false;StateStorage::init();return StateStorage::available();}
__declspec(dllexport) void revokeCapabilities(void) {relocated=expanded=false;}
__declspec(dllexport) u32 beginRename(u32 id,u32 crc,const char *name) {return StateStorage::rename(id,crc,name);}
__declspec(dllexport) u32 beginDelete(u32 id,u32 crc) {return StateStorage::remove(id,crc);}
__declspec(dllexport) const void *mailbox(void) {return &testMailbox;}
__declspec(dllexport) u32 beginExport(u32 size,u32 offset) {
 SusamuneStateArchiveHeader h={};h.metadataSize=8;h.packedSize=size;h.rawSize=size*2;
 h.gameId=0x474D5345;h.buildCrc=1234;h.snapshotVersion=15;
 const u32 meta[2]={1,2}; return StateStorage::startExport(h,meta,offset);
}
__declspec(dllexport) void acknowledge(u32 status,u32 change,u32 oldSeq) {
 auto &r=testMailbox.request;auto &receipt=testMailbox.receipt;
 receipt.session=r.session;receipt.command=r.command;receipt.id=r.id;
 receipt.seq=r.seq;testMailbox.response.ackSeq=r.seq;testMailbox.response.status=status;
 if(change==1)receipt.session^=1;if(change==2)receipt.command^=1;if(change==3)receipt.id^=1;
 if(change==4)receipt.seq^=1;
 if(oldSeq)testMailbox.response.ackSeq=oldSeq;
}
__declspec(dllexport) u32 result(void) {StateStorage::Result r;if(!StateStorage::takeResult(r))return 999;StateStorage::consumeResult(r);return r.status;}
__declspec(dllexport) u32 projectResult(void) {StateStorage::Result r;if(!StateStorage::takeProjectResult(r))return 999;StateStorage::consumeResult(r);return r.status;}
__declspec(dllexport) u32 beginProject(const char *name) {return StateStorage::projectBegin(name);}
__declspec(dllexport) u32 beginProjectRead(u32 id,u32 crc) {return StateStorage::projectRead(id,crc);}
__declspec(dllexport) u32 beginProjectCatalog(void) {return StateStorage::projectCatalog(0);}
__declspec(dllexport) u32 prepareProject(u32 corrupt) {
 auto &p=testMailbox.tasProject;memset(&p,0,sizeof(p));
 p.magic=SUSAMUNE_TAS_MAGIC;p.version=SUSAMUNE_TAS_VERSION;p.projectId=10;p.generation=1;
 p.gameId=0x474D5350;p.buildCrc=23;p.configId=123;p.sceneKey=0x01020000;
 p.currentRole=1;p.componentCount=2;memcpy(p.name,"Test TAS",9);p.startKey[1]=123;
 p.components[0]={1,101,100,0,p.sceneKey};p.components[1]={2,102,120,42,p.sceneKey};
 p.tape={3,103,676};p.tapeFrames=42;
 if(corrupt==1)p.components[1].componentId=1;if(corrupt==2)p.components[0].frames=1;
 if(corrupt==3)p.components[1].frames=SUSAMUNE_TAS_MAX_FRAMES+1;if(corrupt==4)p.currentRole=2;
 if(corrupt==5)p.components[2].sceneKey=1;if(corrupt==6)p.components[1].packedBytes=SUSAMUNE_STATE_POOL_EXPANDED_SIZE;
 if(corrupt==7)p.componentCount=3;if(corrupt==8)p.startKey[1]=0;
 if(corrupt==9)p.tape.componentId=0;
 p.checksum=SusamuneTasManifestCrc(&p);return p.checksum;
}
__declspec(dllexport) u32 projectValid(void) {return SusamuneTasManifestValid(&testMailbox.tasProject);}
__declspec(dllexport) u32 beginProjectCommit(u32 previous) {return StateStorage::projectCommit(testMailbox.tasProject,previous);}
__declspec(dllexport) void projectReceipt(u32 corrupt) {
 acknowledge(0,0,0);auto&p=testMailbox.tasProject;auto&r=testMailbox.receipt;
 testMailbox.response.resultId=10;r.headerCrc=p.checksum;
 if(corrupt==1)r.headerCrc^=1;if(corrupt==2)testMailbox.response.resultId++;
 if(corrupt==3)p.name[0]^=1;
 if(corrupt==4){p.name[0]^=1;p.checksum=SusamuneTasManifestCrc(&p);r.headerCrc=p.checksum;}
}
__declspec(dllexport) u32 beginProjectExport(u32 corrupt) {
 SusamuneStateArchiveHeader h={};h.metadataSize=8;h.packedSize=100;h.rawSize=200;
 h.gameId=0x474D5345;h.buildCrc=1234;h.snapshotVersion=15;
 const u32 meta[2]={123,456};SusamuneTasRequest context={10,0,1,0,345,{0,0},0};
 if(corrupt==1)context.componentId=7;if(corrupt==2)context.role=3;
 context.checksum=SusamuneTasRequestCrc(&context);if(corrupt==3)context.checksum^=1;
 return StateStorage::startExport(h,meta,32,&context);
}
__declspec(dllexport) void exportReceipt(u32 id) {
 acknowledge(0,0,0);auto &r=testMailbox.receipt;auto &h=testMailbox.header;
 testMailbox.response.resultId=id;r.headerCrc=h.headerCrc;r.packedSize=h.packedSize;
 r.metadataSize=h.metadataSize;r.reserved=SusamuneStateCrc(testMailbox.resultName,32);
}
__declspec(dllexport) u32 beginProjectImport(u32 corrupt) {
 SusamuneTasRequest context={10,7,1,1,345,{0,0},0};
 if(corrupt==1)context.componentId=8;if(corrupt==2)context.role=4;
 if(corrupt==3)context.reserved[1]=1;
 context.checksum=SusamuneTasRequestCrc(&context);if(corrupt==4)context.checksum^=1;
 return StateStorage::startImport(7,999,100,0,&context);
}
__declspec(dllexport) u32 projectContextFlushedBeforeRequest(void) {
 int context=-1,request=-1;for(u32 i=0;i<flushCount;++i){
  if(flushed[i].address==&testMailbox.tasRequest && flushed[i].size==32)context=i;
  if(flushed[i].address==&testMailbox.request)request=i;}
 return context>=0 && request>context && testMailbox.tasRequest.projectId==10;
}
__declspec(dllexport) void windowReceipt(u32 corrupt) {
 acknowledge(0,0,0);auto &r=testMailbox.receipt;auto &h=testMailbox.header;auto &w=testMailbox.window;
 r.headerCrc=h.headerCrc;r.packedSize=h.packedSize;r.metadataSize=h.metadataSize;
 r.reserved=SusamuneStateCrc(testMailbox.resultName,32);testMailbox.response.resultId=testMailbox.request.id;
 w.offset=testMailbox.request.poolOffset;w.size=testMailbox.request.reserved&SUSAMUNE_STATE_WINDOW_SIZE_MASK;w.checksum=42;
 testMailbox.response.transferred=w.size;
 if(corrupt==1)w.offset++;if(corrupt==2)w.size--;if(corrupt==3)w.reserved[4]=1;
 if(corrupt==4)testMailbox.response.transferred--;if(corrupt==5)testMailbox.metadata[0]^=1;
 if(corrupt==6)testMailbox.response.resultId++;if(corrupt==7)r.headerCrc++;
 if(corrupt==8)w.size|=SUSAMUNE_STATE_WINDOW_TAIL;
}
__declspec(dllexport) void tick(void) {StateStorage::update();}
__declspec(dllexport) u32 busy(void) {return StateStorage::busy();}
__declspec(dllexport) u32 cancel(void) {return StateStorage::cancel();}
__declspec(dllexport) u32 seq(void) {return testMailbox.request.seq;}
__declspec(dllexport) u32 command(void) {return testMailbox.request.command;}
__declspec(dllexport) void clearCacheLog(void) {flushCount=invalidateCount=0;}
__declspec(dllexport) u32 stagingInvalidations(void) {
 u32 count=0;for(u32 i=0;i<invalidateCount;++i) if(invalidated[i].address==testStaging)++count;return count;
}
__declspec(dllexport) u32 projectScratchFlushedBeforeRequest(void) {
 int scratch=-1,request=-1;for(u32 i=0;i<flushCount;++i){
  if(flushed[i].address==testStaging && flushed[i].size==SUSAMUNE_STATE_CHUNK_SIZE)scratch=i;
  if(flushed[i].address==&testMailbox.request)request=i;}
 return scratch>=0 && request>scratch;
}
__declspec(dllexport) u32 projectScratchInvalidated(void) {
 for(u32 i=0;i<invalidateCount;++i)
  if(invalidated[i].address==testStaging && invalidated[i].size==SUSAMUNE_STATE_CHUNK_SIZE)return 1;
 return 0;
}
__declspec(dllexport) u32 poolTailInvalidated(u32 offset,u32 size) {
 for(u32 i=0;i<invalidateCount;++i) if(invalidated[i].address==testPool+offset && invalidated[i].size==size)return 1;
 return 0;
}
__declspec(dllexport) u32 headerValid(void) {return SusamuneStateHeaderValid(&testMailbox.header);}
__declspec(dllexport) void expand(void) {expanded=true;StateStorage::init();}
__declspec(dllexport) u32 prepareCompaction(void) {
 expanded=true;StateStorage::init();StatePoolMemory memory=statePoolMemory();
 StateSlotPool pool={};pool.slots[0]={0,SUSAMUNE_STATE_POOL_SIZE-64};
 pool.slots[1]={SUSAMUNE_STATE_POOL_SIZE-64,96};
 pool.slots[2]={SUSAMUNE_STATE_POOL_SIZE+32,128};pool.used=SUSAMUNE_STATE_POOL_SIZE+160;
 for(u32 i=0;i<128;++i)expected[i]=(u8)(i*17+3);
 StatePoolMemoryCopyIn(&memory,pool.slots[2].offset,expected,128);
 memset(physical,0xA5,sizeof(physical));watch=true;
 if(!StateSlotPoolClearBanked(&pool,&memory,1))return 0;
 return pool.slots[2].offset==SUSAMUNE_STATE_POOL_SIZE-64;
}
__declspec(dllexport) u32 exportFlushedCompaction(void) {return requestSawFlushed;}
__declspec(dllexport) u32 exactPoolFlushes(void) {
 u32 count=0;for(u32 i=0;i<flushCount;++i){const CacheCall&f=flushed[i];
  if((f.address==testPool+SUSAMUNE_STATE_POOL_SIZE-64 && f.size==64) ||
     (f.address==testExtra && f.size==64))++count;}
 return count;
}
__declspec(dllexport) u32 extraInvalidated(u32 size) {
 for(u32 i=0;i<invalidateCount;++i)if(invalidated[i].address==testExtra && invalidated[i].size==size)return 1;return 0;}
__declspec(dllexport) u32 prepareMutation(void) {
 auto &h=testMailbox.header;memset(&h,0,sizeof(h));h.magic=SUSAMUNE_STATE_ARCHIVE_MAGIC;h.version=1;
 h.headerSize=sizeof(h);h.metadataSize=8;h.packedSize=100;h.rawSize=200;h.gameId=0x474D5345;
 h.buildCrc=12;h.snapshotVersion=15;h.configId=777;memcpy(h.name,"Original",9);
 h.headerCrc=SusamuneStateHeaderCrc(&h);
 return h.headerCrc;
}
__declspec(dllexport) void mutationReceipt(u32 corruption) {
 auto &h=testMailbox.header;
 acknowledge(0,0,0);auto &r=testMailbox.receipt;r.headerCrc=h.headerCrc;r.packedSize=h.packedSize;r.metadataSize=h.metadataSize;
 testMailbox.response.resultId=testMailbox.request.id;
 memcpy(testMailbox.resultName,"Renamed state",14);r.reserved=SusamuneStateCrc(testMailbox.resultName,32);
 if(corruption==1)testMailbox.resultName[0]^=1;if(corruption==2)testMailbox.response.resultId^=1;
 if(corruption==3)r.headerCrc^=1;if(corruption==4)h.headerCrc^=1;
}
__declspec(dllexport) u32 renamedResult(void) {
 StateStorage::Result r;if(!StateStorage::takeResult(r))return 0;StateStorage::consumeResult(r);
 return !r.status&&!r.metadata&&SusamuneStateHeaderValid(&r.header)&&r.name[0]=='R' && r.name[8]=='s' && r.header.name[0]=='O';
}
static u8 tapeFrames[65536],tapeTransitions[512];
__declspec(dllexport) u32 beginTape(u32 frames,u32 transitions,u32 fault) {
 SusamuneTasTakeData take={};take.version=1;take.frames=take.position=frames;
 take.transitionCount=transitions;take.originKey[0]=17;take.startScene=take.endScene=0x10203;
 if(fault==1)take.reserved[2]=1;if(fault==2)take.flags=1;
 for(u32 i=0;i<sizeof(tapeFrames);++i)tapeFrames[i]=(u8)(i%251);
 for(u32 i=0;i<sizeof(tapeTransitions);++i)tapeTransitions[i]=(u8)(i%197);
 SusamuneStateArchiveHeader h={};h.gameId=0x474D5350;h.buildCrc=123;
 SusamuneTasRequest request={10,0,0,3,0,{0,0},0};request.checksum=SusamuneTasRequestCrc(&request);
 return StateStorage::startTapeExport(h,take,fault==3?0:tapeFrames,tapeTransitions,request);
}
__declspec(dllexport) u32 beginPackedTape(u32 fault) {
 SusamuneTasTakeData take={};take.version=SUSAMUNE_TAS_PACKED_TAPE_VERSION;take.frames=take.position=8192;
 take.transitionCount=2;take.originKey[0]=17;take.startScene=take.endScene=0x10203;
 unsigned bytes=TasTape::kIndex;
 for(u32 i=0;i<take.frames;++i){
  TasTape::Frame frame={};frame.input.buttons=i/8;frame.fingerprint=i*7;
  if(!TasTape::append(tapeFrames,i,bytes,frame))return 0;
 }
 take.reserved[0]=bytes;
 if(fault==1)tapeFrames[0]^=4;
 for(u32 i=0;i<sizeof(tapeTransitions);++i)tapeTransitions[i]=(u8)(i%197);
 SusamuneStateArchiveHeader h={};h.gameId=0x474D5350;h.buildCrc=123;
 SusamuneTasRequest request={10,0,0,3,0,{0,0},0};request.checksum=SusamuneTasRequestCrc(&request);
 return StateStorage::startTapeExport(h,take,tapeFrames,tapeTransitions,request);
}
__declspec(dllexport) u32 tapeExportOwnership(void) {
 int staging=-1,request=-1;for(u32 i=0;i<flushCount;++i){
  if(flushed[i].address==testStaging && flushed[i].size==testMailbox.header.packedSize)staging=i;
  if(flushed[i].address==&testMailbox.request)request=i;}
 return staging>=0 && request>staging && testMailbox.request.poolOffset==0 && testMailbox.tasRequest.role==3;
}
__declspec(dllexport) u32 completeTapeExport(void) {
 auto &h=testMailbox.header;h.payloadCrc=SusamuneStateCrc(testStaging,h.packedSize);h.headerCrc=SusamuneStateHeaderCrc(&h);
 exportReceipt(3);StateStorage::update();StateStorage::Result result;
 if(!StateStorage::takeResult(result))return 0;StateStorage::consumeResult(result);return result.status==0;
}
__declspec(dllexport) u32 beginTapeRead(void) {
 const auto&h=testMailbox.header;SusamuneTasManifest p={};p.magic=SUSAMUNE_TAS_MAGIC;p.version=SUSAMUNE_TAS_VERSION;
 p.projectId=10;p.generation=1;p.gameId=h.gameId;p.buildCrc=h.buildCrc;p.configId=h.configId;
 p.sceneKey=h.sceneKey;p.componentCount=1;p.startKey[0]=17;memcpy(p.name,"Tape",5);
 const auto&t=*(const SusamuneTasTakeData*)testMailbox.metadata;p.tapeFrames=t.frames;
 p.components[0]={1,101,100,0,p.sceneKey};p.tape={3,h.headerCrc,h.packedSize};
 p.checksum=SusamuneTasManifestCrc(&p);return StateStorage::startTapeImport(p);
}
__declspec(dllexport) void tapeImportReceipt(u32 fault) {
 if(fault==1)testStaging[testMailbox.header.packedSize-1]^=1;
 if(fault==2)testMailbox.metadata[0]^=1;
 if(fault==3)testStaging[0]=1;
 exportReceipt(3);StateStorage::update();
}
__declspec(dllexport) u32 readTape(void) {
 StateStorage::Result result;SusamuneTasTakeData take;const void*frames,*transitions;
 if(!StateStorage::takeResult(result))return 0;
 struct Consume {StateStorage::ResultToken token;~Consume(){StateStorage::consumeResult(token);}} consumed={result.token};
 if(!StateStorage::tapePayload(result,take,frames,transitions))return 0;
 const auto*frameData=static_cast<const u8*>(frames);
 if(frameData!=testStaging+4||transitions!=testStaging+4+SusamuneTasFrameBytes(&take))return 0;
 if(take.version==SUSAMUNE_TAS_PACKED_TAPE_VERSION){
  if(take.frames!=8192)return 0;
  for(u32 i=0;i<take.frames;++i){
   const auto frame=TasTape::frameAt(frameData,i);
   if(frame.input.buttons!=i/8||frame.fingerprint!=i*7)return 0;
  }
 }else{
  for(u32 i=0;i<take.frames*16;++i)if(frameData[i]!=(u8)(i%251))return 0;
 }
 for(u32 i=0;i<take.transitionCount*16;++i)if(((const u8*)transitions)[i]!=(u8)(i%197))return 0;
 return 1;
}
}
'''


class StateStorageClientTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        compiler = ROOT / 'toolchain/clang++.exe'
        if not compiler.exists(): raise unittest.SkipTest('Bundled host compiler required')
        cls.temp = tempfile.TemporaryDirectory(prefix='moonshine-state-client-')
        cls.addClassCleanup(cls.temp.cleanup)
        path = Path(cls.temp.name)
        source = (ROOT / 'src/state_storage.cpp').read_text()
        source = re.sub(r'^#(?:include|pragma) .*$', '', source, flags=re.M)
        start = source.index('#if IS_EMULATOR\nconst u32 kMailbox')
        end = source.index('#endif', start)+len('#endif')
        source = source[:start] + '''const size_t kMailbox=reinterpret_cast<size_t>(&testMailbox);
const size_t kStaging=reinterpret_cast<size_t>(testStaging);''' + source[end:]
        lease = re.sub(r'^#include[^\n]*\n', '', (ROOT/'src/transfer_lease.cpp').read_text(), flags=re.M)
        fixture = PREAMBLE + lease + source + EXPORTS
        if hasattr(cls, 'fixture_transform'): fixture = cls.fixture_transform(fixture)
        fixture += getattr(cls, 'fixture_source', '')
        (path / 'test.cpp').write_text(fixture)
        proc = subprocess.run([str(compiler), '--target=x86_64-pc-windows-msvc', '-shared', '-O1', '-DIS_EMULATOR=0',
            '-fno-builtin', '-fno-exceptions', '-nostdlib', '-fuse-ld=lld', '-Xlinker', '/noentry',
            '-I', str(ROOT/'include'), str(path/'test.cpp'), '-o', str(path/'test.dll')], capture_output=True, text=True)
        if proc.returncode: raise RuntimeError(proc.stdout+proc.stderr)
        cls.lib = C.CDLL(str(path/'test.dll'))
        cls.lib.beginRename.argtypes = [C.c_uint, C.c_uint, C.c_char_p]
        cls.lib.beginProject.argtypes = [C.c_char_p]
        cls.lib.mailbox.restype = C.c_void_p
        cls.pool_size,cls.staging_size=cls.lib.poolSize(),cls.lib.stagingSize()
        cls.addClassCleanup(lambda: C.windll.kernel32.FreeLibrary(C.c_void_p(cls.lib._handle)))

    def setUp(self): self.lib.reset(0)

    def test_tape_export_and_import_use_staging_for_zero_and_maximum_timelines(self):
        for frames, transitions in ((0,0),(27,2),(4096,32)):
            with self.subTest(frames=frames,transitions=transitions):
                self.setUp()
                self.assertEqual(self.lib.beginTape(frames,transitions,0),1)
                self.assertEqual(self.lib.tapeExportOwnership(),1)
                self.assertEqual(self.lib.completeTapeExport(),1)
                self.lib.clearCacheLog()
                self.assertEqual(self.lib.beginTapeRead(),1)
                self.assertEqual(self.lib.stagingInvalidations(),0)
                self.lib.tapeImportReceipt(0)
                self.assertEqual(self.lib.stagingInvalidations(),1)
                self.assertEqual(self.lib.readTape(),1)

    def test_tape_input_bounds_and_reserved_fields_reject_before_publication(self):
        for frames, transitions, fault in ((4097,0,0),(1,33,0),(0,1,0),(1,0,1),(1,0,2),(1,0,3)):
            with self.subTest(values=(frames,transitions,fault)):
                self.setUp()
                self.assertEqual(self.lib.beginTape(frames,transitions,fault),0)
                self.assertEqual(self.lib.command(),0)

    def test_failed_tape_read_never_exposes_corrupted_staging(self):
        for fault in (1,2,3):
            with self.subTest(fault=fault):
                self.setUp();self.assertEqual(self.lib.beginTape(20,2,0),1)
                self.assertEqual(self.lib.completeTapeExport(),1)
                self.assertEqual(self.lib.beginTapeRead(),1)
                self.lib.tapeImportReceipt(fault)
                self.assertEqual(self.lib.readTape(),0)

    def test_packed_tape_round_trip_keeps_index_and_transitions(self):
        self.assertEqual(self.lib.beginPackedTape(0), 1)
        self.assertEqual(self.lib.tapeExportOwnership(), 1)
        self.assertEqual(self.lib.completeTapeExport(), 1)
        self.assertEqual(self.lib.beginTapeRead(), 1)
        self.lib.tapeImportReceipt(0)
        self.assertEqual(self.lib.readTape(), 1)

    def test_packed_tape_rejects_bad_index_even_with_valid_transport_checksums(self):
        self.assertEqual(self.lib.beginPackedTape(1), 1)
        self.assertEqual(self.lib.completeTapeExport(), 1)
        self.assertEqual(self.lib.beginTapeRead(), 1)
        self.lib.tapeImportReceipt(0)
        self.assertEqual(self.lib.readTape(), 0)

    def test_project_manifest_enforces_roles_identity_capacity_and_start(self):
        self.lib.prepareProject(0)
        self.assertEqual(self.lib.projectValid(),1)
        for corruption in range(1,10):
            self.lib.prepareProject(corruption)
            self.assertEqual(self.lib.projectValid(),0)
            self.assertEqual(self.lib.beginProjectCommit(0),0)
            self.assertEqual(self.lib.seq(),0)

    def test_project_read_receipt_is_checked_and_not_consumed_by_state_manager(self):
        for corruption in range(4):
            self.lib.reset(0)
            crc=self.lib.prepareProject(0)
            self.assertEqual(self.lib.beginProjectRead(10,crc),1)
            self.lib.projectReceipt(corruption);self.lib.tick()
            self.assertEqual(self.lib.result(),999)
            self.assertEqual(self.lib.projectResult(),0 if corruption==0 else 3)
            self.assertEqual(self.lib.projectResult(),999)

    def test_project_context_is_validated_and_published_before_transfer_request(self):
        for corruption in range(1,5):
            self.assertEqual(self.lib.beginProjectImport(corruption),0)
            self.assertEqual(self.lib.seq(),0)
        self.assertEqual(self.lib.beginProjectImport(0),1)
        self.assertEqual(self.lib.projectContextFlushedBeforeRequest(),1)
        self.lib.acknowledge(3,0,0);self.lib.tick()
        self.assertEqual(self.lib.projectResult(),999)
        self.assertEqual(self.lib.result(),3)

    def test_project_commit_owns_mailbox_until_receipt_and_cannot_be_canceled(self):
        self.lib.prepareProject(0)
        self.assertEqual(self.lib.beginProjectCommit(0),1)
        self.assertEqual(self.lib.cancel(),0)
        self.assertEqual(self.lib.beginProject(b'Other'),0)
        self.lib.projectReceipt(0);self.lib.tick()
        self.assertEqual(self.lib.projectResult(),0)
        self.assertEqual(self.lib.beginProject(b'Other'),1)

    def test_all_project_operations_keep_their_project_result_route(self):
        for operation in ('begin', 'read', 'catalog'):
            with self.subTest(operation=operation):
                self.lib.reset(0)
                accepted = (self.lib.beginProject(b'New') if operation == 'begin' else
                            self.lib.beginProjectRead(10, 0) if operation == 'read' else
                            self.lib.beginProjectCatalog())
                self.assertEqual(accepted, 1)
                sequence = self.lib.seq()
                self.assertEqual(self.lib.cancel(), 0)
                self.assertEqual(self.lib.seq(), sequence)
                self.lib.acknowledge(3, 0, 0); self.lib.tick()
                self.assertEqual(self.lib.result(), 999)
                self.assertEqual(self.lib.projectResult(), 3)

    def test_project_commit_hands_off_scratch_until_matching_receipt(self):
        self.lib.prepareProject(0)
        self.assertEqual(self.lib.beginProjectCommit(0), 1)
        self.assertEqual(self.lib.projectScratchFlushedBeforeRequest(), 1)
        self.lib.clearCacheLog()
        self.lib.acknowledge(3, 1, 0); self.lib.tick()
        self.assertEqual(self.lib.stagingInvalidations(), 0)
        self.assertEqual(self.lib.busy(), 1)
        self.lib.acknowledge(3, 0, 0); self.lib.tick()
        self.assertEqual(self.lib.projectScratchInvalidated(), 1)
        self.assertEqual(self.lib.projectResult(), 3)

    def test_commit_receipt_must_match_the_submitted_project_contents(self):
        self.lib.prepareProject(0)
        self.assertEqual(self.lib.beginProjectCommit(0), 1)
        self.lib.projectReceipt(4); self.lib.tick()
        self.assertEqual(self.lib.projectResult(), 3)

    def test_rejected_export_context_keeps_borrowed_metadata_unchanged(self):
        for corruption in (1, 2, 3):
            self.lib.reset(0)
            self.lib.prepareWindow(100)
            before = C.string_at(self.lib.mailbox(), 8192)
            self.assertEqual(self.lib.beginProjectExport(corruption), 0)
            self.assertEqual(C.string_at(self.lib.mailbox(), 8192), before)
        self.assertEqual(self.lib.beginProjectExport(0), 1)
        self.assertEqual(self.lib.projectContextFlushedBeforeRequest(), 1)

    def test_export_receipt_requires_a_valid_new_file_identity(self):
        for identity in (0, 100000000, 1):
            self.lib.reset(0)
            self.assertEqual(self.lib.beginExport(100, 32), 1)
            self.lib.exportReceipt(identity); self.lib.tick()
            self.assertEqual(self.lib.result(), 0 if identity == 1 else 3)

    def test_all_four_receipt_identity_fields_must_match(self):
        self.assertEqual(self.lib.beginImport(100,0),1)
        for field in (1,2,3,4):
            self.lib.acknowledge(3,field,0);self.lib.tick()
            self.assertEqual(self.lib.busy(),1)
            self.assertEqual(self.lib.result(),999)
        self.lib.acknowledge(3,0,0);self.lib.tick()
        self.assertEqual(self.lib.busy(),0)
        self.assertEqual(self.lib.result(),3)

    def test_cancel_keeps_import_cache_ownership_until_own_receipt(self):
        self.assertEqual(self.lib.beginImport(0x400123,0x200000),1)
        old=self.lib.seq();self.lib.clearCacheLog()
        self.assertEqual(self.lib.cancel(),1)
        self.assertEqual(self.lib.command(),4)
        self.assertEqual(self.lib.stagingInvalidations(),0)
        self.lib.acknowledge(6,0,old);self.lib.tick()
        self.assertEqual(self.lib.busy(),1)
        self.assertEqual(self.lib.stagingInvalidations(),0)
        self.lib.acknowledge(6,0,0);self.lib.tick()
        self.assertEqual(self.lib.busy(),0)
        self.assertEqual(self.lib.stagingInvalidations(),1)
        self.assertEqual(self.lib.poolTailInvalidated(0x200000,0x123),1)
        self.assertEqual(self.lib.result(),6)

    def test_long_wait_never_unlocks_or_overwrites_request(self):
        self.assertEqual(self.lib.beginImport(100,0),1)
        seq=self.lib.seq()
        for _ in range(2000):self.lib.tick()
        self.assertEqual(self.lib.busy(),1)
        self.assertEqual(self.lib.beginExport(100,0),0)
        self.assertEqual(self.lib.seq(),seq)

    def test_reinjection_retires_prior_client_before_new_requests(self):
        self.lib.reset(400)
        self.assertEqual(self.lib.busy(),1)
        self.assertEqual(self.lib.seq(),401)
        self.assertEqual(self.lib.command(),4)
        self.assertEqual(self.lib.beginImport(100,0),0)
        self.lib.acknowledge(6,0,0);self.lib.tick()
        self.assertEqual(self.lib.result(),6)
        self.assertEqual(self.lib.beginImport(100,0),1)

    def test_export_fills_valid_crc_header_but_refuses_bad_ranges(self):
        for size,offset in ((0,0),(self.pool_size+1,0),(100,self.pool_size)):
            self.assertEqual(self.lib.beginExport(size,offset),0)
        self.assertEqual(self.lib.beginExport(100,32),1)
        self.assertEqual(self.lib.headerValid(),1)

    def test_old_launcher_refuses_extra_bank_and_new_launcher_splits_cache_ranges(self):
        self.assertEqual(self.lib.beginImport(self.staging_size+256,self.pool_size-16),0)
        self.lib.expand()
        self.assertEqual(self.lib.beginImport(self.staging_size+256,self.pool_size-16),1)
        self.lib.clearCacheLog();self.lib.acknowledge(3,0,0);self.lib.tick()
        self.assertEqual(self.lib.poolTailInvalidated(self.pool_size-16,16),1)
        self.assertEqual(self.lib.extraInvalidated(240),1)

    def test_previous_protocol_with_old_bank_boundary_exposes_no_service(self):
        self.assertGreater(self.lib.version(),3)
        for version in (2,3,4,5):
            with self.subTest(version=version):
                self.lib.reset(0)
                self.assertEqual(self.lib.setVersion(version),0)
                self.assertEqual(self.lib.beginImport(100,0),0)
                self.assertEqual(self.lib.beginExport(100,0),0)
                self.assertEqual(self.lib.beginRename(7,999,b'Name'),0)
                self.assertEqual(self.lib.beginDelete(7,999),0)
                self.assertEqual(self.lib.seq(),0)

    def test_current_protocol_requires_matching_full_primary_capability(self):
        self.assertEqual(self.lib.legacyLayout(),0)
        self.assertEqual(self.lib.beginImport(100,0),0)
        self.assertEqual(self.lib.beginExport(100,0),0)
        self.assertEqual(self.lib.seq(),0)

    def test_pending_import_keeps_its_latched_bank_map_if_capability_bytes_change(self):
        self.lib.expand()
        self.assertEqual(self.lib.beginImport(self.staging_size+256,self.pool_size-16),1)
        self.lib.revokeCapabilities()
        self.lib.clearCacheLog();self.lib.acknowledge(3,0,0);self.lib.tick()
        self.assertEqual(self.lib.poolTailInvalidated(self.pool_size-16,16),1)
        self.assertEqual(self.lib.extraInvalidated(240),1)
        self.assertEqual(self.lib.busy(),0)

    def test_export_flushes_dirty_compacted_slot_before_publishing_request(self):
        self.assertEqual(self.lib.prepareCompaction(),1)
        self.lib.clearCacheLog()
        self.assertEqual(self.lib.exportFlushedCompaction(),0)
        self.assertEqual(self.lib.beginExport(128,self.pool_size-64),1)
        self.assertEqual(self.lib.exactPoolFlushes(),2)
        self.assertEqual(self.lib.exportFlushedCompaction(),1,
                         'ARM must see both compacted pieces before the export request')

    def test_name_bounds_and_mutations_hold_ownership_through_receipt(self):
        for name in (None, b'', b'a'*32, b'a\nb', b'\xFF'):
            self.assertEqual(self.lib.beginRename(7,999,name),0)
        self.assertEqual(self.lib.beginRename(0,999,b'Name'),0)
        self.assertEqual(self.lib.beginDelete(100000000,999),0)
        for command in (5,6):
            with self.subTest(command=command):
                self.lib.reset(0)
                accepted = self.lib.beginRename(7,999,b'a'*31) if command==5 else self.lib.beginDelete(7,999)
                self.assertEqual(accepted,1)
                self.assertEqual(self.lib.command(),command)
                self.assertEqual(self.lib.cancel(),0)
                self.assertEqual(self.lib.beginImport(100,0),0)
                self.lib.acknowledge(7,3,0);self.lib.tick()
                self.assertEqual(self.lib.busy(),1)
                self.lib.acknowledge(7,0,0);self.lib.tick()
                self.assertEqual(self.lib.result(),7)
                self.assertEqual(self.lib.busy(),0)

    def test_effective_name_is_separate_from_immutable_header_and_has_receipt_crc(self):
        for corrupt in range(5):
            with self.subTest(corrupt=corrupt):
                self.lib.reset(0)
                crc=self.lib.prepareMutation()
                self.assertEqual(self.lib.beginRename(7,crc,b'Renamed state'),1)
                self.lib.mutationReceipt(corrupt);self.lib.tick()
                if corrupt:self.assertEqual(self.lib.result(),3)
                else:self.assertEqual(self.lib.renamedResult(),1)

    def test_window_bounds_and_verified_receipt_before_releasing_staging(self):
        for packed,offset,size in ((0,0,1),(100,100,1),(100,0,101),(100,0,0),
                                   (0x500000,0,self.staging_size+1),(100,0xffffffff,10)):
            self.assertEqual(self.lib.beginWindow(packed,offset,size,123),0)
        for corrupt in range(8):
            with self.subTest(corrupt=corrupt):
                self.lib.reset(0)
                crc=self.lib.prepareWindow(0x500123)
                self.assertEqual(self.lib.beginWindow(0x500123,0x400000,0x100123,crc),1)
                self.lib.clearCacheLog()
                self.lib.windowReceipt(corrupt);self.lib.tick()
                self.assertEqual(self.lib.result(),3 if corrupt else 0)
                self.assertEqual(self.lib.stagingInvalidations(),1)
                self.assertEqual(self.lib.busy(),0)

    def test_canceled_window_rejects_late_read_receipt_and_keeps_ownership(self):
        crc=self.lib.prepareWindow(0x500000)
        self.assertEqual(self.lib.beginWindow(0x500000,0x400000,0x100000,crc),1)
        old=self.lib.seq();self.lib.clearCacheLog()
        self.assertEqual(self.lib.cancel(),1)
        self.lib.acknowledge(0,0,old);self.lib.tick()
        self.assertEqual(self.lib.stagingInvalidations(),0)
        self.assertEqual(self.lib.busy(),1)
        self.lib.acknowledge(6,0,0);self.lib.tick()
        self.assertEqual(self.lib.result(),6)
        self.assertEqual(self.lib.stagingInvalidations(),1)


if __name__ == '__main__': unittest.main()
