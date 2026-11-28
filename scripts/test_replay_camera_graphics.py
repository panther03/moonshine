"""Verify that replay camera restoration only copies an owned graphics snapshot."""
import ctypes
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

from test_nested_menu_focus import function

ROOT = Path(__file__).resolve().parents[1]


class ReplayCameraGraphicsTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        compiler = ROOT / "toolchain/clang++.exe"
        if sys.platform != "win32" or not compiler.exists():
            raise unittest.SkipTest("Bundled Windows compiler required")
        temp = tempfile.TemporaryDirectory(prefix="moonshine-replay-graphics-")
        cls.addClassCleanup(temp.cleanup)
        source = (ROOT / "src/replay_camera.cpp").read_text(encoding="utf-8")
        code = r'''
namespace JDrama { struct TGraphics { unsigned char bytes[0xf0]; }; }
static unsigned copies, invalidCopies, cameraRestores;
static void *copyGraphics(void *dest, const void *source, unsigned size) {
    ++copies;
    if (reinterpret_cast<__UINTPTR_TYPE__>(dest) < 0x10000 ||
        reinterpret_cast<__UINTPTR_TYPE__>(source) < 0x10000) {
        ++invalidCopies;
        return dest;
    }
    auto *out = static_cast<unsigned char *>(dest);
    auto *in = static_cast<const unsigned char *>(source);
    for (unsigned i = 0; i < size; ++i) out[i] = in[i];
    return dest;
}
namespace GhostCamera { void restore() { ++cameraRestores; } }
namespace ReplayCamera {
static struct { JDrama::TGraphics *graphics; unsigned char graphicsView[0x7c]; } s;
bool active() { return true; }
'''
        for signature in ("void saveGraphics(", "void restoreGraphics(", "void beforeStateChange("):
            code += function(source, signature).replace("memcpy(", "copyGraphics(") + "\n"
        code += r'''
}
static JDrama::TGraphics graphics, other;
#define API extern "C" __declspec(dllexport)
API void reset() {
    copies = invalidCopies = cameraRestores = 0;
    ReplayCamera::s.graphics = nullptr;
    for (unsigned i = 0; i < sizeof(graphics); ++i) {
        graphics.bytes[i] = 0x3a;
        other.bytes[i] = 0x5b;
    }
}
API void beforeStateChange() { ReplayCamera::beforeStateChange(); }
API void snapshot() { ReplayCamera::saveGraphics(&graphics); graphics.bytes[0x74] = 0x78; }
API void restoreOther() { ReplayCamera::restoreGraphics(&other); }
API unsigned count(unsigned value) { return value == 0 ? copies : value == 1 ? invalidCopies : cameraRestores; }
API unsigned view() { return graphics.bytes[0x74]; }
API unsigned otherView() { return other.bytes[0x74]; }
'''
        path = Path(temp.name) / "replay.cpp"
        path.write_text(code, encoding="ascii")
        dll = path.with_suffix(".dll")
        build = subprocess.run([str(compiler), "--target=x86_64-pc-windows-msvc",
                                "-shared", "-nostdlib", "-fno-builtin", "-fuse-ld=lld",
                                "-Xlinker", "/noentry", str(path), "-o", str(dll)],
                               capture_output=True, text=True)
        if build.returncode:
            raise RuntimeError(build.stderr)
        cls.dll = ctypes.CDLL(str(dll))
        cls.addClassCleanup(lambda: ctypes.windll.kernel32.FreeLibrary(ctypes.c_void_p(cls.dll._handle)))

    def setUp(self):
        self.dll.reset()

    def test_state_change_before_any_camera_draw_restores_camera_without_copy(self):
        self.dll.beforeStateChange()
        self.assertEqual([self.dll.count(i) for i in range(3)], [0, 0, 1])

    def test_repeated_state_change_only_copies_snapshot_once(self):
        self.dll.snapshot()
        self.dll.beforeStateChange()
        self.dll.beforeStateChange()
        self.assertEqual(self.dll.view(), 0x3a)
        self.assertEqual([self.dll.count(i) for i in range(3)], [2, 0, 2])

    def test_other_graphics_owner_leaves_the_snapshot_available(self):
        self.dll.snapshot()
        self.dll.restoreOther()
        self.assertEqual(self.dll.view(), 0x78)
        self.assertEqual(self.dll.otherView(), 0x5b)
        self.dll.beforeStateChange()
        self.assertEqual(self.dll.view(), 0x3a)
        self.assertEqual([self.dll.count(i) for i in range(3)], [2, 0, 2])
