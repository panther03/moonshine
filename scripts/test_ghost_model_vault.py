"""Run ARM model vault publication and revalidation with bounded host buffers."""
import ctypes as C
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

from mod_transport import shared_define


ROOT = Path(__file__).resolve().parents[1]
ENVELOPE = shared_define("SUSAMUNE_MEM2_MODBIN_SIZE", "mem2_map.h")
VAULT = shared_define("SUSAMUNE_GHOST_ASSET_VAULT_OFFSET", "mem2_map.h")
SHADOW = (0x5347534D, 0x10000, 0xFD20, 0xF8C0, 0xFC04D868)
PIANTA = (0x5347504D, 0x12000, 0x119C0, 0x119A0, 0x448001A9)


class ModelVaultTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        compiler = ROOT / "toolchain/clang.exe"
        if sys.platform != "win32" or not compiler.is_file():
            raise unittest.SkipTest("Bundled Windows compiler required")
        cls.temp = tempfile.TemporaryDirectory(prefix="moonshine-model-vault-")
        cls.addClassCleanup(cls.temp.cleanup)
        folder = Path(cls.temp.name)
        source = folder / "vault.c"
        patch = (ROOT / "launcher/kernel/Patch.c").read_text()
        implementation = patch[patch.index("static bool SusamuneShadowAssetValid("):
                               patch.index("// Relocate hardcoded-heap-address Gecko codes")]
        source.write_text(r'''
#include "susamune/ghost_model_asset.h"
typedef unsigned char u8;
typedef unsigned int u32;
typedef _Bool bool;

static u8 *staging, *stagedShadow, *stagedPianta;
static u32 reads, writes, hazard;
#undef SUSAMUNE_GHOST_SHADOW_STAGING_PHYS_PTR
#undef SUSAMUNE_GHOST_PIANTA_STAGING_PHYS_PTR
#undef SUSAMUNE_GHOST_SHADOW_MASTER_PHYS_PTR
#undef SUSAMUNE_GHOST_PIANTA_MASTER_PHYS_PTR
#define SUSAMUNE_GHOST_SHADOW_STAGING_PHYS_PTR (stagedShadow)
#define SUSAMUNE_GHOST_PIANTA_STAGING_PHYS_PTR (stagedPianta)
#define SUSAMUNE_GHOST_SHADOW_MASTER_PHYS_PTR (staging + SUSAMUNE_GHOST_ASSET_VAULT_OFFSET)
#define SUSAMUNE_GHOST_PIANTA_MASTER_PHYS_PTR (SUSAMUNE_GHOST_SHADOW_MASTER_PHYS_PTR + SUSAMUNE_GHOST_PIANTA_MASTER_OFFSET)
#define dbgprintf(...) ((void)0)

struct SusamuneModHeader { u32 size, compact; };
static int SusamuneModV4CompactShadow(const struct SusamuneModHeader *h) { return h->compact != 0; }
static u32 SusamuneModFileSize(const struct SusamuneModHeader *h) { return h->size; }

static void *memset(void *p, int value, __SIZE_TYPE__ size) {
    u8 *dst = p;
    for (__SIZE_TYPE__ i = 0; i < size; ++i) dst[i] = (u8)value;
    return p;
}
static void *memcpy(void *p, const void *q, __SIZE_TYPE__ size) {
    u8 *dst = p;
    const u8 *src = q;
    for (__SIZE_TYPE__ i = 0; i < size; ++i) dst[i] = src[i];
    return p;
}

static bool within(const void *p, u32 size, const u8 *base, u32 cap) {
    const __UINTPTR_TYPE__ offset = (__UINTPTR_TYPE__)p - (__UINTPTR_TYPE__)base;
    return offset <= cap && size <= cap - offset;
}

static void check_sync(const void *p, u32 size) {
    if (((__UINTPTR_TYPE__)p | size) & 31u ||
        !(within(p, size, stagedShadow, SUSAMUNE_GHOST_SHADOW_ASSET_SIZE) ||
          within(p, size, stagedPianta, SUSAMUNE_GHOST_PIANTA_ASSET_SIZE) ||
          within(p, size, SUSAMUNE_GHOST_SHADOW_MASTER_PHYS_PTR, SUSAMUNE_GHOST_SHADOW_MASTER_SIZE) ||
          within(p, size, SUSAMUNE_GHOST_PIANTA_MASTER_PHYS_PTR, SUSAMUNE_GHOST_PIANTA_MASTER_SIZE))) ++hazard;
}
static void sync_before_read(const void *p, u32 size) { ++reads; check_sync(p, size); }
static void sync_after_write(const void *p, u32 size) { ++writes; check_sync(p, size); }

static u32 SusamuneCrc32(const void *p, u32 size) {
    const u8 *payload = p;
    if (size == SUSAMUNE_GHOST_SHADOW_ASSET_SIZE - SUSAMUNE_GHOST_MODEL_ASSET_HEADER_SIZE &&
        payload[0] == 0x37) return SUSAMUNE_GHOST_SHADOW_PAYLOAD_CRC32;
    if (size == SUSAMUNE_GHOST_PIANTA_BMD_SIZE &&
        payload[0] == 0x3a) return SUSAMUNE_GHOST_PIANTA_PAYLOAD_CRC32;
    return 0;
}
''' + implementation + r'''
__declspec(dllexport) u32 preserve(u8 *blob, u8 *shadow, u8 *pianta, u32 fileSize, u32 compact) {
    const struct SusamuneModHeader h = {fileSize, compact};
    staging = blob;
    stagedShadow = shadow;
    stagedPianta = pianta;
    reads = writes = hazard = 0;
    SusamunePreserveGhostModelAssets(&h);
    return (hazard << 16) | (reads << 8) | writes;
}
''', encoding="ascii")
        library = folder / "vault.dll"
        subprocess.run([str(compiler), "--target=x86_64-pc-windows-msvc", "-std=c11",
                        "-O2", "-fno-builtin", "-fuse-ld=lld", "-ffreestanding",
                        "-I", str(ROOT / "include"), "-shared", "-nostdlib", "-Wl,/noentry",
                        str(source), "-o", str(library)], check=True)
        cls.lib = C.CDLL(str(library))
        cls.addClassCleanup(lambda: C.windll.kernel32.FreeLibrary(C.c_void_p(cls.lib._handle)))
        cls.lib.preserve.argtypes = [C.c_void_p, C.c_void_p, C.c_void_p, C.c_uint, C.c_uint]
        cls.lib.preserve.restype = C.c_uint

    @staticmethod
    def aligned(data):
        # Copy into an aligned subrange, retaining the owning object in the caller.
        buffer = C.create_string_buffer(len(data) + 31)
        address = (C.addressof(buffer) + 31) & ~31
        C.memmove(address, data, len(data))
        return buffer, address

    @staticmethod
    def asset(spec, marker):
        magic, stage_bytes, exact, bmd, checksum = spec
        header = struct.pack("=IHH6I", magic, 1, 32, 1, exact, 32, bmd, checksum, 0)
        payload = bytes((marker + i) & 255 for i in range(exact - 32))
        return (header + payload).ljust(stage_bytes, b"\xef")

    def setUp(self):
        self.shadow_asset = self.asset(SHADOW, 0x37)
        self.pianta_asset = self.asset(PIANTA, 0x3A)
        self.envelope, self.address = self.aligned(b"\xa7" * (ENVELOPE + 32))
        self.shadow, self.shadow_address = self.aligned(self.shadow_asset)
        self.pianta, self.pianta_address = self.aligned(self.pianta_asset)

    def preserve(self, file_size=VAULT, compact=False):
        return self.lib.preserve(self.address, self.shadow_address, self.pianta_address,
                                 file_size, compact)

    def test_exact_payloads_preserve_staged_mod_and_survive_reset(self):
        self.assertEqual(VAULT + SHADOW[2] + PIANTA[2], ENVELOPE)
        self.assertEqual(self.preserve(), (2 << 8) | 8)
        expected = (b"\xa7" * VAULT + self.shadow_asset[:SHADOW[2]] +
                    self.pianta_asset[:PIANTA[2]] + b"\xa7" * 32)
        self.assertEqual(C.string_at(self.address, len(expected)), expected)
        for address, asset in ((self.shadow_address, self.shadow_asset),
                               (self.pianta_address, self.pianta_asset)):
            self.assertEqual(C.string_at(address, len(asset)), bytes(32) + asset[32:])
        self.assertEqual(self.preserve(), 4 << 8)
        self.assertEqual(C.string_at(self.address, len(expected)), expected)

    def test_compact_master_and_grown_mod_prefix_survive_arm_repatch(self):
        compact_base = 0xA3640
        packed = b"\x5d" * 0xC000
        C.memmove(self.address + compact_base, packed, len(packed))
        self.assertEqual(self.preserve(compact_base, True), (1 << 8) | 4)
        want = b"\xa7" * compact_base + packed + self.pianta_asset[:PIANTA[2]] + b"\xa7" * 32
        self.assertEqual(C.string_at(self.address, len(want)), want)
        self.assertEqual(C.string_at(self.shadow_address, len(self.shadow_asset)), self.shadow_asset)
        self.assertEqual(self.preserve(compact_base, True), 2 << 8)
        self.assertEqual(C.string_at(self.address, len(want)), want)

    def test_overlap_rejection_precedes_all_model_access(self):
        self.assertEqual(self.preserve(VAULT + 32), 0)
        self.assertEqual(C.string_at(self.address, ENVELOPE + 32), b"\xa7" * (ENVELOPE + 32))
        self.assertEqual(C.string_at(self.shadow_address, len(self.shadow_asset)), self.shadow_asset)
        self.assertEqual(C.string_at(self.pianta_address, len(self.pianta_asset)), self.pianta_asset)


if __name__ == "__main__":
    unittest.main()

