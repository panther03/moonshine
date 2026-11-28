"""Exercise the accepted Stageloader result and the prior route PB used by its HUD."""
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest

from test_nested_menu_focus import function

ROOT = Path(__file__).resolve().parents[1]

SUPPORT = r"""
StageLoaderRuntime sRuntime;
StageLoaderQueues sQueues;
PlaylistState sPlaylist;
SusamuneStagePlaylistsCfg localCfg;
#define PLAYLIST_CFG_PTR (&localCfg)
constexpr unsigned kPlaylistRegion = 2;
bool sPlaylistsAvailable, sPlaylistSavePending;
void publishPlaylistSave(int) {}
void clearShinePublishLatch() {}
struct Mario { unsigned mState; } mario, *gpMarioOriginal = &mario;
struct Settings { bool getBool(int) { return true; } unsigned get(int) { return 0; } } gSettings;
enum { SETTING_STREAK_AUTO_RESET, SETTING_STREAK_FAILURE_DURATION };
namespace ILing { bool sameEpisodeShine(int,int) { return false; } u8 rejectionCause() { return 1; } }
"""

SCENARIOS = r"""
int main() {
    using namespace StageLoader;
    u32 now, prior;
    bool gold;
    constexpr u32 none = SUSAMUNE_STAGE_PLAYLIST_BEST_UNSET;
    const auto start = [](unsigned count, unsigned best, unsigned id) {
        resetSession();
        sRuntime.activeCount = count;
        sRuntime.priorPlaylistBestQf = best;
        sRuntime.activePlaylistId = id;
        sRuntime.activePlaylistHash = sPlaylist.current.key = 42;
        sRuntime.playlistPbEligible = 1;
        sRuntime.state = STATE_RUNNING;
        sPlaylistsAvailable = sPlaylist.extras = true;
        if (id < SUSAMUNE_STAGE_PLAYLIST_TOTAL_COUNT) {
            localCfg.contentHashes[id] = 42;
            localCfg.bestQf[kPlaylistRegion][id] = best;
        }
        for (unsigned i = 0; i < count; ++i) sQueues.active[i] = i + 2;
    };
    const auto seedPrior = [](unsigned key) {
        auto &s = sPlaylist.mailbox.splits;
        s = {}; s.key = key; s.count = 2; s.qf[0] = 50; s.qf[1] = 150;
        s.checksum = SusamunePlaylistSplitChecksum(&s);
        acceptPlaylistSplits();
    };

    // Retries count towards route time, and only an accepted item advances the split.
    for (unsigned id : {0u, 6u}) {
        start(2, 150, id); seedPrior(42);
        assert(!shineDelta(now, prior, gold));
        observeQf(11);
        sRuntime.lastObservedQf = -1;
        onILResult(2, 30, true);
        assert(shineDelta(now, prior, gold) && now == 41 && prior == 50 && !gold);
        onILResult(2, 99, true);
        assert(shineDelta(now, prior, gold) && now == 41 && sRuntime.activeIndex == 1);
        sRuntime.state = STATE_RUNNING; sRuntime.lastObservedQf = -1;
        onILResult(3, 90, true);
        assert(localCfg.bestQf[kPlaylistRegion][id] == 131);
        assert(shineDelta(now, prior, gold) && now == 131 && prior == 150 && gold);
        cancel();
        assert(!shineDelta(now, prior, gold));
    }

    // Missing and stale split files stay neutral; legacy total-only records still compare at the finish.
    start(2, 150, 0); seedPrior(14); onILResult(2, 100, true);
    assert(shineDelta(now, prior, gold) && now == 100 && prior == none && !gold);
    sRuntime.state = STATE_RUNNING; sRuntime.lastObservedQf = -1;
    onILResult(3, 50, true);
    assert(shineDelta(now, prior, gold) && now == prior && !gold);
    start(1, none, 255); onILResult(2, 73, true);
    assert(shineDelta(now, prior, gold) && prior == none && !gold);
    sRuntime.displayFrames = 0;
    assert(!shineDelta(now, prior, gold));

    start(2, 150, 0); onILResult(3, 33, true);
    assert(!shineDelta(now, prior, gold));
    start(2, 150, 0); onILResult(2, 33, false);
    assert(!shineDelta(now, prior, gold));
    sRuntime.state = STATE_RUNNING; onILResult(2, 99, true);
    assert(!shineDelta(now, prior, gold));
    start(1, 150, 0); sRuntime.mode = MODE_STREAKING; onILResult(2, 75, true);
    assert(!shineDelta(now, prior, gold));

    // Crossing the full unsigned QF range cannot turn a slower result into a gold.
    start(1, 50, 0); sRuntime.totalObservedActiveQf = 0x80000000ull;
    onILResult(2, 47, true);
    assert(shineDelta(now, prior, gold) && now == 0x8000002fu && prior == 50 && !gold);
    start(1, 50, 0); sRuntime.totalObservedActiveQf = 0x100000000ull;
    onILResult(2, 47, true);
    assert(!shineDelta(now, prior, gold));
}
"""


class ShineDeltaTests(unittest.TestCase):
    def test_real_playlist_results_and_pb_history(self):
        compiler = shutil.which("g++")
        if not compiler:
            self.skipTest("Host C++ compiler required")
        source = (ROOT / "src/stage_loader.cpp").read_text()
        parts = ["#include <cassert>\n#include <cstring>\n#include <initializer_list>\n#undef NULL",
                 '#include "susamune/stage_loader.hxx"\n#include "susamune/stage_playlist_extra.h"',
                 "enum { kQueueActionBytes=15, kRetryDelayFrames=90, kResultDisplayFrames=240, "
                 "kMarioWinDemoState=0x1302, kInvalidPlaylistId=255, PLAYLIST_SAVE_BEST=3 };"]
        for tag, name in (("enum","SessionState"),("enum","Outcome"),("enum","ModalState"),
                          ("struct","StageLoaderRuntime"),("struct","StageLoaderQueues"),("struct","PlaylistState")):
            parts.append(re.search(r"^" + tag + " " + name + r" \{.*?^\};", source, re.M | re.S).group())
        parts.append(SUPPORT)
        for sig in ("bool actionAt(", "void incrementSaturated(", "void addSaturated(", "void observeQf(",
                    "int expectedStartEntry(", "int expectedResultEntry(", "void resetSession(",
                    "void acceptPlaylistSplits(", "void queueFailure(", "void finishPlaylistBest() {",
                    "void queueSuccess("):
            parts.append(function(source, sig))
        parts.append("namespace StageLoader {")
        for sig in ("void invalidatePlaylistBest(", "void onILResult(", "void cancel()", "bool shineDelta("):
            parts.append(function(source, sig))
        parts.extend(("}", SCENARIOS))
        with tempfile.TemporaryDirectory(prefix="moonshine-stage-delta-") as folder:
            fixture = Path(folder) / "test.cpp"
            exe = fixture.with_suffix(".exe")
            fixture.write_text("\n".join(parts), encoding="utf-8")
            subprocess.run([compiler, "-std=c++17", "-O2", "-I", str(ROOT / "include"), str(fixture),
                            "-o", str(exe)], check=True)
            subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    unittest.main()

