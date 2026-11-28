"""Asynchronous recording preparation must finish before stage setup, without blocking the fade."""
import ctypes as C,os,subprocess,tempfile,unittest
from pathlib import Path
from test_nested_menu_focus import function
ROOT=Path(__file__).resolve().parents[1]
FIXTURE=r'''
#include "susamune/ghost_departure.hxx"
static int answer,prepared,polled,canceled,missed;static unsigned lastScene;static bool lastSelected;
namespace Ghost {void prepareStreamDeparture(bool keepIncomplete){prepared+=keepIncomplete?100:1;}}
namespace GhostRecording {
Gate beforeDeparture(unsigned scene,bool selected){++polled;lastScene=scene;lastSelected=selected;return static_cast<Gate>(answer);}
void cancelArmed(){++canceled;}void unrecordedDeparture(){++missed;}
}
#define API extern "C" __declspec(dllexport)
API void reset(){GhostDeparture::cancel();answer=prepared=polled=canceled=missed=0;}
API int begin(unsigned scene,int selected){return GhostDeparture::begin(scene,selected!=0);}
API void response(int value){answer=value;}
API void tick(){GhostDeparture::poll();}
API int waiting(){return GhostDeparture::waiting();}
API int finish(){return GhostDeparture::finish();}
API void cancel(){GhostDeparture::cancel();}
API unsigned value(int n){return n==0?prepared:n==1?polled:n==2?canceled:n==3?missed:n==4?lastScene:lastSelected;}
'''
SELECTOR_FIXTURE=r'''
struct TGameSequence {
 enum { AREA_DOLPIC=1, AREA_AIRPORT=0 };
 unsigned mAreaID,mEpisodeID;
};
struct Application {
 TGameSequence mNextScene;
 void *mGamePads[1];
} gpApplication;
namespace LevelWarp {struct Dest {unsigned area,episode,variant;};}
static LevelWarp::Dest sDest,sSource;
static bool sTailPending,sOverrideSource;
static unsigned applied;
struct Menu {void toast(const char*){}};
static Menu *gMenu;
enum ClassicCommand {CLASSIC_WARP,CLASSIC_RESTART_DEFAULT,CLASSIC_RESTART_PARENT};
enum {SETTING_PB_GHOST_SAVE_POLICY, PB_SAVE_DONT_ASK};
struct Settings {int get(int){return 1;}} gSettings;
ClassicCommand resolveClassicSelector(void *,bool,LevelWarp::Dest *dest){*dest={5,0,0};return CLASSIC_WARP;}
LevelWarp::Dest currentDest(bool){return {5,0,0};}
void unprotectAllPBs(){}
void cancelExplicitPractice(){sTailPending=false;GhostDeparture::cancel();}
void applyDest(const LevelWarp::Dest &dest){applied=dest.area*256+dest.episode;}
void overrideSourceForDefaultSpawn(const LevelWarp::Dest &){}
using u32 = unsigned;
namespace Ghost {bool copyUnsavedPBName(char *,unsigned,unsigned *){return false;}}
namespace GhostRecording {bool enabled(){return true;}const char *statusText(){return "test";}}
'''
SELECTOR_API=r'''
API unsigned chart(bool explicitExit){
 sTailPending=explicitExit;sOverrideSource=false;sDest={};applied=0;
 gpApplication={{1,0},{&gpApplication}};
 return applyTransitionSelector();
}
API unsigned selectedScene(){return (sDest.area<<8)|sDest.episode;}
API unsigned appliedScene(){return applied;}
API bool tailPending(){return sTailPending;}
'''

SAVE_PREPARATION_FIXTURE=r'''
#include "susamune/ghost_run_flags.h"
namespace SavePreparation {
using s32 = int;
static bool capture, automatic, selected, sRecording, sStreamPastPoseLimit;
static int finished, discarded, tail;
static unsigned sAttemptSerial;
static struct Track {bool valid, completed;unsigned count,runFlags;} sRecord;
static struct {int liveQf;} sRecordClock;
static struct {
 bool currentQf(int*){return false;}
 bool practiceAssisted()const{return false;}
 unsigned attemptSerial()const{return 1;}
} gQFTTimer;
enum {CLOCK_FINISHED};
static unsigned sClockPhase;
int SusamuneGhostClockMap(void *,int qf){return qf;}
bool hasSaveableTrack(){return selected;}
void finishStreamRecord(const Track&){++finished;}
void finishStreamTail(int,bool){++tail;}
namespace GhostRecording {
 bool capturing(){return capture;}
 bool automaticCapture(){return automatic;}
 void cancelActive(){++discarded;capture=false;}
}
'''
SAVE_PREPARATION_API=r'''
}
API unsigned prepareSave(unsigned mode) {
 using namespace SavePreparation;
 const bool valid=mode==2||mode==4||mode==5;
 capture=true;automatic=selected=mode==2||mode==5;sStreamPastPoseLimit=mode==3;
 finished=discarded=tail=0;sRecording=valid;sAttemptSerial=1;
 sRecord={valid,false,valid?2u:0u,mode==5?SUSAMUNE_GHOST_RUN_TAS:0u};
 if(mode==1)prepareStreamDeparture(false);
 else prepareStreamDeparture();
 return unsigned(capture)|unsigned(finished)<<8|unsigned(discarded)<<16|unsigned(tail)<<24;
}
'''

class DepartureTests(unittest.TestCase):
 @classmethod
 def setUpClass(cls):
  cls.tmp=tempfile.TemporaryDirectory(prefix='msgt-departure-');cls.addClassCleanup(cls.tmp.cleanup);d=Path(cls.tmp.name)
  source=(ROOT/'src/warp_wheel.cpp').read_text(encoding='utf-8')
  selector=function(source, 'enum SelectorResult')+';\n'+function(source,'SelectorResult applyTransitionSelector()')
  ghost=(ROOT/'src/ghost.cpp').read_text(encoding='utf-8')
  preparation='\n'.join(function(ghost, signature) for signature in (
   'void prepareStreamDeparture(bool keepIncomplete)', 'void prepareStreamDeparture()'))
  (d/'fixture.cpp').write_text(FIXTURE+SELECTOR_FIXTURE+selector+SELECTOR_API+
                               SAVE_PREPARATION_FIXTURE+preparation+SAVE_PREPARATION_API)
  env=dict(os.environ,PATH='C:/msys64/mingw64/bin;'+os.environ['PATH'])
  result=subprocess.run(['C:/msys64/mingw64/bin/g++.exe','-shared','-static','-std=c++11','-O2','-DMOONSHINE_GHOST_TRACE=1','-I',str(ROOT/'include'),'-I',str(ROOT/'include/susamune'),str(d/'fixture.cpp'),str(ROOT/'src/ghost_departure.cpp'),'-o',str(d/'fixture.dll')],env=env,capture_output=True,text=True)
  if result.returncode:raise RuntimeError(result.stderr)
  cls.lib=C.CDLL(str(d/'fixture.dll'));cls.addClassCleanup(lambda:C.windll.kernel32.FreeLibrary(C.c_void_p(cls.lib._handle)))
 def setUp(self):self.lib.reset()
 def test_pending_close_and_open_can_overlap_fade_but_not_stage_setup(self):
  self.lib.response(1);self.assertEqual(self.lib.begin(0x603,1),1)
  for _ in range(30):self.lib.tick();self.assertEqual(self.lib.waiting(),1)
  self.assertEqual(self.lib.value(0),1);self.assertEqual(self.lib.finish(),0);self.assertEqual(self.lib.waiting(),1)
  self.lib.response(0);self.lib.tick();self.assertEqual(self.lib.waiting(),0);self.assertEqual(self.lib.finish(),0)
  count=self.lib.value(1);self.lib.tick();self.assertEqual(self.lib.value(1),count)
 def test_cancel_does_not_commit_a_stale_request_to_a_later_departure(self):
  self.lib.response(1);self.lib.begin(0x603,1);self.lib.cancel();self.assertEqual(self.lib.waiting(),0)
  self.assertEqual(self.lib.value(2),1);self.lib.response(0);self.assertEqual(self.lib.begin(0x200,0),0)
  self.assertEqual(self.lib.value(4),0x200);self.assertEqual(self.lib.value(5),0);self.assertEqual(self.lib.finish(),0)
 def test_late_failure_records_unavailable_once_without_deadlocking_handoff(self):
  self.lib.response(1);self.lib.begin(0x603,1);self.lib.response(2);self.lib.tick()
  self.assertEqual(self.lib.waiting(),0);self.assertEqual(self.lib.finish(),1)
  self.assertEqual(self.lib.value(2),1);self.assertEqual(self.lib.value(3),1)
  self.assertEqual(self.lib.finish(),0);self.assertEqual(self.lib.value(3),1)
 def test_pending_destination_is_immutable_until_canceled(self):
  self.lib.response(1);self.lib.begin(0x603,1);self.assertEqual(self.lib.begin(0x200,0),2)
  self.lib.tick();self.assertEqual(self.lib.value(4),0x603);self.assertEqual(self.lib.value(0),1)
 def test_exit_chart_arms_the_actual_beach_before_applying_it(self):
  self.lib.response(1)
  self.assertEqual(self.lib.chart(True),3)
  self.assertTrue(self.lib.tailPending())
  self.assertEqual(self.lib.selectedScene(),0x500)
  self.assertEqual(self.lib.appliedScene(),0)
  self.assertEqual((self.lib.value(4),self.lib.value(5)),(0x500,1))
  self.lib.response(0);self.lib.tick()
  self.assertFalse(self.lib.waiting())
  self.assertEqual(self.lib.finish(),0)
 def test_non_exit_chart_has_no_new_capture_barrier(self):
  self.lib.response(1)
  self.assertEqual(self.lib.chart(False),1)
  self.assertFalse(self.lib.waiting())
  self.assertEqual(self.lib.appliedScene(),0x500)
 def test_save_request_keeps_a_new_capture_armed(self):
  self.assertEqual(self.lib.prepareSave(0),1)
  self.assertEqual(self.lib.prepareSave(1),1<<16)
 def test_save_request_keeps_existing_automatic_selection_and_can_finalize_both_track_forms(self):
  self.assertEqual(self.lib.prepareSave(2),1)
  self.assertEqual(self.lib.prepareSave(3),1|(1<<24))
  self.assertEqual(self.lib.prepareSave(4),1|(1<<8))
  self.assertEqual(self.lib.prepareSave(5),1|(1<<8))
 def test_native_return_one_also_waits_when_an_explicit_tail_is_pending(self):
  source=(ROOT/'src/warp_wheel.cpp').read_text()
  line=next(line.strip() for line in source.splitlines() if 'appState!=0' in line and 'GhostDeparture::waiting()' in line)
  expression=line.removeprefix('if(').removesuffix('){').removesuffix(')return 0;')
  expression=expression.replace('TApplication::CONTEXT_DIRECT_MAIN_LOOP','1').replace('GhostDeparture::waiting()','pending').replace('&&',' and ').replace('||',' or ')
  cases=[('fade in progress',0,True,True,False),('explicit fade completed',1,True,True,True),
         ('ordinary frame return',1,False,True,False),('new scene return',5,False,True,True),
         ('recording ready',1,True,False,False)]
  for label,appState,sTailPending,pending,expected in cases:
   held=eval(expression,{},dict(appState=appState,sTailPending=sTailPending,pending=pending))
   self.assertEqual(held,expected,label)

if __name__=='__main__':unittest.main()
