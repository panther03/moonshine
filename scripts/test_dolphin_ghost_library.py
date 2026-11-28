"""Exercise native library transactions using the real CARD job worker."""
from pathlib import Path
import ctypes as C
import os,struct,subprocess,unittest,zlib
import test_dolphin_files
from test_ghost_trace_reader import capture, fnv, record
ROOT=Path(__file__).resolve().parents[1];OUT=Path(os.environ.get('MOONSHINE_TEST_WORK', ROOT/'build/test-dolphin-library'))
class Response(C.Structure):
 _fields_=[('magic',C.c_uint),('version',C.c_ushort),('flags',C.c_ushort),('seq',C.c_uint),('status',C.c_int),('bytes',C.c_uint),('generation',C.c_uint),('slot',C.c_uint),('count',C.c_ushort),('profile',C.c_ushort)]
def streamed_fixture(nonce=17, run=23, profile=0):
 body = bytearray(capture([record(body=bytes(range(250))*80)], game=0x474d534a))
 cap = 0x2ffff
 for at, word in ((16,nonce),(20,run),(28,cap),(64,run),
                  (len(body)-28,run),(len(body)-16,cap)):
  struct.pack_into('>I',body,at,word)
 struct.pack_into('>I',body,60,fnv(body[:60]))

 manifest = bytearray(256)
 struct.pack_into('>IHHI',manifest,0,0x4d53474d,1,256,256)
 for at, word in ((16,nonce),(20,run),(24,cap),(32,0x474d534a),(48,0xffffffff),
                  (52,150),(56,50),(60,150),(64,100),(68,1),(84,nonce),(88,run),
                  (224,len(body)),(228,1),(232,fnv(body[:60])),(236,fnv(body[-32:])),
                  (240,1)):
  struct.pack_into('>I',manifest,at,word)
 manifest[38:43] = bytes((profile,3,2,0,0))
 manifest[43:48] = bytes((4,13,0,255,0))
 manifest[93] = 5
 manifest[95] = 1
 manifest[120:125] = b'Trace'
 struct.pack_into('>I',manifest,12,zlib.crc32(manifest))
 return bytes(manifest), bytes(body)

class Tests(unittest.TestCase):
 @classmethod
 def setUpClass(cls):
  OUT.mkdir(parents=True,exist_ok=True)
  source=(ROOT/'native/dolphin_https/library.cpp').read_text();source='\n'.join(l for l in source.splitlines() if not l.startswith('#include'))
  source=source.replace('NativeStorage::region','SUSAMUNE_GAME_VERSION')
  source=source.replace('Work &s=*reinterpret_cast<Work *>(DOLPHIN_LIBRARY_WORK_BASE);','Work s;')
  source=source.replace('reinterpret_cast<void *>(SUSAMUNE_DOLPHIN_GHOST_FILE_TRANSFER_PPC_BASE)','transfer')
  source=source.replace('reinterpret_cast<const DolphinWebApi *>(DOLPHIN_WEB_API_BASE)','&webApi')
  a=source.index('    const u32 address=reinterpret_cast<u32>(api->describe);');b=source.index('    if(s.header.fileSize',a);source=source[:a]+source[b:]
  base=test_dolphin_files.fixture_source()
  base=base.replace('static int fault=0,','static int failWriteAt;\nstatic int fault=0,').replace('++writes;if(fault==2)','++writes;if(failWriteAt==writes || fault==2)')
  shim=r"""
#include "susamune/dolphin_ghost_library.hxx"
#include "susamune/dolphin_web_api.h"
#include "susamune/ghost_format.h"
#include "susamune/dolphin_storage_api.hxx"
#include "susamune/dolphin_trace_file.h"
#include "susamune/dolphin_trace.hxx"
#include "susamune/ghost_trace_share_file.h"
static std::vector<unsigned char> recording;
static bool leased,lastSaved;
static unsigned leases,releases,recordBytes,savePayload;
static const void *leaseTrace(unsigned nonce,unsigned run,unsigned bytes){
 if(leased || bytes!=recordBytes || bytes!=recording.size() ||
    nonce!=MsRecordingWord(recording.data()+16) || run!=MsRecordingWord(recording.data()+20))return nullptr;
 leased=true;++leases;return recording.data();
}
static void releaseTrace(unsigned nonce,unsigned run,bool saved){
 if(leased && nonce==MsRecordingWord(recording.data()+16) && run==MsRecordingWord(recording.data()+20)){
    leased=false;++releases;lastSaved=saved;
 }
}
static DolphinStorageHost mockHost;
namespace NativeStorage { const DolphinStorageHost *host=&mockHost; }
static unsigned char transfer[SUSAMUNE_GHOST_MAX_FILE_SIZE];
static unsigned crc(const void *p,unsigned n){unsigned c=0xffffffff;const auto *b=(const unsigned char*)p;for(unsigned i=0;i<n;++i){c^=b[i];for(int j=0;j<8;++j)c=(c>>1)^(0xedb88320u&(0u-(c&1)));}return c^0xffffffff;}
// Canonical parsing has separate byte-order/format tests; this dependency models checked input.
namespace Ghost{bool inspectFile(const void *p,u32 size,SusamuneGhostFileHeader *out){
 const auto &h=*(const SusamuneGhostFileHeader*)p;
 if(size<256 || h.magic!=SUSAMUNE_GHOST_FILE_MAGIC || h.fileSize!=size || h.payloadChecksum!=crc((const unsigned char*)p+256,size-256))return false;
 *out=h;return true;}}
static int describe(const void *p,unsigned bytes,unsigned profile,unsigned,int imported,SusamuneGhostSlotInfo *out){
 const auto &h=*(const SusamuneGhostFileHeader*)p;if(bytes<256 || h.magic!=SUSAMUNE_GHOST_FILE_MAGIC || (!imported && h.sourceProfile!=profile))return 0;
 memset(out,0,sizeof(*out));out->generation=h.fileChecksum;out->payloadSize=h.fileSize;out->durationQf=h.durationQf;
 out->flags=SUSAMUNE_GHOST_SLOT_PRESENT|(imported?SUSAMUNE_GHOST_SLOT_IMPORTED:0);return 1;}
static const DolphinWebApi webApi={DOLPHIN_WEB_API_MAGIC,DOLPHIN_WEB_API_VERSION,sizeof(DolphinWebApi),nullptr,nullptr,nullptr,nullptr,describe,nullptr};
"""+source+r"""
static unsigned sequence;
extern "C" {
__declspec(dllexport) void libReset(){
 reset();DolphinGhostLibrary::initialized=false;sequence=0;failWriteAt=0;
 leased=lastSaved=false;leases=releases=recordBytes=savePayload=0;recording.clear();
 mockHost.traceForSave=leaseTrace;mockHost.traceSaveDone=releaseTrace;
}
__declspec(dllexport) void restart(){DolphinGhostLibrary::initialized=false;}
__declspec(dllexport) void prepare(unsigned id,unsigned profile){
 savePayload=20000;memset(transfer,0,20000);auto &h=*(SusamuneGhostFileHeader*)transfer;h.magic=SUSAMUNE_GHOST_FILE_MAGIC;h.fileSize=20000;h.ghostIdLo=id;h.ghostIdHi=77;h.sourceProfile=profile;h.durationQf=100;
 for(unsigned i=256;i<20000;++i)transfer[i]=(i+id)%251;h.payloadChecksum=crc(transfer+256,20000-256);h.fileChecksum=h.payloadChecksum;}
__declspec(dllexport) int request(unsigned command,unsigned profile,unsigned slot,unsigned generation){
 SusamuneGhostStorageRequest r={};r.requestMagic=SUSAMUNE_GHOST_STORAGE_MAGIC;r.protocolVersion=SUSAMUNE_GHOST_STORAGE_VERSION;r.requestSeq=++sequence;r.command=command;r.profile=profile;r.slot=slot;r.expectedGeneration=generation;r.payloadSize=command==1?savePayload:profile==SUSAMUNE_GHOST_IMPORTED_PROFILE&&(command==2||command==3)?SUSAMUNE_GHOST_IMPORT_LEAF_SIZE:0;return DolphinGhostLibrary::begin(r);}
__declspec(dllexport) int run(SusamuneGhostStorageResponse *out){for(unsigned i=0;i<2000;++i){DolphinGhostLibrary::update();DolphinFiles::perform(sector);if(DolphinGhostLibrary::take(out))return i+1;}return 0;}
__declspec(dllexport) unsigned row(unsigned index,int field){auto &e=((SusamuneGhostCatalogPage*)transfer)->entries[index];return field?e.info.generation:e.id;}
__declspec(dllexport) void prepareTrace(const void *m,const unsigned char *data,unsigned size){
 memcpy(transfer,m,256);recording.assign(data,data+size);recordBytes=size;savePayload=256;
}
__declspec(dllexport) int importTrace(const void *data,unsigned bytes,unsigned duration,int corrupt){
 GhostServiceEntry e={};e.bytes=bytes;e.durationQf=duration;e.resultQf=SUSAMUNE_GHOST_RESULT_QF_NONE;
 memcpy(e.title,"Web trace",10);DolphinHttps::api()->sha256(data,bytes,e.sha256);
 if(corrupt)e.sha256[0]^=1;
 return DolphinGhostLibrary::beginTraceImport(e,data,bytes);
}
__declspec(dllexport) void importSteps(unsigned n){while(n--){DolphinGhostLibrary::update();DolphinFiles::perform(sector);}}
__declspec(dllexport) void cancelImport(){DolphinGhostLibrary::cancelTraceImport();}
__declspec(dllexport) const char *rowLeaf(unsigned i){return ((SusamuneGhostCatalogPage*)transfer)->entries[i].leaf;}
__declspec(dllexport) unsigned leaseStatus(unsigned i){return i==0?leased:i==1?leases:i==2?releases:lastSaved;}
__declspec(dllexport) const void *loaded(){return transfer;}
__declspec(dllexport) const void *diskData(unsigned i){return files[i].data.data();}
__declspec(dllexport) unsigned diskSize(unsigned i){return files[i].data.size();}
__declspec(dllexport) unsigned rowFlags(unsigned i){return ((SusamuneGhostCatalogPage*)transfer)->entries[i].info.flags;}
__declspec(dllexport) unsigned total(){return ((SusamuneGhostCatalogPage*)transfer)->totalCount;}
__declspec(dllexport) unsigned fileCount(){unsigned n=0;for(const auto &f:files)if(f.used)++n;return n;}
__declspec(dllexport) unsigned diskHash(){unsigned c=0;for(const auto &f:files)if(f.used)c^=crc(f.data.data(),f.data.size());return c;}
__declspec(dllexport) void failWrite(unsigned after){failWriteAt=writes+after;}
__declspec(dllexport) void damage(unsigned index){files[index].data[500]^=1;}
}
"""
  (OUT/'fixture.cpp').write_text(base+'\n'+shim)
  r=subprocess.run(['C:/msys64/mingw64/bin/g++.exe','-std=c++17','-O2','-shared','-static-libgcc','-static-libstdc++','-DTIMEWARP_LIVE_RACING=1','-I'+str(ROOT/'include'),str(OUT/'fixture.cpp'),'-o',str(OUT/'library.dll')],capture_output=True,text=True)
  if r.returncode:raise RuntimeError(r.stderr[-4000:])
  cls.lib=test_dolphin_files.load_fixture(OUT/'library.dll')
  cls.lib.setApi.argtypes=[C.c_void_p];cls.lib.setApi(C.byref(test_dolphin_files.https_fixture()))
  cls.lib.prepareTrace.argtypes=[C.c_void_p,C.c_void_p,C.c_uint]
  cls.lib.importTrace.argtypes=[C.c_void_p,C.c_uint,C.c_uint,C.c_int]
  cls.lib.rowLeaf.restype=C.c_char_p
  cls.lib.loaded.restype=C.c_void_p
  cls.lib.diskData.restype=C.c_void_p
  cls.lib.row.restype=C.c_uint32
 def setUp(self):self.lib.libReset()
 def request(self,command,profile=0,slot=0,generation=0):
  self.assertTrue(self.lib.request(command,profile,slot,generation));r=Response();self.assertTrue(self.lib.run(C.byref(r)));return r
 def save(self,id=1,profile=0):
  self.lib.prepare(id,profile);return self.request(1,profile,0xffffffff)
 def test_save_reopen_catalogue_load_delete(self):
  self.assertEqual(self.save().status,0);self.lib.restart();r=self.request(4);self.assertEqual((r.status,r.count,self.lib.total()),(0,1,1))
  index,gen=self.lib.row(0,0),self.lib.row(0,1)
  r=self.request(2,slot=index,generation=gen);self.assertEqual((r.status,r.bytes),(0,20000))
  self.assertEqual(self.request(3,slot=index,generation=gen).status,0);self.assertEqual(self.request(4).count,0)
 def test_duplicate_save_does_not_overwrite(self):
  self.assertEqual(self.save().status,0);before=self.lib.diskHash();self.assertEqual(self.save().status,-10);self.assertEqual(self.lib.diskHash(),before)
 def test_failed_write_removes_only_new_file(self):
  self.assertEqual(self.save().status,0);before=self.lib.diskHash();self.lib.failWrite(3)
  self.assertNotEqual(self.save(2).status,0);self.assertEqual(self.lib.fileCount(),1);self.assertEqual(self.lib.diskHash(),before)
 def test_stale_generation_cannot_load_or_delete(self):
  self.save();self.request(4);index=self.lib.row(0,0);gen=self.lib.row(0,1)
  self.assertNotEqual(self.request(2,slot=index,generation=gen^1).status,0)
  self.assertNotEqual(self.request(3,slot=index,generation=gen^1).status,0);self.assertEqual(self.lib.fileCount(),1)
 def test_profiles_and_paging_are_independent(self):
  for i in range(19):self.assertEqual(self.save(i+1,i%2).status,0)
  self.assertEqual(self.request(4,profile=0).count,10);self.assertEqual(self.request(4,profile=1).count,9)
  self.assertEqual(self.request(4,profile=0,slot=16).count,0)
 def test_body_damage_rejected_even_with_valid_catalogue_header(self):
  self.save();self.request(4);index,gen=self.lib.row(0,0),self.lib.row(0,1);self.lib.damage(index)
  self.assertEqual(self.request(2,slot=index,generation=gen).status,-4)
 def test_download_uses_same_checked_save_transaction(self):
  self.lib.prepare(5,0);r=self.request(1,profile=4,slot=0xffffffff)
  self.assertEqual(r.status,0);self.assertEqual(self.request(4,profile=4).count,1)
  before=self.lib.diskHash();self.lib.prepare(5,0)
  self.assertEqual(self.request(1,profile=4,slot=0xffffffff).status,-10)
  self.assertEqual(self.lib.diskHash(),before)
 def prepare_stream(self, manifest, body):
  self.lib.prepareTrace(manifest, body, len(body))
 def test_streamed_commit_survives_reopen_and_loads_manifest_only(self):
  manifest,body=streamed_fixture(profile=1)
  self.prepare_stream(manifest,body)
  self.assertTrue(self.lib.request(1,1,0xffffffff,0))
  self.assertEqual([self.lib.leaseStatus(i) for i in range(3)],[1,1,0])
  r=Response();self.assertTrue(self.lib.run(C.byref(r)));self.assertEqual(r.status,0)
  self.assertEqual([self.lib.leaseStatus(i) for i in range(4)],[0,1,1,1])
  self.assertEqual(self.lib.diskSize(0),24576)
  self.assertEqual(C.string_at(self.lib.diskData(0),len(manifest+body)),manifest+body)
  self.lib.restart()
  self.assertEqual(self.request(4,profile=0).count,0)
  self.assertEqual(self.request(4,profile=1).count,1)
  self.assertEqual(self.lib.rowFlags(0),9)
  index,gen=self.lib.row(0,0),self.lib.row(0,1)
  self.assertEqual(gen,r.generation)
  self.assertEqual(self.request(2,profile=1,slot=index,generation=gen^1).status,-8)
  r=self.request(2,profile=1,slot=index,generation=gen)
  self.assertEqual((r.status,r.bytes),(0,256))
  self.assertEqual(C.string_at(self.lib.loaded(),256),manifest)
  self.assertEqual(self.request(3,profile=1,slot=index,generation=gen^1).status,-8)
  self.assertEqual(self.request(3,profile=1,slot=index,generation=gen).status,0)
  self.assertEqual(self.request(4,profile=1).count,0)
 def test_streamed_failure_releases_lease_once_preserves_existing_and_allows_retry(self):
  manifest,body=streamed_fixture()
  self.prepare_stream(manifest,body)
  self.assertEqual(self.request(1,slot=0xffffffff).status,0)
  before=self.lib.diskHash()
  self.prepare_stream(manifest,body)
  self.assertEqual(self.request(1,slot=0xffffffff).status,-10)
  self.assertEqual(self.lib.diskHash(),before)
  manifest,body=streamed_fixture(run=24)
  self.prepare_stream(manifest,body)
  self.lib.failWrite(3)
  self.assertNotEqual(self.request(1,slot=0xffffffff).status,0)
  self.assertEqual(self.lib.diskHash(),before)
  self.assertEqual([self.lib.leaseStatus(i) for i in range(4)],[0,3,3,0])
  self.prepare_stream(manifest,body)
  self.assertEqual(self.request(1,slot=0xffffffff).status,0)
  self.assertEqual(self.lib.fileCount(),2)
 def test_streamed_save_rejects_mismatched_footer_before_creating_card_file(self):
  manifest,body=streamed_fixture()
  self.prepare_stream(manifest,body[:-1]+bytes((body[-1]^1,)))
  self.assertEqual(self.request(1,slot=0xffffffff).status,-4)
  self.assertEqual(self.lib.fileCount(),0)
  self.assertEqual([self.lib.leaseStatus(i) for i in range(4)],[0,1,1,0])
 def test_streamed_save_rejects_wrong_profile_before_acquiring_trace(self):
  manifest,body=streamed_fixture(profile=1)
  self.prepare_stream(manifest,body)
  self.assertEqual(self.request(1,profile=2,slot=0xffffffff).status,-4)
  self.assertEqual(self.lib.fileCount(),0)
  self.assertEqual([self.lib.leaseStatus(i) for i in range(4)],[0,0,0,0])
 def web_fixture(self):
  _,raw=streamed_fixture()
  body=bytearray(raw)
  for at,value in ((4,3),(20,0x40000017),(28,0x7ffff),(40,0x50525631),(64,0x40000017),
                   (len(body)-28,0x40000017),(len(body)-16,0x7ffff),(len(body)-12,0x4d535431),
                   (len(body)-8,100),(len(body)-4,0)):
   struct.pack_into('>I',body,at,value)
  struct.pack_into('>I',body,60,fnv(body[:60]))
  return bytes(body)
 def import_result(self,body,duration=100,corrupt=False):
  self.assertTrue(self.lib.importTrace(body,len(body),duration,corrupt))
  response=Response()
  self.assertTrue(self.lib.run(C.byref(response)))
  return response
 def test_modern_download_validates_bytes_hash_duration_and_lists_only_as_imported(self):
  body=self.web_fixture()
  self.assertEqual(self.import_result(body,corrupt=True).status,-25)
  self.assertEqual(self.import_result(body,duration=99).status,-4)
  broken=bytearray(body);struct.pack_into('>I',broken,12,0x474d5350)
  self.assertEqual(self.import_result(bytes(broken)).status,-4)
  self.assertEqual(self.lib.fileCount(),0)
  self.assertEqual(self.import_result(body).status,0)
  self.assertEqual(self.request(4).count,0)
  self.assertEqual(self.request(4,profile=4).count,1)
  self.assertEqual(self.lib.rowFlags(0),13)
  leaf=self.lib.rowLeaf(0)
  self.assertTrue(leaf.startswith(b'ms_im_') and leaf.endswith(b'.msgt'))
  index,gen=self.lib.row(0,0),self.lib.row(0,1)
  C.memmove(self.lib.loaded(),leaf+b'\0'*96,96)
  r=self.request(2,profile=4,slot=index,generation=gen)
  self.assertEqual((r.status,r.bytes),(0,256))
  self.assertEqual(C.string_at(self.lib.diskData(0)+256,len(body)),body)
 def test_modern_cancel_drains_and_removes_only_its_new_file_before_retry(self):
  self.assertEqual(self.save().status,0)
  before=self.lib.diskHash()
  body=self.web_fixture()
  self.assertTrue(self.lib.importTrace(body,len(body),100,0))
  self.lib.importSteps(5)
  self.assertEqual(self.lib.fileCount(),2)
  self.lib.cancelImport()
  response=Response()
  self.assertTrue(self.lib.run(C.byref(response)))
  self.assertEqual(response.status,-26)
  self.assertEqual((self.lib.fileCount(),self.lib.diskHash()),(1,before))
  self.assertEqual(self.import_result(body).status,0)
  self.assertEqual(self.lib.fileCount(),2)
if __name__=='__main__':unittest.main()
