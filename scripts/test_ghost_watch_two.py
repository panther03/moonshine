"""Comparison lease ownership, clock alignment and production pose rendering."""
import os
from pathlib import Path
import re
import subprocess
import tempfile
import unittest
from test_ghost_tas_clock import function

ROOT = Path(__file__).resolve().parents[1]


def pose_fixture(source):
    renderer = r"""
#include "susamune/ghost_comparison_render.hxx"
namespace Ghost {
using Sample = SusamuneGhostPoseSample;
constexpr s32 kPositionScale = SUSAMUNE_GHOST_POSITION_SCALE;
struct TVec3f {
    f32 x, y, z;
    void set(f32 a, f32 b, f32 c) { x = a; y = b; z = c; }
};
"""
    for signature in ("u32 readU24(", "s32 readS24(", "s32 sampleX(", "s32 sampleY(", "s32 sampleZ(",
                      "u16 sampleAnimationId(", "u16 sampleAnimationPhase(", "u8 sampleYoshi(",
                      "u8 sampleHeld(", "u16 interpolateAnimationPhase(", "f32 samplePosition("):
        renderer += function(source, signature) + "\n"
    for signature in ("void sampleAttachments(const PoseTrack &", "bool sampleObserverTrack(const PoseTrack &"):
        renderer += "template <typename PoseTrack>\n" + function(source, signature) + "\n"
    renderer += function(source, "bool renderComparedPose(") + "\n}\n"
    return renderer


def rewind_fixture(source, pad):
    buttons = ", ".join(re.search(r"\b" + name + r"\s*=\s*0x[0-9a-fA-F]+", pad).group(0)
                        for name in ("B", "START", "Z", "R", "DPAD_LEFT"))
    native = r"""
#include <assert.h>
#undef NULL
#include "susamune/ghost_comparison_native.hxx"
struct JUTGamePad { enum { BUTTON_VALUES }; };
namespace GhostStageContext {unsigned stage=1;unsigned generation(){return stage;}}
namespace LevelWarp {
struct Dest { u8 area, episode, gameInt3; };
Dest destination;
unsigned warps;
bool readyForOnlineRace() { return true; }
void warpFrom(const Dest &, const Dest &dest) { destination = dest; ++warps; }
}
constexpr int SETTING_SLOWDOWN_PRESET = 1;
struct Settings { unsigned get(int) const { return 50; } } gSettings;
namespace GhostComparisonNative {
namespace C = GhostComparison;
namespace P = Loader::Projection;
static View *view;
static unsigned stops;
unsigned game() { return view->pair.game; }
void stop() { ++stops; C::stop(view->clock); }
""".replace("BUTTON_VALUES", buttons)
    for signature in ("bool equal(", "bool displaying()", "bool target(C::Scene &out)",
                      "unsigned introPlan()", "bool fastIntro()", "bool skipIntro(", "bool present(", "bool alignSplit(", "bool alignElapsed()",
                      "bool visual(", "bool cameraFocus(", "void tick(", "bool paused()", "bool pause(",
                      "unsigned speed(", "bool setSpeed(", "bool holdFrame(", "bool stopShortcut(",
                      "void departed("):
        native += function(source, signature) + "\n"
    return native + r"""
}

void testNativeRewind(const GhostComparisonHandoff::Pair &pair) {
    namespace C = GhostComparison;
    namespace N = GhostComparisonNative;
    N::View view{};
    view.pair = pair;
    N::view = &view;
    assert(C::begin(view.clock, view.pair, pair.game));
    assert(C::step(view.clock, 80));
    C::Scene newer{}, earlier{};
    assert(N::target(newer) && newer.segment == 1);
    view.sceneReady = true;
    view.lastRawQf = 90;
    const unsigned left = JUTGamePad::DPAD_LEFT;
    N::tick(newer.route, true, 100, false, left);
    assert(view.clock.relativeQf == 70 && LevelWarp::warps == 0);
    N::tick(newer.route, true, 140, false, left);
    assert(N::target(earlier) && earlier.segment == 0 && earlier.route.scene == 0x0603);
    C::Sample a{}, b{};
    assert(!C::sample(view.clock, 0, newer, a) && !C::sample(view.clock, 1, newer, b));
    N::tick(newer.route, true, 144, false, left);
    assert(LevelWarp::warps == 1 && view.warpQueued && !view.sceneReady);
    assert(LevelWarp::destination.area == 6 && LevelWarp::destination.episode == 3);
    assert(LevelWarp::destination.gameInt3 == 3);
    N::tick(newer.route, false, 160, false, left);
    assert(LevelWarp::warps == 1 && view.clock.relativeQf == 30);
    N::tick(earlier.route, true, 12, false, left);
    assert(!view.warpQueued && view.sceneReady && view.clock.relativeQf == 30);
    N::tick(earlier.route, true, 50, true, left);
    assert(view.clock.relativeQf == 30);
    N::tick(earlier.route, true, 150, false, left);
    assert(view.clock.relativeQf == view.clock.firstQf);
    assert(C::sample(view.clock, 0, earlier, a) && a.qf == 40);
    assert(C::sample(view.clock, 1, earlier, b) && b.qf == 60);
    N::tick(earlier.route, true, 154, false, 0);
    assert(C::sample(view.clock, 0, earlier, a) && a.qf == 44);
    assert(C::sample(view.clock, 1, earlier, b) && b.qf == 64);
    N::view = nullptr;
}

void testNativeControls(const GhostComparisonHandoff::Pair &pair) {
    namespace C = GhostComparison;
    namespace N = GhostComparisonNative;
    N::View view{};
    view.pair = pair;
    view.speed = 100;
    N::view = &view;
    N::stops = 0;
    {
        auto &s = view.pair.bank[0].segments[0];
        const auto orig = s;
        s.reserved0 = GhostTraceRaceProjection::kIntroRecorded | 5;
        s.reserved1 = 92;
        view.loaded.segment = ~0u;
        assert(C::begin(view.clock,view.pair,pair.game));
        C::Scene want{};
        assert(N::target(want) && !N::fastIntro());
        assert(!N::skipIntro(want.route.scene,4));
        N::tick(want.route,true,4000,false,0);
        assert(view.warpQueued && !view.sceneReady && !N::skipIntro(want.route.scene,4));
        ++GhostStageContext::stage;
        assert(!N::skipIntro(want.route.scene+1,4) && !N::skipIntro(want.route.scene,3));
        assert(N::skipIntro(want.route.scene,4));
        N::tick(want.route,true,88,false,0);
        assert(!view.sceneReady);
        N::tick(want.route,true,92,false,0);
        assert(view.sceneReady && !view.warpQueued);
        assert(view.clock.relativeQf == (int)s.startQf-(int)view.clock.anchor[0]);
        C::stop(view.clock);s=orig;view.sceneReady=false;view.lastRawQf=0;
    }
    assert(C::begin(view.clock, view.pair, pair.game));
    C::Scene scene{};
    assert(N::target(scene) && N::present(scene, true, 0));
    assert(N::speed(false) == 100 && N::speed(true) == 50 && !N::holdFrame());
    N::tick(scene.route, true, 4, false, 0);
    assert(view.clock.relativeQf == 4);
    assert(N::pause(true) && N::paused() && N::holdFrame());
    N::tick(scene.route, true, 8, true, 0);
    assert(view.clock.relativeQf == 4);
    assert(N::pause(true) && N::paused() && !N::holdFrame());
    N::tick(scene.route, true, 20, false, 0);
    assert(view.clock.relativeQf == 8 && N::holdFrame());
    assert(N::pause(false) && !N::paused());
    assert(N::setSpeed(50, false) && !N::holdFrame());
    N::tick(scene.route, true, 24, false, 0);
    assert(view.clock.relativeQf == 12 && N::holdFrame());
    N::tick(scene.route, true, 28, true, 0);
    assert(view.clock.relativeQf == 12 && !N::holdFrame());
    assert(N::setSpeed(35, true) && N::speed(true) == 35 && N::speed(false) == 50);
    assert(!N::stopShortcut(JUTGamePad::B));
    assert(N::stopShortcut(JUTGamePad::B | JUTGamePad::START));
    assert(!N::displaying() && !N::stopShortcut(JUTGamePad::B | JUTGamePad::START));
    assert(N::stops == 1);
    assert(C::begin(view.clock, view.pair, pair.game));
    view.warpQueued = true;
    N::departed();
    assert(N::displaying());
    view.warpQueued = false;
    N::departed();
    assert(!N::displaying() && N::stops == 2);
    N::view = nullptr;
}

void testNativeFocus(const GhostComparisonHandoff::Pair &pair) {
    namespace C = GhostComparison;
    namespace N = GhostComparisonNative;
    N::View view{};
    view.pair = pair;
    N::view = &view;
    assert(C::begin(view.clock, view.pair, pair.game));
    C::Scene scene{};
    Vec focus{};
    f32 separation = -1.0f;
    assert(N::target(scene) && !N::cameraFocus(focus, separation));
    assert(N::present(scene, true, 15));
    Ghost::VisualState a{}, b{};
    assert(N::visual(0, a) && N::visual(1, b));
    assert(N::cameraFocus(focus, separation));
    assert(focus.x == (a.x + b.x) * 0.5f);
    assert(separation == (a.x - b.x) * (a.x - b.x) && separation > 0);
    assert(N::present(scene, true, 20) && !N::cameraFocus(focus, separation));

    // The secondary has crossed this split-aligned route boundary first.
    assert(N::alignSplit(0) && C::step(view.clock, -24) && N::target(scene));
    assert(N::present(scene, true, 0) && N::visual(0, a) && !N::visual(1, b));
    assert(N::cameraFocus(focus, separation));
    assert(focus.x == a.x && focus.y == a.y && focus.z == a.z && separation == 0);
    C::stop(view.clock);
    assert(!N::cameraFocus(focus, separation));
    N::view = nullptr;
}
"""


class Tests(unittest.TestCase):
    def test_serial_pair_and_expired_lease(self):
        compiler = Path("C:/msys64/mingw64/bin/g++.exe")
        if not compiler.is_file():
            self.skipTest("MinGW compiler required")
        env = {**os.environ, "PATH": str(compiler.parent) + os.pathsep + os.environ["PATH"]}
        with tempfile.TemporaryDirectory(prefix="moonshine-compare-") as folder:
            path = Path(folder)
            renderer = path / "pose.cpp"
            renderer.write_text(pose_fixture((ROOT / "src/ghost.cpp").read_text(encoding="utf-8")))
            rewind = path / "rewind.cpp"
            rewind.write_text(rewind_fixture(
                (ROOT / "src/ghost_comparison_native.cpp").read_text(encoding="utf-8"),
                (ROOT / "include/JSystem/JUtility/JUTGamePad.hxx").read_text(encoding="utf-8")))
            fixture = ROOT / "scripts/ghost_comparison_fixture.cpp"
            units = ("ghost_comparison.cpp", "ghost_comparison_load.cpp", "ghost_comparison_handoff.cpp",
                     "ghost_trace_race_projection.cpp", "ghost_trace_initial_flags.cpp")
            binary = path / "compare.exe"
            result = subprocess.run([str(compiler), "-std=c++17", "-O2", "-static-libgcc", "-static-libstdc++",
                                    "-I", str(ROOT / "include"), str(fixture), str(renderer), str(rewind),
                                    *(str(ROOT / "src" / unit) for unit in units), "-o", str(binary)],
                                    env=env, capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            validation = subprocess.run([str(binary)], env=env, capture_output=True, text=True)
            self.assertEqual(validation.returncode, 0, validation.stdout + validation.stderr)


if __name__ == "__main__":
    unittest.main()
