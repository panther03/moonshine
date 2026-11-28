"""Run the production landing/GB observer through retail quarterframe calls."""

import ctypes as C
from pathlib import Path
import re
import subprocess
import tempfile
import unittest
from test_practice_tape import function_source

ROOT = Path(__file__).resolve().parents[1]
JUMP, DIVE, GROUND = 0x02000880, 0x0080088A, 0x0C400201
A, B = 0x100, 0x200


class MovementTimingTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        compiler = ROOT / "toolchain/clang++.exe"
        if not compiler.exists():
            raise unittest.SkipTest("Bundled Windows compiler required")
        cls.temp = tempfile.TemporaryDirectory(prefix="moonshine-movement-timing-")
        cls.addClassCleanup(cls.temp.cleanup)
        work = Path(cls.temp.name)
        source = (ROOT / "src/movement_timing_display.cpp").read_text(encoding="utf-8")
        tracking = source
        tracking = re.sub(r"^#include[^\n]*", "", tracking, flags=re.M)
        tracking = re.sub(r'asm\("[^"]+"\)', "", tracking)
        code = r'''
extern "C" int _fltused=0;
typedef unsigned char u8; typedef unsigned short u16; typedef unsigned u32;
namespace JDrama {struct TGraphics {};}
struct TMarioControllerWork { enum {A=0x100,B=0x200}; unsigned mFrameInput; };
struct TMario {
 void **vtable;
 enum {STATE_JUMP=0x02000880, STATE_AIRBORN=0x800,
       STATE_WATERBORN=0x2000, STATE_CUTSCENE=0x1000,
       STATE_WALLSLIDE=0x8a7,STATE_WALLJUMP=0x2000886,
       STATE_DIVE=0x80088a,STATE_DIVEJUMP=0x2000889,
       STATE_JUMPSPIN=0x890,STATE_JUMPSPINR=0x895,STATE_JUMPSPINL=0x896};
 unsigned mState,mPrevState;
 unsigned mActionState;unsigned short mSubStateTimer;const void *mFloorTriangle;
 bool currentFloorSlips;bool isSlipStart(){return currentFloorSlips;}
 struct {float x,y,z;} mTranslation,mSpeed;
 TMarioControllerWork *mControllerWork;
};
enum {SETTING_GB_SKIP_DISPLAY,SETTING_JUMP_DISPLAY,SETTING_WALLKICK_DISPLAY};
struct Settings {unsigned on[3]; bool getBool(int id) const{return on[id]!=0;}
 unsigned get(int id) const{return on[id];}} gSettings;
struct TMarDirector {enum{STATE_NORMAL=4};unsigned _260,mCurState,unk58;};
TMarDirector director,otherDirector;
TMarDirector *currentDirector;
namespace RetailInput {TMarDirector *stageDirector(){return currentDirector;}}
void DCStoreRange(void*,unsigned long long){}
TMarioControllerWork pad;
TMario mario[2];
TMario *gpMarioOriginal;
namespace GhostWorldRuntime {void movement(TMario*,unsigned){}}
namespace GhostSimulation {void observeMovement(TMario*,unsigned){}}
namespace GhostTrace {void movement(TMario*,unsigned){}}
namespace GhostComparisonNative {bool active;bool displaying(){return active;}}

extern "C" void *marioTimingVtable[9]={};
unsigned outputState,outputPressed,retailCalls,lastCue,swapOwner;
int slipMode;unsigned slipQueries;
extern "C" int retailSlipJumpMode(TMario*){++slipQueries;return slipMode;}
JDrama::TGraphics *lastGraphics;
extern "C" void retailMarioTimingPerform(TMario*m,unsigned cue,JDrama::TGraphics*g){
 ++retailCalls;lastCue=cue;lastGraphics=g;
 m->mState=outputState;pad.mFrameInput=outputPressed;
 m->mTranslation.y+=77;m->mSpeed.y-=123;
 if(swapOwner)gpMarioOriginal=&mario[1];
}
int (*snprintf)(char*,unsigned long long,const char*,...);
void *memcpy(void*d,const void*s,unsigned long long n){
 for(unsigned long long i=0;i<n;i++)((char*)d)[i]=((const char*)s)[i];return d;}
struct Menu{};
struct CreationStyle{int x,y;u8 scale,padding[3];};
struct SusamuneWallkickStyleCfg{int x,y;u8 scale,padding[3],rgb[7][3];};
char drawnText[80],drawnTexts[4][80];unsigned drawnColor,drawnDisplay,drawnMask,drawnColors[4];
struct CreationExtras{
 void drawPracticeDisplay(Menu*,const char*text,unsigned display,int color){
  unsigned i=0;while(text[i]){drawnText[i]=drawnTexts[display][i]=text[i];++i;}
  drawnText[i]=drawnTexts[display][i]=0;
  drawnColor=color;drawnDisplay=display;drawnColors[display]=color;drawnMask|=1u<<display;}
 void drawWallkickDisplay(Menu*m,const char*text,unsigned color){
  drawPracticeDisplay(m,text,3,color);}
} gCreationExtras;
namespace JapaneseUi {using TextBuffer=char[128]; const char *text(const char*s, TextBuffer&){return s;}}
enum {SUSAMUNE_PRACTICE_DISPLAY_GB,SUSAMUNE_PRACTICE_DISPLAY_JUMP,SUSAMUNE_PRACTICE_DISPLAY_BUTTSLIDE,SUSAMUNE_PRACTICE_DISPLAY_COUNT};
enum {MOONSHINE_HUD_SWIM,MOONSHINE_HUD_STAGE_DELTA};
'''
        extras = ROOT / "src/creation_extras.cpp"
        extras_source = extras.read_text(encoding="utf-8")
        for pool in ("kGbTimingNames", "kButtslideNames", "kWallkickNames"):
            code += re.search(rf"const char {pool}\[\]\s*=\s*[^;]+;", extras_source).group() + "\n"
        code += "namespace PackedText {" + function_source(
            ROOT / "src/packed_text.cpp", "const char *at(") + "}\n"
        code += function_source(extras, "void formatPracticeDisplay(") + "\n"
        code += function_source(extras, "const char *wallkickDisplayLabel(") + "\n"
        code += tracking
        code += re.sub(r"^#include[^\n]*", "",
                       (ROOT / "src/wallkick_display.cpp").read_text(encoding="utf-8"),
                       flags=re.M)
        code += r'''
#define API extern "C" __declspec(dllexport)
JDrama::TGraphics graphics;
API void init(){
 gSettings.on[0]=true;gSettings.on[1]=gSettings.on[2]=false;gpMarioOriginal=&mario[0];
 mario[0].vtable=marioTimingVtable;mario[1].vtable=marioTimingVtable;
 mario[0].mControllerWork=&pad;mario[1].mControllerWork=&pad;
 mario[0].mFloorTriangle=&director;mario[0].mState=0;slipMode=slipQueries=0;
 currentDirector=&director;director._260=1;director.mCurState=4;director.unk58=0;
 marioTimingVtable[8]=(void*)&retailMarioTimingPerform;
 MovementTimingDisplay::onStageSetup();retailCalls=0;swapOwner=0;
 WallkickDisplay::onStageSetup();
}
API void enable(unsigned gb,unsigned jump){gSettings.on[0]=gb;gSettings.on[1]=jump;}
API void loaded(){MovementTimingDisplay::onSavestateLoaded();}
API void setup(){MovementTimingDisplay::onStageSetup();}
API void tick(unsigned before,unsigned after,unsigned pressed,float y,float v,unsigned active){
 gpMarioOriginal->mState=before;gpMarioOriginal->mTranslation.y=y;gpMarioOriginal->mSpeed.y=v;
 MovementTimingDisplay::beforeDirect(active!=0);
 // As in retail, only the first quarterframe owns the controller edge.
 for(unsigned i=0;i<4;i++){
  if(active)++director.unk58;outputState=after;outputPressed=i?0:pressed;
  MovementTimingDisplay::perform(gpMarioOriginal,1,&graphics);
 }
 MovementTimingDisplay::afterDirect(active!=0);
}
API void landAtQuarter(unsigned quarter){
 MovementTimingDisplay::beforeDirect(true);gpMarioOriginal->mState=0x02000880;
 for(unsigned i=0;i<4;i++){
  ++director.unk58;outputState=i>=quarter?0x0C400201:0x02000880;outputPressed=0;
  MovementTimingDisplay::perform(gpMarioOriginal,1,&graphics);
 }
 MovementTimingDisplay::afterDirect(true);
}
API void jumpAtPhase(unsigned phase){
 MovementTimingDisplay::beforeDirect(true);gpMarioOriginal->mState=0x0C400201;
 for(unsigned i=0;i<4;i++){
  ++director.unk58;outputState=i>=phase?0x02000880:0x0C400201;
  outputPressed=i==phase?0x100:0;
  MovementTimingDisplay::perform(gpMarioOriginal,1,&graphics);
 }
 MovementTimingDisplay::afterDirect(true);
}
API void landAndJumpSameFrame(){
 MovementTimingDisplay::beforeDirect(true);gpMarioOriginal->mState=0x02000880;
 for(unsigned i=0;i<4;i++){
  ++director.unk58;outputState=i<2?0x0C400201:0x02000880;outputPressed=i==2?0x100:0;
  MovementTimingDisplay::perform(gpMarioOriginal,1,&graphics);
 }
 MovementTimingDisplay::afterDirect(true);
}
API void groundQuarters(unsigned count){
 MovementTimingDisplay::beforeDirect(true);gpMarioOriginal->mState=0x0C400201;
 for(unsigned i=0;i<count;i++){
  ++director.unk58;outputState=0x0C400201;outputPressed=0;
  MovementTimingDisplay::perform(gpMarioOriginal,1,&graphics);
 }
 MovementTimingDisplay::afterDirect(true);
}
API void ownerChangeDuringFrame(){
 MovementTimingDisplay::beforeDirect(true);swapOwner=1;
 MovementTimingDisplay::perform(gpMarioOriginal,1,&graphics);swapOwner=0;
 MovementTimingDisplay::afterDirect(true);
}
API void guardCase(unsigned which){
 MovementTimingDisplay::beforeDirect(true);
 if(which==0)currentDirector=&otherDirector;
 if(which==1)mario[0].vtable=0;
 if(which==2)director.mCurState=5;
 if(which==3)director._260=0;
 outputState=0x0080088A;outputPressed=0x200;
 MovementTimingDisplay::perform(&mario[0],which==4?8:1,&graphics);
 MovementTimingDisplay::afterDirect(true);
}
API unsigned drawCue(unsigned compare,unsigned who,unsigned cue,unsigned owner){
 GhostComparisonNative::active=compare;gpMarioOriginal=&mario[owner];
 unsigned before=retailCalls;
 MovementTimingDisplay::perform(&mario[who],cue,&graphics);
 return retailCalls==before?0:lastCue;
}
API unsigned shown(){return MovementTimingDisplay::sPopupFrames;}
API unsigned result(){return MovementTimingDisplay::sResult;}
API unsigned resultFrames(){return MovementTimingDisplay::sResultFrames;}
API unsigned jumpShown(){return MovementTimingDisplay::sJumpPopupFrames;}
API unsigned jumpFrames(){return MovementTimingDisplay::sJumpResultFrames;}
API unsigned delayQf(){return MovementTimingDisplay::sJumpDelayQf;}
API void setQf(unsigned qf){director.unk58=qf;}
API float y(){return MovementTimingDisplay::sResultY;}
API float v(){return MovementTimingDisplay::sResultV;}
API unsigned input(){return pad.mFrameInput;}
API unsigned calls(){return retailCalls;}
API unsigned cue(){return lastCue;}
API unsigned graphicsPassed(){return lastGraphics==&graphics;}
API void setFormatter(void*p){snprintf=(decltype(snprintf))p;}
API const char *drawResult(){
 Menu menu;drawnText[0]=0;drawnMask=0;
 for(unsigned i=0;i<3;i++)drawnTexts[i][0]=0;
 MovementTimingDisplay::draw(&menu);return drawnText;}
API const char *displayText(unsigned display){return drawnTexts[display];}
API unsigned displayColor(unsigned display){return drawnColors[display];}
API unsigned displayMask(){return drawnMask;}
API unsigned color(){return drawnColor;}
API unsigned display(){return drawnDisplay;}
API void conflictingHook(){marioTimingVtable[8]=0;MovementTimingDisplay::onStageSetup();}
API unsigned hookReady(){return MovementTimingDisplay::sHookReady;}
API unsigned slotUntouched(){return marioTimingVtable[8]==0;}
API unsigned slide(unsigned state,unsigned timer,unsigned mode,unsigned input){
 mario[0].mState=state;mario[0].mSubStateTimer=timer;mario[0].mActionState=input;slipMode=mode;
 mario[0].currentFloorSlips=(input&8)!=0;
 return MovementTimingDisplay::buttslideStatus();}
API unsigned slideChangedFloor(unsigned state,unsigned timer,unsigned mode,
                               unsigned oldInput,unsigned newSlippery){
 mario[0].mState=state;mario[0].mSubStateTimer=timer;
 mario[0].mActionState=oldInput;mario[0].currentFloorSlips=newSlippery;slipMode=mode;
 return MovementTimingDisplay::buttslideStatus();}
API void wallkick(){
 gSettings.on[2]=true;mario[0].mState=TMario::STATE_WALLSLIDE;
 WallkickDisplay::beforeDirect(true);
 mario[0].mState=TMario::STATE_WALLJUMP;mario[0].mPrevState=TMario::STATE_WALLSLIDE;
 WallkickDisplay::afterDirect(true);
}
API unsigned queries(){return slipQueries;}
API unsigned slideGuard(unsigned which){
 if(which==0)currentDirector=0;if(which==1)currentDirector=&otherDirector;
 if(which==2)director._260=0;if(which==3)director.mCurState=5;
 if(which==4)mario[0].vtable=0;if(which==5)gpMarioOriginal=&mario[1];
 if(which==6)mario[0].mFloorTriangle=0;
 return MovementTimingDisplay::buttslideStatus();}
'''
        menu = (ROOT / "src/menu.cpp").read_text(encoding="utf-8")
        draw_calls = menu.split("gCreationExtras.draw(this);", 1)[1].split(
            "MovementDisplay::draw(this);", 1)[0].replace("this", "&menu")
        code += 'API unsigned menuMovementDraw(){Menu menu;drawnMask=0;' + draw_calls + \
                'return drawnMask;}\n'
        # Execute the retail common handlers and their shared early jump path.
        # The remaining sliding movement is neutral in this decision fixture.
        code += r'''
typedef int BOOL;
enum{MARIO_STATUS_CATCH_STOP=0x8a6,MARIO_STATUS_JUMP=0x02000880};
struct RetailSlip {
 unsigned short mStatusTimer;unsigned mInput;int mode;bool jumped;
 int canSlipJump(){return mode;}void isForceSlip(){}
 int changePlayerJumping(int,int){jumped=true;return 1;}
 int changePlayerDropping(int,int){jumped=true;return 1;}
 int changePlayerStatus(int,int,bool){jumped=true;return 1;}
 int getSlideStopNormal(){return 0;}bool doSliding(int){return false;}
 void slippingBasic(int,int,int);BOOL slipForeCommon(int,int,int,int);BOOL slipBackCommon(int,int,int);
};
'''
        code += r'''

void RetailSlip::slippingBasic(int statusOnStop, int statusOnFall, int slipAnim)
{
	isForceSlip();
	if ((mInput & 0x2) && canSlipJump() == 1) {
		changePlayerStatus(MARIO_STATUS_JUMP, 0, false);
		return;
	}
}

BOOL RetailSlip::slipForeCommon(int arg0, int arg1, int arg2, int arg3)
{
	if (mStatusTimer > 20 && canSlipJump()) {
		if (mInput & 0x2)
			return changePlayerJumping(arg1, 0);
	} else {
		mStatusTimer++;
	}

	if (doSliding(getSlideStopNormal()))
		return changePlayerStatus(arg0, 0, false);

	slippingBasic(arg0, arg2, arg3);
	return 0;
}

BOOL RetailSlip::slipBackCommon(int arg0, int arg1, int arg2)
{
	if (mStatusTimer > 20) {
		if (!(mInput & 0x8) && (mInput & 0x2) && canSlipJump())
			return changePlayerDropping(MARIO_STATUS_CATCH_STOP, 0);
	} else {
		mStatusTimer++;
	}

	if (doSliding(getSlideStopNormal()))
		return changePlayerStatus(arg0, 0, false);

	slippingBasic(arg0, arg1, arg2);
	return 0;
}
'''
        code += r'''
API unsigned retailReady(unsigned back,unsigned timer,unsigned mode,unsigned input){
 RetailSlip r={(unsigned short)timer,input|2,(int)mode,false};
 if(back)r.slipBackCommon(0,0,0);else r.slipForeCommon(0,0,0,0);
 return r.jumped;
}
'''
        path = work / "fixture.cpp"
        path.write_text(code, encoding="ascii")
        dll = work / "fixture.dll"
        build = subprocess.run([str(compiler), "--target=x86_64-pc-windows-msvc", "-shared",
                                "-nostdlib", "-fno-builtin", "-fuse-ld=lld", "-Wl,/noentry", "-O2",
                                str(path), "-o", str(dll)], capture_output=True, text=True)
        if build.returncode:
            raise AssertionError(build.stderr)
        cls.lib = C.CDLL(str(dll))
        from _ctypes import FreeLibrary
        cls.addClassCleanup(FreeLibrary, cls.lib._handle)
        cls.lib.tick.argtypes = [C.c_uint, C.c_uint, C.c_uint,
                                C.c_float, C.c_float, C.c_uint]
        cls.lib.y.restype = cls.lib.v.restype = C.c_float
        cls.lib.drawResult.restype = C.c_char_p
        cls.lib.displayText.restype = C.c_char_p
        cls.lib.setFormatter.argtypes = [C.c_void_p]
        cls.crt = C.CDLL("msvcrt.dll")
        cls.lib.setFormatter(C.cast(cls.crt._snprintf, C.c_void_p))

    def setUp(self):
        self.lib.init()

    def test_watch_two_excludes_only_current_marios_model_entry(self):
        entry, calc_view = 0x200, 4
        for owner in (0, 1):
            self.assertEqual(self.lib.drawCue(1, owner, entry, owner), 0)
            self.assertEqual(self.lib.drawCue(1, owner, entry | calc_view, owner), calc_view)
            self.assertEqual(self.lib.drawCue(1, 1-owner, entry, owner), entry)
            self.assertEqual(self.lib.drawCue(0, owner, entry, owner), entry)

    def tick(self, before=JUMP, after=JUMP, pressed=0, y=404, v=6, active=True):
        self.lib.tick(before, after, pressed, y, v, active)

    def jump(self, frames):
        self.tick(GROUND, JUMP, A, 230, 38)
        for _ in range(frames - 1):
            self.tick()

    def combined_results(self):
        self.lib.enable(1, 3)
        self.lib.landAtQuarter(2)
        self.lib.jumpAtPhase(3)
        for _ in range(8):
            self.tick()
        self.tick(after=DIVE, pressed=B)

    def test_three_displays_render_concurrently_without_prefixes(self):
        self.combined_results()
        self.lib.slide(0x00840452, 21, 2, 0)
        self.lib.drawResult()
        self.assertEqual(self.lib.displayMask(), 7)
        self.assertEqual([self.lib.displayText(i) for i in range(3)],
                         [b"On time 9f Y404 V6.0", b"1f qf5", b"Ready"])
        self.assertEqual([self.lib.displayColor(i) for i in range(3)], [1, 0, 0])
        self.lib.slide(0x00840452, 20, 2, 0)
        self.lib.drawResult()
        self.assertEqual(self.lib.displayMask(), 7)
        self.assertEqual(self.lib.displayText(2), b"Waiting")
        self.assertEqual(self.lib.displayColor(2), 1)

    def test_new_jump_result_does_not_erase_or_change_gb_result(self):
        self.combined_results()
        self.lib.landAtQuarter(0)
        self.tick(GROUND, GROUND)
        self.tick(GROUND, GROUND)
        self.lib.jumpAtPhase(1)
        self.lib.drawResult()
        self.assertEqual(self.lib.displayMask(), 3)
        self.assertEqual(self.lib.displayText(0), b"On time 9f Y404 V6.0")
        self.assertEqual(self.lib.displayText(1), b"3f qf13")
        self.assertEqual((self.lib.shown(), self.lib.jumpShown()), (86, 90))

    def test_result_timeouts_are_independent_and_holds_freeze_both(self):
        self.combined_results()
        self.assertEqual((self.lib.shown(), self.lib.jumpShown()), (90, 81))
        for _ in range(300):
            self.tick(GROUND, GROUND, active=False)
        self.assertEqual((self.lib.shown(), self.lib.jumpShown()), (90, 81))
        for _ in range(81):
            self.tick(GROUND, GROUND)
        self.lib.drawResult()
        self.assertEqual((self.lib.shown(), self.lib.jumpShown()), (9, 0))
        self.assertEqual(self.lib.displayMask(), 1)
        for _ in range(9):
            self.tick(GROUND, GROUND)
        self.assertEqual(self.lib.drawResult(), b"")
        self.assertEqual(self.lib.displayMask(), 0)

    def test_toggles_clear_only_their_own_result_without_resurrection(self):
        for gb, jump, expected in ((0, 3, 6), (1, 2, 5), (1, 1, 3)):
            with self.subTest(gb=gb, jump=jump):
                self.lib.init()
                self.combined_results()
                self.lib.enable(gb, jump)
                self.tick(GROUND, GROUND)
                self.lib.slide(0x00840452, 21, 2, 0)
                self.lib.drawResult()
                self.assertEqual(self.lib.displayMask(), expected)
                self.lib.enable(1, 3)
                self.tick(GROUND, GROUND)
                self.lib.slide(0x00840452, 21, 2, 0)
                self.lib.drawResult()
                self.assertEqual(self.lib.displayMask(), expected | 4)

    def test_stage_and_state_load_clear_both_results(self):
        for reset in (self.lib.setup, self.lib.loaded):
            self.lib.init()
            self.combined_results()
            reset()
            self.assertEqual((self.lib.shown(), self.lib.jumpShown()), (0, 0))
            self.assertEqual(self.lib.drawResult(), b"")

    def test_gb_result_text_uses_shared_formatter_for_each_outcome(self):
        for frames, y, expected in (
            (8, 404, b"Early 8f Y404 V6.0"),
            (9, 404, b"On time 9f Y404 V6.0"),
            (10, 404, b"Late 10f Y404 V6.0"),
            (9, 405, b"Check jump 9f Y405 V6.0"),
            (270, 404, b"Late 255+f Y404 V6.0"),
        ):
            with self.subTest(frames=frames, y=y):
                self.lib.init()
                self.jump(frames)
                self.tick(after=DIVE, pressed=B, y=y)
                self.assertEqual(self.lib.drawResult(), expected)

    def test_ninth_completed_frame_uses_pre_dive_y_and_velocity(self):
        self.jump(9)
        self.tick(after=DIVE, pressed=B)
        self.assertEqual((self.lib.result(), self.lib.resultFrames()), (1, 9))
        self.assertEqual((self.lib.y(), self.lib.v()), (404, 6))
        self.assertEqual(self.lib.shown(), 90)
        self.assertEqual(self.lib.input(), 0)  # Later retail quarters cleared it.
        self.assertEqual(self.lib.calls(), 40)

    def test_early_and_late_frames(self):
        for frames, expected in ((1, 0), (8, 0), (10, 2), (22, 2), (270, 2)):
            with self.subTest(frames=frames):
                self.lib.init()
                self.jump(frames)
                self.tick(after=DIVE, pressed=B)
                self.assertEqual(self.lib.result(), expected)
                self.assertEqual(self.lib.resultFrames(), min(frames, 255))

    def test_nine_frames_alone_cannot_report_on_time(self):
        for y, v in ((403, 6), (405, 6), (404, 5.9), (404, 6.1),
                     (float("nan"), 6), (404, float("inf"))):
            with self.subTest(y=y, v=v):
                self.lib.init()
                self.jump(9)
                self.tick(after=DIVE, pressed=B, y=y, v=v)
                self.assertEqual(self.lib.result(), 3)

    def test_reference_tolerance_matches_display_precision(self):
        self.jump(9)
        self.tick(after=DIVE, pressed=B, y=403.75, v=6.02)
        self.assertEqual(self.lib.result(), 1)

    def test_menu_and_practice_holds_do_not_age_jump_or_popup(self):
        self.jump(8)
        for _ in range(300):
            self.tick(active=False)
        self.tick()
        self.tick(after=DIVE, pressed=B)
        self.assertEqual(self.lib.result(), 1)
        for _ in range(300):
            self.tick(active=False)
        self.assertEqual(self.lib.shown(), 90)
        for _ in range(90):
            self.tick(before=GROUND, after=GROUND)
        self.assertEqual(self.lib.shown(), 0)

    def test_untracked_airborne_start_cannot_invent_takeoff(self):
        for previous in (JUMP, 0x0000088C, 0x0000088B, 0x000024D7, 0x10001308):
            with self.subTest(previous=previous):
                self.lib.init()
                self.tick(previous, JUMP, A)
                self.tick(after=DIVE, pressed=B)
                self.assertEqual(self.lib.shown(), 0)

    def test_a_must_cause_a_grounded_single_jump_before_gb_can_track(self):
        for after, pressed in ((GROUND, A), (JUMP, 0), (0x02000881, A)):
            self.lib.init()
            self.tick(GROUND, after, pressed)
            for _ in range(8):
                self.tick()
            self.tick(after=DIVE, pressed=B)
            self.assertEqual(self.lib.shown(), 0)

    def test_diving_without_a_new_consumed_b_edge_does_not_report(self):
        self.jump(9)
        self.tick(after=DIVE, pressed=0)
        self.assertEqual(self.lib.shown(), 0)

    def test_landing_hover_and_other_jumps_end_gb_tracking(self):
        for next_state in (GROUND, 0x0000088B, 0x02000881, 0x00000890):
            with self.subTest(next_state=next_state):
                self.lib.init()
                self.jump(8)
                self.tick(after=next_state)
                self.tick(after=DIVE, pressed=B)
                self.assertEqual(self.lib.shown(), 0)

    def test_stage_state_and_owner_changes_discard_old_counter(self):
        for reset in (self.lib.setup, self.lib.loaded, self.lib.ownerChangeDuringFrame):
            self.lib.init()
            self.jump(9)
            reset()
            self.tick(after=DIVE, pressed=B)
            self.assertEqual(self.lib.shown(), 0)

    def test_disabled_display_cannot_resume_mid_jump(self):
        self.jump(8)
        self.lib.enable(0, 0)
        self.tick()
        self.lib.enable(1, 0)
        self.tick(after=DIVE, pressed=B)
        self.assertEqual(self.lib.shown(), 0)

    def test_jump_reports_exact_elapsed_quarters_for_same_frame_count(self):
        for landing in range(4):
            for phase in range(4):
                with self.subTest(landing=landing, phase=phase):
                    self.lib.init()
                    self.lib.enable(0, 1)
                    self.lib.landAtQuarter(landing)
                    self.lib.jumpAtPhase(phase)
                    self.assertEqual((self.lib.jumpShown(), self.lib.jumpFrames()), (90, 1))
                    self.assertEqual(self.lib.delayQf(), 4 - landing + phase)

    def test_jump_delay_is_independent_of_global_phase_and_wraps_safely(self):
        for base in (0, 1, 2, 3, 987654, 0xFFFFFFFC):
            self.lib.init()
            self.lib.enable(0, 1)
            self.lib.setQf(base)
            self.lib.landAtQuarter(3)
            self.lib.jumpAtPhase(0)
            self.assertEqual(self.lib.delayQf(), 1)
            self.assertEqual(self.lib.drawResult(), b"1f qf1")

    def test_same_rendered_frame_landing_jump_keeps_subframe_distance(self):
        self.lib.enable(0, 1)
        self.lib.landAndJumpSameFrame()
        self.assertEqual((self.lib.jumpFrames(), self.lib.delayQf()), (1, 2))

    def test_jump_delay_uses_executed_quarters_not_assumed_four_per_frame(self):
        for quarters in (1, 2, 3, 5, 7):
            self.lib.init()
            self.lib.enable(0, 1)
            self.lib.landAtQuarter(3)
            self.lib.groundQuarters(quarters)
            self.lib.jumpAtPhase(0)
            self.assertEqual((self.lib.jumpFrames(), self.lib.delayQf()),
                             (2, quarters + 1))

    def test_unannounced_backward_clock_change_cannot_show_unsigned_garbage(self):
        self.lib.enable(0, 1)
        self.lib.setQf(1000)
        self.lib.landAtQuarter(3)
        self.lib.setQf(10)
        self.lib.jumpAtPhase(0)
        self.assertEqual(self.lib.jumpShown(), 0)

    def test_jump_waits_and_holds_are_separate(self):
        self.lib.enable(0, 1)
        self.lib.landAtQuarter(2)
        for _ in range(5):
            self.tick(GROUND, GROUND)
        for _ in range(300):
            self.tick(GROUND, GROUND, active=False)
        self.lib.jumpAtPhase(3)
        self.assertEqual((self.lib.jumpFrames(), self.lib.delayQf()), (6, 25))

    def test_landing_jump_shows_one_through_six_then_late_with_qf(self):
        for frames in (1, 2, 3, 4, 5, 6, 7, 252, 1001):
            with self.subTest(frames=frames):
                self.lib.init()
                self.lib.enable(0, 1)
                self.lib.landAtQuarter(2)
                for _ in range(frames - 1):
                    self.tick(GROUND, GROUND)
                self.lib.jumpAtPhase(3)
                self.assertEqual(self.lib.jumpFrames(), min(frames, 7))
                label = f"{frames}f" if frames <= 6 else "Late"
                self.assertEqual(self.lib.drawResult().decode(), f"{label} qf{4 * frames + 1}")
                self.assertEqual(self.lib.color(), min(frames, 7) - 1)

    def test_landing_clock_starts_at_most_recent_landing_not_stage_start(self):
        self.lib.enable(0, 1)
        for _ in range(252):
            self.tick(GROUND, GROUND)
        self.lib.landAtQuarter(3)
        self.lib.jumpAtPhase(1)
        self.assertEqual(self.lib.drawResult(), b"1f qf2")
        self.lib.landAtQuarter(0)
        for _ in range(6):
            self.tick(GROUND, GROUND)
        self.lib.jumpAtPhase(2)
        self.assertEqual(self.lib.drawResult(), b"Late qf30")
        self.lib.landAtQuarter(2)
        self.lib.jumpAtPhase(0)
        self.assertEqual(self.lib.drawResult(), b"1f qf2")

    def test_landing_history_is_cleared_on_stage_and_state_load(self):
        for reset in (self.lib.setup, self.lib.loaded):
            with self.subTest(reset=reset):
                self.lib.init()
                self.lib.enable(0, 1)
                self.lib.landAtQuarter(2)
                reset()
                self.lib.jumpAtPhase(1)
                self.assertEqual(self.lib.drawResult(), b"")
                self.lib.landAtQuarter(0)
                self.lib.jumpAtPhase(2)
                self.assertEqual(self.lib.drawResult(), b"1f qf6")

    def test_jump_requires_observed_landing_and_disallows_walkoff(self):
        self.lib.enable(0, 1)
        self.tick(GROUND, JUMP, A)
        self.assertEqual(self.lib.jumpShown(), 0)
        self.lib.landAtQuarter(1)
        self.tick(GROUND, 0x0000088C)
        self.tick(GROUND, JUMP, A)
        self.assertEqual(self.lib.jumpShown(), 0)

    def test_retained_foreign_hook_is_never_overwritten(self):
        self.lib.conflictingHook()
        self.assertEqual(self.lib.hookReady(), 0)
        self.assertEqual(self.lib.slotUntouched(), 1)
        self.jump(9)
        self.tick(after=DIVE, pressed=B)
        self.assertEqual(self.lib.shown(), 0)

    def test_buttslide_matches_retail_jump_gates_for_both_directions(self):
        self.lib.enable(0,2)
        for back in (0,1):
            for mode in (0,1,2,3,255):
                for timer in (0,1,19,20,21,22,65535):
                    for input_ in (0,8):
                        with self.subTest(back=back,mode=mode,timer=timer,input=input_):
                            ready=self.lib.retailReady(back,timer,mode,input_)
                            shown=self.lib.slide(0x00840452+back,timer,mode,input_)
                            self.assertEqual(shown,2 if ready else 1)

    def test_buttslide_is_live_read_only_and_has_no_animation_guess(self):
        self.lib.enable(0,2)
        calls=self.lib.calls()
        self.assertEqual(self.lib.slide(0x00840452,20,2,0),1)
        self.assertEqual(self.lib.slide(0x00840452,21,2,0),2)
        self.assertEqual(self.lib.slide(0x00840452,21,0,0),1)
        self.assertEqual(self.lib.slide(0x00840452,0,1,0),2)
        for _ in range(100):self.assertEqual(self.lib.slide(0x00840452,20,2,0),1)
        self.assertEqual(self.lib.calls(),calls)
        self.assertEqual(self.lib.shown(),0)

    def test_backslide_uses_current_floor_instead_of_prior_input_flags(self):
        self.lib.enable(0, 2)
        for old_input in (0, 8):
            for floor_slips in (0, 1):
                shown = self.lib.slideChangedFloor(
                    0x00840453, 21, 2, old_input, floor_slips)
                self.assertEqual(shown, 1 if floor_slips else 2)
                self.assertEqual(self.lib.slideChangedFloor(
                    0x00840452, 21, 2, old_input, floor_slips), 2)
                self.assertEqual(self.lib.slideChangedFloor(
                    0x00840453, 0, 1, old_input, floor_slips), 2)

    def test_actual_menu_draw_calls_preserve_wallkick_with_every_movement_popup(self):
        self.combined_results()
        self.lib.wallkick()
        self.lib.slide(0x00840452, 21, 2, 0)
        self.assertEqual(self.lib.menuMovementDraw(), 15)
        self.assertEqual(self.lib.displayText(3), b"1st")

    def test_buttslide_modes_and_runtime_guards(self):
        for setting,expected in ((0,0),(1,0),(2,2),(3,2)):
            self.lib.enable(0,setting)
            self.assertEqual(self.lib.slide(0x00840452,21,2,0),expected)
        for state in (GROUND,JUMP,DIVE,0x00800456,0x0084045d,0x04808459):
            calls=self.lib.queries()
            self.assertEqual(self.lib.slide(state,21,2,0),0)
            self.assertEqual(self.lib.queries(),calls)
        for guard in range(7):
            self.lib.init();self.lib.enable(0,2);self.lib.slide(0x00840452,21,2,0)
            calls=self.lib.queries()
            self.assertEqual(self.lib.slideGuard(guard),0)
            self.assertEqual(self.lib.queries(),calls)

    def test_buttslide_only_does_not_record_landing_popup_both_does(self):
        for setting,frames in ((2,0),(3,90)):
            self.lib.init();self.lib.enable(0,setting);self.lib.landAtQuarter(1)
            self.lib.jumpAtPhase(2)
            self.assertEqual(self.lib.jumpShown(),frames)

    def test_live_feedback_selects_independent_style_and_target_color(self):
        self.lib.enable(0, 1)
        self.lib.landAtQuarter(1)
        self.lib.jumpAtPhase(2)
        self.lib.drawResult()
        self.assertEqual((self.lib.display(), self.lib.color()), (1, 0))
        for frames, color in ((8, 0), (9, 1), (10, 2)):
            self.lib.init()
            self.jump(frames)
            self.tick(after=DIVE, pressed=B)
            self.lib.drawResult()
            self.assertEqual((self.lib.display(), self.lib.color()), (0, color))
        self.lib.init()
        self.jump(9)
        self.tick(after=DIVE, pressed=B, y=405)
        self.lib.drawResult()
        self.assertEqual((self.lib.display(), self.lib.color()), (0, 3))
        self.lib.enable(0, 2)
        for mode, color in ((0, 1), (1, 0)):
            self.lib.slide(0x00840452, 21, mode, 0)
            self.lib.drawResult()
            self.assertEqual((self.lib.display(), self.lib.color()), (2, color))

    def test_guarded_nonmovement_calls_still_forward_once_unchanged(self):
        for guard in range(5):
            self.lib.init()
            self.jump(9)
            before = self.lib.calls()
            self.lib.guardCase(guard)
            self.assertEqual(self.lib.calls(), before + 1)
            self.assertEqual(self.lib.shown(), 0)
            self.assertEqual(self.lib.cue(), 8 if guard == 4 else 1)
            self.assertEqual(self.lib.graphicsPassed(), 1)


if __name__ == "__main__":
    unittest.main()
