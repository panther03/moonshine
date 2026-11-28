"""Dolphin race loading uses the production archive, reader, decoder and replay lease."""
import ctypes
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import unittest
import zlib

import test_dolphin_files
import test_dolphin_trace_writer as writer
from test_ghost_trace_race_projection import JP, PAL, record, stage, visual

ROOT = Path(__file__).resolve().parents[1]
IDLE, READING, PROJECTING, CANCELING, READY, FAILED, CANCELLED = range(7)
NONE, INVALID_REQUEST, IMAGE_BUSY, ARCHIVE_ERROR, BAD_SOURCE, PROJECTION_ERROR = range(6)
NAME = b"ms_p0_1234567880000005"

WRAPPER = r"""
#include "susamune/dolphin_ghost_race.hxx"
#include "susamune/dolphin_trace_archive.hxx"

namespace Race = DolphinGhostRace;
static Race::Job job, other;
static GhostTraceRaceProjection::Track result;
static SusamuneGhostPoseSample poses[4096];
static SusamuneGhostSegment segments[64];
alignas(32) static unsigned char raceChunk[MS_TRACE_BUFFER_BYTES];
alignas(32) static unsigned char racePacked[0x4000];
static unsigned char parentArea(unsigned char area){return area==7||area==14||area==40?6:255;}

#define API extern "C" __declspec(dllexport)
API void seedReplay(const char *name, const void *data, unsigned bytes) {
    ::reset(); DolphinTrace::init();
    auto &f=files[0];f.used=true;f.entry={};f.entry.mGameCode=0x474d534a;f.entry.mCompany=0x5355;
    strcpy(f.entry.mFilename,name);
    const auto *p=static_cast<const unsigned char*>(data);
    f.data.assign(p,p+bytes);
}
API int raceBegin(const void *manifest, unsigned game, unsigned cap, unsigned second, unsigned alias, unsigned imported) {
    auto &which=second?other:job;
    return which.begin(manifest,256,game,parentArea,{poses,segments,cap,64},
        {alias?static_cast<void*>(poses):raceChunk,racePacked,sizeof(raceChunk),sizeof(racePacked)}, imported);
}
API int racePoll(){return job.poll();}
API void raceCancel(){job.cancel();}
API unsigned raceError(){return job.error();}
API unsigned raceDetail(){return job.detail();}
API int raceResult(){return job.result(result);}
API unsigned raceCount(unsigned index){return index==0?result.poseCount:result.segmentCount;}
API int raceSegment(unsigned n,unsigned i){
    if(n>=result.segmentCount)return -1;
    const auto &s=result.segments[n];
    const int fields[]={int(s.firstSample),int(s.sampleCount),int(s.startQf),int(s.endQf),s.routeVariant,
        s.routeArea,s.routeEpisode,s.routeParentArea,s.routeFlags};
    return i<9?fields[i]:-1;
}
API unsigned raceLease(){return DolphinTrace::w.replayBytes;}
API unsigned archiveBusy(){return DolphinTraceArchive::busy();}
API void mutateReplay(unsigned offset){files[0].data[offset]^=1;}
API void startWriter(){
    boxFixture.request={MS_TRACE_MAGIC,MS_TRACE_VERSION,boxFixture.response.nonce,1,MS_TRACE_START,0x80000001u,0x500,3};
    DolphinTrace::service(0);
}
"""

WRITER_BINDINGS = (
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
)


def hash32(data):
    digest = 2166136261
    for byte in data:
        digest = ((digest ^ byte) * 16777619) & 0xFFFFFFFF
    return digest


def saved_trace(count=8, origin=0, imported=False, flags=0, declared=0):
    caps = (1 << 16) | (1 << 17) | ((1 << 13) if flags else 0)
    nonce, run = 0x12345678, 0x40000005 if imported else 0x80000005
    scene, gen = 0x603, 1
    header = bytearray(64)
    struct.pack_into(">9I", header, 0, 0x4D535452, 3, 64, JP, nonce, run, scene, caps, 0x80000)
    struct.pack_into(">I", header, 60, hash32(header[:60]))
    payload = stage(1, scene, 3, gen)
    payload += b"".join(visual(i + 2, scene, gen, origin + i * 4) for i in range(count))
    if flags:
        payload += record(28, count + 2, struct.pack(">2I", 1, flags))
    chunk = struct.pack(">8I", run, 1, len(payload), hash32(payload), 1, count + 1 + bool(flags), 0, 0)
    body = header + chunk + payload
    footer = struct.pack(">8I", 0x444F4E45, run, 1, len(body), caps, 0, 0, 0)
    body += footer

    manifest = bytearray(256)
    struct.pack_into(">IHH", manifest, 0, 0x4D53474D, 1, 256)
    last_qf = (count - 1) * 4
    for offset, value in {8: 256, 16: nonce, 20: run, 24: caps, 28: declared, 32: JP, 48: 3,
                          52: 0xffffffff if imported else last_qf, 60: last_qf, 64: last_qf, 68: count + 1,
                          84: nonce, 88: run, 224: len(body), 228: 1, 232: hash32(header[:60]),
                          236: hash32(footer), 240: 1}.items():
        struct.pack_into(">I", manifest, offset, value)
    manifest[39:41] = b"\x03\x02"
    manifest[43:47] = b"\x04\x06\x03\xff"
    manifest[93], manifest[95], manifest[120] = 1, 1, ord("A")
    struct.pack_into(">I", manifest, 12, zlib.crc32(manifest))
    return bytes(manifest), bytes(body)


class DolphinGhostRaceTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        compiler = Path("C:/msys64/mingw64/bin/g++.exe")
        if not compiler.exists():
            raise unittest.SkipTest("MinGW compiler required")
        temp = tempfile.TemporaryDirectory(prefix="moonshine-dolphin-race-")
        cls.addClassCleanup(temp.cleanup)
        folder = Path(temp.name)

        writer_source = (ROOT / "src/dolphin_trace.cpp").read_text(encoding="utf-8")
        for old, new in WRITER_BINDINGS:
            if writer_source.count(old) != 1:
                raise ValueError(f"Writer fixture could not bind {old}")
            writer_source = writer_source.replace(old, new)
        archive_source = (ROOT / "src/dolphin_trace_archive.cpp").read_text(encoding="utf-8")
        archive_source = archive_source.replace(
            "Read &job = *reinterpret_cast<Read *>(kReadOffset);", "Read job;")
        fixture = folder / "fixture.cpp"
        fixture.write_text(test_dolphin_files.fixture_source() + writer.PREFIX + "\n" +
                           writer_source + archive_source + WRAPPER, encoding="utf-8")
        library = folder / "race.dll"
        sources = ["dolphin_ghost_race", "ghost_trace_race_projection", "ghost_trace_initial_flags",
                   "ghost_trace_reader", "ghost_trace_decode", "ghost_world_witness", "state_codec"]
        build = subprocess.run([str(compiler), "-std=c++17", "-O2", "-shared", "-static",
                                "-DIS_EMULATOR=1", "-DMOONSHINE_GHOST_TRACE=1",
                                "-I", str(ROOT / "include"), str(fixture),
                                *(str(ROOT / "src" / (name + ".cpp")) for name in sources),
                                "-o", str(library)],
                               env={**os.environ, "PATH": str(compiler.parent) + ";" + os.environ["PATH"]},
                               capture_output=True, text=True)
        if build.returncode:
            raise RuntimeError(build.stderr)
        cls.dll = ctypes.CDLL(str(library))
        cls.addClassCleanup(lambda: ctypes.windll.kernel32.FreeLibrary(ctypes.c_void_p(cls.dll._handle)))
        cls.dll.seedReplay.argtypes = [ctypes.c_char_p, ctypes.c_void_p, ctypes.c_uint]
        cls.dll.raceBegin.argtypes = [ctypes.c_void_p, *([ctypes.c_uint] * 5)]

    def setUp(self):
        self.load(*saved_trace())

    def load(self, manifest, body, name=NAME):
        self.manifest, self.body = manifest, body
        saved = manifest + body
        saved = saved.ljust((len(saved) + 8191) & ~8191, b"\0")
        self.dll.seedReplay(name, saved, len(saved))

    def begin(self, game=JP, capacity=4096, second=0, alias=0, imported=False):
        return self.dll.raceBegin(self.manifest, game, capacity, second, alias, imported)

    def drain(self):
        count = 0
        for _ in range(4096):
            phase = self.dll.racePoll()
            if phase >= READY:
                return phase, count
            count += phase == PROJECTING
            if phase != PROJECTING:
                self.dll.step()
        self.fail("Saved race never retired")

    def issue_body(self):
        self.assertEqual(self.dll.racePoll(), READING)
        self.dll.step()
        self.assertEqual(self.dll.racePoll(), READING)
        self.assertEqual(self.dll.racePoll(), READING)
        self.assertTrue(self.dll.pending())

    def test_checked_card_source_produces_pose_cache_and_releases_image(self):
        self.assertTrue(self.begin())
        self.assertFalse(self.dll.raceResult())
        self.assertEqual(self.dll.raceLease(), len(self.body))
        self.assertEqual(self.drain()[0], READY)
        self.assertEqual(self.dll.raceLease(), 0)
        self.assertTrue(self.dll.raceResult())
        self.assertEqual((self.dll.raceCount(0), self.dll.raceCount(1)), (8, 1))
        self.assertEqual([self.dll.raceSegment(0, n) for n in range(9)], [0,8,0,28,3,6,3,255,0])
        self.assertEqual(self.dll.count(1), 0)

    def test_imported_uses_exact_distinct_locator_and_ungraded_pose_clock(self):
        self.load(*saved_trace(origin=600, imported=True), name=b"ms_im_1234567840000005")
        self.assertTrue(self.begin())
        self.assertEqual(self.drain()[0], FAILED)
        self.assertEqual(self.dll.raceError(), ARCHIVE_ERROR)
        self.assertFalse(self.dll.raceResult())
        self.assertTrue(self.begin(imported=True))
        self.assertEqual(self.drain()[0], READY)
        self.assertTrue(self.dll.raceResult())
        self.assertEqual([self.dll.raceSegment(0, n) for n in range(4)], [0, 8, 0, 28])
        self.assertEqual(self.dll.raceLease(), 0)

    def test_import_cannot_hide_recorded_provenance(self):
        for declared in (0, 0x21):
            with self.subTest(declared=declared):
                self.load(*saved_trace(origin=600, imported=True, flags=0x21, declared=declared),
                          name=b"ms_im_1234567840000005")
                self.assertTrue(self.begin(imported=True))
                self.assertEqual(self.drain()[0], READY if declared else FAILED)
                self.assertEqual(self.dll.raceError(), NONE if declared else BAD_SOURCE)
                self.assertEqual(bool(self.dll.raceResult()), bool(declared))
                self.assertEqual(self.dll.raceLease(), 0)

    def test_cancel_pending_body_does_not_release_until_exact_receipt(self):
        self.assertTrue(self.begin())
        self.issue_body()
        self.dll.raceCancel()
        self.assertEqual(self.dll.racePoll(), CANCELING)
        self.assertEqual(self.dll.raceLease(), len(self.body))
        self.assertFalse(self.begin(second=1))
        self.assertFalse(self.dll.raceResult())
        self.dll.step()
        self.assertEqual(self.dll.racePoll(), CANCELLED)
        self.assertEqual(self.dll.raceLease(), 0)
        self.assertTrue(self.begin())
        self.assertEqual(self.drain()[0], READY)

    def test_cancel_during_cpu_projection_is_immediate_and_never_publishes(self):
        self.load(*saved_trace(450))
        self.assertTrue(self.begin())
        while self.dll.racePoll() == READING:
            self.dll.step()
        self.assertFalse(self.dll.archiveBusy())
        self.assertGreater(self.dll.raceLease(), 0)
        self.dll.raceCancel()
        self.assertEqual(self.dll.racePoll(), CANCELLED)
        self.assertEqual(self.dll.raceLease(), 0)
        self.assertFalse(self.dll.raceResult())

    def test_projection_budget_spreads_large_chunks_across_polls(self):
        self.load(*saved_trace(1400))
        self.assertTrue(self.begin())
        phase, projection_polls = self.drain()
        self.assertEqual(phase, READY)
        self.assertGreaterEqual(projection_polls, 3)
        self.assertTrue(self.dll.raceResult())
        self.assertEqual(self.dll.raceCount(0), 1400)

    def test_card_failure_and_changed_manifest_retire_and_allow_retry(self):
        self.assertTrue(self.begin())
        self.issue_body()
        self.dll.setFault(1)
        self.dll.step()
        self.assertEqual(self.dll.racePoll(), FAILED)
        self.assertEqual(self.dll.raceError(), ARCHIVE_ERROR)
        self.assertEqual(self.dll.raceLease(), 0)
        self.assertFalse(self.dll.raceResult())
        self.dll.setFault(0)
        self.assertTrue(self.begin())
        self.issue_body()
        self.dll.step()
        self.assertEqual(self.dll.racePoll(), READING)
        self.dll.mutateReplay(120)
        self.assertEqual(self.drain()[0], FAILED)
        self.assertEqual(self.dll.raceError(), ARCHIVE_ERROR)
        self.assertEqual(self.dll.raceLease(), 0)

    def test_chunk_corruption_passes_archive_envelope_but_fails_checked_decode(self):
        self.dll.mutateReplay(256 + 64 + 32 + 21)
        self.assertTrue(self.begin())
        self.assertEqual(self.drain()[0], FAILED)
        self.assertEqual(self.dll.raceError(), BAD_SOURCE)
        self.assertEqual(self.dll.raceLease(), 0)
        self.assertFalse(self.dll.raceResult())

    def test_insufficient_pose_capacity_never_exposes_partial_track(self):
        self.assertTrue(self.begin(capacity=3))
        self.assertEqual(self.drain()[0], FAILED)
        self.assertEqual(self.dll.raceError(), PROJECTION_ERROR)
        self.assertEqual(self.dll.raceDetail(), 5)
        self.assertFalse(self.dll.raceResult())
        self.assertEqual(self.dll.raceLease(), 0)

    def test_region_overlap_and_live_writer_do_not_start_archive_reads(self):
        self.assertFalse(self.begin(game=PAL))
        self.assertEqual(self.dll.raceError(), INVALID_REQUEST)
        self.assertFalse(self.begin(alias=1))
        self.assertEqual(self.dll.raceError(), INVALID_REQUEST)
        self.dll.startWriter()
        self.assertFalse(self.begin())
        self.assertEqual(self.dll.raceError(), IMAGE_BUSY)
        self.assertFalse(self.dll.archiveBusy())
        self.assertFalse(self.dll.pending())


if __name__ == "__main__":
    unittest.main()
