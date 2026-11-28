"""Exercise the PR99 HUD gates, real delta renderer and editor target bindings."""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile
import unittest

from test_native_timer_creation import function

ROOT = Path(__file__).resolve().parents[1]


class StageDeltaHudTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory(prefix="moonshine-stage-delta-")
        cls.addClassCleanup(cls.temp.cleanup)
        work = Path(cls.temp.name)
        splits = (ROOT / "src/split_stats.cpp").read_text(encoding="utf-8")
        extras = (ROOT / "src/creation_extras.cpp").read_text(encoding="utf-8")
        code = r'''
#include <cassert>
#include <cstdio>
#include <cstring>
#undef NULL
#define private public
#include "susamune/creation_extras.hxx"
#undef private
#include "susamune/settings.hxx"
#include "susamune/extra_hud_styles.h"
static MoonshineHudStyles hud;
#undef MOONSHINE_HUD_STYLES_LIVE
#define MOONSHINE_HUD_STYLES_LIVE (&hud)
const char *Settings::name(SettingId id) { return id == SETTING_SWIM_DISPLAY ? "Swim jump display" : "Stageloader delta"; }
namespace PackedText { const char *at(const char *text, int n) { while(n--) text+=strlen(text)+1; return text; } }
namespace JUtility { struct TColor { u8 r,g,b,a; TColor(u8 r,u8 g,u8 b,u8 a):r(r),g(g),b(b),a(a){} }; }
static char last[80];
static int boxes, visible, calls, textX, textY;
static u8 colour[3];
static u32 current, prior;
static bool gold, outcome;
struct Menu {
    bool shown() const { return visible; }
    void fillBox(int,int,int,int,JUtility::TColor) { ++boxes; }
    void drawText(const char *text,int x,int y,int,int,JUtility::TColor value) {
        std::strcpy(last,text); textX=x; textY=y; colour[0]=value.r;colour[1]=value.g;colour[2]=value.b; ++calls;
    }
    static int textWidth(const char *s,int size){return int(std::strlen(s))*size/2;}
};
namespace Creation {
int textWidth(const char *s,int size) { return Menu::textWidth(s,size); }
void drawTextBox(Menu *,const CreationStyle &style,const u8 (*rgb)[3],u16,const char *text,bool,u16) {
    std::strcpy(last,text); std::memcpy(colour,*rgb,3); textX=style.x;textY=style.y;++calls;
}
}
namespace StageLoader {
bool shineDelta(u32 &a,u32 &b,bool &c) { a=current;b=prior;c=gold;return outcome; }
}
'''
        code += splits[splits.index("enum OverlayColor {"):splits.index("struct RouteDesc")]
        code += function(splits,"formatDeltaMagnitude")
        code += "namespace SplitStats {\n" + "\n".join(function(splits,n) for n in (
            "overlayBrightness","drawPositiveDelta","drawStageDeltaText","drawStageDelta")) + "\n}\n"
        code += extras[extras.index("const char kWallkickNames"):extras.index("inline int clampi")]
        code += function(extras,"practiceDisplayName")
        code += r'''
void CreationEditor::begin(CreationStyle *style,u8 (*rgb)[3],u8 (*backup)[3],u16 slots,u16 targets,
                           const char *names,u16 caps,u16 *mask) {
    mEditing=true; mStyle=style; mTextRgb=rgb; mTextSlots=slots; mTargetSlots=targets;
    mTargetNames=names; mCapabilities=caps;
}
'''
        code += function(extras,"CreationExtras::beginOverlayEditor").replace(
            '__attribute__((section(".foxtrot.text"))) ', '')
        code += function(extras,"CreationExtras::beginPracticeDisplayEditor")
        code += r'''
int main(int argc,char **argv) {
    assert(argc == 2);
    Menu menu; MoonshineHudStylesInit(&hud); assert(MoonshineHudStylesValid(&hud));
    if (argv[1][0] == 'e') {
        CreationExtras controller{};
        for(unsigned i=0; i<2; ++i) {
            controller.mEditor.mEditing=false;
            controller.beginPracticeDisplayEditor(SUSAMUNE_PRACTICE_DISPLAY_COUNT+i);
            const auto &editor=controller.mEditor;
            assert(editor.mEditing && editor.mTextSlots==(i?4:7) && editor.mTargetSlots==editor.mTextSlots);
            assert(editor.mStyle==reinterpret_cast<CreationStyle*>(&hud.entries[i].x));
            assert(editor.mTextRgb==hud.entries[i].rgb && editor.mCapabilities==CreationEditor::CAP_ALL);
            editor.mStyle->x=400+i;
        }
        assert(hud.entries[0].x==400 && hud.entries[1].x==401);
        hud.entries[1].padding=17; assert(!MoonshineHudStylesValid(&hud));
        hud.entries[1].padding=255; assert(MoonshineHudStylesValid(&hud));
        return 0;
    }
    outcome=true; current=1200; prior=SUSAMUNE_STAGE_PLAYLIST_BEST_UNSET;
    SplitStats::drawStageDelta(&menu); assert(calls==0);
    hud.showStageDelta=1; visible=1; SplitStats::drawStageDelta(&menu); assert(calls==0);
    visible=0;outcome=false;SplitStats::drawStageDelta(&menu);assert(calls==0);
    outcome=true; SplitStats::drawStageDelta(&menu); assert(!std::strcmp(last,"--"));
    assert(!std::memcmp(colour,hud.entries[1].rgb[1],3));
    prior=current;SplitStats::drawStageDelta(&menu);assert(!std::strcmp(last,"0.000"));
    prior=1320;SplitStats::drawStageDelta(&menu);assert(!std::strcmp(last,"-1.001"));
    assert(!std::memcmp(colour,hud.entries[1].rgb[2],3));
    gold=true;SplitStats::drawStageDelta(&menu);assert(!std::memcmp(colour,hud.entries[1].rgb[3],3));
    hud.entries[1].x=299;hud.entries[1].y=207;hud.entries[1].rgb[0][0]=11;
    gold=false; prior=1080;boxes=0;SplitStats::drawStageDelta(&menu);
    assert(!std::strcmp(last,"1.001") && colour[0]==11 && boxes==3 && textX>299 && textY==207);
    current=0xfffffffeu;prior=0;SplitStats::drawStageDelta(&menu);
    unsigned long long ms=static_cast<unsigned long long>(current)*1001/120;
    char expected[40];std::snprintf(expected,sizeof(expected),"%llu:%02llu.%03llu",ms/60000,ms/1000%60,ms%1000);
    assert(!std::strcmp(last,expected));
    return 0;
}
'''
        src = work / "exercise.cpp"
        src.write_text(code, encoding="utf-8")
        cls.exe = work / "exercise.exe"
        compiler = shutil.which("g++") or "C:/msys64/mingw64/bin/g++.exe"
        env = dict(os.environ, PATH=str(Path(compiler).parent) + os.pathsep + os.environ["PATH"])
        subprocess.run([compiler,"-std=c++17","-O2","-static","-I",str(ROOT/"include"),
                        str(src),"-o",str(cls.exe)],env=env,check=True)

    def test_editor_points_at_the_distinct_swim_and_stage_styles(self):
        subprocess.run([self.exe,"editor"],check=True)

    def test_render_gate_colours_positive_sign_and_long_playlist_deltas(self):
        subprocess.run([self.exe,"delta"],check=True)


if __name__ == "__main__":
    unittest.main()
