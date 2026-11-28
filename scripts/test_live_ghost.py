"""Exercise the live presentation timeline and the actual renderer selector."""
import ctypes as C
import _ctypes
from pathlib import Path
import subprocess
import tempfile
import unittest

from test_native_timer_creation import function

ROOT = Path(__file__).resolve().parents[1]


class LiveGhostTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        compiler = ROOT / "toolchain/clang++.exe"
        if not compiler.exists():
            raise unittest.SkipTest("Bundled Windows compiler required")
        cls.temp = tempfile.TemporaryDirectory(prefix="live-ghost-", dir=ROOT / "build")
        cls.addClassCleanup(cls.temp.cleanup)
        source = (ROOT / "src/live_ghost.cpp").read_text()
        header = (ROOT / "include/susamune/ghost.hxx").read_text()
        visual = header[header.index("struct VisualState {"):header.index("void init();")]
        code = r'''
using u8=unsigned char;using s16=short;using u16=unsigned short;
using u32=unsigned;using s32=int;using u64=unsigned long long;using f32=float;
extern "C" int _fltused=0;
extern "C" void* memset(void*p,int c,unsigned long long n){auto*b=(u8*)p;while(n--)*b++=(u8)c;return p;}
extern "C" void* memcpy(void*p,const void*q,unsigned long long n){auto*b=(u8*)p;auto*a=(const u8*)q;while(n--)*b++=*a++;return p;}
#include "susamune/ghost_format.h"
#include "susamune/ghost_fludd.h"
#include "susamune/live_race_wire.h"
#include "susamune/practice_input.h"
namespace Ghost {
'''
        code += visual + r'''
bool preparation,watch;
bool observerPreparing(){return preparation;}
bool observerStatsSuppressed(){return watch;}
bool visualState(VisualState*out){out->x=-1;return true;}
bool secondaryVisualState(VisualState*out){out->x=-2;return true;}
}
namespace ReplaySession {bool blocksResults(){return false;}}
namespace GhostComparisonNative {
bool displaying(){return false;}
bool visual(unsigned,Ghost::VisualState&){return false;}
}
namespace GhostVisualProvider {bool active(){return false;}}
#include "susamune/live_group_rules.hxx"
namespace LiveRace {LiveGroupRules::State group;bool grouped;const LiveGroupRules::State *groupState(){return grouped?&group:nullptr;}int opponentModel(){return -1;}}
alignas(32) unsigned char testLiveStorage[2048];
#define SUSAMUNE_LIVE_GHOSTS_PPC_BASE ((__UINTPTR_TYPE__)testLiveStorage)
#define SUSAMUNE_LIVE_GHOSTS_SIZE 2048
namespace LiveGhost {void resetAll();enum{Channels=3};bool visualStateFor(unsigned,Ghost::VisualState*);bool setName(const char*,unsigned);bool submit(const Ghost::VisualState&,u32,u32,u32,u32,const SusamunePracticeInput* = nullptr);}
'''
        code += source[source.index("namespace LiveGhost {"):source.index("void drawName(")]
        code += "\n".join(function(source, name) for name in ("visualStateFor", "submitFor", "tickFor", "resetFor", "resetAll"))
        code += "}\nnamespace Ghost {\n"
        code += function((ROOT / "src/ghost.cpp").read_text(), "renderVisualState")
        code += r'''
}
#define CHECK(x) do{if(!(x))return __LINE__;}while(0)
static Ghost::VisualState pose(float x){Ghost::VisualState p={};p.x=x;p.visible=true;return p;}
static bool close(float a,float b){return a>b-.01f&&a<b+.01f;}
#define API extern "C" __declspec(dllexport)
API unsigned stateBytes(){return sizeof(LiveGhost::State);}
API unsigned scenario(unsigned test){
 using namespace LiveGhost;
 resetAll();LiveRace::grouped=false;Ghost::preparation=Ghost::watch=false;
 Ghost::VisualState p=pose(0),q=pose(100),out={};
 if(test==0){
  p.yaw=32000;q.yaw=-32000;p.animationPhase=4000;q.animationPhase=200;
  CHECK(submit(p,1,100,9,1000));CHECK(submit(q,2,200,9,1100));
  // 900 ms one-way clock offset, no jitter: shown 100 ms behind the sender.
  tick(1120,true);CHECK(LiveGhost::visualState(&out));CHECK(close(out.x,20));
  CHECK(s.offset==900&&!s.delayMs);
  CHECK(out.yaw==32307);CHECK(out.animationPhase==4059);CHECK(out.visualQf==2);
  const auto copy=out;CHECK(LiveGhost::visualState(&out));CHECK(out.x==copy.x&&out.visualQf==copy.visualQf&&out.recordingToken==copy.recordingToken);
  // Dry buffer: last velocity for 175 ms, angle and animation stop at the newest pose, then hold.
  tick(1300,true);CHECK(LiveGhost::visualState(&out)&&close(out.x,200)&&out.yaw==-32000&&out.animationPhase==200);
  tick(1400,true);CHECK(LiveGhost::visualState(&out)&&close(out.x,275));
  tick(2100,true);CHECK(LiveGhost::visualState(&out)&&close(out.x,275));
  tick(2101,true);CHECK(!LiveGhost::visualState(&out));
  tick(1200,false);CHECK(!LiveGhost::visualState(&out));
  // Never backwards: a late frame time holds the last shown moment.
  reset();CHECK(submit(p,1,100,9,1000));CHECK(submit(q,2,200,9,1100));
  tick(1150,true);CHECK(LiveGhost::visualState(&out)&&close(out.x,50));
  tick(1140,true);CHECK(LiveGhost::visualState(&out)&&close(out.x,50));
  q=pose(150);CHECK(submit(q,3,250,9,1150));tick(1220,true);
  CHECK(LiveGhost::visualState(&out)&&close(out.x,120)&&out.visualQf==14);
 }else if(test==1){
  CHECK(submit(p,10,100,9,1000));CHECK(!submit(q,9,200,9,1100));
  CHECK(!submit(q,11,99,9,1100));CHECK(!submit(q,11,100,9,1100));
  CHECK(!submit(q,11,200,9,999));CHECK(!submit(q,100,200,8,1100));
  tick(1000,true);CHECK(LiveGhost::visualState(&out)&&out.x==0);const u32 token=out.recordingToken;
  CHECK(submit(q,0,1,10,1100));CHECK(LiveGhost::visualState(&out)&&out.x==0);
  tick(1100,true);CHECK(LiveGhost::visualState(&out)&&out.x==100&&out.recordingToken!=token);
  CHECK(!submit(p,100,300,9,1110));
 }else if(test==2){
  CHECK(submit(p,0xffffffffu,0xfffffff0u,0xffffffffu,0xfffffff0u));
  CHECK(submit(q,0,0x20,0xffffffffu,0x20));
  tick(0x20+100,true);CHECK(LiveGhost::visualState(&out)&&close(out.x,100)&&out.visualQf==5);
  CHECK(submit(p,0,4,0,0x80));tick(0x80,true);CHECK(LiveGhost::visualState(&out)&&out.x==0);
  tick(0x80+1001,true);CHECK(!LiveGhost::visualState(&out));
 }else if(test==3){
  CHECK(submit(p,1,100,1,1000));union{u32 u;float f;}bits={0x7fc00000u};
  q.x=bits.f;CHECK(!submit(q,2,200,1,1100));bits.u=0x7f800000u;
  q.x=bits.f;CHECK(!submit(q,2,200,1,1100));q=pose(1000001);CHECK(!submit(q,2,200,1,1100));
  q=pose(1);q.animationId=336;CHECK(!submit(q,2,200,1,1100));
  q=pose(1);q.animationPhase=4096;CHECK(!submit(q,2,200,1,1100));
  q=pose(1);q.yoshi=6;CHECK(!submit(q,2,200,1,1100));
  q=pose(1);q.yoshi=1;CHECK(!submit(q,2,200,1,1100));
  q.animationId=0xb6;CHECK(submit(q,2,200,1,1100));
  q=pose(1);q.fludd.mode=15;CHECK(!submit(q,3,300,1,1200));
  q=pose(1);q.fludd.power=1;CHECK(!submit(q,3,300,1,1200));
  tick(1100,true);CHECK(LiveGhost::visualState(&out));CHECK(out.animationId==0);
 }else if(test==4){
  CHECK(submit(p,1,100,1,1000));tick(1000,true);CHECK(LiveGhost::visualState(&out));u32 token=out.recordingToken;
  q=pose(1001);CHECK(submit(q,2,150,1,1050));tick(1050,true);
  CHECK(LiveGhost::visualState(&out)&&out.x==1001&&out.visualQf==0&&out.recordingToken!=token);
  token=out.recordingToken;CHECK(submit(q,3,1200,1,2100));tick(2100,true);
  CHECK(LiveGhost::visualState(&out)&&out.recordingToken!=token);
  CHECK(setName("1234567890123456",16));CHECK(!setName("12345678901234567",17));
  CHECK(!setName("bad\nname",8));CHECK(!setName(nullptr,1));CHECK(!setName("",0));
 }else if(test==5){
  CHECK(submit(q,1,100,1,1000));tick(1000,true);
  CHECK(Ghost::renderVisualState(0,&out)&&out.x==-1);
  CHECK(Ghost::renderVisualState(1,&out)&&out.x==100);
  Ghost::preparation=true;CHECK(Ghost::renderVisualState(1,&out)&&out.x==-2);
  Ghost::preparation=false;Ghost::watch=true;CHECK(Ghost::renderVisualState(1,&out)&&out.x==-2);
  Ghost::watch=false;tick(2001,true);CHECK(!Ghost::renderVisualState(1,&out));
  CHECK(!Ghost::renderVisualState(2,&out));CHECK(!Ghost::renderVisualState(1,nullptr));
 }else if(test==6){
  SusamunePracticeInput first={},second={},input={};
  first.buttons=0x100;first.stickX=-80;first.substickY=37;first.triggerR=160;
  second.buttons=0x200;second.stickX=80;second.substickY=-37;second.triggerR=255;
  CHECK(submit(p,1,100,1,1000,&first));CHECK(submit(q,2,200,1,1100,&second));
  tick(1100,true);CHECK(inputState(&input));CHECK(input.buttons==0x100&&input.stickX==-80&&input.substickY==37&&input.triggerR==160);
  tick(1190,true);CHECK(inputState(&input)&&input.buttons==0x100);
  tick(1200,true);CHECK(inputState(&input));CHECK(input.buttons==0x200&&input.stickX==80&&input.substickY==-37&&input.triggerR==255);
  tick(2101,true);CHECK(!inputState(&input));tick(1200,false);CHECK(!inputState(&input));
  CHECK(submit(q,1,1,2,1400));tick(1400,true);CHECK(inputState(&input)&&input.buttons==0&&input.stickX==0&&input.triggerR==0);
  q.visible=false;CHECK(submit(q,2,2,2,1500,&first));tick(1580,true);CHECK(!inputState(&input));
  CHECK(!inputState(nullptr));
 }else if(test==8){
  // Bursty arrival (three poses at once, up to 66 ms late) must not make the opponent
  // stutter: steady motion stays monotonic and the delay grows to cover it.
  float previous=-1;unsigned packet=0;
  for(unsigned now=1000;now<4000;now+=17){
   while(packet<90){const u32 remote=100+33*packet,arrive=100+33*(packet/3*3+2)+900;
    if(arrive>now)break;CHECK(submit(pose(remote),packet+1,remote,1,arrive));++packet;}
   if(!packet)continue;tick(now,true);CHECK(LiveGhost::visualState(&out));
   CHECK(out.x+.01f>=previous);previous=out.x;
   if(now>2500){const float behind=float(now-900)-out.x;CHECK(behind>=99&&behind<=100+s.delayMs+1);}
  }
  CHECK(s.jitter>=20&&s.delayMs>=20&&s.delayMs<=100&&s.offset>=900&&s.offset<=905);
  // A big jump or level change snaps without lerping.
  CHECK(submit(pose(5000),200,100+33*90,1,4100));tick(4100,true);CHECK(LiveGhost::visualState(&out)&&out.x==5000);
  CHECK(sizeof(s.samples)/sizeof(s.samples[0])==8);
 }else if(test==7){
  SusamunePracticeInput input={};input.buttons=0x80;CHECK(!submit(p,1,100,1,1000,&input));
  input.buttons=0x8000;CHECK(!submit(p,1,100,1,1000,&input));input.buttons=0x1f7f;
  input.error=-1;CHECK(!submit(p,1,100,1,1000,&input));input.error=0;input.flags=1;
  CHECK(!submit(p,1,100,1,1000,&input));input.flags=0;CHECK(submit(p,1,100,1,1000,&input));
  setInputsShown(false);CHECK(!inputsShown());reset();CHECK(!inputsShown());setInputsShown(true);CHECK(inputsShown());
 }else if(test==10){
  // Lost updates conceal a stop. A fresh stop corrects prediction gradually,
  // then converges exactly; a real warp still takes effect immediately.
  CHECK(submit(pose(0),1,0,1,1000));CHECK(submit(pose(100),2,100,1,1100));
  tick(1250,true);CHECK(LiveGhost::visualState(&out)&&close(out.x,150));
  CHECK(submit(pose(100),3,200,1,1250));
  float prior=out.x;
  for(unsigned now=1267;now<=1369;now+=17){
   tick(now,true);CHECK(LiveGhost::visualState(&out));
   CHECK(out.x<=prior+.01f&&out.x>=100&&prior-out.x<=9);prior=out.x;
  }
  CHECK(close(out.x,100));
  CHECK(submit(pose(2000),4,400,1,1400));tick(1400,true);
  CHECK(LiveGhost::visualState(&out)&&out.x==2000);
 }else if(test==11){
  // Mixed 25/30 Hz and missing movement packets must not add delay or drift
  // to straight motion once the initial interpolation buffer is populated.
  for(unsigned interval=33;interval<=40;interval+=7){
   reset();unsigned packet=0;float prior=-1;
   for(unsigned now=1000;now<5000;now+=17){
    while(packet*interval+1000<=now){
     const unsigned t=packet*interval;
     if(packet%5!=2&&packet%5!=3)CHECK(submit(pose(t),packet+1,t,1,t+1000));
     ++packet;
    }
    tick(now,true);CHECK(LiveGhost::visualState(&out));
    if(now>=1200)CHECK(close(out.x,float(now-1100))&&out.x>prior);
    prior=out.x;
   }
  }
 }else if(test==9){
  LiveRace::grouped=true;LiveRace::group.config.players=4;
  for(unsigned i=0;i<3;++i){CHECK(submitFor(i,pose(100*i),1,100,1,1000,nullptr));tickFor(i,1000,true);}
  for(unsigned i=0;i<3;++i){CHECK(Ghost::renderVisualState(i,&out));CHECK(out.x==100*i);}
  CHECK(!Ghost::renderVisualState(3,&out));resetFor(1);CHECK(!Ghost::renderVisualState(1,&out));
  CHECK(Ghost::renderVisualState(0,&out)&&out.x==0);CHECK(Ghost::renderVisualState(2,&out)&&out.x==200);
  CHECK(submitFor(1,pose(900),1,10,2,1100,nullptr));tickFor(1,1100,true);CHECK(Ghost::renderVisualState(1,&out)&&out.x==900);
 }
 return 0;
}
'''
        cls.generated = code
        directory = Path(cls.temp.name)
        cpp, dll = directory / "test.cpp", directory / "test.dll"
        cpp.write_text(code)
        result = subprocess.run([str(compiler), "--target=x86_64-pc-windows-msvc", "-shared", "-nostdlib",
                        "-fno-builtin", "-fno-exceptions", "-fno-rtti", "-fuse-ld=lld", "-Wl,/noentry", "-O2", "-ffast-math",
                        "-I", str(ROOT / "include"), str(cpp), "-o", str(dll)],
                       capture_output=True, text=True)
        if result.returncode:
            raise RuntimeError(result.stdout + result.stderr)
        cls.lib = C.CDLL(str(dll))
        cls.addClassCleanup(lambda: _ctypes.FreeLibrary(cls.lib._handle))

    def test_timeline_and_input_boundaries(self):
        self.assertLess(self.lib.stateBytes(), 2048)
        for number, name in enumerate(("interpolation/stale", "ordering/scene", "wrap",
                                       "invalid poses", "teleport/name", "Watch provider",
                                       "matching input timeline", "input validation and toggle",
                                       "jitter buffer", "three channels and independent reconnect",
                                       "prediction correction after a missing stop", "mixed rate packet loss")):
            with self.subTest(name=name):
                line = self.lib.scenario(number)
                self.assertEqual(line, 0, self.generated.splitlines()[line - 1] if line else "")


if __name__ == "__main__":
    unittest.main()
