"""Verify modern MSGT takeover keeps the loaded world and retires playback safely."""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile
import unittest

from test_nested_menu_focus import function

ROOT = Path(os.environ.get("MOONSHINE_REPO", Path(__file__).resolve().parents[1]))
SOURCE = Path(os.environ.get("MOONSHINE_TAKEOVER_SOURCE", ROOT))


FIXTURE = r"""
#include <cassert>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include "susamune/replay_policy.h"

static unsigned restored, paused, stripped, suppressed, mounted, nativePad;
static int world[7] = {22, 64, -44, 22, 6, 19, -6};
static bool armed = true, setupFinished = true, stageSafe = true, noCard = true;
static bool assist, nativeFlagsLoaded;
static uint16_t fontEncoding;
#define SUSAMUNE_ADDR_FONT_ENCODING (&fontEncoding)
using s32 = int;
using u16 = unsigned short;
using CARDCallback = void(*)(int, int);
enum { CARD_SLOTA = 0, CARD_SLOTB = 1, CARD_ERROR_NOCARD=-3, CARD_ERROR_ENCODING=-13 };
s32 mountCard(s32, void *, CARDCallback) { ++mounted; return 0; }
void CARDUnmount(s32) {}
enum { SUSAMUNE_GHOST_RUN_TAS = 32 };
struct JUTGamePad { enum { A = 0x100, START = 0x1000 }; };
struct { void suppressUntilRelease() { ++suppressed; } } gBinds;
struct TMarDirector {
    enum { STATE_NORMAL = 4 };
    int mCurState = STATE_NORMAL;
    int mDemoState = 0;
} director, *gpMarDirector = &director;
struct Card { bool mMounted = false; } card, *gpCardManager = &card;
void *gpMarioOriginal = &world;

static int gSetupThread;
bool OSIsThreadTerminated(int*) { return setupFinished; }
namespace RetailInput { TMarDirector *stageDirector() { return armed ? &director : nullptr; } }
namespace LevelWarp { bool readyForOnlineRace() { return stageSafe; } }

namespace ReplaySession {
    ReplayPolicy::State state;
    bool initialized = true;
    void begin(bool);
    void takeOver();
    void fileSelect();
    bool blocksNativeSave();
    bool blocksResults();
    void stageEntry(bool);
    void stop() { ReplayPolicy::stop(state); }
}
namespace PracticeSession {
    bool available() { return true; }
    void pauseForCheckpoint() { ++paused; assist=true; }
    void stripShortcutButtons(unsigned buttons) { stripped=buttons; }
}
namespace ReplayCamera { void stop() { ++restored; } }
namespace GhostWorldRuntime {void stop();}
namespace GhostRecordingNative {void cancelWatch(){GhostWorldRuntime::stop();}}
namespace GhostSpinObservation {
    enum { PLAYBACK=1 };
    bool uninstall(int) { ++restored; return true; }
}
namespace GhostSimulation {
    void restoreSettings(bool &lease) { if(lease){++restored;lease=false;} }
}
namespace GhostTrace { bool recording() { return false; } }
namespace GhostTraceHooks { void setActive(bool b) { assert(!b); ++restored; } }
namespace R {
    enum { READY, COMPLETE };
    template<class T> unsigned state(const T &) { return READY; }
}
namespace I {
    template<class T> void restore(T &borrow) { borrow.active=false; nativePad=1; ++restored; }
}
namespace L {
    struct Work{bool pending;};
    Work status(bool value){return {value};}
    bool releaseEvent(bool,unsigned){++restored;return true;}
    void close(bool &value){value=false;++restored;}
}
namespace GhostWorldRuntime {
namespace {
    bool enabled = true;
    struct Hold {
        unsigned error, declaredRunFlags;
        bool active, started, continuationApplying, drawingHold;
        bool flagsDeclared, settingsLease, streaming, eventPending;
        bool viewerPaused, viewerStep, viewerBlocked;
        unsigned viewerPercent, viewerPhase;
        struct {
            struct { unsigned observations; } stage;
            unsigned playedFrames, runFlags, logicalCursor;
            bool running;
        } replay;
        struct { bool active; } borrow;
    } s;
    struct { bool logical; unsigned ticket; bool raceOwned; } file;
    bool noCards(){return noCard;}
    void fail(unsigned code){s.error=code;}
    void saveFailure(){assert(!s.error);}
    void restoreFlags(){++restored;nativeFlagsLoaded=true;}
    void restorePreReadMode(){nativePad=1;}
}
"""
TAIL = r"""
}
static void begin() {
    using namespace GhostWorldRuntime;
    s = {}; s.active=s.started=s.streaming=s.settingsLease=s.eventPending=true;
    s.replay.playedFrames=22; s.replay.logicalCursor=440; s.viewerStep=true;
    file = {true, 1, false};
    ReplaySession::begin(false);
}
int main(int argc, char **argv) {
    assert(argc == 2);
    const int mode=std::atoi(argv[1]);
    using namespace GhostWorldRuntime;
    ReplaySession::state.flags=ReplayPolicy::TAKEOVER;
    ReplaySession::initialized=false;
    begin();
    assert(!ReplaySession::blocksNativeSave());
    if(mode == 0) {
        int prior[7];std::memcpy(prior,world,sizeof(world));
        beginViewerFrame(true); // a menu cannot consume the pending recorded Step
        assert(s.viewerBlocked && s.viewerStep);
        assert(takeOver());
        assert(!s.active && paused==1 && assist && suppressed==1);
        assert(stripped==(JUTGamePad::A|JUTGamePad::START));
        assert(nativeFlagsLoaded && nativePad && !s.settingsLease && !file.logical);
        assert(restored==7);
        assert(s.replay.logicalCursor==440 && s.replay.playedFrames==22);
        assert(std::memcmp(prior,world,sizeof(world))==0);
        assert(ReplaySession::blocksResults() && ReplaySession::blocksNativeSave());
        assert(!ReplayPolicy::playing(ReplaySession::state));
        assert(susamuneCardMount(CARD_SLOTA,nullptr,nullptr)==CARD_ERROR_NOCARD);
        assert(susamuneCardMount(CARD_SLOTB,nullptr,nullptr)==0 && mounted==1);
        ReplaySession::stageEntry(false);
        assert(ReplaySession::blocksResults() && ReplaySession::blocksNativeSave());
        ReplaySession::begin(false);
        ReplaySession::stop();
        assert(ReplaySession::blocksResults() && ReplaySession::blocksNativeSave());
        ReplaySession::fileSelect();
        assert(!ReplaySession::blocksResults() && !ReplaySession::blocksNativeSave());
        assert(susamuneCardMount(CARD_SLOTA,nullptr,nullptr)==0 && mounted==2);
    } else if(mode == 1) {
        beginViewerFrame(false);
        assert(!s.viewerBlocked && !takeOver());
        for(int i=0;i<9;++i){
            begin();
            s.viewerBlocked = true;
            switch(i) {
                case 0: s.replay.playedFrames=0;break;
                case 1: s.replay.running=true;break;
                case 2: s.borrow.active=true;break;
                case 3: stageSafe=false;break;
                case 4: noCard=false;break;
                case 5: card.mMounted=true;break;
                case 6: director.mDemoState=1;break;
                case 7: gpMarioOriginal=nullptr;break;
                case 8: setupFinished=false;break;
            }
            assert(!takeOver() && s.active && !paused && !restored);
            assert(s.replay.logicalCursor==440);
            stageSafe=noCard=setupFinished=true;card.mMounted=false;director.mDemoState=0;
            gpMarioOriginal=&world;
        }
    } else if (mode == 3) {
        s.active = false;
        file.raceOwned = true;
        stop();
        assert(file.logical && file.ticket == 1 && file.raceOwned);
        assert(!restored && !nativePad && !nativeFlagsLoaded);
    } else {
        stop();
        assert(!ReplayPolicy::playing(ReplaySession::state));
        assert(ReplaySession::blocksResults() && !ReplaySession::blocksNativeSave() && !paused);
        ReplaySession::stageEntry(false);
        assert(!ReplaySession::blocksResults());
        assert(susamuneCardMount(CARD_SLOTA,nullptr,nullptr)==0 && mounted==1);
    }
}
"""


class ModernReplayTakeoverTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        compiler = shutil.which("g++")
        if not compiler:
            raise unittest.SkipTest("G++ compiler required")
        temp = tempfile.TemporaryDirectory(prefix="moonshine-modern-takeover-")
        cls.addClassCleanup(temp.cleanup)
        work = Path(temp.name)
        runtime = (SOURCE / "src/ghost_world_runtime.cpp").read_text(encoding="utf-8")
        session = (SOURCE / "src/replay_session.cpp").read_text(encoding="utf-8")
        card = (SOURCE / "src/card_encoding.cpp").read_text(encoding="utf-8")
        exact_runtime = "\n".join(function(runtime, marker) for marker in (
            "bool hooksActive()", "void stop()", "bool viewerStageReady()", "bool takeOver()",
            "void beginViewerFrame(",
        ))
        exact_session = "\n".join(function(session, marker) for marker in (
            "void begin(bool tas)", "void takeOver()", "void fileSelect()", "bool blocksNativeSave()", "bool blocksResults()",
            "void stageEntry(",
        ))
        card_hook = 'extern "C" ' + function(card, "s32 susamuneCardMount(")
        source = (FIXTURE + exact_runtime + "\n}\nnamespace ReplaySession {\n" + exact_session +
                  "\n}\n" + card_hook + "\nnamespace GhostWorldRuntime {\n" + TAIL)
        fixture = work / "fixture.cpp"
        fixture.write_text(source, encoding="utf-8")
        cls.exe = work / ("fixture.exe" if os.name == "nt" else "fixture")
        subprocess.run([compiler, "-std=c++17", "-O2", "-I", str(SOURCE / "include"),
                        str(fixture), "-o", str(cls.exe)], check=True)

    def test_takeover_retires_replay_pauses_and_preserves_world(self):
        subprocess.run([str(self.exe), "0"], check=True)

    def test_only_loaded_safe_frame_can_be_taken_over(self):
        subprocess.run([str(self.exe), "1"], check=True)

    def test_plain_stop_does_not_block_card_or_pause(self):
        subprocess.run([str(self.exe), "2"], check=True)

    def test_watch_stop_leaves_borrowed_race_reader_owned(self):
        subprocess.run([str(self.exe), "3"], check=True)

    def test_modern_menu_a_takes_over_x_still_stops(self):
        menu = (SOURCE / "src/menu.cpp").read_text(encoding="utf-8")
        finish_watch = function(menu, "bool finishWatch(Menu *menu, int count)")
        self.assertIn("if (worldReplay) mSel = TARGET_ROW;", finish_watch)
        self.assertLess(finish_watch.index("mSel = TARGET_ROW"), finish_watch.index("menu->hide()"))
        activate = function(menu, "void activate(Menu *menu)")
        self.assertIn("if (GhostWorldRuntime::takeOver())", activate)
        self.assertIn('Ghost::stopObserver(); menu->toast("Replay stopped");', menu)
        self.assertIn('SUSAMUNE_GLYPH_A " Take over    " SUSAMUNE_GLYPH_X " Stop replay"', menu)


if __name__ == "__main__":
    unittest.main()
