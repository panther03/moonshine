"""Check saved MSGT pose projection using the production typed decoder."""
import ctypes
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
JP, PAL = 0x474D534A, 0x474D5350
NONE, ARGUMENT, REGION, ROUTE, CLOCK, TOO_LONG, TOO_COMPLEX, NO_POSES, SOURCE_INCOMPLETE, CONTINUATION = range(10)

FIXTURE = r"""
#include "susamune/ghost_trace_race_projection.hxx"
#include <cstring>
namespace P=GhostTraceRaceProjection;
namespace D=GhostTraceDecode;
P::Builder builder;
P::Track track;
D::Decoder decoder;
SusamuneGhostPoseSample poses[SUSAMUNE_GHOST_MAX_SAMPLE_COUNT+1];
SusamuneGhostSegment segments[SUSAMUNE_GHOST_V4_MAX_SEGMENTS+1];
unsigned cap, segCap;
unsigned char parent(unsigned char area) {
    static const unsigned char table[] = { PARENT_AREA_TABLE };
    return area < sizeof(table) ? table[area] : 255;
}
#define API extern "C" __declspec(dllexport)
API int start(unsigned game,unsigned target,unsigned samples,unsigned scenes,unsigned first,unsigned last,unsigned relative) {
    memset(poses,0xa5,sizeof(poses)); memset(segments,0xa5,sizeof(segments));
    cap=samples; segCap=scenes; track={};
    if(!D::begin(decoder,3,game,(1u<<16)|(1u<<17),(1u<<16)|(1u<<17)))return 0;
    return P::begin(builder,{game,target,first,last,parent,relative!=0},{poses,segments,samples,scenes});
}
API void compareTiming() { builder.storage.comparisonTiming=true; }
API unsigned clockField(unsigned n,unsigned field){return field==0?segments[n].reserved0:segments[n].reserved1;}
API bool decoderHeader(unsigned version,unsigned game,unsigned capabilities) { return D::begin(decoder,version,game,capabilities,(1u<<16)|(1u<<17)); }
API bool decode(const void *p,unsigned size) {
    if(!D::pushChunk(decoder,p,size))return false;
    D::Event event{};
    D::Result state;
    while((state=D::next(decoder,event))==D::EVENT)if(!P::feed(builder,event))return false;
    return state==D::CHUNK_DONE;
}
API bool finish(int complete) { return P::finish(builder,complete && !decoder.error); }
API bool result() {return P::result(builder,track);}
API unsigned errors(unsigned n) { return n ? decoder.error : builder.error; }
API unsigned attachmentLimit() { return SUSAMUNE_GHOST_V4_ATTACHMENT_DESCRIPTOR_COUNT; }
API unsigned count(unsigned n){return n==0?track.poseCount:n==1?track.segmentCount:track.attachmentCount;}
API int segment(unsigned n,unsigned field) {
    if(n>=track.segmentCount)return -1;
    const auto &s=track.segments[n];
    const int fields[]={int(s.firstSample),int(s.sampleCount),int(s.startQf),int(s.endQf),s.routeVariant,
        s.routeArea,s.routeEpisode,s.routeParentArea,s.routeFlags};
    return field<9?fields[field]:-1;
}
unsigned read24(const unsigned char *s){return (unsigned(s[0])<<16)|(unsigned(s[1])<<8)|s[2];}
API unsigned sample(unsigned n,unsigned field) {
    if(n>=track.poseCount)return ~0u;
    const auto &s=track.poses[n];
    const unsigned fields[]={unsigned(static_cast<unsigned short>(s.yaw)),s.deltaQf,
        read24(s.x),read24(s.y),read24(s.z),read24(s.animation)};
    return field<6?fields[field]:~0u;
}
API unsigned attachment(unsigned n,unsigned field) {
    if(n>=track.attachmentCount)return ~0u;
    const auto &a=track.attachments[n];
    if(field==0)return unsigned(a.objectId[0])<<24|unsigned(a.objectId[1])<<16|
        unsigned(a.objectId[2])<<8|a.objectId[3];
    return unsigned(a.nameKey[0])<<8|a.nameKey[1];
}
API bool guards() {
    if(cap<=SUSAMUNE_GHOST_MAX_SAMPLE_COUNT)
        for(unsigned char v:reinterpret_cast<const unsigned char (&)[16]>(poses[cap]))
            if(v!=0xa5)return false;
    if(segCap<=SUSAMUNE_GHOST_V4_MAX_SEGMENTS)
        for(unsigned char v:reinterpret_cast<const unsigned char (&)[32]>(segments[segCap]))
            if(v!=0xa5)return false;
    return true;
}
API bool rejectsAlias() {
    return !P::begin(builder,{0x474d534au,0x474d534au,0,100,parent},
        {poses,reinterpret_cast<SusamuneGhostSegment*>(poses),16,2});
}
"""


def record(kind, frame, body):
    return struct.pack(">HHII", kind, len(body), frame, frame) + body


def stage(frame, scene, variant, generation, *, game=JP, have_flags=True):
    body = bytearray(960)
    struct.pack_into(">16I", body, 0, 1, int(have_flags), scene, 0,
                     scene << 16, scene << 16, 1, generation, 896, 0, 0, 0, game, 0, 0, 0)
    if have_flags:
        struct.pack_into(">i", body, 64 + 0xDC, variant)
    return record(22, frame, body)


def visual(frame, scene, generation, qf, *, attempt=42, flags=3,
           visible=True, x=2.25, y=-3.5, z=0.125, held=0x12345678, held_name=77):
    body = bytearray(64)
    struct.pack_into(">IIiI", body, 0, 1, flags, qf if flags & 2 else 0, scene)
    if flags & 1:
        struct.pack_into(">fffhHHHI", body, 16, x, y, z, -300, 123, 4095, held_name, held)
        body[40] = 2
        body[41] = int(visible)
    struct.pack_into(">3I", body, 52, frame, attempt, generation)
    return record(23, frame, body)


class RaceProjectionTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        compiler = Path("C:/msys64/mingw64/bin/g++.exe")
        if not compiler.exists():
            raise unittest.SkipTest("MinGW compiler required")
        temp = tempfile.TemporaryDirectory(prefix="moonshine-race-projection-")
        cls.addClassCleanup(temp.cleanup)
        folder = Path(temp.name)
        fixture = folder / "test.cpp"
        warp = (ROOT / "src/warp_wheel.cpp").read_text(encoding="utf-8")
        table = warp.split("constexpr u8 kParentAreas[] = {", 1)[1].split("};", 1)[0]
        table = "\n".join(line.split("//", 1)[0] for line in table.splitlines())
        fixture.write_text(FIXTURE.replace("PARENT_AREA_TABLE", table), encoding="utf-8")
        output = folder / "projection.dll"
        compile = subprocess.run([str(compiler), "-std=c++17", "-O2", "-Wall", "-Wextra", "-shared", "-static",
                          "-I", str(ROOT / "include"), str(fixture),
                          *(str(ROOT / "src" / (name + ".cpp")) for name in (
                              "ghost_trace_race_projection", "ghost_trace_initial_flags",
                              "ghost_trace_decode", "ghost_world_witness")), "-o", str(output)],
                          env={**os.environ, "PATH": str(compiler.parent) + ";" + os.environ["PATH"]},
                          capture_output=True, text=True)
        if compile.returncode:
            raise RuntimeError(compile.stderr)
        cls.dll = ctypes.CDLL(str(output))
        cls.addClassCleanup(lambda: ctypes.windll.kernel32.FreeLibrary(ctypes.c_void_p(cls.dll._handle)))
        cls.dll.start.argtypes = [ctypes.c_uint] * 7
        cls.dll.decode.argtypes = [ctypes.c_void_p, ctypes.c_uint]
        cls.dll.decode.restype = cls.dll.finish.restype = cls.dll.result.restype = ctypes.c_bool
        cls.dll.guards.restype = cls.dll.rejectsAlias.restype = ctypes.c_bool
        cls.dll.attachment.restype = cls.dll.sample.restype = ctypes.c_uint

    def setUp(self):
        self.start()

    def tearDown(self):
        self.assertTrue(self.dll.guards())

    def start(self, samples=32, scenes=8, first=0, last=1000, relative=False):
        self.assertTrue(self.dll.start(JP, JP, samples, scenes, first, last, relative), self.dll.errors(1))

    def push(self, *events):
        chunk = b"".join(events)
        return self.dll.decode(chunk, len(chunk))

    def complete(self, poses, segments):
        self.assertFalse(self.dll.result())
        self.assertTrue(self.dll.finish(True))
        self.assertTrue(self.dll.result())
        self.assertEqual((self.dll.count(0), self.dll.count(1)), (poses, segments))

    def seg(self, n):
        return [self.dll.segment(n, i) for i in range(9)]

    def test_secret_pan_records_only_the_first_real_primary_skip(self):
        scene = 0x2f00
        header = (1 << 1) | (1 << 10) | (1 << 16) | (1 << 17) | (1 << 18)
        def sample(frame, state, buttons, held=False):
            fields = struct.pack(">8I",scene,5,frame,0,1,frame,state,6)
            pad = bytearray(300)
            struct.pack_into(">I",pad,4,0x80000000 | int(held))
            struct.pack_into(">I",pad,20,1)
            struct.pack_into(">I",pad,24+0xd4,buttons)
            return (record(2,frame,fields),visual(frame,scene,1,0,flags=0,visible=False),record(14,frame,pad))
        for timing in (False, True):
            with self.subTest(comparison=timing):
                self.start()
                self.assertTrue(self.dll.decoderHeader(3,JP,header))
                if timing: self.dll.compareTiming()
                self.assertTrue(self.push(stage(1,scene,2,1),*sample(2,0,0x20),
                    *sample(4,1,0x40,True),*sample(8,1,0x20),*sample(12,1,0x61),
                    visual(96,scene,1,92),visual(100,scene,1,96),
                    visual(104,scene,1,0,flags=0,visible=False),
                    visual(108,scene,1,104),visual(112,scene,1,108)),self.dll.errors(1))
                self.complete(4,2)
                self.assertEqual(self.dll.clockField(0,0)&0xffffffff,0x80000009 if timing else 0)
                self.assertEqual(self.dll.clockField(0,1),96 if timing else 0)
                self.assertEqual(self.dll.clockField(1,0),0)

    def test_sirena_repeated_scene_and_parent_variant_keep_source_order(self):
        timeline = [(0x603, 3), (0x702, 3), (0xE00, 3), (0x2800, 3), (0x702, 4)]
        for index, (scene, variant) in enumerate(timeline):
            frame = index * 3
            self.assertTrue(self.push(stage(frame, scene, variant, index + 1),
                                      visual(frame + 1, scene, index + 1, 10 * index),
                                      visual(frame + 2, scene, index + 1, 10 * index + 4)))
        self.complete(10, 5)
        for index, (scene, variant) in enumerate(timeline):
            parent = 255 if index == 0 else 6
            self.assertEqual(self.seg(index), [index * 2, 2, index * 10, index * 10 + 4,
                                               variant, scene >> 8, scene & 255, parent, int(parent != 255)])
        self.assertEqual([self.dll.sample(i, 1) for i in range(10)], [0, 4] * 5)

    def test_equal_qf_uses_last_pose_and_keeps_native_packet_precision(self):
        self.assertTrue(self.push(stage(0, 0x203, 3, 9),
                                  visual(1, 0x203, 9, 4, x=2, held=99),
                                  visual(2, 0x203, 9, 4, x=2.25),
                                  visual(3, 0x203, 9, 8, held=0, held_name=0)))
        self.complete(2, 1)
        self.assertEqual([self.dll.sample(0, n) for n in range(6)],
                         [65236, 0, 18, 0xFFFFE4, 1, 123 << 15 | 255 << 7 | 2 << 4 | 1])
        self.assertEqual(self.dll.count(2), 1)
        self.assertEqual([self.dll.attachment(0,n) for n in range(2)], [0x12345678,77])
        self.assertEqual(self.dll.sample(1, 5) & 15, 0)

    def test_relative_duplicate_ticks_keep_only_the_final_visible_pose(self):
        self.start(relative=True)
        self.assertTrue(self.push(stage(0,0x500,0,4), visual(1,0x500,4,500,x=1),
                                  visual(2,0x500,4,500,x=2), visual(3,0x500,4,504,x=3),
                                  visual(4,0x500,4,504,x=4), visual(5,0x500,4,508,x=5)))
        self.complete(3, 1)
        self.assertEqual(self.seg(0)[:4], [0,3,0,8])
        self.assertEqual([self.dll.sample(i, 2) for i in range(3)], [16,32,40])

    def test_unobserved_pose_opens_a_new_segment_without_interpolating_over_gap(self):
        self.assertTrue(self.push(stage(0, 0x500, 0, 5), visual(1, 0x500, 5, 4),
                                  visual(2, 0x500, 5, 8), visual(3, 0x500, 5, 12, flags=2),
                                  visual(4, 0x500, 5, 16), visual(5, 0x500, 5, 20)))
        self.complete(4, 2)
        self.assertEqual(self.seg(0)[:4], [0,2,4,8])
        self.assertEqual(self.seg(1)[:4], [2,2,16,20])

    def test_window_uses_original_qf_and_drops_only_pre_or_post_roll(self):
        self.start(first=7, last=14)
        self.assertTrue(self.push(stage(0, 0x500, 0, 5), *(visual(i, 0x500, 5, 4*i) for i in range(1,6))))
        self.complete(2, 1)
        self.assertEqual(self.seg(0)[:4], [0,2,8,12])

    def test_short_capacity_rejects_without_partial_result(self):
        self.start(samples=2)
        self.assertTrue(self.push(stage(0, 0x500, 0, 5), *(visual(i, 0x500, 5, 4*i) for i in range(1,4))))
        self.assertFalse(self.dll.finish(True))
        self.assertEqual(self.dll.errors(0), TOO_LONG)
        self.assertFalse(self.dll.result())
        self.assertEqual(self.dll.count(0), 0)

    def test_exact_capacity_passes_at_native_limit(self):
        self.start(samples=26974, last=4*26974)
        self.assertTrue(self.push(stage(0, 0x500, 0, 5)))
        for first in range(1,26975,1000):
            self.assertTrue(self.push(*(visual(i, 0x500, 5, i*4) for i in range(first,min(first+1000,26975)))))
        self.complete(26974, 1)

    def test_excess_routes_or_attachments_have_explicit_capacity_failure(self):
        self.start(scenes=1)
        self.assertTrue(self.push(stage(0, 0x500, 0, 5), visual(1, 0x500, 5, 4),
                                  stage(2, 0xD00, 0, 6), visual(3, 0xD00, 6, 12)))
        self.assertFalse(self.dll.finish(True))
        self.assertEqual(self.dll.errors(0), TOO_COMPLEX)
        self.assertFalse(self.dll.result())
        self.start()
        self.assertTrue(self.push(stage(0,0x500,0,5), *(visual(i,0x500,5,i*4,held=i) for i in range(1,self.dll.attachmentLimit()+2))))
        self.assertFalse(self.dll.finish(True))
        self.assertEqual(self.dll.errors(0), TOO_COMPLEX)
        self.assertFalse(self.dll.result())

    def test_unknown_parent_or_inconsistent_generation_is_never_guessed(self):
        for stage_args, scene, generation in (((0,0x2800,3,1),0x2800,2), ((0,0x2800,-1,1),0x2800,1),
                                             ((0,0x2800,3,1),0x700,1)):
            self.start()
            self.assertFalse(self.push(stage(*stage_args), visual(1,scene,generation,4)))
            self.assertEqual(self.dll.errors(0), ROUTE)
        self.start()
        self.assertFalse(self.push(stage(0,0x2800,3,1,have_flags=False),visual(1,0x2800,1,4)))
        self.assertEqual(self.dll.errors(0), ROUTE)

    def test_restarts_and_rebased_clocks_require_unambiguous_metadata(self):
        for qf, attempt in ((3,42),(6,43)):
            self.start()
            self.assertFalse(self.push(stage(0,0x500,0,1),visual(1,0x500,1,4),
                                       stage(2,0xD00,0,2),visual(3,0xD00,2,qf,attempt=attempt)))
            self.assertEqual(self.dll.errors(0), CLOCK)
            self.assertFalse(self.dll.result())

    def test_unchecked_eof_and_corrupt_typed_events_do_not_publish(self):
        for corrupt in (False,True):
            self.start()
            self.assertTrue(self.push(stage(0,0x500,0,1),visual(1,0x500,1,4),visual(2,0x500,1,8)))
            if corrupt:
                self.assertFalse(self.push(visual(3,0x500,1,12,flags=7)))
                self.assertNotEqual(self.dll.errors(1), NONE)
            self.assertFalse(self.dll.finish(corrupt))
            self.assertEqual(self.dll.errors(0), SOURCE_INCOMPLETE)
            self.assertFalse(self.dll.result())

    def test_savestate_continuation_is_refused_without_rebasing_source_clock(self):
        basic_caps = (1 << 16) | (1 << 17)
        self.assertTrue(self.dll.decoderHeader(3, JP, basic_caps | (1 << 21)))
        boundary = record(27, 3, struct.pack(">12I", 1, 0x23, 0, 1, 2, 3, 4, 0, 8, 42, 1, 1))
        self.assertFalse(self.push(stage(0,0x500,0,1), visual(1,0x500,1,4), visual(2,0x500,1,8), boundary))
        self.assertEqual(self.dll.errors(1), NONE)
        self.assertEqual(self.dll.errors(0), CONTINUATION)
        self.assertFalse(self.dll.result())

    def test_region_and_unpublished_storage_are_checked_at_admission(self):
        self.assertFalse(self.dll.start(JP, PAL, 20, 8, 0, 100, 0))
        self.assertEqual(self.dll.errors(0), REGION)
        self.assertTrue(self.dll.rejectsAlias())
        self.assertEqual(self.dll.errors(0), ARGUMENT)
        self.assertFalse(self.dll.result())


if __name__ == "__main__":
    unittest.main()
