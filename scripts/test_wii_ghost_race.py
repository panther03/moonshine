"""Route Wii race preparation through the production ARM/PPC logical stream."""
import ctypes
import os
from pathlib import Path
import struct
import unittest
from unittest.mock import patch
import zlib

import test_ghost_trace_logical as logical
from test_ghost_trace_race_projection import JP, PAL, record, stage, visual

ROOT = Path(__file__).resolve().parents[1]
IDLE, READING, RETIRING, READY, FAILED, CANCELLED = range(6)
NONE, INVALID_REQUEST, SOURCE_BUSY, BAD_SOURCE, PROJECTION_ERROR = range(5)
CAPS = (1 << 16) | (1 << 17)

WRAPPER = r"""
#include "susamune/wii_ghost_race.hxx"
static WiiGhostRace::Job race, other;
static GhostTraceRaceProjection::Track projected;
static SusamuneGhostPoseSample racePoses[4096];
static SusamuneGhostSegment raceSegments[64];
static unsigned char parentArea(unsigned char area){ return area==7||area==14||area==40?6:255; }
API int raceBegin(const void *manifest,unsigned target,unsigned cap,unsigned selector) {
    auto &job=selector==1?other:race;
    return job.begin(manifest,256,target,parentArea,
        {selector==2?reinterpret_cast<SusamuneGhostPoseSample *>(hostBanks[0]):racePoses,raceSegments,cap,64},
        {logical,work.segments[0],maps,stream,transport}, selector==3);
}
API int racePoll(){return race.poll();}
API void raceCancel(){race.cancel();}
API unsigned raceError(){return race.error();}
API unsigned raceDetail(){return race.detail();}
API int raceResult(){return race.result(projected);}
API unsigned raceCount(unsigned index){return index==0?projected.poseCount:projected.segmentCount;}
API int raceSegment(unsigned n,unsigned i){
    if(n>=projected.segmentCount)return -1;
    const auto &s=projected.segments[n];
    const int fields[]={int(s.firstSample),int(s.sampleCount),int(s.startQf),int(s.endQf),s.routeVariant,
        s.routeArea,s.routeEpisode,s.routeParentArea,s.routeFlags};
    return i<9?fields[i]:-1;
}
API unsigned racePendingRead(){return transport.channels[0].operation;}
"""


def set_manifest_crc(value):
    struct.pack_into(">I", value, 12, 0)
    struct.pack_into(">I", value, 12, zlib.crc32(value))
    return bytes(value)


def descriptor(data, start=0, end=1000):
    header = struct.unpack_from(">16I", data)
    footer = struct.unpack_from(">8I", data, len(data) - 32)
    game, nonce, run, scene, caps = header[3:8]
    m = bytearray(256)
    struct.pack_into(">IHH", m, 0, 0x4D53474D, 1, 256)
    for off, value in {8:256, 16:nonce, 20:run, 24:caps, 32:game,
                       48:3, 52:end, 56:start, 60:end, 64:end-start, 68:9,
                       84:nonce, 88:run, 224:len(data), 228:footer[2],
                       232:header[15], 236:logical.files.fnv(data[-32:]), 240:1}.items():
        struct.pack_into(">I", m, off, value)
    m[37] = {JP: 0, 0x474D5345: 1, PAL: 2}[game]
    m[39:41] = b"\x03\x02"
    area, episode = scene >> 8, scene & 255
    m[43:47] = bytes((4, area, episode, 255))
    m[93], m[95], m[120] = 1, 1, ord("A")
    return set_manifest_crc(m)


class WiiGhostRaceTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        original_compile = logical.physical.compile_run

        def compile_fixture(command):
            if any(Path(arg).name == "driver.cpp" for arg in command):
                sources = [ROOT / "src" / (name + ".cpp") for name in (
                    "wii_ghost_race", "ghost_trace_race_projection", "ghost_trace_initial_flags")]
                command = command[:1] + ["-I", str(ROOT / "include"),
                    "-DIS_EMULATOR=0", "-DMOONSHINE_GHOST_TRACE=1"] + command[1:]
                command = command[:-2] + list(map(str, sources)) + command[-2:]
            return original_compile(command)

        with patch.object(logical, "EXTRA_PPC", logical.EXTRA_PPC + WRAPPER), \
             patch.object(logical.physical, "compile_run", compile_fixture):
            logical.LogicalTests.setUpClass.__func__(cls)
        cls.ppc.raceBegin.argtypes = [ctypes.c_void_p, *([ctypes.c_uint] * 3)]

    def setUp(self):
        logical.LogicalTests.setUp(self)

    def load(self, payloads, run=1, caps=CAPS, start=0, end=1000):
        data = logical.capture(run, payloads, caps)
        self.manifest = descriptor(data, start, end)
        logical.LogicalTests.add(self, run, data)
        return data

    named = logical.LogicalTests.named

    def begin(self, target=JP, cap=512, selector=0):
        return self.ppc.raceBegin(self.manifest, target, cap, selector)

    def drain(self):
        for _ in range(4096):
            state = self.ppc.racePoll()
            if state >= READY:
                return state
            self.arm.readStep(1)
        self.fail("Wii stream never retired")

    def seg(self, index):
        return [self.ppc.raceSegment(index, i) for i in range(9)]

    def test_multiple_chunks_keep_exact_physical_route_and_qf_history(self):
        self.load([stage(0,0x603,3,1)+visual(1,0x603,1,4), visual(2,0x603,1,8),
                   stage(3,0x702,3,2)+visual(4,0x702,2,12),
                   visual(5,0x702,2,16)+stage(6,0x702,4,3)+visual(7,0x702,3,24),
                   visual(8,0x702,3,28)])
        self.assertTrue(self.begin())
        self.assertFalse(self.ppc.raceResult())
        self.assertEqual(self.drain(), READY)
        self.assertTrue(self.ppc.raceResult())
        self.assertEqual([self.ppc.raceCount(i) for i in range(2)], [6,3])
        self.assertEqual(self.seg(0), [0,2,4,8,3,6,3,255,0])
        self.assertEqual(self.seg(1), [2,2,12,16,3,7,2,6,1])
        self.assertEqual(self.seg(2), [4,2,24,28,4,7,2,6,1])
        self.assertFalse(self.ppc.logicalGet(5))
        self.assertEqual(self.ppc.get(9),0x10C000)

    def test_portable_clock_uses_checked_poses_across_subareas(self):
        self.load([stage(0,0x603,3,1)+visual(1,0x603,1,500)+visual(2,0x603,1,504),
                   stage(3,0x702,3,2)+visual(4,0x702,2,510)+visual(5,0x702,2,514)], end=14)
        ungraded=bytearray(self.manifest)
        struct.pack_into(">I", ungraded, 52, 0xffffffff)
        self.manifest=set_manifest_crc(ungraded)
        self.assertTrue(self.begin(selector=3))
        self.assertEqual(self.drain(), READY)
        self.assertTrue(self.ppc.raceResult())
        self.assertEqual(self.seg(0), [0,2,0,4,3,6,3,255,0])
        self.assertEqual(self.seg(1), [2,2,10,14,3,7,2,6,1])

    def test_import_cannot_hide_recorded_provenance(self):
        movie=stage(0,0x603,3,1)+visual(1,0x603,1,500)+visual(2,0x603,1,504)
        movie+=record(28,3,struct.pack(">2I",1,0x21))
        self.load([movie],caps=CAPS | (1 << 13),end=4)
        target=bytearray(self.manifest)
        struct.pack_into(">I",target,52,0xffffffff)
        self.manifest=set_manifest_crc(target)
        self.assertTrue(self.begin(selector=3))
        self.assertEqual(self.drain(),FAILED)
        self.assertEqual(self.ppc.raceError(),BAD_SOURCE)
        self.assertFalse(self.ppc.raceResult())
        struct.pack_into(">I",target,28,0x21)
        self.manifest=set_manifest_crc(target)
        self.assertTrue(self.begin(selector=3))
        self.assertEqual(self.drain(),READY)
        self.assertTrue(self.ppc.raceResult())

    def test_cancel_waits_for_lookup_receipt_and_same_controls_can_retry(self):
        self.load([stage(0,0x500,0,1)+visual(1,0x500,1,4)+visual(2,0x500,1,8)])
        self.assertTrue(self.begin())
        self.assertEqual(self.ppc.racePoll(), READING)
        self.assertFalse(self.begin(selector=1))
        self.ppc.raceCancel()
        for _ in range(5):
            self.assertEqual(self.ppc.racePoll(), RETIRING)
        self.assertTrue(self.ppc.logicalGet(5))
        self.assertFalse(self.ppc.raceResult())
        self.assertEqual(self.drain(), CANCELLED)
        self.assertFalse(self.ppc.logicalGet(5))
        self.assertTrue(self.begin())
        self.assertEqual(self.drain(), READY)

    def test_cancel_waits_for_outstanding_data_and_releases_both_chunk_leases(self):
        block = stage(0,0x500,0,1)+b"".join(visual(i,0x500,1,i*4) for i in range(1,120))
        self.load([block])
        self.assertTrue(self.begin())
        for _ in range(100):
            self.assertEqual(self.ppc.racePoll(), READING)
            if self.ppc.racePendingRead() == 2:
                break
            self.arm.readStep(1)
        else:
            self.fail("No pending data read")
        self.ppc.raceCancel()
        self.assertEqual(self.ppc.racePoll(), RETIRING)
        self.assertFalse(self.ppc.raceResult())
        self.assertEqual(self.drain(), CANCELLED)
        self.assertEqual(self.ppc.get(9),0x10C000)

    def test_stale_manifest_and_corrupt_chunk_retire_without_publication(self):
        payload = stage(0,0x500,0,1)+visual(1,0x500,1,4)+visual(2,0x500,1,8)
        data = self.load([payload])
        manifest = bytearray(self.manifest)
        manifest[235] ^= 1
        self.manifest = set_manifest_crc(manifest)
        self.assertTrue(self.begin())
        self.assertEqual(self.drain(), FAILED)
        self.assertEqual(self.ppc.raceError(), BAD_SOURCE)
        self.assertFalse(self.ppc.raceResult())
        self.manifest = descriptor(data)
        damaged = bytearray(data)
        damaged[123] ^= 1
        logical.LogicalTests.add(self,1,bytes(damaged))
        self.assertTrue(self.begin())
        self.assertEqual(self.drain(), FAILED)
        self.assertFalse(self.ppc.raceResult())
        self.assertEqual(self.ppc.get(9),0x10C000)
        logical.LogicalTests.add(self,1,data)
        self.assertTrue(self.begin())
        self.assertEqual(self.drain(), READY)

    def test_reader_and_pose_buffers_must_not_overlap(self):
        self.load([stage(0,0x500,0,1)+visual(1,0x500,1,4)+visual(2,0x500,1,8)])
        self.assertFalse(self.begin(target=PAL))
        self.assertEqual(self.ppc.raceError(), INVALID_REQUEST)
        self.assertFalse(self.begin(selector=2))
        self.assertEqual(self.ppc.raceError(), INVALID_REQUEST)
        self.assertFalse(self.ppc.logicalGet(5))
        self.assertEqual(self.ppc.get(9),0x10C000)

    def test_storage_overflow_waits_for_stream_close_and_exposes_reason(self):
        self.load([stage(0,0x500,0,1)+b"".join(visual(i,0x500,1,i*4) for i in range(1,10))])
        self.assertTrue(self.begin(cap=3))
        self.assertEqual(self.drain(), FAILED)
        self.assertEqual((self.ppc.raceError(),self.ppc.raceDetail()), (PROJECTION_ERROR,5))
        self.assertFalse(self.ppc.raceResult())
        self.assertEqual(self.ppc.get(9),0x10C000)

    def test_fork_only_uses_one_plan_slot_and_reports_unsupported_continuation(self):
        caps = CAPS | (1 << 21)
        prefix = stage(0,0x500,0,1)+visual(1,0x500,1,4)
        root = self.load([prefix],caps=caps)
        after = logical.boundary(1,1,prefix)+visual(2,0x500,1,8)
        self.load([after],run=2,caps=caps)
        logical.LogicalTests.map(self,2,logical.branch(2,1,root))
        self.assertTrue(self.begin())
        self.assertEqual(self.drain(), FAILED)
        self.assertEqual((self.ppc.raceError(),self.ppc.raceDetail()), (PROJECTION_ERROR,9))
        self.assertFalse(self.ppc.raceResult())
        self.assertEqual(self.ppc.get(9),0x10C000)


if __name__ == "__main__":
    unittest.main()
