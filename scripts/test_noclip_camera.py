"""Exercise the real Noclip controller against a draw-only camera."""
from pathlib import Path
import os
import re
import shutil
import subprocess
import tempfile
import unittest


FIXTURE = r"""
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>

using u16 = uint16_t;
using f32 = float;
struct TVec3f {
    f32 x, y, z;
    TVec3f() = default;
    TVec3f(f32 x, f32 y, f32 z) : x(x), y(y), z(z) {}
    void set(f32 a, f32 b, f32 c) { x = a; y = b; z = c; }
    TVec3f operator-(const TVec3f &other) const { return {x - other.x, y - other.y, z - other.z}; }
    TVec3f &operator+=(const TVec3f &other) {
        x += other.x; y += other.y; z += other.z;
        return *this;
    }
};
using Vec = TVec3f;

struct PADStatus {
    u16 mButton;
    unsigned char mStickX, mStickY, mTriggerRight, mTriggerLeft;
    bool mCurError;
};
struct JUTGamePad {
    enum : u16 { A = 0x100, B = 0x200, X = 0x400 };
    static inline PADStatus mPadStatus[1]{};
};
struct RawPromptInput {
    u16 previous;
    void begin(u16 mask) { previous = JUTGamePad::mPadStatus[0].mButton & mask; }
    u16 update() {
        const u16 now = JUTGamePad::mPadStatus[0].mButton;
        const u16 pressed = now & ~previous;
        previous = now;
        return pressed;
    }
};
struct Camera {
    f32 mTRSMatrix[3][4]{{0, 0, 1, 170}, {-1, 0, 0, 75}, {0, -1, 0, 232}};
    TVec3f eye{75, 232, -170}, target{12, 10, -80};
    int mAngleYaw = 0;
    void addMoveCameraAndMario(const Vec &delta) { eye += delta; target += delta; }
} camera;
using CPolarSubCamera = Camera;
Camera *gpCamera = &camera;

struct TMarDirector {
    enum { STATE_NORMAL };
    bool _260 = true;
    int mDemoState = 0, mCurState = STATE_NORMAL;
} director, *gpMarDirector = &director;
struct TBGCheckData {
    bool isIllegalData() const { return false; }
    int mType = 0;
} ground;
struct Map {
    f32 floorY = -300;
    bool inArea = true;
    bool isInArea(f32, f32) const { return inArea; }
    f32 checkGroundIgnoreWaterSurface(f32, f32, f32, const TBGCheckData **out) {
        *out = &ground;
        return floorY;
    }
    f32 checkRoof(f32, f32, f32, const TBGCheckData **) { return 0.0f; }
    bool isTouchedOneWall(f32, f32, f32, f32) const { return false; }
    const TBGCheckData *getIllegalCheckData() const { return nullptr; }
} map, *gpMap = &map;
struct TMario {
    enum { STATE_IDLE, STATE_FALL, ANIMATION_IDLE, ANIMATION_FALL };
    TVec3f mTranslation{-140, 60, 22}, mAngle{}, mLastPosition{}, mLastPos{}, mLastGroundedPos{};
    TVec3f mSpeed{}, mPrevSpeed{};
    f32 mForwardSpeed, mFloorBelow;
    const TBGCheckData *mFloorTriangle, *mWallTriangle, *mRoofTriangle;
    void *mHolder = nullptr, *mHeldObject = nullptr;
    unsigned mState = 0;
    struct Controller { struct { bool mDisable = false; } mState; } controller, *mController = &controller;
    bool onYoshi() const { return false; }
    void changePlayerStatus(int, int, bool) {}
    void setAnimation(int, float) {}
} mario, *gpMarioOriginal = &mario;

struct Menu { void toast(const char *) {} } *gMenu;
struct SavestateManager {
    static bool diskBusy() { return false; }
    bool loadPending() const { return false; }
} *gSavestateMgr;
struct { void markPracticeAssisted() {} } gQFTTimer;
static unsigned refreshed;
namespace GhostModel { void refreshPlayerAfterTakeover() { ++refreshed; } }
namespace RetailInput { auto stageDirector() { return &director; } }
namespace StageLoader { bool active() { return false; } }
namespace Ghost { bool observerStatsSuppressed() { return false; } void invalidateForAssist() {} }
namespace GhostTrace { bool continuationPending() { return false; } }
namespace GhostRecording { void cancelActive() {} bool capturing() { return false; } }
namespace ILing { void invalidateForAssist() {} }
namespace Records { void invalidateAttempt() {} }
namespace PracticeSession {
    bool ownsGameplayInput() { return false; }
    bool pausePending() { return false; }
    bool recording() { return false; }
}
"""
CHECKS = r"""
static void neutral() { JUTGamePad::mPadStatus[0] = {}; }
static void near(f32 actual, f32 expected) { assert(std::abs(actual - expected) < 0.012f); }
static void near(const TVec3f &actual, const TVec3f &expected) {
    near(actual.x, expected.x); near(actual.y, expected.y); near(actual.z, expected.z);
}
static f32 project(const f32 (&row)[4], const TVec3f &p) {
    return row[0]*p.x + row[1]*p.y + row[2]*p.z + row[3];
}
static void follows(const Camera &entry, const TVec3f &orig) {
    const TVec3f travel = mario.mTranslation - orig;
    near(camera.eye - entry.eye, travel);
    near(camera.target - entry.target, travel);
    for (unsigned i = 0; i < 3; ++i) {
        assert(std::memcmp(camera.mTRSMatrix[i], entry.mTRSMatrix[i], 3 * sizeof(float)) == 0);
        near(project(camera.mTRSMatrix[i], mario.mTranslation), project(entry.mTRSMatrix[i], orig));
    }
}
static void releaseExit() {
    assert(Noclip::beforeDirect(&director, false));
    neutral();
    assert(Noclip::beforeDirect(&director, false));
    assert(!Noclip::beforeDirect(&director, false));
}
int main(int argc, char **argv) {
    assert(argc == 2);
    const unsigned mode = std::strtoul(argv[1], nullptr, 10);
    const Camera entry = camera;
    const TVec3f orig = mario.mTranslation;
    auto &pad = JUTGamePad::mPadStatus[0];
    if (mode == 2) gpCamera = nullptr;
    assert(Noclip::enter());
    pad = {JUTGamePad::X, 64, 34, 110, 20, false};
    assert(Noclip::beforeDirect(&director, true));
    assert(refreshed == 0);
    assert(Noclip::beforeDirect(&director, false));
    if (mode == 2) {
        assert(refreshed == 1 && mario.mTranslation.x != orig.x);
        assert(std::memcmp(&camera, &entry, sizeof(camera)) == 0);
        gpCamera = &camera;
        assert(Noclip::beforeDirect(&director, false));
        assert(std::memcmp(camera.mTRSMatrix, entry.mTRSMatrix, sizeof(camera.mTRSMatrix)) == 0);
        return 0;
    }
    follows(entry, orig);
    if (mode == 0) {
        for (int i = 0; i < 16; ++i) {
            pad = {0, static_cast<unsigned char>(-42-i), static_cast<unsigned char>(33+i), 14, 95, false};
            assert(Noclip::beforeDirect(&director, false));
            follows(entry, orig);
        }
        pad.mButton = JUTGamePad::B;
        assert(Noclip::beforeDirect(&director, false));
        follows(entry, orig);
        assert(std::memcmp(camera.mTRSMatrix, entry.mTRSMatrix, sizeof(camera.mTRSMatrix)) == 0);
        near(mario.mTranslation, orig);
        releaseExit();
    } else {
        neutral();
        map.floorY = mario.mTranslation.y + 9.0f;
        pad.mButton = JUTGamePad::A;
        map.inArea = false;
        assert(Noclip::beforeDirect(&director, false));
        assert(mario.mTranslation.y < map.floorY);
        near(camera.target.y - entry.target.y, mario.mTranslation.y - orig.y);
        neutral();
        assert(Noclip::beforeDirect(&director, false));
        pad.mButton = JUTGamePad::A;
        map.inArea = true;
        assert(Noclip::beforeDirect(&director, false));
        near(mario.mTranslation.y, map.floorY);
        follows(entry, orig);
        const Camera landed = camera;
        releaseExit();
        near(mario.mTranslation.y, map.floorY);
        assert(std::memcmp(camera.mTRSMatrix, landed.mTRSMatrix, sizeof(camera.mTRSMatrix)) == 0);
    }
}
"""


class NoclipCameraTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        compiler = shutil.which("g++")
        if not compiler:
            raise unittest.SkipTest("G++ compiler required")
        temp = tempfile.TemporaryDirectory(prefix="moonshine-noclip-camera-")
        cls.addClassCleanup(temp.cleanup)
        work = Path(temp.name)
        root = Path(__file__).resolve().parents[1]
        source_path = Path(os.environ.get("MOONSHINE_NOCLIP_SOURCE", root / "src/noclip.cpp"))
        source = re.sub(r"^#include [^\n]+\n", "", source_path.read_text(encoding="utf-8"), flags=re.M)
        fixture = work / "test.cpp"
        fixture.write_text(FIXTURE + source + CHECKS, encoding="utf-8")
        cls.exe = work / ("test.exe" if os.name == "nt" else "test")
        subprocess.run([compiler, "-std=c++17", "-O2", str(fixture), "-o", str(cls.exe)], check=True)

    def test_draw_follows_and_cancel_restores_entry(self):
        subprocess.run([str(self.exe), "0"], check=True)

    def test_blocked_then_valid_landing_hands_back_view(self):
        subprocess.run([str(self.exe), "1"], check=True)

    def test_missing_camera_keeps_player_control(self):
        subprocess.run([str(self.exe), "2"], check=True)


if __name__ == "__main__":
    unittest.main()

