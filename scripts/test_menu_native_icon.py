"""Exercise the production own-disc decoder; native fixtures remain local."""
import argparse
import ctypes as C
import _ctypes
import hashlib
import json
import mmap
import os
from pathlib import Path
import re
import struct
import subprocess
import tempfile
import unittest

from inspect_rarc_asset import disc_files, decode_yaz0, encode_yaz0, rarc_files
from test_nested_menu_focus import function

ROOT = Path(__file__).resolve().parents[1]
OPTIONS = None


def picture(data):
    from PIL import Image
    width, height = struct.unpack_from(">HH", data, 2)
    image = Image.new("RGBA", (width, height))
    for y in range(height):
        for x in range(width):
            offset = 32 + (((y // 4) * ((width + 3) // 4) + x // 4) * 16 +
                           (y & 3) * 4 + (x & 3)) * 2
            p = struct.unpack_from(">H", data, offset)[0]
            color = (((p >> 10) & 31) * 255 // 31, ((p >> 5) & 31) * 255 // 31,
                     (p & 31) * 255 // 31, 255) if p & 0x8000 else (
                     ((p >> 8) & 15) * 17, ((p >> 4) & 15) * 17,
                     (p & 15) * 17, ((p >> 12) & 7) * 255 // 7)
            image.putpixel((x, y), color)
    return image


class NativeIconTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory(prefix="native-menu-icon-", dir=ROOT / "build")
        cls.addClassCleanup(cls.temp.cleanup)
        cpp = Path(cls.temp.name) / "fixture.cpp"
        archive_source = (ROOT / "src/menu_theme_assets.cpp").read_text()
        archive_state = archive_source[archive_source.index("struct Archive {"):
            archive_source.index("// Include every file extent")]
        archive_methods = "\n".join(function(archive_source, name) for name in (
            "bool range(", "bool openArchive(", "bool guideArchive(",
            "DrawScope::DrawScope(", "DrawScope::~DrawScope("))
        archive_methods = archive_methods.replace("Archive &out) {", "Archive &out) { ++scans;")
        archive_methods = archive_methods.replace("DrawScope::", "MenuThemeAssets::DrawScope::")
        title_source = (ROOT / "src/menu_subtitle_title.cpp").read_text()
        title_methods = "\n".join(function(title_source, name) for name in (
            "void restoreLayout(", "void copy("))
        cpp.write_text(r'''
#include "susamune/menu_native_icon.h"
using namespace MenuNativeIcon;
struct Guarded { Byte before[32]; Workspace value; Byte after[32]; } workspace;
Word sourceSize, calls, requested, failedAt;
bool badRead;
bool readInput(void *context, Word at, Byte *out, Word size) {
 ++calls; requested += size;
 if ((at & 31) || size > sizeof(workspace.value.metadata) || !range(at,size,sourceSize)) {
  badRead=true; return false;
 }
 if(at>=failedAt)return false;
 const Byte*p=static_cast<const Byte*>(context)+at;
 for(Word i=0;i<size;++i)out[i]=p[i];
 return true;
}
#define API extern "C" __declspec(dllexport)
API bool run(Byte*input,Word size,Byte*out,Word cap,Word fail) {
 sourceSize=size; calls=requested=0;badRead=false;failedAt=fail;
 for(Word i=0;i<32;++i)workspace.before[i]=workspace.after[i]=0xa7;
 return extract(readInput,input,size,workspace.value,out,cap);
}
API bool guards() {
 for(Word i=0;i<32;++i)if(workspace.before[i]!=0xa7||workspace.after[i]!=0xa7)return false;
 return !badRead;
}
API Word readCalls(){return calls;}
API Word bytesRequested(){return requested;}
API bool controller(const Byte*p,Word n,Byte*out,Word cap){return shrinkController(p,n,out,cap);}
API bool pianta(const Byte*p,Word n,Byte*out,Word cap){return shrinkPianta(p,n,out,cap);}
API bool glasses(const Byte*p,Word n,Byte*out,Word cap){return shrinkGlasses(p,n,out,cap);}
API bool mario(const Byte*p,Word n,Byte*out,Word cap){return shrinkMario(p,n,out,cap);}
API bool title(const Byte*p,Word n,Byte*out,Word cap){return shrinkTitle(p,n,out,cap);}
API bool tables(const Byte*p,Word n,Word outputSize){
 if(n>sizeof(workspace.value.metadata))return false;
 for(Word i=0;i<n;++i)workspace.value.metadata[i]=p[i];
 Decoder d={workspace.value,readInput,0,0,0,0,0,outputSize,0,n,0,workspace.value.input,false};
 return d.tables();
}
#include "susamune/menu_theme_assets.hxx"
constexpr u32 kGuideOffset=0x5ae00;
u32 scans;
bool gSetupThread;
bool OSIsThreadTerminated(bool *ready){return *ready;}
''' + archive_state + archive_methods + r'''
static bool lookup(u32 *header) {
 Archive temporary;
 Archive &archive=sCacheDrawArchive?sDrawArchive:temporary;
 return guideArchive(reinterpret_cast<const u8*>(header),archive);
}
static void guide(u32 *h) {
 h[0]=0x52415243;h[1]=144;h[2]=32;h[3]=80;h[4]=32;
 h[8]=1;h[9]=32;h[10]=1;h[11]=48;h[12]=1;h[13]=68;
 h[23]=16;
}
API u32 scanGuide(unsigned shown,unsigned ready,unsigned repeats) {
 scans=0;gSetupThread=ready;
 u32 first[36]={},second[36]={};guide(first);guide(second);
 {
  MenuThemeAssets::DrawScope scope(shown);
  for(unsigned i=0;i<repeats;++i)if(!lookup(first))return ~0u;
  if(!lookup(second))return ~0u;
 }
 if(!lookup(second))return ~0u;
 return scans;
}
API bool rejectGuideAndRecheck() {
 scans=0;gSetupThread=true;
 u32 h[36]={};guide(h);h[23]=33;
 {
  MenuThemeAssets::DrawScope scope(true);
  if(lookup(h)||lookup(h)||scans!=1)return false;
 }
 h[23]=16;
 {
  MenuThemeAssets::DrawScope scope(true);
  return lookup(h)&&lookup(h)&&scans==2;
 }
}
#include "susamune/menu_subtitle_title.hxx"
static const unsigned char *decodedTitle;
class JKRDecomp {
public:
 static void decodeSZS(unsigned char *, unsigned char *out, unsigned size, unsigned skip) {
  if (skip || size != MenuSubtitleTitle::Bytes) return;
  for (unsigned i=0;i<size;++i) out[i]=decodedTitle[i];
 }
};
namespace MenuSubtitleTitle {
''' + title_methods + r'''
}
API void subtitleTitle(const unsigned char *decoded, unsigned char *out, unsigned char *scratch) {
 decodedTitle=decoded;
 MenuSubtitleTitle::copy(out,scratch);
}
''')
        dll = cpp.with_suffix(".dll")
        command = [str(ROOT / "toolchain/clang++.exe"), "--target=x86_64-pc-windows-msvc",
                   "-shared", "-nostdlib", "-fuse-ld=lld", "-Wl,/noentry", "-fno-builtin", "-fno-exceptions",
                   "-O2", "-I", str(ROOT / "include"), str(cpp), "-o", str(dll)]
        result = subprocess.run(command, capture_output=True, text=True,
                                env={**os.environ, "TEMP": cls.temp.name, "TMP": cls.temp.name})
        if result.returncode:
            raise AssertionError(result.stderr)
        cls.lib = C.CDLL(str(dll))
        cls.addClassCleanup(lambda: _ctypes.FreeLibrary(cls.lib._handle))
        cls.lib.run.argtypes = [C.c_char_p, C.c_uint, C.c_void_p, C.c_uint, C.c_uint]
        cls.lib.run.restype = cls.lib.guards.restype = C.c_bool
        cls.lib.controller.argtypes = [C.c_char_p, C.c_uint, C.c_void_p, C.c_uint]
        cls.lib.controller.restype = C.c_bool
        cls.lib.pianta.argtypes = cls.lib.controller.argtypes
        cls.lib.pianta.restype = C.c_bool
        cls.lib.glasses.argtypes = cls.lib.controller.argtypes
        cls.lib.glasses.restype = C.c_bool
        cls.lib.mario.argtypes = cls.lib.controller.argtypes
        cls.lib.mario.restype = C.c_bool
        cls.lib.title.argtypes = cls.lib.controller.argtypes
        cls.lib.title.restype = C.c_bool
        cls.lib.tables.argtypes = [C.c_char_p, C.c_uint, C.c_uint]
        cls.lib.tables.restype = C.c_bool
        cls.lib.scanGuide.argtypes = [C.c_uint] * 3
        cls.lib.scanGuide.restype = C.c_uint
        cls.lib.rejectGuideAndRecheck.restype = C.c_bool
        cls.lib.subtitleTitle.argtypes = [C.c_char_p, C.c_void_p, C.c_void_p]
        cls.lib.subtitleTitle.restype = None

    def extract(self, source, capacity=2080, fail=0xffffffff):
        out = C.create_string_buffer(b"\x69" * (2080 + 64))
        ok = self.lib.run(source, len(source), C.byref(out, 32), capacity, fail)
        self.assertTrue(self.lib.guards())
        self.assertEqual(out.raw[:32], b"\x69" * 32)
        self.assertEqual(out.raw[2112:2144], b"\x69" * 32)
        if not ok:
            self.assertEqual(out.raw[32:2112], b"\x69" * 2080)
        return ok, out.raw[32:2112]

    def test_guidebook_scans_once_per_image_in_a_draw(self):
        self.assertEqual(self.lib.scanGuide(1, 1, 12), 3)
        self.assertEqual(self.lib.scanGuide(0, 1, 12), 14)
        self.assertEqual(self.lib.scanGuide(1, 0, 12), 14)

    def test_invalid_guidebook_is_rechecked_on_the_next_draw(self):
        self.assertTrue(self.lib.rejectGuideAndRecheck())

    def test_packed_artwork_matches_the_original_texture_bytes(self):
        assets = (
            ("menu_icon_frames", "packed", r"0x([0-9a-f]{2})", 16, 1536,
             "3e10dacede11a50f27ce3e68f9cccdf643422d9f7c889c6c687ab340af78671c"),
            ("menu_subtitle_title", "runs", r"[0-9]+", 10, 4640,
             "1037e43b465fd7e81824b20c61c72378b3c113c948e24d8c35ed4328d8de945a"),
        )
        for filename, array, pattern, radix, size, digest in assets:
            with self.subTest(filename=filename):
                source = (ROOT / "src" / (filename + ".cpp")).read_text()
                values = source.split(f"{array}[] = {{", 1)[1].split("};", 1)[0]
                packed = bytes(int(n, radix) for n in re.findall(pattern, values))
                raw = decode_yaz0(packed)
                self.assertEqual(len(raw), size)
                self.assertEqual(encode_yaz0(raw), packed)
                if filename == "menu_subtitle_title":
                    guard = b"\x69" * 32
                    output = C.create_string_buffer(guard + b"\0" * size + guard)
                    scratch = C.create_string_buffer(guard + b"\0" * size + guard)
                    self.lib.subtitleTitle(raw, C.byref(output, 32), C.byref(scratch, 32))
                    for guarded in (output, scratch):
                        self.assertEqual(guarded.raw[:32], guard)
                        self.assertEqual(guarded.raw[32 + size:64 + size], guard)
                    self.assertEqual(scratch.raw[32:32 + size], raw)
                    raw = output.raw[32:32 + size]
                self.assertEqual(hashlib.sha256(raw).hexdigest(), digest)

    def test_bad_yaz0_and_metadata_fail_without_publication(self):
        header = b"Yaz0" + struct.pack(">I", 0x10000) + bytes(8)
        cases = (b"", header, b"Bad0" + header[4:], header + b"\0\0\0",
                 header + b"\xff" + b"not RARC", header[:4] + b"\xff" * 4 + header[8:])
        for source in cases:
            with self.subTest(source=source[:20]):
                self.assertFalse(self.extract(source)[0])
        metadata = bytearray(64)
        metadata[:4] = b"RARC"
        struct.pack_into(">III", metadata, 4, 0x10000, 0x20, 0x20)
        struct.pack_into(">I", metadata, 0x20, 0xffffffff)
        self.assertFalse(self.lib.tables(bytes(metadata), len(metadata), 0x10000))

    def test_controller_rejects_bounds_and_preserves_transparency(self):
        source = bytearray(24992)
        source[0] = 5
        struct.pack_into(">HH", source, 2, 120, 104)
        struct.pack_into(">I", source, 28, 32)
        out = C.create_string_buffer(2912)
        self.assertTrue(self.lib.controller(bytes(source), len(source), out, 2912))
        self.assertEqual(struct.unpack_from(">HH", out.raw, 2), (40, 36))
        self.assertEqual(out.raw[32:], bytes(2880))
        self.assertFalse(self.lib.controller(bytes(source), len(source) - 1, out, 2912))
        self.assertFalse(self.lib.controller(bytes(source), len(source), out, 2911))
        struct.pack_into(">I", source, 28, 0)
        self.assertFalse(self.lib.controller(bytes(source), len(source), out, 2912))

    def test_glasses_transparency_padding_and_extent(self):
        source = bytearray(3776)
        source[0] = 2
        struct.pack_into(">HH", source, 2, 100, 36)
        struct.pack_into(">I", source, 28, 32)
        out = C.create_string_buffer(b"\x69" * (1152 + 64))
        self.assertTrue(self.lib.glasses(bytes(source), len(source), C.byref(out, 32), 1152))
        self.assertEqual(out.raw[:32], b"\x69" * 32)
        self.assertEqual(out.raw[1184:1216], b"\x69" * 32)
        self.assertEqual(struct.unpack_from(">HH", out.raw, 34), (50, 18))
        self.assertEqual(out.raw[64:1184], bytes(1120))
        self.assertFalse(self.lib.glasses(bytes(source), len(source) - 1, C.byref(out, 32), 1152))
        self.assertFalse(self.lib.glasses(bytes(source), len(source), C.byref(out, 32), 1151))

    def test_pianta_odd_native_extents_and_cache_guards(self):
        for width, height in ((83, 106), (82, 104)):
            source = bytearray(32 + ((width + 3) & ~3) * ((height + 3) & ~3) * 2)
            source[0] = 5
            struct.pack_into(">HH", source, 2, width, height)
            struct.pack_into(">I", source, 28, 32)
            source[32:] = b"\xff\xff" * ((len(source) - 32) // 2)
            out = C.create_string_buffer(b"\x69" * (1568 + 64))
            self.assertTrue(self.lib.pianta(bytes(source), len(source), C.byref(out, 32), 1568))
            self.assertEqual(out.raw[:32], b"\x69" * 32)
            self.assertEqual(out.raw[1600:1632], b"\x69" * 32)
            self.assertEqual(struct.unpack_from(">HH", out.raw, 34), (24, 32))
            self.assertEqual(out.raw[64:1600], b"\xff\xff" * 768)
            self.assertFalse(self.lib.pianta(bytes(source), len(source) - 1, C.byref(out, 32), 1568))
            self.assertFalse(self.lib.pianta(bytes(source), len(source), C.byref(out, 32), 1567))

    def test_mario_native_extent_and_output_guards(self):
        source = bytearray(3200)
        source[0] = 5
        struct.pack_into(">HH", source, 2, 34, 44)
        struct.pack_into(">I", source, 28, 32)
        out = C.create_string_buffer(b"\x69" * (992 + 64))
        self.assertTrue(self.lib.mario(bytes(source), len(source), C.byref(out, 32), 992))
        self.assertEqual(out.raw[:32], b"\x69" * 32)
        self.assertEqual(out.raw[1024:1056], b"\x69" * 32)
        self.assertEqual(struct.unpack_from(">HH", out.raw, 34), (17, 22))
        self.assertFalse(self.lib.mario(bytes(source), len(source) - 1, C.byref(out, 32), 992))
        self.assertFalse(self.lib.mario(bytes(source), len(source), C.byref(out, 32), 991))

    def test_title_half_scale_tiled_nibbles_and_capacity(self):
        def pixel(width, x, y):
            return (y // 8 * ((width + 7) // 8) + x // 8) * 64 + (y & 7) * 8 + (x & 7)
        for width, height in ((190, 20), (220, 24)):
            source = bytearray(32 + ((width + 7) // 8) * ((height + 7) // 8) * 32)
            source[1] = 2
            struct.pack_into(">HH", source, 2, width, height)
            struct.pack_into(">I", source, 28, 32)
            for y in range(height):
                for x in range(width):
                    p = pixel(width, x, y)
                    source[32 + p // 2] |= ((x + y * 3) & 15) << (0 if p & 1 else 4)
            out = C.create_string_buffer(b"\x69" * (928 + 64))
            self.assertTrue(self.lib.title(bytes(source), len(source), C.byref(out, 32), 928))
            self.assertEqual(out.raw[:32], b"\x69" * 32)
            self.assertEqual(out.raw[960:992], b"\x69" * 32)
            result = out.raw[32:960]
            self.assertEqual(struct.unpack_from(">HH", result, 2), (width // 2, height // 2))
            for y in range(height // 2):
                for x in range(width // 2):
                    p = pixel(width // 2, x, y)
                    actual = (result[32 + p // 2] >> (0 if p & 1 else 4)) & 15
                    expected = (2 + sum(((x * 2 + dx + (y * 2 + dy) * 3) & 15)
                                        for dy in range(2) for dx in range(2))) // 4
                    self.assertEqual(actual, expected)
            for n, cap in ((len(source) - 1, 928), (len(source), 927)):
                self.assertFalse(self.lib.title(bytes(source), n, C.byref(out, 32), cap))
                self.assertEqual(out.raw[32:960], result)
            struct.pack_into(">H", source, 2, width - 1)
            self.assertFalse(self.lib.title(bytes(source), len(source), C.byref(out, 32), 928))
            self.assertEqual(out.raw[32:960], result)

    def test_three_retail_regions_produce_identical_boo(self):
        if not OPTIONS or not OPTIONS.iso_root:
            self.skipTest("supply --iso-root for private native fixtures")
        receipts, outputs = [], []
        for region, leaf in (
            ("jp", "SUper Mario Sunshine (Japan).iso"),
            ("us", "Super Mario Sunshine (USA).iso"),
            ("pal", "Super Mario Sunshine (Europe) (En,Fr,De,Es,It).iso"),
        ):
            with (OPTIONS.iso_root / leaf).open("rb") as f, mmap.mmap(
                    f.fileno(), 0, access=mmap.ACCESS_READ) as iso:
                files = disc_files(iso)
                at, size = files["data/scene/casino0.szs"]
                source = iso[at:at + size]
                ok, image = self.extract(source)
                self.assertTrue(ok, region)
                outputs.append(image)
                receipts.append(dict(region=region, disc_id=iso[:6].decode("ascii"),
                                     compressed_bytes=size, bytes_requested=self.lib.bytesRequested(),
                                     read_calls=self.lib.readCalls(),
                                     boo_sha256=hashlib.sha256(image).hexdigest()))
                self.assertFalse(self.extract(source, capacity=2079)[0])
                self.assertFalse(self.extract(source[:1024])[0])
                self.assertFalse(self.extract(source, fail=1024)[0])
                if region == "pal":
                    decoded_archive = bytearray(decode_yaz0(source))
                    model = next(v for k, v in rarc_files(decoded_archive).items()
                                 if k.endswith("/srotdram.bmd"))
                    model_at = decoded_archive.index(model)
                    decoded_archive[model_at + 32] ^= 1
                    prefix = decoded_archive[:model_at + len(model)]
                    corrupt = (source[:16] + b"".join(
                        b"\xff" + prefix[p:p + 8] for p in range(0, len(prefix), 8)))
                    self.assertFalse(self.extract(corrupt)[0])
                    at, size = files["data/option.szs"]
                    option = rarc_files(decode_yaz0(iso[at:at + size]))
                    controller = next(v for k, v in option.items() if k.endswith("/option_control.bti"))
                    out = C.create_string_buffer(2912)
                    self.assertTrue(self.lib.controller(controller, len(controller), out, 2912))
                    if OPTIONS.receipt:
                        picture(out.raw).save(OPTIONS.receipt.parent / "controller-40x36.png")
        self.assertEqual(outputs[0], outputs[1])
        self.assertEqual(outputs[0], outputs[2])
        decoded = picture(outputs[0])
        self.assertEqual(decoded.getpixel((0, 0))[3], 0)
        self.assertGreater(sum(c[3] == 255 for c in decoded.get_flattened_data()), 200)
        if OPTIONS.receipt:
            OPTIONS.receipt.parent.mkdir(parents=True, exist_ok=True)
            decoded.save(OPTIONS.receipt.parent / "boo-32x32.png")
            decoded.resize((256, 256)).save(OPTIONS.receipt.parent / "boo-preview.png")
            OPTIONS.receipt.write_text(json.dumps(dict(
                core_sha256=hashlib.sha256((ROOT / "include/susamune/menu_native_icon.h").read_bytes()).hexdigest(),
                workspace_bytes=76704, cache_bytes=12192, regions=receipts), indent=2))


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--iso-root", type=Path)
    parser.add_argument("--receipt", type=Path)
    OPTIONS, rest = parser.parse_known_args()
    if OPTIONS.receipt:
        OPTIONS.receipt.parent.mkdir(parents=True, exist_ok=True)
    unittest.main(argv=[__file__, *rest])
