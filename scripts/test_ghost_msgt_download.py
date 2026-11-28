"""Test Wii streamed downloads through the real ARM command state machine and in-memory FatFS."""
from pathlib import Path
import ctypes as C
import hashlib
import json
import re
import os
import struct
import tempfile
import unittest
import subprocess

import test_ghost_trace_export as export
import test_ghost_trace_stream as native
import test_ghost_service as service
from test_ghost_format import build_ghost

ROOT = Path(__file__).resolve().parents[1]
STAGE = Path(os.environ.get('MOONSHINE_DOWNLOAD_SOURCE',ROOT))
IMPORT = '/Moonshine data/ghosts/import/'
TEMP = IMPORT + 'download.tmp'
SIZE = 1_345_500
DURATION = 1200
RUN = 0x40000003
NONCE = 0x12345678
GAME = 0x474d534a
CAPS = 0x3fffff

BRIDGE = r"""
__declspec(dllexport) int download(const void*p,unsigned bytes,const struct GhostServiceEntry*e,unsigned inject){
 webEnabled=true;webHold=webCancelled=false;webData=p;webSize=bytes;webResult=0;Retiring=false;
 SusamuneGhostInit();
 struct SusamuneGhostStorageRequest*q=&testMailbox.request;
 memset(q,0,32);q->requestMagic=SUSAMUNE_GHOST_STORAGE_MAGIC;q->protocolVersion=SUSAMUNE_GHOST_STORAGE_VERSION;
 q->command=SUSAMUNE_GHOST_CMD_WEB_DOWNLOAD;q->profile=SUSAMUNE_GHOST_IMPORTED_PROFILE;
 q->requestSeq=GhostAckSeq+1;q->payloadSize=sizeof(*e);
 memcpy(testPayload,e,sizeof(*e));
 for(unsigned i=0;i<1200&&SusamuneGhostPending();++i){
  if(Phase==OP_WEB_READ&&inject==1){
   int f=lookup(WebTempPath);
   if(f>=0)((unsigned char*)testFiles[f].bytes)[400]^=1;
   inject=0;
  }
  if((Phase==OP_WEB_READ&&inject==2)||(Phase==OP_WEB_VALIDATE&&inject==3)){Retiring=true;inject=0;}
  SusamuneGhostService();
 }
 Retiring=false;
 return SusamuneGhostPending()?-2000:testMailbox.response.status;
}
"""


PARSER = r"""
#include "GhostServiceJson.h"
__declspec(dllexport) int pageMode(const void*data,unsigned size,struct GhostServicePage*out,int accept){
 struct GhostJson scratch;return GhostServiceParsePageMode(&scratch,data,size,out,accept);
}
"""

def fnv(raw):
    value=2166136261
    for b in raw:
        value=((value^b)*16777619)&0xffffffff
    return value


def make_trace(game=GAME, duration=DURATION, dependency=0):
    head=struct.pack('>15I',0x4d535452,3,64,game,NONCE,RUN,0x0200,CAPS,0x80000,
                     0,0x50525631,dependency,0,0,0)
    head+=struct.pack('>I',fnv(head))
    pieces=[]
    left=SIZE-96-3*32
    for ordinal in range(1,4):
        n=min(left,0x80000);left-=n
        raw=bytes([ordinal])*n
        pieces.append(struct.pack('>8I',RUN,ordinal,n,fnv(raw),ordinal,ordinal,0,0)+raw)
    foot=struct.pack('>8I',0x444f4e45,RUN,3,SIZE-32,CAPS,0x4d535431,duration,0)
    return head+b''.join(pieces)+foot


class DownloadTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        tmp=tempfile.TemporaryDirectory(prefix='wii-msgtd-')
        cls.addClassCleanup(tmp.cleanup)
        work=Path(tmp.name)
        previous=native.compile_run
        native.compile_run=lambda *_:None
        try:native.build_backend(work)
        finally:native.compile_run=previous
        c=work/'backend.c'
        base=c.read_text()
        real_hash='#include "bearssl_hash.h"'
        mock=r'typedef struct \{ unsigned checksum; \} br_sha256_context;.*?(?=\n#endif)'
        base,count=re.subn(mock,real_hash,base,count=1,flags=re.S)
        assert count==1
        # Legacy upload fixture uses the mock checksum's internals for diagnostics.
        base=base.replace('hash.checksum','0')
        catalog=(STAGE/'launcher/kernel/SusamuneGhost.c').read_text()
        catalog=catalog.replace('#include "GhostCanonical.inc"',(ROOT/'launcher/kernel/GhostCanonical.inc').read_text())
        catalog=re.sub(r'^#include .*$', '', catalog, flags=re.M)
        catalog=catalog.replace('#define RECORDING_PIN ((struct RecordingPinTransaction*)(MS_TRACE_CONTROL_PHYS+MS_TRACE_LIBRARY_PIN_OFFSET))',
             'static struct RecordingPinTransaction recordingPin;\n#define RECORDING_PIN (&recordingPin)')
        c.write_text(base+catalog+export.ARM+BRIDGE+PARSER)
        ssl=ROOT/'launcher/third_party/bearssl'
        dll=work/'backend.dll'
        command=['C:/msys64/mingw64/bin/gcc.exe','-shared','-O2','-std=gnu99','-fno-builtin','-static','-DMOONSHINE_GHOST_TRACE=1',
                 '-I',str(STAGE/'include'),'-I',str(ROOT/'include'),'-I',str(ROOT/'include/susamune'),
                 '-I',str(ssl/'inc'),'-I',str(ssl/'src'),'-iquote',str(ROOT/'include/susamune'),
                 '-iquote',str(STAGE/'launcher/kernel'),
                 str(c),str(ROOT/'launcher/kernel/GhostTraceCompression.c'),str(ssl/'src/hash/sha2small.c'),
                 str(ssl/'src/codec/dec32be.c'),str(ssl/'src/codec/enc32be.c'),str(STAGE/'launcher/kernel/GhostServiceJson.c'),'-o',str(dll)]
        subprocess.run(command,check=True)
        cls.lib=C.CDLL(str(dll))
        cls.addClassCleanup(lambda:C.windll.kernel32.FreeLibrary(C.c_void_p(cls.lib._handle)))
        cls.lib.download.argtypes=[C.c_void_p,C.c_uint,C.POINTER(service.Entry),C.c_uint]
        cls.lib.namedBytes.argtypes=[C.c_char_p,C.POINTER(C.c_uint)]
        cls.lib.namedBytes.restype=C.c_void_p
        cls.lib.importRequest.argtypes=[C.c_uint,C.c_uint,C.c_char_p]
        cls.lib.pageMode.argtypes=[C.c_void_p,C.c_uint,C.POINTER(service.Page),C.c_int]
        cls.valid=make_trace()

    def setUp(self):
        self.lib.readReset()
        self.lib.nativeInit()
        self.lib.exportReset()

    def file(self,path):
        out=C.c_uint()
        ptr=self.lib.namedBytes(path.encode(),C.byref(out))
        return C.string_at(ptr,out.value) if ptr else None

    def request(self,blob,*,inject=0,duration=DURATION):
        e=service.Entry()
        e.path=b'/functions/v1/moonshine-api/v1/ghosts/12345678-9abc-def0-1234-567890abcdef/msgt'
        e.durationQf=duration
        e.bytes=len(blob)
        h=hashlib.sha256(blob).digest()
        e.sha256[:]=h
        payload=C.create_string_buffer(blob)
        return self.lib.download(payload,len(blob),C.byref(e),inject),IMPORT+'g_'+h.hex()+'.msgt'

    def test_larger_than_legacy_is_installed_and_recognized_by_import(self):
        code,path=self.request(self.valid)
        self.assertEqual(code,0)
        self.assertIsNone(self.file(TEMP))
        self.assertEqual(self.file(path),self.valid)
        self.assertEqual(self.lib.importRequest(6,0,None),0)
        self.assertEqual(self.lib.importDuration(),DURATION)
        generation=self.lib.importGeneration()
        self.assertTrue(generation)
        self.assertEqual(self.lib.importRequest(2,generation,path.rsplit('/',1)[1].encode()),0)
        self.assertEqual(self.request(self.valid)[0],-10)
        self.assertEqual(self.file(path),self.valid)

    def test_legacy_download_still_installs_sghf(self):
        blob=build_ghost()
        e=service.Entry()
        e.path=b'/storage/v1/object/public/ghosts/test.smsghost'
        e.bytes=len(blob)
        digest=hashlib.sha256(blob).digest()
        e.sha256[:]=digest
        buf=C.create_string_buffer(blob)
        self.assertEqual(self.lib.download(buf,len(blob),C.byref(e),0),0)
        self.assertEqual(self.file(IMPORT+'g_'+digest.hex()+'.smsghost'),blob)

    def test_sd_corruption_fails_the_bound_sha(self):
        code,path=self.request(self.valid,inject=1)
        self.assertEqual(code,-25)
        self.assertIsNone(self.file(path))
        self.assertIsNone(self.file(TEMP))

    def test_region_timing_and_dependency_are_rejected_even_with_valid_sha(self):
        for value,duration in ((make_trace(game=0x474d5350),DURATION),
                               (make_trace(duration=0),DURATION),
                               (make_trace(dependency=1),DURATION),
                               (self.valid,DURATION+1)):
            self.setUp()
            code,path=self.request(value,duration=duration)
            self.assertEqual(code,-4)
            self.assertIsNone(self.file(path))
            self.assertIsNone(self.file(TEMP))

    def test_cancel_cleans_up_before_rename(self):
        for inject in (2,3):
            self.setUp()
            code,path=self.request(self.valid,inject=inject)
            self.assertEqual(code,-26)
            self.assertIsNone(self.file(path))
            self.assertIsNone(self.file(TEMP))


    def test_schema2_requires_explicit_support_and_same_origin_version3(self):
        host='https://cvadewafbthfhvzgdgay.supabase.co'
        route='/functions/v1/moonshine-api/v1/ghosts/12345678-9abc-def0-1234-567890abcdef/msgt'
        entry=dict(id='12345678-9abc-def0-1234-567890abcdef',title='PAL ghost',
                   author={'username':'runner'},format={'magic':'MSTR','version':3},
                   timing={'result_qf':None,'duration_qf':DURATION},
                   file={'sha256':'ab'*32,'byte_length':SIZE,'raw':host+route})
        page=dict(api_version=1,catalogue_schema=2,total=1,next_cursor='page-two',items=[entry])
        def parse(accepted):
            wire=json.dumps(page).encode()
            out=service.Page()
            return self.lib.pageMode(wire,len(wire),C.byref(out),accepted),out
        status,out=parse(1)
        self.assertEqual((status,out.count,out.next,out.entries[0].bytes),(1,1,b'page-two',SIZE))
        self.assertEqual(parse(0)[0],0)
        page['catalogue_schema']=1
        status,out=parse(1)
        self.assertEqual((status,out.count,out.reserved), (1,0,8))
        page['catalogue_schema']=2
        entry['format']['version']=4
        self.assertEqual(parse(1)[1].count,0)
        entry['format']['version']=3
        for forged in ('https://elsewhere.invalid'+route,host+route+'?redirect=1',host+route.replace('/msgt','/raw')):
            entry['file']['raw']=forged
            self.assertEqual(parse(1)[0],0)
        entry['file']['raw']=host+route
        entry['file']['byte_length']=104857601
        self.assertEqual(parse(1)[0],0)

if __name__=='__main__':unittest.main()
