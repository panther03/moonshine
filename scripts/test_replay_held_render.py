"""Keep MSGT's held render outside the recorded simulation."""

import ctypes
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

from test_nested_menu_focus import function

ROOT = Path(__file__).resolve().parents[1]


class ReplayHeldRenderTests(unittest.TestCase):
    def test_held_draw_preserves_stage_controller_and_random_state(self):
        compiler = ROOT / "toolchain/clang++.exe"
        if sys.platform != "win32" or not compiler.exists():
            raise unittest.SkipTest("Bundled Windows compiler required")
        temp = tempfile.TemporaryDirectory(prefix="moonshine-held-render-")
        self.addCleanup(temp.cleanup)
        source = Path(temp.name) / "held.cpp"
        runtime = (ROOT / "src/ghost_world_runtime.cpp").read_text(encoding="utf-8")
        practice = (ROOT / "src/practice_session.cpp").read_text(encoding="utf-8")
        source.write_text(r'''
#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)
using uintptr_t = unsigned long long;
extern "C" void *memcpy(void *dst, const void *src, uintptr_t n) {
    for (uintptr_t i = 0; i < n; ++i)
        ((volatile char *)dst)[i] = ((volatile const char *)src)[i];
    return dst;
}
extern "C" void *memset(void *dst, int value, uintptr_t n) {
    for (uintptr_t i = 0; i < n; ++i)
        ((volatile char *)dst)[i] = (char)value;
    return dst;
}
struct TMarDirector {
    enum { STATE_NORMAL = 4, STATE_STAGE_EXIT_2 = 12 };
    unsigned char _260 = 1, mCurState = STATE_NORMAL;
    unsigned short mGameState = 42;
    int mTickBudget = 11, unk5C = 97;
    void direct();
} stage;
TMarDirector *gpMarDirector = &stage;
struct TMarioGamePad { unsigned char bytes[0xf0]; } allocated[4];
struct { TMarioGamePad *mGamePads[4] = {&allocated[0], nullptr, &allocated[2], &allocated[3]}; } gpApplication;
unsigned char scratch[0x1000 + 1];
unsigned seed;
#define SUSAMUNE_ADDR_LIBC_RAND_SEED (&::seed)
#define MS_TRACE_BUFFER1_PPC ((uintptr_t)scratch)
#define MS_TRACE_BUFFER_BYTES 0
bool sFreeze, sBorrowedPause;
unsigned draws;
bool drawIsolated = true;
namespace GhostWorldRuntime {
struct { bool drawingHold; struct { bool running; } replay; } s;
bool started = true;
bool hooksActive() { return started && !s.drawingHold; }
}
void TMarDirector::direct() {
    drawIsolated &= mCurState == STATE_STAGE_EXIT_2 && sFreeze && sBorrowedPause &&
        !GhostWorldRuntime::hooksActive();
    ++draws;
    mGameState = mTickBudget = unk5C = seed = mCurState = 0;
    for (auto *pad : gpApplication.mGamePads) {
        if (pad) memset(pad->bytes, 0xff, sizeof(pad->bytes));
    }
}
namespace PracticeSession {
''' + function(practice, "void drawReplayHold()") + r'''
}
namespace GhostWorldRuntime {
''' + function(runtime, "void drawHeldStage(") + r'''
}
extern "C" __declspec(dllexport) int run() {
    memset(scratch, 0x29, sizeof(scratch));
    memset(allocated, 0x84, sizeof(allocated));
    seed = 0xcafef00d;
    auto hold = GhostWorldRuntime::drawHeldStage;
    // Refuse inactive, consuming, non-stage, unloaded or non-normal frames.
    GhostWorldRuntime::started = false;
    hold(&stage, 4);
    GhostWorldRuntime::started = true;
    GhostWorldRuntime::s.replay.running = true;
    hold(&stage, 4);
    GhostWorldRuntime::s.replay.running = false;
    hold(nullptr, 4);
    hold(&stage, 1);
    stage._260 = 0;
    hold(&stage, 4);
    CHECK(draws == 0);
    stage._260 = 1;
    // Menus may already have lent the director state 12.
    for (int originalState = 4; originalState <= 12; originalState += 8) {
        for (int originalFlags = 0; originalFlags < 4; ++originalFlags) {
            sFreeze = originalFlags & 1;
            sBorrowedPause = originalFlags & 2;
            stage.mCurState = originalState;
            hold(&stage, 4);
            CHECK(stage.mCurState == originalState && stage.mGameState == 42);
            CHECK(stage.mTickBudget == 11 && stage.unk5C == 97);
            CHECK(sFreeze == bool(originalFlags & 1) && sBorrowedPause == bool(originalFlags & 2));
            CHECK(GhostWorldRuntime::hooksActive() && !GhostWorldRuntime::s.replay.running);
            CHECK(seed == 0xcafef00d);
            for (const auto &pad : allocated) {
                for (unsigned char data : pad.bytes) CHECK(data == 0x84);
            }
            for (uintptr_t i = sizeof(allocated); i < sizeof(scratch); ++i) CHECK(scratch[i] == 0x29);
        }
    }
    CHECK(draws == 8 && drawIsolated);
    return 0;
}
''')
        library = source.with_suffix(".dll")
        subprocess.run([str(compiler), "--target=x86_64-pc-windows-msvc", "-shared", "-nostdlib",
                        "-fuse-ld=lld", "-Wl,/noentry", "-fno-exceptions", "-O2",
                        str(source), "-o", str(library)], check=True)
        lib = ctypes.CDLL(str(library))
        self.addCleanup(lambda: ctypes.windll.kernel32.FreeLibrary(ctypes.c_void_p(lib._handle)))
        self.assertEqual(lib.run(), 0, "Held draw violated a native fixture assertion")


    def test_source_holds_do_not_consume_viewer_frames_or_steps(self):
        compiler = ROOT / "toolchain/clang++.exe"
        if sys.platform != "win32" or not compiler.exists():
            raise unittest.SkipTest("Bundled Windows compiler required")
        temp = tempfile.TemporaryDirectory(prefix="moonshine-replay-clock-")
        self.addCleanup(temp.cleanup)
        source = Path(temp.name) / "cadence.cpp"
        runtime = (ROOT / "src/ghost_world_runtime.cpp").read_text(encoding="utf-8")
        source.write_text(r'''
#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)
using u8 = unsigned char;
using u16 = unsigned short;
using s16 = short;
struct TMarDirector { enum { STATE_NORMAL=4 }; };
struct TMarioGamePad {
    unsigned short mState = 0, _E4 = 0;
    unsigned _E8 = 0;
    void updateMeaning() { ++_E8; }
} pad;
struct { TMarioGamePad *mGamePads[4] = {&pad}; } gpApplication;
unsigned seed, ticks, cost, holds, commits, rendered, suppressedHolds, modeFinishes;
#define SUSAMUNE_ADDR_LIBC_RAND_SEED (&seed)
#define OSMillisecondsToTicks(n) ((n) * 100u)
unsigned OSGetTick() { return ticks; }
bool OSDisableInterrupts() { return true; }
void OSRestoreInterrupts(bool) {}
namespace GhostSimulation { enum { FREE_CAMERA_ACTIVE }; }
namespace GhostWorldRuntime {
struct Replay {
    struct { unsigned rngSeed; } frame;
    struct { unsigned flags; } boundary;
    unsigned settings[1], error, detail;
};
namespace D { enum { kInputSuppressed=2 }; }
namespace I {
enum Error { OK };
template<class Borrow> Error finishPracticeHold(Borrow &) { ++modeFinishes; return OK; }
}
namespace R {
bool isolatedPracticeHold(const Replay &) { return holds != 0; }
bool endFrame(Replay &, bool, bool) { ++commits; return true; }
}
struct {
    bool viewerBlocked, compactReadValid, viewerStep, compacting;
    Replay replay;
    struct { bool active; } borrow;
    struct { u16 flags; s16 stickTimer; int disabledFrames; } compactReadMode;
} s;
bool viewerStageReady() { return true; }
bool hooksActive() { return true; }
bool beforeDirect(bool frozen, bool suppressed, unsigned state) {
    if (!frozen) ++rendered;
    if (suppressed) ++suppressedHolds;
    return s.compacting && frozen && state == TMarDirector::STATE_NORMAL;
}
void afterWorldDraw() {}
bool fail(unsigned, unsigned = 0) { return false; }
bool pumpBoundary() { --holds; ticks += cost; return true; }
''' + function(runtime, "void compactCadence()") + r'''
}
extern "C" __declspec(dllexport) int run() {
    using namespace GhostWorldRuntime;
    holds = 220; cost = 4; s.viewerStep = true;
    compactCadence();
    CHECK(!holds && commits == 220 && modeFinishes == 220 && !suppressedHolds &&
          !rendered && s.viewerStep && !s.viewerBlocked);
    s.replay.boundary.flags = D::kInputSuppressed;
    holds = 300; commits = ticks = pad._E8 = 0; cost = 100;
    compactCadence();
    CHECK(holds == 276 && commits == 24 && modeFinishes == 244 && suppressedHolds == 24 &&
          !rendered && s.viewerStep && s.viewerBlocked && !s.compacting);
    // Yield before synthesizing a second controller read for the next output.
    CHECK(pad._E8 == 23);
    compactCadence();
    CHECK(holds == 276 && commits == 24 && s.viewerStep);
    s.viewerBlocked = false;
    s.replay.settings[GhostSimulation::FREE_CAMERA_ACTIVE] = 1;
    compactCadence();
    CHECK(holds == 276 && commits == 24);
    return 0;
}
''')
        library = source.with_suffix(".dll")
        subprocess.run([str(compiler), "--target=x86_64-pc-windows-msvc", "-shared", "-nostdlib",
                        "-fuse-ld=lld", "-Wl,/noentry", "-fno-exceptions", "-O2",
                        str(source), "-o", str(library)], check=True)
        lib = ctypes.CDLL(str(library))
        self.addCleanup(lambda: ctypes.windll.kernel32.FreeLibrary(ctypes.c_void_p(lib._handle)))
        self.assertEqual(lib.run(), 0, "Recorded holds consumed a viewer frame or step")

    def test_held_draw_never_calls_replay_frame_commit(self):
        source = (ROOT / "src/main.cpp").read_text(encoding="utf-8")
        block = source.split("const bool advanced=GhostWorldRuntime::beforeDirect(freeze,suppressPad,heldDirectorState);", 1)[1]
        block = block.split("if (suppressPad && retailPad)", 1)[0]
        self.assertEqual(block.count("GhostWorldRuntime::afterDirect();"), 1)
        self.assertLess(block.index("GhostWorldRuntime::afterDirect();"), block.index("else GhostWorldRuntime::drawHeldStage("))
        self.assertIn("int state=0;", block)


if __name__ == "__main__":
    unittest.main()
