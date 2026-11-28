"""Exercise the actual Dolphin MSGT writer with a local mailbox and arena."""
import ctypes as C
from pathlib import Path
import struct
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
PREFIX = r'''
#include <cstring>
#include "susamune/dolphin_trace.hxx"
#include "susamune/ghost_trace_prepare.h"
using u64 = unsigned long long;
static unsigned physSize=0x02000000u, simSize=0x01800000u, gameId=0x474d5350u;
static unsigned char scratch[0x10000], output[0x5000], bank[2][MS_TRACE_BUFFER_BYTES];
static unsigned char heap[DolphinTrace::kImageCapacity];
static MsTraceMailbox boxFixture;
static MsTracePrepareMailbox prepareFixture;
#include "susamune/ghost_trace_checkpoint.h"
static MsTraceFenceInfo fenceFixture;
static unsigned pinnedRun;
void DCStoreRange(void*,size_t){}
namespace GhostTrace {
bool checkpointSourceOwned(unsigned, unsigned run){return run && run==pinnedRun;}
bool continuationPending(){return pinnedRun!=0;}
}
u64 __OSGetSystemTime(){return 0x12345678u;}
'''
COMPRESSION = r'''
#include "susamune/ghost_trace_compression.h"
static bool realCompression;
namespace DolphinTrace {
int compressBlock(void *state,const unsigned char *data,unsigned bytes,unsigned char *out) {
    return realCompression ? MsTraceCompress(state,data,bytes,out) : 0;
}
}
'''
SUFFIX = r'''
#define API extern "C" __declspec(dllexport)
API unsigned reset(unsigned size){physSize=size;pinnedRun=0;realCompression=false;return DolphinTrace::init();}
API void request(unsigned seq,unsigned run,unsigned op,unsigned scene){
 boxFixture.request={MS_TRACE_MAGIC,MS_TRACE_VERSION,boxFixture.response.nonce,seq,op,run,scene,0x20400u};
}
API void chunk(unsigned run,unsigned seq,unsigned bytes,unsigned bad){
 auto *data=bank[(seq-1)&1];memset(data,0x55,bytes);
 boxFixture.chunks[(seq-1)&1]={run,seq,bytes,MsTraceHash(2166136261u,data,bytes)^bad,1,2,{0,0}};
}
API void mixedChunk(unsigned run) {
  realCompression=true;
  unsigned random=0x950ba317;
  for(unsigned i=0;i<MS_TRACE_BUFFER_BYTES;++i){
    const unsigned block=i/MS_TRACE_PACK_BLOCK;
    random^=random<<13;random^=random>>17;random^=random<<5;
    bank[0][i]=block>=8 && block%4==3 ? random>>24 : 0x55;
  }
  boxFixture.chunks[0]={run,1,MS_TRACE_BUFFER_BYTES,MsTraceHash(2166136261u,bank[0],MS_TRACE_BUFFER_BYTES),1,2,{0,0}};
}
API void prepareFile(unsigned sequence,unsigned run){
 prepareFixture.request={MS_TRACE_PREPARE_MAGIC,MS_TRACE_PREPARE_VERSION,boxFixture.response.nonce,
    sequence,MS_PREP_FILE,run,0x20400u,MS_TRACE_PREPARE_UNKNOWN_SCENE};
}
static MsTraceBranch forkBranch(unsigned source,unsigned target,unsigned which,unsigned damage){
  MsTraceBranch branch{};
  branch.nonce=boxFixture.response.nonce;branch.run=target;
  branch.capabilities=0x20400u;branch.game=gameId;
  branch.parent={branch.nonce,source,1,2,2,which,fenceFixture.recordBytes,fenceFixture.checksum};
  branch.fence=fenceFixture;branch.fence.headerHash^=damage;
  branch.ownerKind=MS_TRACE_BRANCH_FORK_OWNER;branch.ownerId=branch.ownerGeneration=1;
  return branch;
}
API int forkStep(unsigned source,unsigned target,unsigned which){return DolphinTrace::forkImage(forkBranch(source,target,which,0));}
API unsigned copied(){return DolphinTrace::w.fork.at;}
API int fork(unsigned source,unsigned target,unsigned which,unsigned damage){
  auto branch=forkBranch(source,target,which,damage);
  int status=DolphinTrace::forkImage(branch);
  for(unsigned n=0;!status&&n<4096;++n){DolphinTrace::service(1);status=DolphinTrace::forkImage(branch);}
  return status==1;
}
API void pin(unsigned source){pinnedRun=source;}
API unsigned preparedPhase(){return prepareFixture.response.phase;}
API void step(unsigned count){DolphinTrace::service(count);}
API unsigned word(unsigned n){return reinterpret_cast<unsigned*>(&boxFixture.response)[n];}
API const void *view(unsigned run,unsigned bytes){return DolphinTrace::readCompleted(boxFixture.response.nonce,run,bytes);}
API void done(unsigned run,unsigned saved){DolphinTrace::releaseCompleted(boxFixture.response.nonce,run,saved!=0);}
API void *replay(unsigned bytes){return DolphinTrace::acquireReplay(bytes);}
API void release(){DolphinTrace::releaseReplay();}
API void *upload(unsigned bytes){return DolphinTrace::acquireUpload(bytes);}
API void releaseUpload(){DolphinTrace::releaseUpload();}
'''


class DolphinTraceWriterTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        directory = tempfile.TemporaryDirectory(prefix="ms-trace-writer-")
        cls.addClassCleanup(directory.cleanup)
        folder = Path(directory.name)
        source = (ROOT / "src/dolphin_trace.cpp").read_text(encoding="utf-8-sig")
        for before, after in (
            ('#include "Dolphin/mem.h"', ''), ('#include "Dolphin/OS.h"', ''),
            ('Writer &w = *reinterpret_cast<Writer *>(MS_TRACE_CONTROL_PPC + MS_TRACE_ARM_OFFSET);', 'Writer w;'),
            ('*reinterpret_cast<MsTraceMailbox *>(MS_TRACE_CONTROL_PPC)', 'boxFixture'),
            ('*reinterpret_cast<MsTracePrepareMailbox *>(MS_TRACE_PREPARE_PPC)', 'prepareFixture'),
            ('*reinterpret_cast<MsTraceFenceInfo *>(MS_TRACE_CONTROL_PPC + MS_TRACE_FENCE_INFO_OFFSET)', 'fenceFixture'),
            ('reinterpret_cast<unsigned char *>(kImageBase)', 'heap'),
            ('reinterpret_cast<const unsigned char *>(index ? MS_TRACE_BUFFER1_PPC : MS_TRACE_BUFFER0_PPC)', 'bank[index]'),
            ('reinterpret_cast<unsigned char *>(MS_TRACE_EXPORT_BUFFER_PPC)', 'output'),
            ('reinterpret_cast<void *>(kScratch)', 'scratch'),
            ('*reinterpret_cast<volatile const unsigned *>(0x80000028u)', 'physSize'),
            ('*reinterpret_cast<volatile const unsigned *>(0x800000f0u)', 'simSize'),
            ('*reinterpret_cast<volatile const unsigned *>(0x80000000u)', 'gameId'),
        ):
            if source.count(before) != 1:
                raise ValueError(f"Writer fixture could not bind {before}")
            source = source.replace(before, after)
        cpp, dll = folder / "writer.cpp", folder / "writer.dll"
        cpp.write_text(PREFIX + COMPRESSION + source + SUFFIX, encoding="utf-8")
        compiler = Path("C:/msys64/mingw64/bin/g++.exe")
        command = [compiler, "-std=c++17", "-O2", "-shared", "-static", "-DMOONSHINE_GHOST_TRACE=1",
                   "-DIS_EMULATOR=1", "-I", ROOT / "include", cpp, ROOT / "launcher/kernel/GhostTraceCompression.c", "-o", dll]
        built = subprocess.run(list(map(str, command)), capture_output=True, text=True)
        if built.returncode:
            raise RuntimeError(built.stderr)
        cls.lib = C.CDLL(str(dll))
        cls.addClassCleanup(lambda: C.windll.kernel32.FreeLibrary(C.c_void_p(cls.lib._handle)))
        cls.lib.view.restype = cls.lib.replay.restype = cls.lib.upload.restype = C.c_void_p

    def setUp(self):
        self.assertEqual(self.lib.reset(0x2000000), 1)

    def start(self, seq, run):
        self.lib.request(seq, run, 1, 0x200)
        self.lib.step(0)
        self.assertEqual(self.lib.word(4), 2)

    def keep(self, seq, run):
        self.lib.chunk(run, 1, 17000, 0)
        self.lib.request(seq, run, 2, 1)
        self.lib.step(1)
        self.assertEqual(self.lib.word(6), 0)
        self.lib.step(1)
        self.assertEqual((self.lib.word(3), self.lib.word(4)), (seq, 4))
        return self.lib.word(7)

    def test_start_consumes_its_prepared_run_and_leaves_the_next_run_available(self):
        self.lib.prepareFile(70, 4)
        self.lib.step(0)
        self.assertEqual(self.lib.preparedPhase(), 6)
        self.start(1, 4)
        self.assertEqual(self.lib.preparedPhase(), 9)
        self.keep(2, 4)
        self.lib.done(4, 1)
        self.lib.prepareFile(71, 5)
        self.lib.step(0)
        self.assertEqual(self.lib.preparedPhase(), 6)
        self.start(3, 5)
        self.assertEqual(self.lib.preparedPhase(), 9)

    def test_start_preserves_an_unrelated_prepared_run(self):
        self.lib.prepareFile(70, 5)
        self.lib.step(0)
        self.start(1, 4)
        self.assertEqual(self.lib.preparedPhase(), 6)

    def test_requires_expansion_override(self):
        self.assertEqual(self.lib.reset(0x1800000), 0)

    def test_canonical_receipt_and_save_retry(self):
        self.start(1, 4)
        size = self.keep(2, 4)
        address = self.lib.view(4, size)
        payload = C.string_at(address, size)
        self.assertEqual(struct.unpack_from(">4I", payload), (0x4d535452, 3, 64, 0x474d5350))
        self.assertEqual(struct.unpack_from(">3I", payload, 64), (4, 1, 17000))
        self.assertEqual(payload[104:104+16384], b"\x55" * 16384)
        self.assertEqual(struct.unpack_from(">5I", payload, size-32), (0x444f4e45, 4, 1, size-32, 0x20400))
        self.start(3, 5)
        self.keep(4, 5)
        self.assertEqual(C.string_at(address, size), payload)
        self.lib.done(4, 0)
        self.assertEqual(C.string_at(self.lib.view(4, size), size), payload)
        self.lib.done(4, 1)
        self.assertIsNone(self.lib.view(4, size))

    def test_checkpoint_fork_keeps_only_the_saved_prefix_in_a_standalone_file(self):
        self.start(1, 4)
        self.lib.pin(4)
        self.lib.chunk(4, 1, 256, 0)
        self.lib.request(2, 4, 4, 1)
        self.lib.step(1)
        self.assertEqual((self.lib.word(3), self.lib.word(4)), (2, 2))
        self.lib.chunk(4, 2, 700, 0)
        self.lib.request(3, 4, 2, 2)
        self.lib.step(1)
        self.start(4, 5)
        self.assertFalse(self.lib.fork(4, 5, 1, 1))
        self.assertTrue(self.lib.fork(4, 5, 1, 0))
        self.lib.chunk(5, 1, 32, 0)
        self.lib.request(5, 5, 2, 1)
        self.lib.step(1)
        size=self.lib.word(7)
        data=C.string_at(self.lib.view(5,size),size)
        self.assertEqual(struct.unpack_from(">4I",data,36),(0x23,0x50525631,0,0))
        self.assertEqual(struct.unpack_from(">3I",data,64),(5,1,256))
        self.assertEqual(struct.unpack_from(">3I",data,360),(5,2,32))
        self.assertEqual(struct.unpack_from(">3I",data,size-32),(0x444f4e45,5,2))
        self.assertEqual(size,464)

    def test_compressed_prefix_spends_one_encoded_budget_across_short_blocks(self):
        self.start(1,4);self.lib.pin(4);self.lib.mixedChunk(4)
        self.lib.request(2,4,4,1);self.lib.step(32)
        end=self.lib.word(7)
        self.lib.request(3,4,2,1);self.lib.step(0)
        source=C.string_at(self.lib.view(4,end+32),end+32);self.lib.done(4,0)
        bounds=[];literal=0;at=96
        for _ in range(32):
            raw,encoded=struct.unpack_from(">2I",source,at)
            self.assertEqual(raw,0x4000)
            literal+=not (encoded>>31)
            at+=8+(encoded&0x7fffffff);bounds.append(at)
        self.assertEqual(at,end);self.assertEqual(literal,6)
        self.start(4,5)
        self.assertEqual(self.lib.forkStep(4,5,1),0)
        self.lib.step(0);self.assertEqual(self.lib.copied(),64)
        self.lib.step(8);self.assertEqual(self.lib.copied(),bounds[7])
        frames=1
        while not self.lib.forkStep(4,5,1):
            before=self.lib.copied();self.lib.step(8);after=self.lib.copied()
            self.assertGreater(after,before)
            self.assertLessEqual(after-before,0x4000+40)
            frames+=1;self.assertLess(frames,24)
        self.assertEqual(self.lib.word(7),end)
        self.lib.chunk(5,1,32,0);self.lib.request(5,5,2,1);self.lib.step(1)
        size=self.lib.word(7);child=C.string_at(self.lib.view(5,size),size)
        self.assertEqual(child[68:end],source[68:end]);self.assertEqual(struct.unpack_from(">I",child,64)[0],5)

    def test_large_literal_prefix_has_zero_foreground_copy_and_hard_byte_bound(self):
        self.start(1,4);self.lib.pin(4)
        for seq in range(1,5):
            self.lib.chunk(4,seq,0x80000,0)
            if seq==4:self.lib.request(2,4,4,seq)
            self.lib.step(32)
        self.assertEqual(self.lib.word(3),2)
        self.lib.request(3,4,2,4);self.lib.step(0);self.start(4,5)
        self.assertEqual(self.lib.forkStep(4,5,4),0)
        self.assertEqual(self.lib.copied(),64)
        for _ in range(8):
            self.lib.step(0);self.assertEqual(self.lib.forkStep(4,5,4),0)
        self.assertEqual(self.lib.copied(),64)
        self.assertFalse(self.lib.upload(1024))
        steps=0
        while True:
            previous=self.lib.copied();self.lib.step(1000);next_=self.lib.copied()
            self.assertGreater(next_,previous);self.assertLessEqual(next_-previous,0x4000+40)
            steps+=1
            status=self.lib.forkStep(4,5,4)
            if status:
                self.assertEqual(status,1);break
            self.assertLess(steps,129)
        self.assertEqual(steps,128)
        self.assertGreater(self.lib.word(7),0x200000)

    def test_invalid_chunk_fails_without_publishing(self):
        self.start(1, 4)
        self.lib.chunk(4, 1, 8, 1)
        self.lib.step(1)
        self.assertEqual((self.lib.word(4), self.lib.word(5)), (6, 3))
        self.assertIsNone(self.lib.view(4, self.lib.word(7)))

    def test_replay_buffer_waits_for_writer_and_preserves_completed_take(self):
        self.start(1, 4)
        self.assertIsNone(self.lib.replay(1024))
        size = self.keep(2, 4)
        self.assertIsNotNone(self.lib.replay(1024))
        self.lib.release()
        self.assertIsNotNone(self.lib.view(4, size))

    def test_upload_lease_preserves_writer_and_releases_space(self):
        self.start(1, 4)
        self.assertIsNone(self.lib.upload(0x7a0000))
        lease = self.lib.upload(0x7a0000 - 18000)
        self.assertIsNotNone(lease)
        C.memset(lease, 0x79, 32)
        size = self.keep(2, 4)
        self.assertEqual(C.string_at(lease, 32), b"y" * 32)
        self.assertIsNone(self.lib.replay(1024))
        self.assertIsNone(self.lib.upload(64))
        self.lib.releaseUpload()
        self.assertIsNotNone(self.lib.replay(1024))
        self.lib.release()
        self.assertIsNotNone(self.lib.view(4, size))
