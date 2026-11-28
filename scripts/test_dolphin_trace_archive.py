"""Exercise the native Dolphin MSGT reader with deterministic CARD receipts."""
import ctypes as C
from pathlib import Path
import struct
import subprocess
import tempfile
import unittest
import zlib

ROOT = Path(__file__).resolve().parents[1]
SHIM = r"""
#include "susamune/dolphin_files.hxx"
#include "susamune/dolphin_trace_file.h"

namespace {
unsigned char file[0x4000];
char fileName[MS_DOLPHIN_TRACE_NAME_BYTES];
unsigned fileBytes, sequence, ticket, offset, bytes, issued;
void *destination;
bool complete, enabled = true;
int status;
}

namespace DolphinFiles {
bool available() { return enabled; }
u32 read(const char *name, void *out, u32 length, u32 at) {
    if (!enabled || ticket) return 0;
    destination = out;
    bytes = length;
    offset = at;
    ticket = ++sequence;
    ++issued;
    complete = false;
    status = __builtin_memcmp(name, fileName, sizeof(fileName)) ? -4 : 0;
    return ticket;
}
bool take(u32 expected, Result *result) {
    if (ticket != expected || !complete) return false;
    ticket = 0;
    *result = {status, bytes};
    return true;
}
}
"""
WRAPPERS = r"""
#define API extern "C" __declspec(dllexport)
API void seed(const void *src, unsigned n, const char *name) {
    __builtin_memcpy(file, src, n);
    __builtin_memcpy(fileName, name, sizeof(fileName));
    fileBytes = n;
    issued = 0;
    enabled = true;
}
API void mutate(unsigned at) { file[at] ^= 1; }
API void service(int mode) {
    if (!ticket || complete) return;
    if (offset > fileBytes || bytes > fileBytes - offset || mode < 0) status = -5;
    if (mode > 0) --bytes;
    if (!status) __builtin_memcpy(destination, file + offset, bytes);
    complete = true;
}
API int begin(const void *manifest, void *out, unsigned capacity) {
    return DolphinTraceArchive::begin(manifest, out, capacity);
}
API int busy() { return DolphinTraceArchive::busy(); }
API void cancel() { DolphinTraceArchive::cancel(); }
API int poll() { return DolphinTraceArchive::poll(); }
API unsigned reads() { return issued; }
API unsigned allocBytes(unsigned bytes) { return MsDolphinTraceCardBytes(bytes); }
API int formatName(char *out, unsigned profile, unsigned nonce, unsigned run) {
    return MsDolphinTraceName(out, profile, nonce, run);
}
API int parseName(const char *name, unsigned *profile, unsigned *nonce, unsigned *run) {
    return MsDolphinTraceParseName(name, profile, nonce, run);
}
"""
PENDING, READY, FAILED = 0, 1, 2
GAME, NONCE, RUN, CAPS = 0x474d534a, 0x12345678, 0x80000005, 0x20000
NAME = b"ms_p0_1234567880000005"


def hash32(data):
    value = 2166136261
    for byte in data:
        value = ((value ^ byte) * 16777619) & 0xffffffff
    return value


def sample():
    body = bytearray(64)
    struct.pack_into(">9I", body, 0, 0x4d535452, 3, 64, GAME, NONCE, RUN, 0x201, CAPS, 0x80000)
    struct.pack_into(">I", body, 60, hash32(body[:60]))
    record = struct.pack(">HHII", 2, 0, 1, 4)
    body += struct.pack(">8I", RUN, 1, len(record), hash32(record), 1, 1, 0, 0)
    body += record
    footer = struct.pack(">8I", 0x444f4e45, RUN, 1, len(body), CAPS, 0, 0, 0)
    body += footer
    manifest = bytearray(256)
    struct.pack_into(">IHH", manifest, 0, 0x4d53474d, 1, 256)
    fields = {8: 256, 16: NONCE, 20: RUN, 24: CAPS, 32: GAME, 48: 0xffffffff,
              52: 4, 56: 0, 60: 4, 64: 4, 68: 2, 84: NONCE, 88: RUN,
              224: len(body), 228: 1, 232: hash32(body[:60]), 236: hash32(footer), 240: 1}
    for offset, value in fields.items():
        struct.pack_into(">I", manifest, offset, value)
    manifest[39:41] = b"\x03\x02"
    manifest[43:47] = b"\x04\x02\x01\xff"
    manifest[93], manifest[95], manifest[120] = 1, 1, ord("A")
    struct.pack_into(">I", manifest, 12, zlib.crc32(manifest))
    return bytes(manifest), bytes(body)


class DolphinTraceArchiveTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        directory = tempfile.TemporaryDirectory(prefix="moonshine-card-trace-")
        cls.addClassCleanup(directory.cleanup)
        compiler = Path("C:/msys64/mingw64/bin/g++.exe")
        cls.path = Path(directory.name)
        source = (ROOT / "src/dolphin_trace_archive.cpp").read_text(encoding="utf-8-sig")
        source = source.replace("Read &job = *reinterpret_cast<Read *>(kReadOffset);", "Read job;")
        fixture = cls.path / "fixture.cpp"
        fixture.write_text(SHIM + source + WRAPPERS, encoding="utf-8")
        module = cls.path / "fixture.dll"
        compile_result = subprocess.run(
            [str(compiler), "-shared", "-static", "-std=c++17", "-Werror", "-O2",
             "-DIS_EMULATOR=1", "-DMOONSHINE_GHOST_TRACE=1", "-I", str(ROOT / "include"),
             str(fixture), "-o", str(module)], text=True, capture_output=True)
        if compile_result.returncode:
            raise RuntimeError(compile_result.stderr)
        cls.dll = C.CDLL(str(module))
        cls.addClassCleanup(lambda: C.windll.kernel32.FreeLibrary(C.c_void_p(cls.dll._handle)))
        cls.dll.seed.argtypes = [C.c_void_p, C.c_uint, C.c_char_p]
        cls.dll.begin.argtypes = [C.c_void_p, C.c_void_p, C.c_uint]
        cls.dll.allocBytes.restype = C.c_uint

    def setUp(self):
        self.manifest, self.body = sample()
        self.destination = C.create_string_buffer(len(self.body))
        self.saved = (self.manifest + self.body).ljust(8192, b"\x00")
        self.dll.seed(self.saved, len(self.saved), NAME)

    def start(self):
        self.assertTrue(self.dll.begin(self.manifest, self.destination, len(self.body)))

    def step(self, receipt=0):
        self.assertEqual(self.dll.poll(), PENDING)
        self.dll.service(receipt)
        return self.dll.poll()

    def test_reads_the_same_manifest_on_both_sides_of_the_body(self):
        self.start()
        self.assertFalse(self.dll.begin(self.manifest, self.destination, len(self.body)))
        self.assertEqual(self.step(), PENDING)
        self.assertEqual(self.step(), PENDING)
        self.assertEqual(self.step(), READY)
        self.assertEqual(self.destination.raw, self.body)
        self.assertEqual(self.dll.reads(), 3)
        self.assertFalse(self.dll.busy())

    def test_changed_manifest_is_rejected_before_body(self):
        self.dll.mutate(120)
        self.start()
        self.assertEqual(self.step(), FAILED)
        self.assertEqual(self.dll.reads(), 1)
        self.assertEqual(self.destination.raw, b"\x00" * len(self.body))

    def test_changed_manifest_is_rejected_after_body(self):
        self.start()
        self.assertEqual(self.step(), PENDING)
        self.assertEqual(self.step(), PENDING)
        self.dll.mutate(120)
        self.assertEqual(self.step(), FAILED)

    def test_wrong_body_footer_is_rejected(self):
        self.dll.mutate(len(self.manifest) + len(self.body) - 1)
        self.start()
        self.assertEqual(self.step(), PENDING)
        self.assertEqual(self.step(), FAILED)

    def test_short_or_failed_body_never_completes(self):
        for mode in (1, -1):
            self.start()
            self.assertEqual(self.step(), PENDING)
            self.assertEqual(self.step(mode), FAILED)
            self.assertFalse(self.dll.busy())

    def test_cancel_drains_in_flight_body_before_releasing_destination(self):
        self.start()
        self.assertEqual(self.step(), PENDING)
        self.assertEqual(self.dll.poll(), PENDING)
        self.dll.cancel()
        self.assertEqual(self.dll.poll(), PENDING)
        self.assertTrue(self.dll.busy())
        self.dll.service(0)
        self.assertEqual(self.dll.poll(), FAILED)
        self.assertFalse(self.dll.busy())
        self.start()
        self.dll.cancel()
        self.assertEqual(self.dll.poll(), FAILED)

    def test_refuses_invalid_manifest_and_out_of_bounds_destination(self):
        corrupt = self.manifest[:-1] + b"\x01"
        self.assertFalse(self.dll.begin(corrupt, self.destination, len(self.body)))
        self.assertFalse(self.dll.begin(self.manifest, self.destination, len(self.body) - 1))
        self.assertFalse(self.dll.busy())
        self.assertEqual(self.dll.reads(), 0)

    def test_deterministic_leaf_and_exact_card_geometry(self):
        leaf = C.create_string_buffer(23)
        self.assertTrue(self.dll.formatName(leaf, 0, NONCE, RUN))
        self.assertEqual(leaf.value, NAME)
        args = tuple(C.c_uint() for _ in range(3))
        ptrs = tuple(C.byref(x) for x in args)
        self.assertTrue(self.dll.parseName(leaf, *ptrs))
        self.assertEqual(tuple(x.value for x in args), (0, NONCE, RUN))
        for bad in (b"", b"ms_p0_", b"ms_p4_1234567880000005", b"ms_p0_1234567880000005x",
                    b"ms_p0_0000000080000005", b"ms_p0_12345678800000AF"):
            self.assertFalse(self.dll.parseName(bad, *ptrs))
        self.assertEqual(self.dll.allocBytes(7936), 8192)
        self.assertEqual(self.dll.allocBytes(7937), 16384)
        self.assertEqual(self.dll.allocBytes(2043 * 8192 - 256), 2043 * 8192)
        self.assertEqual(self.dll.allocBytes(2043 * 8192 - 255), 0)


if __name__ == "__main__":
    unittest.main()
