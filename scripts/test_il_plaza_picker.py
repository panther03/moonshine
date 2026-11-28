"""Exercise the IL row's real controller dispatch and physical one-edge picker."""
import ctypes
import os
from pathlib import Path
import subprocess
import tempfile
import unittest
from test_ghost_tas_clock import function

ROOT=Path(__file__).resolve().parents[1]
A,B,X,Y,Z,START=0x100,0x200,0x400,0x800,0x10,0x1000

class PlazaPickerTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        tmp=tempfile.TemporaryDirectory(prefix="moonshine-plaza-picker-")
        cls.addClassCleanup(tmp.cleanup)
        d=Path(tmp.name)
        menu=(ROOT/"src/menu.cpp").read_text()
        tab=menu[menu.index("class ILingTab"):menu.index("class GhostsTab")]
        raw=(ROOT/"include/susamune/raw_prompt_input.hxx").read_text()
        raw=function(raw,"class RawPromptInput")+ ";"
        modal=function(tab,"if (mChoosingEpisode) {")
        actions=tab[tab.index("        if (rapid & TMarioGamePad::A) {\n            if (isOption())"):tab.index("        } else if (!isOption() && (rapid & TMarioGamePad::Y))")]
        code=r"""
typedef unsigned short u16; typedef unsigned u32;
struct JUTGamePad{
 enum {A=0x100,B=0x200,X=0x400,Y=0x800,Z=0x10,START=0x1000};
 struct Pad {u16 mButton;};static Pad mPadStatus[1];
};
JUTGamePad::Pad JUTGamePad::mPadStatus[1];
struct TMarioGamePad:JUTGamePad{enum{CSTICK_UP=0x10000,CSTICK_DOWN=0x20000};};
int wrap(int i,int n){return (i+n)%n;}
namespace ILing {
 int location=0,episode=0;
 bool choosesPlazaState(int e){return e==1;}
 bool canChooseEpisode(int e){return e==3;}
 int startChoiceCount(int e){return e==1?11:e==2?3:0;}
 int startChoice(int){return location;}int selectedEpisode(int){return episode;}
 void setStartChoice(int,int v){location=v;}void setEpisode(int,int v){episode=v;}
 int pbQf(int){return 0;}
}
namespace StageLoader{bool running=false;bool active(){return running;}}
namespace WarpWheel{unsigned launches=0;bool requestExplicitILStart(int){++launches;return true;}}
struct Menu {int warnings=0;unsigned nav=0;void hide(){}void toast(const char*){++warnings;}unsigned navigationInput(TMarioGamePad*){return nav;}} ui;
struct {bool editing(){return false;}}gCreationExtras;
"""
        code += raw+ r"""
struct Tab {
 enum { START_LOCATION=0x80 };
 bool mChoosingEpisode=false,mConfirmDelete=false,mEditingName=false,mShowingStats=false,mPbPage=false;
 int mSel=1,mEpisodeChoice=0;
 RawPromptInput mPromptInput;
 bool isOption()const{return mSel==0;}int selectedEntry()const{return mSel;}
 void activateOption(Menu*,int){}
"""
        for signature in ('static bool hasEpisodePicker(', 'static bool plazaPickers(', 'static int pickerValue(', 'static bool canChooseStart(', 'bool grabsInput() const override', 'bool suppressesBinds() const override'):
            code+=function(tab,signature).replace(' override','')+'\n'
        code+="void update(Menu*menu,TMarioGamePad*pad,unsigned rapid){\n"+modal+'\n'+actions+'\n}\n}\n};\n'
        code+=r"""
Tab test;unsigned previous=0,closed=0;
extern "C" __declspec(dllexport) void reset(unsigned row){
 test=Tab{};test.mSel=row;ILing::location=ILing::episode=0;
 JUTGamePad::mPadStatus[0].mButton=0;previous=closed=WarpWheel::launches=ui.warnings=0;StageLoader::running=false;
}
extern "C" __declspec(dllexport) void frame(unsigned held,unsigned nav,int customStartToggle){
 JUTGamePad::mPadStatus[0].mButton=held;unsigned pressed=held&~previous;previous=held;ui.nav=nav;TMarioGamePad pad;
 if(customStartToggle && !test.grabsInput() && pressed==JUTGamePad::START){++closed;return;}
 test.update(&ui,&pad,pressed|nav);
}
extern "C" __declspec(dllexport) unsigned get(unsigned i){
 unsigned fields[]={test.mChoosingEpisode,(unsigned)test.mEpisodeChoice,(unsigned)ILing::location,(unsigned)ILing::episode,WarpWheel::launches,closed,static_cast<unsigned>(ui.warnings)};
 return fields[i];
}
extern "C" __declspec(dllexport) void lock(){StageLoader::running=true;}
"""
        cpp=d/"test.cpp";cpp.write_text(code)
        dll=d/"test.dll";cc=Path("C:/msys64/mingw64/bin/g++.exe")
        subprocess.run([str(cc),"-std=c++17","-O2","-shared","-static",str(cpp),"-o",str(dll)],check=True,env={**os.environ,"PATH":str(cc.parent)+";"+os.environ['PATH']})
        cls.dll=ctypes.CDLL(str(dll))
        import _ctypes
        cls.addClassCleanup(_ctypes.FreeLibrary,cls.dll._handle)

    def frame(self,key=0,nav=0,close=1):
        self.dll.frame(key,nav,close)

    def test_plaza_separate_inputs_and_single_confirmation(self):
        self.dll.reset(1);self.frame(START)
        self.assertEqual((self.dll.get(0),self.dll.get(1),self.dll.get(5)),(1,0x80,0))
        self.frame(START);self.frame(START);self.assertEqual(self.dll.get(0),1)
        self.frame();self.frame(nav=0x20000);self.frame(A);self.frame(A)
        self.assertEqual((self.dll.get(0),self.dll.get(2),self.dll.get(3),self.dll.get(4)),(0,1,0,0))
        self.frame();self.frame(Z);self.assertEqual(self.dll.get(1),0)
        self.frame(Z);self.frame();self.frame(nav=0x20000);self.frame(A);self.frame(A)
        self.assertEqual((self.dll.get(2),self.dll.get(3),self.dll.get(4)),(1,1,0))
        self.frame();self.frame(A);self.assertEqual(self.dll.get(4),1)

    def test_switch_and_back_dont_launch_or_commit_pending_choice(self):
        self.dll.reset(1);self.frame(START);self.frame();self.frame(nav=0x20000)
        self.frame(Z);self.frame(Z);self.assertEqual(self.dll.get(1),0)
        self.frame();self.frame(START);self.assertEqual(self.dll.get(1),0x80)
        self.frame();self.frame(B);self.frame(B)
        self.assertEqual((self.dll.get(0),self.dll.get(2),self.dll.get(3),self.dll.get(4)),(0,0,0,0))

    def test_other_rows_leave_start_available_and_keep_their_z_and_a_behavior(self):
        for row,expected in ((2,0x80),(3,0),(4,None),(0,None)):
            with self.subTest(row=row):
                self.dll.reset(row);self.frame(START);self.assertEqual(self.dll.get(5),1)
                self.frame();self.frame(Z)
                self.assertEqual(self.dll.get(0),int(expected is not None))
                if expected is not None:self.assertEqual(self.dll.get(1),expected)
        self.dll.reset(1);self.dll.lock();self.frame(START)
        self.assertEqual((self.dll.get(6),self.dll.get(0)),(1,0))
        self.frame();self.frame(Z);self.assertEqual((self.dll.get(6),self.dll.get(4)),(2,0))

if __name__=="__main__":unittest.main()
