#!/usr/bin/env python3
"""Host contracts for rollout/dust feedback and the airgrab QFT event."""

from __future__ import annotations

import ctypes
from pathlib import Path
import subprocess
import tempfile
import re
import unittest


ROOT = Path(__file__).resolve().parents[1]
MOVEMENT = ROOT / "src" / "movement_display.cpp"
MAIN = ROOT / "src" / "main.cpp"
MENU = ROOT / "src" / "menu.cpp"
SAVESTATE = ROOT / "src" / "savestate.cpp"
QFT = ROOT / "src" / "qft_timer.cpp"
SETTINGS = ROOT / "include" / "susamune" / "settings_list.h"
DESCS = ROOT / "src" / "settings_descs.inc"


def function(source: str, signature: str) -> str:
    match = re.search(signature + r"\s*\{", source)
    if match is None:
        raise AssertionError(f"function not found: {signature}")
    start = match.end() - 1
    depth = 0
    for end in range(start, len(source)):
        if source[end] == "{":
            depth += 1
        elif source[end] == "}":
            depth -= 1
            if depth == 0:
                return source[start : end + 1]
    raise AssertionError(f"unterminated function: {signature}")


class MovementDisplayContracts(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.source = MOVEMENT.read_text(encoding="utf-8")

    def test_retail_update_is_bracketed_once(self) -> None:
        main = MAIN.read_text(encoding="utf-8")
        before = "MovementDisplay::beforeDirect(marioActive);"
        direct = "state = director->direct();"
        after = "MovementDisplay::afterDirect(marioActive);"
        self.assertEqual(main.count(before), 1)
        self.assertEqual(main.count(after), 1)
        self.assertEqual(main[main.index(before):main.index(after)].count(direct), 1)

    def test_transition_edges_use_both_status_views(self) -> None:
        before = function(self.source, r"void beforeDirect\(bool active\)")
        after = function(self.source, r"void afterDirect\(bool active\)")
        self.assertIn("sStateBefore = sMario->mState;", before)
        self.assertIn("const u32 previous = sMario->mPrevState;", after)
        self.assertRegex(
            after,
            r"sStateBefore != TMario::STATE_DIVESLIDE\s*&&\s*"
            r"previous == TMario::STATE_DIVE\s*&&\s*"
            r"state == TMario::STATE_DIVESLIDE",
        )
        self.assertRegex(
            after,
            r"sStateBefore != TMario::STATE_DIVEJUMP\s*&&\s*"
            r"previous == TMario::STATE_DIVESLIDE\s*&&\s*"
            r"state == TMario::STATE_DIVEJUMP",
        )
        self.assertIn("sStateBefore == TMario::STATE_DIVE", after)

    def test_rollout_counts_physical_a_from_one_through_five(self) -> None:
        before = function(self.source, r"void beforeDirect\(bool active\)")
        after = function(self.source, r"void afterDirect\(bool active\)")
        raw_a = function(self.source, r"bool rawAHeld\(\)")
        self.assertIn("JUTGamePad::mPadStatus[0].mButton", raw_a)
        self.assertIn("JUTGamePad::A", raw_a)
        self.assertIn("sRolloutFrames = 1;", after)
        self.assertIn("sRolloutFrames < 5", before)
        self.assertIn("sRolloutFrames == 5", before)
        self.assertIn('"1f\\0" "2f\\0" "3f\\0" "4f\\0" "5f"', self.source)

    def test_dust_is_one_based_and_late_after_six(self) -> None:
        before = function(self.source, r"void beforeDirect\(bool active\)")
        after = function(self.source, r"void afterDirect\(bool active\)")
        self.assertIn("sGroundFrames = 0;", after)
        self.assertIn("sGroundFrames < 7", before)
        self.assertIn("sGroundFrames++;", before)
        self.assertIn("landedThisDirect ? 1 : sGroundFrames", after)
        self.assertIn("frames > 6 ? 7 : frames", after)
        self.assertIn("dustEnabled() && dryLanding", after)
        self.assertIn("sGroundTracking || landedThisDirect", after)
        self.assertIn("wallkickDisplayLabel(sPopupResult - 1)", self.source)

    def test_dust_ignores_water_slides(self) -> None:
        water = function(self.source, r"bool isWaterSlide\(const TMario \*mario\)")
        before = function(self.source, r"void beforeDirect\(bool active\)")
        after = function(self.source, r"void afterDirect\(bool active\)")
        self.assertIn("mario->mState == TMario::STATE_DIVESLIDE", water)
        self.assertIn("mario->mSubState == 1", water)
        self.assertIn("mAttributes.mLeftRecentWater", water)
        self.assertIn("mAttributes.mIsWater", water)
        self.assertIn("mAttributes.mIsShallowWater", water)
        self.assertIn("mFloorTriangle", water)
        self.assertIn("floor->isWaterSlip()", water)
        self.assertNotIn("floor->mType", water)
        self.assertIn("if (isWaterSlide(sMario)) sGroundDry = false;", before)
        self.assertIn("sGroundDry = !isWaterSlide(sMario);", after)
        self.assertIn("isWaterSlide(sMario)", after)
        self.assertIn("dustEnabled() && dryLanding", after)

    def test_dust_popup_survives_until_rollout_result_is_ready(self) -> None:
        show = function(self.source, r"void showPopup\(u8 kind, u8 result\)")
        tick = function(self.source, r"void tickPopup\(\)")
        self.assertIn("sPopupKind != kind", show)
        self.assertIn("sPendingKind = kind;", show)
        self.assertIn("sPendingResult = result;", show)
        self.assertIn("sPopupKind = sPendingKind;", tick)
        self.assertIn("sPopupFrames = kPopupFrames;", tick)

    def test_stage_and_savestate_resets_are_wired(self) -> None:
        main = MAIN.read_text(encoding="utf-8")
        savestate = SAVESTATE.read_text(encoding="utf-8")
        menu = MENU.read_text(encoding="utf-8")
        self.assertEqual(main.count("MovementDisplay::onStageSetup();"), 1)
        self.assertEqual(
            savestate.count("MovementDisplay::onSavestateLoaded();"), 1
        )
        self.assertEqual(menu.count("MovementDisplay::draw(this);"), 1)

    def test_rollout_and_dust_use_independent_creation_styles(self) -> None:
        creation = (ROOT / "src" / "creation_extras.cpp").read_text(
            encoding="utf-8"
        )
        header = (ROOT / "include/susamune/creation_extras.hxx").read_text(
            encoding="utf-8"
        )
        draw = function(self.source, r"void draw\(Menu \*menu\)")
        self.assertIn("drawRolloutDisplay(menu, text, sPopupResult - 1)", draw)
        self.assertIn("drawDustDisplay(menu, text, sPopupResult - 1)", draw)
        for symbol in (
            "beginRolloutEditor",
            "beginDustEditor",
            "drawRolloutDisplay",
            "drawDustDisplay",
            "mRolloutStyle",
            "mDustStyle",
        ):
            self.assertIn(symbol, header)
            self.assertIn(symbol, creation)
        self.assertIn("SUSAMUNE_ROLLOUT_STYLE_COLOR_COUNT", creation)
        self.assertIn("SUSAMUNE_DUST_STYLE_COLOR_COUNT", creation)



class SwimJumpTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.folder = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.folder.cleanup)
        source = Path(cls.folder.name) / "swim.cpp"
        production = "\n".join(line for line in MOVEMENT.read_text(encoding="utf-8").splitlines()
                                 if not line.startswith("#include"))
        source.write_text("""
using u32=unsigned;using u8=unsigned char;
struct Menu{} menu;
unsigned swimDraws, dustDraws; int swimColor; bool swimOn=true;
struct JUTGamePad { enum {A=256}; struct Pad {unsigned mButton;}; static Pad mPadStatus[1]; };
JUTGamePad::Pad JUTGamePad::mPadStatus[1];
struct TBGCheckData { bool isWaterSlip() const {return false;} };
struct TMario {
    enum {STATE_JUMP=0x02000880,STATE_WATERBORN=0x2000,STATE_DIVE=3,STATE_DIVEJUMP=4,STATE_DIVESLIDE=5};
    unsigned mState,mPrevState,mSubState,mHealth;
    struct {bool mHasFludd,mIsWater,mIsShallowWater,mLeftRecentWater;} mAttributes;
    struct {float y;} mTranslation;
    float mWaterHeight;
    const TBGCheckData*mFloorTriangle;
    struct {struct {float get()const{return 28.f;}}mCanJumpDepth;}mSwimParams;
} mario,*gpMarioOriginal=&mario;
enum {SETTING_ROLLOUT_DISPLAY,SETTING_DUST_DISPLAY,SETTING_SWIM_DISPLAY};
struct Settings {bool getBool(int) const {return false;} bool overlayEnabled(int id) const {return swimOn && id==SETTING_SWIM_DISPLAY;}}gSettings;
struct CreationExtras{
 void drawRolloutDisplay(Menu*,const char*,int){}
 void drawDustDisplay(Menu*,const char*,int){++dustDraws;}
 void drawSwimDisplay(Menu*,const char*,int color){++swimDraws;swimColor=color;}
}gCreationExtras;
namespace PackedText{const char*at(const char*p,unsigned){return p;}}
const char*wallkickDisplayLabel(unsigned){return "";}
int snprintf(char *,unsigned,const char *,...){return 0;}
extern "C" { int _fltused; }
""" + production + """
#define API extern "C" __declspec(dllexport)
API void reset(){mario={};mario.mHealth=8;mario.mWaterHeight=100;swimOn=true;swimDraws=dustDraws=0;swimColor=-1;MovementDisplay::onStageSetup();}
API unsigned tick(unsigned y,unsigned fludd,unsigned jump,unsigned active){
 mario.mState=jump==3?TMario::STATE_JUMP:0x24d7;mario.mTranslation.y=float(y);mario.mAttributes.mHasFludd=fludd!=0;
 MovementDisplay::beforeDirect(active!=0);
 if(jump==4)mario.mTranslation.y=73.0f;
 if(jump==1||jump==2||jump==4){mario.mPrevState=mario.mState;mario.mState=jump==2?0x888:TMario::STATE_JUMP;}
 MovementDisplay::afterDirect(active!=0);
 return MovementDisplay::sPopupKind==MovementDisplay::POPUP_SWIM_JUMP?MovementDisplay::sPopupResult:0;
}
API void toggle(unsigned enabled){swimOn=enabled!=0;}
API void resetStage(){MovementDisplay::onStageSetup();}
API void restoreState(){MovementDisplay::onSavestateLoaded();}
API int draw(){MovementDisplay::draw(&menu);return swimDraws&&!dustDraws?swimColor:-1;}
API unsigned popupFrames(){return MovementDisplay::sPopupFrames;}
""", encoding="ascii")
        dll=source.with_suffix(".dll")
        subprocess.run([str(ROOT/"toolchain/clang++.exe"),"--target=x86_64-pc-windows-msvc",
                        "-shared","-nostdlib","-fuse-ld=lld","-Wl,/noentry","-O2",
                        str(source),"-o",str(dll)],check=True)
        cls.game=ctypes.CDLL(str(dll))
        cls.addClassCleanup(lambda: ctypes.windll.kernel32.FreeLibrary(ctypes.c_void_p(cls.game._handle)))

    def setUp(self):
        self.game.reset()

    def test_first_eligible_frame_and_late_jump(self):
        self.assertEqual(self.game.tick(73,0,1,1),1)
        self.game.reset()
        for _ in range(4):
            self.assertEqual(self.game.tick(73,0,0,1),0)
        self.assertEqual(self.game.tick(73,0,1,1),5)

    def test_both_equipment_states_show_the_ordinary_jump_but_skip_the_powered_exit(self):
        for equipped in (0, 1):
            with self.subTest(equipped=equipped):
                self.game.reset()
                self.assertEqual(self.game.tick(90,equipped,2,1),0)
                self.assertEqual(self.game.draw(),-1)
                self.game.reset()
                self.assertEqual(self.game.tick(90,equipped,0,1),0)
                self.assertEqual(self.game.tick(90,equipped,1,1),2)
                self.assertEqual(self.game.draw(),1)

    def test_crossing_the_surface_on_this_update_displays_first_frame(self):
        for _ in range(3): self.assertEqual(self.game.tick(72,1,0,1),0)
        # Retail can cross the depth threshold between the pre-direct sample and the input check.
        self.assertEqual(self.game.tick(72,1,4,1),1)
        self.assertEqual(self.game.draw(),0)
        before=self.game.popupFrames()
        self.game.tick(90,1,3,1)
        self.assertEqual(self.game.popupFrames(),before-1)

    def test_disabled_frozen_and_new_stage_clear_or_skip_tracking(self):
        self.game.toggle(0)
        self.assertEqual(self.game.tick(90,1,1,1),0)
        self.game.toggle(1)
        for _ in range(4): self.assertEqual(self.game.tick(90,1,0,0),0)
        self.assertEqual(self.game.tick(90,1,1,1),1)
        for reset in (self.game.resetStage,self.game.restoreState):
            self.game.tick(90,1,0,1)
            reset()
            self.assertEqual(self.game.tick(90,1,1,1),1)

class AirgrabFreezeContracts(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.source = QFT.read_text(encoding="utf-8")

    def test_airgrab_is_only_the_failed_grab_status(self) -> None:
        match = re.search(
            r"kAirgrabStatuses\[\]\s*=\s*\{([^}]*)\}", self.source
        )
        self.assertIsNotNone(match)
        values = re.findall(r"0x([0-9A-Fa-f]+)u", match.group(1))
        self.assertEqual(values, ["00000384"])
        self.assertEqual(self.source.count("SETTING_TIMER_FREEZE_AIRGRAB"), 1)
        self.assertIn(
            "STATUS(SETTING_TIMER_FREEZE_AIRGRAB, kAirgrabStatuses)",
            self.source,
        )

    def test_generated_status_cave_has_worst_case_capacity(self) -> None:
        arrays: dict[str, list[int]] = {}
        for name, body in re.findall(
            r"constexpr u32 (k\w+Statuses)\[\]\s*=\s*\{([^}]*)\};",
            self.source,
        ):
            arrays[name] = [
                int(value, 16)
                for value in re.findall(r"0x([0-9A-Fa-f]+)u", body)
            ]

        groups = re.findall(r"STATUS\([^,]+,\s*(k\w+Statuses)\)", self.source)
        self.assertIn("kAirgrabStatuses", groups)
        statuses = [status for group in groups for status in arrays[group]]
        compare_words = sum(1 if status < 0x10000 else 3 for status in statuses)
        # Every comparison after the first merges CR1 into CR0; six words call
        # the freezer, replay the displaced instruction, and branch back.
        required = compare_words + len(statuses) - 1 + 6
        capacity = int(
            re.search(r"kStatusCaveMax\s*=\s*(\d+)", self.source).group(1)
        )
        self.assertEqual(required, 49)
        self.assertGreaterEqual(capacity, required)

    def test_setting_is_appended_and_uses_existing_timer_defaults(self) -> None:
        settings = SETTINGS.read_text(encoding="utf-8")
        descs = DESCS.read_text(encoding="utf-8")
        self.assertRegex(
            settings,
            r"SETTING_DUST_DISPLAY[^\n]*\\\s*\n\s*"
            r"X\(SETTING_TIMER_FREEZE_AIRGRAB,",
        )
        self.assertIn(
            'SBOOL("Freeze: airgrab", 1, SETTING_CAT_TIMER)', descs
        )


if __name__ == "__main__":
    unittest.main()
