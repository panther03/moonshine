"""Actual library journal and trace-pin backend share the same fault-injected filesystem."""
import ctypes as C,os,re,struct,subprocess,sys,tempfile,unittest,zlib
from pathlib import Path
ROOT=Path(__file__).resolve().parents[1];P=ROOT
sys.path.insert(0,str(ROOT/'scripts'))
from test_ghost_kernel_paging import EXPORTS
from test_ghost_trace_storage import ADAPTER
from ghost_trace_publication_fixture import writer_source
from test_ghost_recording import trace,manifest
from test_ghost_format import build_ghost
from test_ghost_trace_reader import fnv
EXTRA=r'''
__declspec(dllexport) void initAll(void){reset();webEnabled=false;testAdmit=1;clockTick=closeFailure=renameFailure=0;testProof.word[MGM_NONCE]=0x12345678;GhostTraceStorageInit();memset(&recordingPin,0,sizeof(recordingPin));}
__declspec(dllexport) void step(void){SusamuneGhostService();}
__declspec(dllexport) int uploadSetup(unsigned nonce,unsigned run,int result){
 static const char path[]="/Moonshine data/ghosts/.web-upload.part";
 struct TraceExportWriter *w=EXPORT_WRITER;
 int i=lookup(path);
 if(i<0)return 99;
 w->uploadFile=1;w->response.phase=MS_TRACE_EXPORT_DONE;w->profile=0;w->nonce=nonce;w->run=run;
 w->identity.version=3;w->identity.bytes=testFiles[i].size;
 w->verifyAdler=MsTraceAdler(1,testFiles[i].bytes,testFiles[i].size);
 strcpy(w->path,path);
 webEnabled=true;webHold=false;webSize=0;webResult=result;
 memset(&WebAccount.secret,0,sizeof(WebAccount.secret));
 memcpy(WebAccount.secret.access,"dga_",4);
 memcpy(WebAccount.secret.refresh,"dgr_",4);
 return WebAccountStore(true);
}
__declspec(dllexport) unsigned uploadFed(unsigned checksum){return checksum?webUploadChecksum:webUploadOffset;}
__declspec(dllexport) int pinned(void){return Phase==OP_SAVE_OPEN&&recordingPin.sequence==Request.seq;}
__declspec(dllexport) void changePayload(unsigned value){memset(testPayload,value,256);}
__declspec(dllexport) int discardSource(unsigned begin,unsigned hash){return GhostTraceRetainedDiscard(1234,0x80000001u,hash,begin);}
__declspec(dllexport) const char *sharedSource(unsigned nonce,unsigned run){
 const struct MsTraceSharedFile *file;
 return GhostTraceImportSource(nonce,run,GAME_ID,&file);
}
'''
class PublicationPinTests(unittest.TestCase):
 @classmethod
 def setUpClass(cls):
  cls.temp=tempfile.TemporaryDirectory(prefix='pr59-library-pins-');cls.addClassCleanup(cls.temp.cleanup);out=Path(cls.temp.name)
  fixture=(ROOT/'scripts/ghost_kernel_fixture.h').read_text().replace('#define FIXTURE_FILES 60000','#define FIXTURE_FILES 100').replace('#define FIXTURE_WRITES 80','#define FIXTURE_WRITES 32').replace('#define FIXTURE_FILE_BYTES 1400000','#define FIXTURE_FILE_BYTES 8192').replace('f_close(','fixture_close(').replace('f_rename_char(','fixture_rename(')
  source=(P/'launcher/kernel/SusamuneGhost.c').read_text().replace('#include "GhostCanonical.inc"',(ROOT/'launcher/kernel/GhostCanonical.inc').read_text());source=re.sub(r'^#include .*$', '',source,flags=re.M)
  source=source.replace('#define RECORDING_PIN ((struct RecordingPinTransaction*)(MS_TRACE_CONTROL_PHYS+MS_TRACE_LIBRARY_PIN_OFFSET))','static struct RecordingPinTransaction recordingPin;\n#define RECORDING_PIN (&recordingPin)')
  code='#define MOONSHINE_GHOST_TRACE 1\n'+fixture+ADAPTER+'\n#include "susamune/ghost_recording_manifest.h"\n'+writer_source(P)+source+EXPORTS+EXTRA
  (out/'kernel.c').write_text(code);env=dict(os.environ,PATH='C:/msys64/mingw64/bin;'+os.environ['PATH'])
  args=['C:/msys64/mingw64/bin/gcc.exe','-shared','-O2','-std=gnu99','-static','-fno-builtin','-DMOONSHINE_GHOST_TRACE=1','-DMS_TRACE_BRANCH_RETENTION_READY=1','-I',str(P/'include'),'-I',str(ROOT/'include'),'-I',str(ROOT/'include/susamune'),'-I',str(ROOT/'scripts'),str(out/'kernel.c'),str(ROOT/'launcher/kernel/GhostTraceCompression.c'),'-o',str(out/'kernel.dll')]
  r=subprocess.run(args,capture_output=True,text=True,env=env)
  if r.returncode:raise RuntimeError(r.stderr)
  cls.lib=C.CDLL(str(out/'kernel.dll'));cls.addClassCleanup(lambda:C.windll.kernel32.FreeLibrary(C.c_void_p(cls.lib._handle)))
  cls.lib.add.argtypes=[C.c_char_p,C.c_void_p,C.c_uint];cls.lib.submit.argtypes=[C.c_uint]*3+[C.c_void_p]+[C.c_uint]*2
  cls.lib.sharedSource.argtypes=[C.c_uint,C.c_uint];cls.lib.sharedSource.restype=C.c_char_p
  cls.lib.response.restype=cls.lib.payload.restype=C.c_void_p;cls.lib.fileBytes.argtypes=[C.c_char_p,C.POINTER(C.c_uint)];cls.lib.fileBytes.restype=C.c_void_p
 def setUp(self):self.lib.initAll();self.keep=[]
 def add(self,path,data):
  owner=C.create_string_buffer(data);self.keep.append(owner);self.assertGreaterEqual(self.lib.add(path.encode(),owner,len(data)),0)
 def file(self,path):
  size=C.c_uint();p=self.lib.fileBytes(path.encode(),C.byref(size));return C.string_at(p,size.value) if p else None
 def request(self,op,slot=0xffffffff,payload=b'',generation=0,profile=0):
  self.lib.submit(op,profile,slot,payload,len(payload),generation);self.assertGreaterEqual(self.lib.run(5000),0);raw=C.string_at(self.lib.response(),32)
  return dict(status=struct.unpack_from('<i',raw,12)[0],generation=struct.unpack_from('<I',raw,20)[0],slot=struct.unpack_from('<I',raw,24)[0])
 def pin(self,slot,generation=1):return f'/Moonshine data/ghosts/recordings/ref_000004D2_80000001_4C420100_{slot+1:08X}_{generation:08X}.msgb'
 def source(self):
  data=trace();self.add('/Moonshine data/ghosts/recordings/trace_000004D2_80000001.msgt',data);return data
 def test_unsupported_trace_upload_keeps_link_and_saved_recording(self):
  source=self.source();saved=self.request(1,payload=manifest(source))
  path='/Moonshine data/ghosts/.web-upload.part'
  self.add(path,source)
  self.assertEqual(self.lib.uploadSetup(0x12345678,0x40000001,-37),0)
  original=self.file('/Moonshine data/delfino-link-b.bin');self.assertIsNotNone(original)
  payload=struct.pack('<241s3xII',b'Sample description',0x12345678,0x40000001)
  result=self.request(9,saved['slot'],payload,saved['generation'])
  self.assertEqual(result['status'],-37)
  self.assertIsNone(self.file(path))
  self.assertIsNone(self.file('/Moonshine data/delfino-link-a.bin'))
  self.assertEqual(self.file('/Moonshine data/delfino-link-b.bin'),original)
  self.assertEqual(self.request(2,saved['slot'],generation=saved['generation'])['status'],0)
 def test_trace_upload_feeds_verified_private_file_and_then_removes_it(self):
  source=self.source();saved=self.request(1,payload=manifest(source))
  path='/Moonshine data/ghosts/.web-upload.part'
  sample=bytes(range(256))*384
  self.add(path,sample)
  self.assertEqual(self.lib.uploadSetup(0x12345678,0x40000001,0),0)
  payload=struct.pack('<241s3xII',b'Sample description',0x12345678,0x40000001)
  self.assertEqual(self.request(9,saved['slot'],payload,saved['generation'])['status'],0)
  self.assertEqual(self.lib.uploadFed(0),len(sample))
  checksum=0
  for byte in sample:checksum=(checksum*31+byte)&0xffffffff
  self.assertEqual(self.lib.uploadFed(1)&0xffffffff,checksum)
  self.assertIsNone(self.file(path))
  self.assertEqual(self.request(2,saved['slot'],generation=saved['generation'])['status'],0)
 def test_pin_is_durable_before_library_envelope_publication(self):
  source=self.source();data=manifest(source);self.lib.submit(1,0,0xffffffff,data,len(data),0)
  for _ in range(1000):
   self.lib.step()
   if self.lib.pinned():break
  self.assertTrue(self.lib.pinned());self.assertIsNotNone(self.file(self.pin(0)));self.assertIsNone(self.file('/Moonshine data/ghosts/jp/p0/g00a.sgh'))
  self.assertGreaterEqual(self.lib.run(5000),0);self.assertEqual(self.file('/Moonshine data/ghosts/jp/p0/g00a.sgh')[64:],data)
 def test_late_ppc_payload_change_cannot_change_pinned_descriptor(self):
  source=self.source();data=manifest(source);self.lib.submit(1,0,0xffffffff,data,len(data),0)
  for _ in range(1000):
   self.lib.step()
   if self.lib.pinned():break
  self.lib.changePayload(0x77);self.assertGreaterEqual(self.lib.run(5000),0)
  self.assertEqual(self.file('/Moonshine data/ghosts/jp/p0/g00a.sgh')[64:],data)
 def test_each_library_reference_has_an_exact_independent_pin(self):
  source=self.source();a=self.request(1,payload=manifest(source));b=self.request(1,payload=manifest(source));self.assertEqual(a['status'],0);self.assertEqual(b['status'],0)
  self.assertEqual(self.request(3,slot=a['slot'],generation=a['generation'])['status'],0)
  self.assertIsNone(self.file(self.pin(a['slot'])));self.assertIsNotNone(self.file(self.pin(b['slot'])))
  self.assertEqual(self.request(3,slot=b['slot'],generation=b['generation'])['status'],0);self.assertIsNone(self.file(self.pin(b['slot'])))
 def test_failed_tombstone_keeps_source_pin(self):
  source=self.source();saved=self.request(1,payload=manifest(source));self.lib.writeFailure(0,0)
  self.assertNotEqual(self.request(3,slot=saved['slot'],generation=saved['generation'])['status'],0);self.assertIsNotNone(self.file(self.pin(saved['slot'])))
 def test_pin_write_failure_never_publishes_library_entry(self):
  source=self.source();self.lib.writeFailure(0,0);self.assertNotEqual(self.request(1,payload=manifest(source))['status'],0)
  self.assertIsNone(self.file('/Moonshine data/ghosts/jp/p0/g00a.sgh'));self.assertEqual(self.file('/Moonshine data/ghosts/recordings/trace_000004D2_80000001.msgt'),source)
 def test_streamed_duration_has_no_legacy_quarter_frame_cap(self):
  source=self.source();data=bytearray(manifest(source));end=1000000
  for offset,value in ((52,end),(60,end),(64,end-100)):struct.pack_into('>I',data,offset,value)
  struct.pack_into('>I',data,12,0);struct.pack_into('>I',data,12,zlib.crc32(data));saved=self.request(1,payload=bytes(data));self.assertEqual(saved['status'],0)
  self.assertEqual(self.request(2,slot=saved['slot'],generation=saved['generation'])['status'],0)
 def test_legacy_save_delete_does_not_touch_streamed_pin(self):
  source=self.source();saved=self.request(1,payload=manifest(source));legacy=self.request(1,payload=build_ghost(version=4));self.assertEqual(legacy['status'],0)
  self.assertEqual(self.request(3,slot=legacy['slot'],generation=legacy['generation'])['status'],0);self.assertIsNotNone(self.file(self.pin(saved['slot'])))
 def shared(self,game=0x474d534a,run=0x40000001,flags=0x21,duration=5200):
  data=bytearray(trace(run));end=len(data)-32
  struct.pack_into('>I',data,12,game)
  struct.pack_into('>II',data,36,flags,0x50525631)
  if duration:struct.pack_into('>II',data,end+20,0x4d535431,duration)
  struct.pack_into('>I',data,60,fnv(data[:60]));return bytes(data)
 def test_portable_trace_scans_and_loads_without_local_recording(self):
  root='/Moonshine data/ghosts/import/';leaf='Renamed replay.MSGT';data=self.shared()
  self.add(root+leaf,data)
  self.assertEqual(self.request(6,slot=0,profile=4)['status'],0)
  page=C.string_at(self.lib.payload(),256)
  self.assertEqual(struct.unpack_from('<H',page,6)[0],1)
  self.assertEqual(struct.unpack_from('<I',page,16)[0],5200)
  generation=struct.unpack_from('<I',page,36)[0]
  self.assertEqual(generation,fnv(data[:60])^fnv(data[-32:]))
  self.assertEqual(self.request(2,payload=leaf.encode().ljust(96,b'\0'),generation=generation,profile=4)['status'],0)
  manifest=C.string_at(self.lib.payload(),256)
  self.assertEqual(struct.unpack_from('>I',manifest,0)[0],0x4d53474d)
  self.assertEqual(struct.unpack_from('>I',manifest,28)[0],0x21)
  self.assertEqual(struct.unpack_from('>I',manifest,64)[0],5200)
  self.assertEqual(self.lib.sharedSource(1234,0x40000001),(root+leaf).encode())
  self.assertIsNone(self.file('/Moonshine data/ghosts/recordings/trace_000004D2_40000001.msgt'))
 def test_legacy_trace_name_supplies_timing_and_invalid_sources_do_not_list(self):
  root='/Moonshine data/ghosts/import/';leaf='2026_09_06_RH4_43376[000000FF].msgt'
  data=self.shared(duration=0);self.add(root+leaf,data)
  self.add(root+'foreign.msgt',self.shared(game=0x474d5350))
  self.add(root+'private.msgt',self.shared(run=0x80000001))
  self.add(root+'truncated.msgt',data[:-1])
  self.add(root+'misnamed.smsghost',data)
  self.assertEqual(self.request(6,slot=0,profile=4)['status'],0)
  page=C.string_at(self.lib.payload(),256)
  self.assertEqual(struct.unpack_from('<H',page,6)[0],1)
  self.assertEqual(struct.unpack_from('<I',page,16)[0],5200)
 def test_replaced_trace_cannot_be_loaded_with_old_catalog_identity(self):
  leaf='run.msgt';path='/Moonshine data/ghosts/import/'+leaf;data=self.shared();self.add(path,data)
  generation=fnv(data[:60])^fnv(data[-32:]);self.add(path,self.shared(duration=5300))
  self.assertEqual(self.request(2,payload=leaf.encode().ljust(96,b'\0'),generation=generation,profile=4)['status'],-4)
  self.assertIsNone(self.lib.sharedSource(1234,0x40000001))
 def test_web_upload_stops_before_sending_a_trace_manifest(self):
  source=self.source();saved=self.request(1,payload=manifest(source));self.assertEqual(saved['status'],0)
  self.assertEqual(self.request(9,slot=saved['slot'],generation=saved['generation'])['status'],-5)
if __name__=='__main__':unittest.main()
