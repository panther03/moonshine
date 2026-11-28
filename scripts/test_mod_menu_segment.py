"""Native fixed-span installation and actual PPC cross-span branch proofs."""
from copy import deepcopy
import ctypes as C
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import unittest
from unittest.mock import patch
import zlib
from lz4.block import compress
import mod_transport as mt
import timewarp_cold_cluster as cold
import link_pinned_mod as pinned
from test_pinned_cold_target_identity import fixture
from timewarp_emulator_export import build_bootstrap

ROOT = Path(__file__).resolve().parents[1]
CAP = 0x4100
TRACE_CAP = mt.shared_define("SUSAMUNE_TRACE_MENU_CODE_SIZE", "mem2_map.h")


def seal(p):
    struct.pack_into(">I", p, 36, zlib.crc32(p[64:]))
    struct.pack_into(">I", p, 40, 0)
    struct.pack_into(">I", p, 40, zlib.crc32(p[:64]))
    return p


def image(flags=0, upper=False):
    menu = bytes(range(256)) * (192 if upper=="trace" else 80 if upper else 4)
    spans = [dict(offset=o, memory_size=64, raw=bytes([i + 1]) * 32)
             for i, (o, _) in enumerate(mt.CAPS)]
    address = mt.shared_define(("SUSAMUNE_TRACE_MENU_CODE_" if upper=="trace" else "SUSAMUNE_UPPER_MENU_CODE_" if upper else "SUSAMUNE_MENU_CODE_") +
        ("DOLPHIN" if flags else "CONSOLE") + "_PPC_BASE", "mem2_map.h")
    p = mt.build_mod_v4(mt.GAMES["jp"], spans, [], flags=flags,
        cold=bytes(range(32)), cold_vma=mt.stage(flags) + 0xC0,
        menu_code=menu, menu_vma=address)
    return p, menu, address


class MenuSegmentTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory(prefix="menu-segment-", dir=ROOT / "build")
        folder = Path(cls.temp.name)
        source = folder / "check.c"
        source.write_text('''#include "susamune/mod_bin.h"
__declspec(dllexport) int install(const void*p,unsigned n,unsigned f,void*d,void*m,unsigned cap,unsigned vma) {
return SusamuneModV4InstallMapped(p,n,SUSAMUNE_MOD_GAME_ID_JP,f,SusamuneModV4Stage(f),d,SUSAMUNE_MOD_REGION_SIZE,SUSAMUNE_MOD_BASE_JP,m,cap,vma); }
__declspec(dllexport) int install_both(const void*p,unsigned n,unsigned f,void*d,void*m,unsigned cap,unsigned vma,
    void*low,unsigned lowcap,unsigned lowvma) {
return SusamuneModV4InstallMappedSpans(p,n,SUSAMUNE_MOD_GAME_ID_JP,f,SusamuneModV4Stage(f),
    d,SUSAMUNE_MOD_REGION_SIZE,SUSAMUNE_MOD_BASE_JP,m,cap,vma,low,lowcap,lowvma); }
__declspec(dllexport) int quick_span(const unsigned char *p, unsigned n, unsigned char *out, unsigned size) {
    return SusamuneModV4QuickWords(p,n,0,size) && SusamuneModV4QuickWords(p,n,out,size);
}
''')
        dll = folder / "check.dll"
        subprocess.run([str(ROOT / "toolchain/clang.exe"), "--target=x86_64-pc-windows-msvc",
            "-std=c11", "-O2", "-fno-builtin", "-ffreestanding", "-Wall", "-Wextra",
            "-Werror", "-I", str(ROOT / "include"), "-shared", "-nostdlib", "-fuse-ld=lld",
            "-Wl,/noentry", str(source), "-o", str(dll)], check=True,
            env=dict(os.environ, TEMP=str(folder), TMP=str(folder)))
        cls.lib = C.CDLL(str(dll))
        cls.lib.install.argtypes = [C.c_void_p, C.c_uint, C.c_uint, C.c_void_p,
                                   C.c_void_p, C.c_uint, C.c_uint]
        cls.lib.install_both.argtypes = [*cls.lib.install.argtypes, C.c_void_p, C.c_uint, C.c_uint]
        cls.lib.quick_span.argtypes = [C.c_void_p, C.c_uint, C.c_void_p, C.c_uint]

    @classmethod
    def tearDownClass(cls):
        C.windll.kernel32.FreeLibrary(C.c_void_p(cls.lib._handle))
        cls.temp.cleanup()

    def run_install(self, p, flags, valid, *, pointer=None, cap=None, vma=None, upper=False):
        _, expected_menu, address = image(flags, upper)
        capacity = TRACE_CAP if upper=="trace" else 0x8000 if upper else CAP
        if cap is None: cap = capacity
        src = C.create_string_buffer(bytes(p))
        hot = C.create_string_buffer(bytes([0xA7]) * (0xC0000 + 128))
        menu = C.create_string_buffer(bytes([0xA7]) * (capacity + 128))
        hp = C.addressof(hot) + 64
        mp = (C.addressof(menu) + 63) & ~31
        mo = mp - C.addressof(menu)
        before = hot.raw, menu.raw
        if pointer == "unaligned":
            mp += 1
        elif pointer == "source":
            mp = (C.addressof(src) + 31) & ~31
        elif pointer == "hot":
            mp = (hp + 31) & ~31
        elif pointer == "null":
            mp = 0
        expected = bytearray(hot.raw)
        expected[64:128] = bytes([1]) * 32 + bytes(32)
        expected[64 + 0x80000:128 + 0x80000] = bytes([2]) * 32 + bytes(32)
        expected_extra = bytearray(menu.raw)
        expected_extra[mo:mo + len(expected_menu)] = expected_menu
        for _ in range(2):
            status = self.lib.install(src, len(p), flags, hp, mp, cap,
                                      address if vma is None else vma)
            if valid:
                self.assertEqual(status, 0)
                self.assertEqual(hot.raw, expected)
                self.assertEqual(menu.raw, expected_extra)
            else:
                self.assertNotEqual(status, 0)
                self.assertEqual((hot.raw, menu.raw), before)
            self.assertEqual(src.raw[:-1], bytes(p))

    def test_exact_install_reset_and_adjacent_canaries_both_environments(self):
        for flags in (0, 1):
            self.run_install(image(flags)[0], flags, True)

    def test_upper_install_reset_and_rejected_wrong_profiles(self):
        for flags in (0,1):
            p,_,address=image(flags,True)
            self.run_install(p,flags,True,upper=True)
            for kw in ({"cap":CAP},{"cap":0x8000+32},{"vma":address+32},{"pointer":"hot"}):
                self.run_install(p,flags,False,upper=True,**kw)
        build_bootstrap(0x804E5020,0x81000000,mt.stage(1)+0xC0,32,0x80005700,(),(0x71C20000,0x8000))

    def test_trace_scratch_profile_and_neighbor_guards(self):
        for flags in (0,1):
            p,_,address=image(flags,"trace")
            self.run_install(p,flags,True,upper="trace")
            for kw in ({"cap":0x8000},{"cap":0x10020},{"vma":address+32},{"pointer":"source"}):
                self.run_install(p,flags,False,upper="trace",**kw)
        build_bootstrap(0x804E5020,0x81000000,mt.stage(1)+0xC0,32,0x80005700,(),(0x71CB8000,0x10000))

    def test_rejects_invalid_mapping_before_any_write(self):
        p, _, address = image()
        for kw in ({"pointer": "null"}, {"pointer": "unaligned"}, {"pointer": "source"},
                   {"pointer": "hot"}, {"cap": CAP - 32}, {"cap": CAP + 32},
                   {"vma": address + 32}):
            with self.subTest(kw=kw):
                self.run_install(p, 0, False, **kw)

    def test_rejects_malformed_descriptor_and_checksum_before_any_write(self):
        p, _, address = image()
        for offset, value in ((32, 6), (160, address + 32), (164, 0),
                              (168, CAP + 32), (172, 0), (180, 0), (188, 1), (44, 1)):
            bad = bytearray(p)
            struct.pack_into(">I", bad, offset, value)
            with self.subTest(offset=offset):
                self.run_install(seal(bad), 0, False)
        bad = bytearray(p)
        bad[-1] ^= 1
        self.run_install(bad, 0, False)

    def test_dictionary_span_exact_length_padding_and_separate_validation(self):
        raw = b"\0" * 4 + bytes.fromhex("48000301") + b"Q" * 504
        filtered = mt.branch_filter(raw)
        lz = compress(filtered, store_size=False)
        dictionary = bytes(range(32))
        bits = "".join(f"0{x:05b}" if x < 32 else f"1{x:08b}" for x in lz)
        stream = bytes(int(bits[i:i+8].ljust(8, "0"), 2) for i in range(0,len(bits),8))
        encoded = struct.pack(">I",len(lz)) + dictionary + stream

        def wrap(body, *, plain=False):
            return struct.pack(">IIII",0x4D534435,mt.BLOCK,len(raw),
                               len(body) | (0x80000000 if plain else 0)) + body

        before = b"\xA7" * (len(raw) + 64)
        expected = before[:32] + raw + before[-32:] + b"\0"
        for packed in (wrap(encoded), wrap(filtered,plain=True)):
            destination = C.create_string_buffer(before)
            self.assertEqual(self.lib.quick_span(packed,len(packed),
                C.addressof(destination)+32,len(raw)),1)
            self.assertEqual(destination.raw,expected)

        malformed = [encoded + b"\0", encoded[:-1],
                     struct.pack(">I",len(lz)+1) + encoded[4:],
                     struct.pack(">I",len(lz)-1) + encoded[4:],
                     encoded[:36], encoded[:5] + encoded[4:5] + encoded[6:]]
        if len(bits) % 8:
            malformed.append(encoded[:-1] + bytes([encoded[-1] | 1]))
        for data in malformed:
            destination = C.create_string_buffer(before)
            packed = wrap(data)
            self.assertEqual(self.lib.quick_span(packed,len(packed),
                C.addressof(destination)+32,len(raw)),0)
            self.assertEqual(destination.raw,before+b"\0")

    def test_dual_menu_images_and_rejected_aliases_are_reset_safe(self):
        for flags in (0, 1):
            trace_vma = mt.menu_base(flags, "SUSAMUNE_TRACE_MENU_CODE_")
            low_vma = mt.menu_base(flags, "SUSAMUNE_MENU_CODE_")
            trace, low = b"T" * 128, b"L" * CAP
            segments = [dict(offset=o, memory_size=32, raw=bytes([i+1])*32)
                        for i,(o,_) in enumerate(mt.CAPS)]
            payload = mt.build_mod_v4(mt.GAMES["jp"], segments, [], flags=flags,
                cold=b"C"*32, cold_vma=mt.stage(flags)+0xE0, menu_code=trace,
                menu_vma=trace_vma, menu_code_low=low, menu_vma_low=low_vma)
            hot = C.create_string_buffer(0xC0000)
            primary = C.create_string_buffer(TRACE_CAP + 64)
            lower = C.create_string_buffer(CAP + 64)
            mp, lp = ((C.addressof(b) + 31) & ~31 for b in (primary, lower))
            before = hot.raw, primary.raw, lower.raw
            src = C.create_string_buffer(payload)
            base_args = (src, len(payload), flags, hot, mp, TRACE_CAP, trace_vma)
            for location, capacity, vma in ((0, CAP, low_vma), (lp+1,CAP,low_vma),
                                            (mp,CAP,low_vma), (lp,CAP-32,low_vma),
                                            (lp,CAP,trace_vma)):
                self.assertNotEqual(self.lib.install_both(*base_args,location,capacity,vma),0)
                self.assertEqual((hot.raw,primary.raw,lower.raw),before)

            bad = bytearray(payload)
            struct.pack_into(">I",bad,192,trace_vma)
            bad_src = C.create_string_buffer(bytes(seal(bad)))
            self.assertNotEqual(self.lib.install_both(bad_src,*base_args[1:],lp,CAP,low_vma),0)
            self.assertEqual((hot.raw,primary.raw,lower.raw),before)
            self.assertNotEqual(self.lib.install(*base_args),0)
            for _ in range(2):
                C.memset(mp,0xA7,TRACE_CAP)
                C.memset(lp,0xA7,CAP)
                self.assertEqual(self.lib.install_both(*base_args,lp,CAP,low_vma),0)
                self.assertEqual(C.string_at(mp, len(trace)+1), trace+b"\xa7")
                self.assertEqual(C.string_at(lp, CAP+1), low+b"\0")
                self.assertEqual(src.raw[:-1],payload)

    def test_dolphin_bootstrap_accepts_only_the_fixed_dual_menu_pair(self):
        args = (0x804E5020,0x81000000,mt.stage(1)+0xE0,32,0x80005700)
        main = (mt.menu_base(1, "SUSAMUNE_TRACE_MENU_CODE_"), TRACE_CAP)
        lower = (mt.menu_base(1, "SUSAMUNE_MENU_CODE_"), CAP)
        self.assertLessEqual(len(build_bootstrap(*args,menu_code=main,
            model_assets=True, native_https=(mt.shared_define("DOLPHIN_HTTPS_IMAGE_BASE", "dolphin_https.h"),32), menu_code_low=lower)),1024)
        for pair in ((lower,main), (None,lower), (main,main)):
            with self.assertRaises(ValueError):
                build_bootstrap(*args,menu_code=pair[0],menu_code_low=pair[1])

    def test_real_ppc_cross_span_branches_exact_and_reachable(self):
        for flags, extra in ((0, 0x91CF9000), (1, 0x713BA000), (0, 0x93400000), (1, 0x71C20000), (0, 0x93498000), (1, 0x71CB8000)):
            functions, targets = fixture()
            original = deepcopy(functions)
            records = [dict(r) for f in original for r in f["relocations"]]
            rows = [dict(moved=True, analysis_address=a, address=b, linked_bytes=4)
                    for a, b in targets.items()]
            base = mt.stage(flags) + 0xC0
            with tempfile.TemporaryDirectory(dir=ROOT / "build") as tmp:
                folder = Path(tmp)
                cold.link_cold(folder, functions, base, "two", targets, shared_tails=True,
                    extension_base=extra, extension_names={"caller_a"}, extension_capacity=CAP)
                payload = (folder / "cold-two.bin").read_bytes()
                tail = (folder / "menu-code-two.bin").read_bytes()
                with patch.object(cold, "final_relocations", return_value=records):
                    pinned.verify_cold_branches(None, payload, base, rows, functions,
                        shared_tails=True, extension=(extra, tail))
                self.assertEqual(functions[0]["cold_address"], extra)

    def test_bootstrap_geometry_and_existing_mailbox(self):
        shim = build_bootstrap(0x804E5020, 0x81000000, mt.stage(1) + 0xC0, 32,
            0x80005700, (), (0x713BA000, 1024))
        self.assertLessEqual(len(shim), 1024)
        for menu in ((0x713BA020, 32), (0x713BA000, CAP + 32), (0x713BA000, 33)):
            with self.assertRaises(ValueError):
                build_bootstrap(0x804E5020, 0x81000000, mt.stage(1) + 0xC0, 32,
                    0x80005700, (), menu)
        asm = (ROOT / "launcher/kernel/asm/FakeEntryLoad.S").read_text()
        for value in ("0x91CF", "0x9000", "0x208"):
            self.assertIn(value, asm)
        boot = (ROOT / "include/susamune/mod_boot.h").read_text()
        self.assertNotIn("0x13003434", boot)
        self.assertNotIn("0x13003438", boot)


if __name__ == "__main__":
    unittest.main()
