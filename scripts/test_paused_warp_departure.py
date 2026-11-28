"""Execute queued warps through native pause/save state lifecycle boundaries."""
import ctypes as C
from pathlib import Path
import subprocess
import tempfile
import unittest

from test_iling_attempt_lifecycle import function

ROOT = Path(__file__).resolve().parents[1]


class PausedWarpTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory(prefix='moonshine-paused-warp-')
        cls.addClassCleanup(cls.temp.cleanup)
        source = (ROOT/'src/warp_wheel.cpp').read_text()
        code = r'''
using u8=unsigned char;
int events, moves; bool ready, pending, busy;
int traceGate;bool traceEnabled;
enum { MS_LOAD_KICK=2 };
namespace LoadingTrace {void mark(unsigned,unsigned){}}
struct Dest{unsigned char area,episode;};Dest sDest;bool sArmStartedIL;
namespace GhostWorldRuntime {bool active(){return false;}bool permitsStartWarp(unsigned){return false;}void stop(){}}
namespace GhostRecording {enum Gate{DEPART_READY,DEPART_WAIT,DEPART_REFUSED};bool enabled(){return traceEnabled;}const char*statusText(){return "test";}}
namespace GhostDeparture {GhostRecording::Gate begin(unsigned,bool){return static_cast<GhostRecording::Gate>(traceGate);}}
extern bool sArmed;void cancelArmedCourseWarp(){sArmed=false;}
struct Menu{void toast(const char*){}};Menu*gMenu=nullptr;
void event(int value){events=events*10+value;}
struct TPauseMenu2{enum{MENU_OPEN=1,MENU_SAVING=3};int mState;void setDrawEnd(){event(2);}}pause;
struct TMarDirector {
    enum{STATE_INTRO_PLAYING=1,STATE_GAME_STARTING=2,STATE_NORMAL=4,STATE_PAUSE_MENU=5,STATE_DEATH=7,STATE_STAGE_EXIT=9,STATE_SAVE_CARD=11};
    u8 mCurState;int _260;TPauseMenu2 *mPauseMenu;
    void moveStage(){event(1);++moves;}
    void currentStateFinalize(u8 n){if(n==9)event(3);}
    void nextStateInitialize(u8 n){if(n==9)event(4);}
}director;
struct Card{int getLastStatus(){return busy?-1:0;}}card;
Card *gpCardManager=&card;constexpr int CARD_ERROR_BUSY=-1;
bool sArmed,sQueuedSessionDeathRestart,sWaitForRetailDeathTail,sWaitForSave;
int sSaveIdleFrames;
TMarDirector *gpMarDirector=&director;
struct TSMSFader{enum{FADE_OFF=1};int mFadeStatus;}fader;
struct Application{TMarDirector *mDirector;TSMSFader *mFader;}gpApplication;
bool sTailPending,sPendingTitleExit,sHoldNaturalDeparture;
enum{DEFERRED_RESTART_NONE,HELD_SESSION_DEPARTURE_NONE=0};
int sDeferredRestart,sHeldSessionDeparture;
namespace StageLoader {bool departureResultPending(){return pending;}}
bool saveFlowActive(){return busy;}
bool armedCourseWarpReady(){return ready;}
void prepareArmedDeparture(){sArmed=false;}
namespace LevelWarp {
'''+function(source,'readyForOnlineRace')+function(source,'kick')+'}\n'+function(source,'servicePausedWarp')+r'''
#define API extern "C" __declspec(dllexport)
API void reset(int state){
    director={(u8)state,1,&pause};events=moves=0;
    ready=sArmed=true;pending=busy=sWaitForSave=false;traceEnabled=false;traceGate=0;sSaveIdleFrames=0;
    sQueuedSessionDeathRestart=sWaitForRetailDeathTail=false;
}
API void set(int option,int value){
    switch(option){case 0:sArmed=value;break;case 1:director._260=value;break;
    case 2:busy=value;break;case 3:ready=value;break;case 4:pending=value;break;
    case 5:sWaitForSave=value;break;case 6:sQueuedSessionDeathRestart=value;break;
    case 7:sWaitForRetailDeathTail=value;break;case 8:director.mPauseMenu=value?&pause:nullptr;}
}
API int tick(){return servicePausedWarp(&director);}
API void recordingGate(int value){traceEnabled=true;traceGate=value;}
API int value(int id){return id==0?director.mCurState:id==1?events:id==2?moves:sArmed;}
API int nullDirector(){return servicePausedWarp(nullptr);}
API int onlineGate(int fault){
 pause.mState=0;director={4,1,&pause};fader.mFadeStatus=1;gpApplication={&director,&fader};gpMarDirector=&director;
 sArmed=sTailPending=sPendingTitleExit=sHoldNaturalDeparture=busy=false;sDeferredRestart=sHeldSessionDeparture=0;
 switch(fault){case 1:gpMarDirector=nullptr;break;case 2:gpApplication.mDirector=nullptr;break;
 case 3:director._260=0;break;case 4:director.mCurState=1;break;case 5:director.mCurState=9;break;
 case 6:director.mCurState=11;break;case 7:fader.mFadeStatus=3;break;case 8:gpApplication.mFader=nullptr;break;
 case 9:sArmed=true;break;case 10:sTailPending=true;break;case 11:busy=true;break;
 case 12:sPendingTitleExit=true;break;case 13:sHoldNaturalDeparture=true;break;
 case 14:sDeferredRestart=1;break;case 15:sHeldSessionDeparture=1;break;
 case 16:director.mCurState=5;pause.mState=3;break;
 case 17:director.mCurState=5;pause.mState=1;break;case 18:director.mCurState=11;busy=true;break;
 case 19:director.mCurState=5;pause.mState=3;busy=true;break;
 case 20:director.mCurState=5;pause.mState=1;busy=true;break;
 case 21:director.mCurState=5;director.mPauseMenu=nullptr;break;
 case 22:director.mCurState=5;pause.mState=0;break;
 case 23:director.mCurState=5;pause.mState=4;break;}
 return LevelWarp::readyForOnlineRace();
}
'''
        path = Path(cls.temp.name)/'paused.cpp';path.write_text(code)
        result=subprocess.run([str(ROOT/'toolchain/clang++.exe'),
            '--target=x86_64-pc-windows-msvc','-shared','-nostdlib','-fuse-ld=lld',
            '-Wl,/noentry','-O2',str(path),'-o',str(path.with_suffix('.dll'))],
            capture_output=True,text=True)
        if result.returncode:raise RuntimeError(result.stdout+result.stderr)
        cls.lib=C.CDLL(str(path.with_suffix('.dll')))
        cls.addClassCleanup(lambda:C.windll.kernel32.FreeLibrary(C.c_void_p(cls.lib._handle)))

    def test_online_requires_loaded_stable_scene_without_pending_work(self):
        self.assertEqual(self.lib.onlineGate(0), 1)
        for fault in [i for i in range(1, 24) if i not in (6, 16, 17)]:
            with self.subTest(fault=fault):
                self.assertEqual(self.lib.onlineGate(fault), 0)
        self.assertEqual(self.lib.onlineGate(0), 1)

    def test_save_box_is_safe_only_while_card_is_idle(self):
        for fault in (6, 16):
            self.assertEqual(self.lib.onlineGate(fault), 1)
        for fault in (18, 19):
            self.assertEqual(self.lib.onlineGate(fault), 0)

    def test_online_accepts_open_pause_but_not_closing_menu_or_card_write(self):
        self.assertEqual(self.lib.onlineGate(17),1)
        for fault in (20,21,22,23):self.assertEqual(self.lib.onlineGate(fault),0)

    def test_recording_io_starts_the_fade_without_advancing_new_stage_setup(self):
        for state in (5,11):
            self.lib.reset(state);self.lib.recordingGate(1)
            self.assertEqual(self.lib.tick(),1)
            self.assertEqual(self.lib.value(0),9)
            self.assertEqual(self.lib.value(2),1)
        self.lib.reset(5);self.lib.recordingGate(2)
        self.assertEqual(self.lib.tick(),0);self.assertEqual(self.lib.value(2),0)

    def test_pause_closes_retail_ui_and_transitions_once(self):
        self.lib.reset(5)
        self.assertEqual(self.lib.tick(),1)
        self.assertEqual([self.lib.value(i)for i in range(4)],[9,1234,1,0])
        self.assertEqual(self.lib.tick(),0)
        self.assertEqual(self.lib.value(2),1)

    def test_save_dialog_runs_retail_lifecycle_without_pause_audio(self):
        self.lib.reset(11)
        self.assertEqual(self.lib.tick(),1)
        self.assertEqual([self.lib.value(i)for i in range(4)],[9,134,1,0])

    def test_busy_card_result_and_pb_decision_keep_departure_armed(self):
        for state in (1,2,5,7,11):
            for option,blocked,allowed in ((2,1,0),(3,0,1),(4,1,0),(7,1,0)):
                self.lib.reset(state);self.lib.set(option,blocked)
                self.assertEqual(self.lib.tick(),0,(state,option))
                self.assertEqual([self.lib.value(i)for i in range(4)],[state,0,0,1])
                self.lib.set(option,allowed)
                self.assertEqual(self.lib.tick(),1,(state,option))

    def test_manual_streak_death_restart_leaves_death_once_armed(self):
        self.lib.reset(7);self.lib.set(6,1)
        self.lib.set(0,0)  # Still deferred: no departure before session resolves.
        self.assertEqual(self.lib.tick(),0)
        self.lib.set(0,1)
        self.assertEqual(self.lib.tick(),1)
        self.assertEqual([self.lib.value(i)for i in range(4)],[9,134,1,0])
        self.assertEqual(self.lib.tick(),0)
        self.assertEqual(self.lib.value(2),1)

    def test_automatic_death_retry_keeps_retail_animation(self):
        self.lib.reset(7);self.lib.set(7,1)
        self.assertEqual(self.lib.tick(),0)
        self.assertEqual([self.lib.value(i)for i in range(4)],[7,0,0,1])

    def test_save_idle_guard_remains_in_force(self):
        self.lib.reset(11);self.lib.set(5,1);self.lib.set(2,1)
        self.assertEqual(self.lib.tick(),0)
        self.lib.set(2,0)
        self.assertEqual(self.lib.tick(),0)
        self.assertEqual(self.lib.tick(),1)

    def test_loaded_intros_depart_but_async_setup_never_does(self):
        for state in (1, 2):
            self.lib.reset(state); self.lib.set(1, 0)
            self.assertEqual(self.lib.tick(), 0)
            self.lib.set(1, 1)
            self.assertEqual(self.lib.tick(), 1)
            self.assertEqual([self.lib.value(i) for i in range(3)], [9, 134, 1])

    def test_unready_normal_borrowed_and_unarmed_states_are_untouched(self):
        for state in (0,4,6,9,12):
            self.lib.reset(state)
            self.assertEqual(self.lib.tick(),0,state)
            self.assertEqual([self.lib.value(i)for i in range(3)],[state,0,0])
        for option in (0,1):
            self.lib.reset(5);self.lib.set(option,0)
            self.assertEqual(self.lib.tick(),0)
            self.assertEqual(self.lib.value(1),0)
        self.assertEqual(self.lib.nullDirector(),0)

    def test_service_runs_before_native_state_early_return(self):
        source=(ROOT/'src/warp_wheel.cpp').read_text()
        update=function(source[source.index('void update(TMarioGamePad *pad)'):],'update')
        self.assertLess(update.index('servicePausedWarp(gpMarDirector)'),
                        update.index('state != TMarDirector::STATE_NORMAL'))
        self.assertLess(update.index('sPrompt.action != PROMPT_NONE'),
                        update.index('servicePausedWarp(gpMarDirector)'))


if __name__=='__main__':unittest.main()
