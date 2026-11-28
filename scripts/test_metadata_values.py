"""Read the production metadata sampler against known movement/floor/nozzle states."""
import pathlib, re, subprocess, tempfile, unittest
from test_practice_tape import function_source
ROOT=pathlib.Path(__file__).resolve().parents[1]
class MetadataValuesTests(unittest.TestCase):
    def test_values_and_discontinuities(self):
        source=(ROOT/'src/metadata_values.cpp').read_text()
        source=re.sub(r'^#include .*\n','',source,flags=re.M)
        source=source.replace('extern "C" f32 metadataSquareRoot(f32) asm("sqrtf__3stdFf");','float metadataSquareRoot(float f){return std::sqrt(f);}')
        source=source.replace("atan2f(", "instrumentedAtan2(")
        mario=(ROOT/'include/SMS/Player/Mario.hxx').read_text()
        enums=mario[mario.index('enum State : u32'):];enums=enums[:enums.index('};')+2]
        extra=(ROOT/'include/susamune/metadata_values.hxx').read_text().split('namespace MetadataValues {',1)[1]
        shim=r"""
#include <cmath>
#include <cstdio>
#include <cassert>
#include <cstring>
#include "susamune/collision_geometry.h"
typedef unsigned u32;typedef unsigned short u16;typedef float f32;
static unsigned atanCalls;
float instrumentedAtan2(float x,float y){++atanCalls;return std::atan2(x,y);}
namespace PackedText {const char *at(const char*p,int n){while(n--)while(*p++){}return p;}}
struct Vec{float x,y,z;};
struct TBGCheckData {u16 mFlags,mType;Vec mNormal;};
template<class T>struct Param{T v;T get()const{return v;}};
struct Nozzle {struct {Param<int> mAmountMax,mTriggerTime;} mEmitParams;};
struct TNozzleTrigger:Nozzle {enum {INACTIVE,ACTIVE,DEAD};int mSprayState,mSprayQuarterFramesLeft;};
struct TWaterGun {Nozzle mNozzleDeform;TNozzleTrigger mNozzleHover;int mCurrentWater;};
struct TMario { ENUMS Vec mSpeed,mTranslation;u32 mState;float mFloorBelow;
 TBGCheckData*mFloorTriangle;TWaterGun*mFludd;struct{bool mHasFludd;}mAttributes;};
namespace MetadataValues { EXTRA
""".replace('ENUMS',enums).replace('EXTRA',extra)
        main=r"""
int main(){
 using namespace MetadataValues;
 TMario m={};reset();char out[80];
 m.mSpeed={3,80,4};auto v=read(&m,4);assert(fabs(v.direction-36.8699f)<.001f&&v.gain==0);
 m.mSpeed={6,2,8};v=read(&m,8);assert(fabs(v.gain-5)<.001f);
 assert(read(&m,8).gain==5);assert(read(&m,16).gain==0);
 m.mSpeed={-1,0,0};assert(fabs(read(&m,20).direction-270)<.001f);
 m.mSpeed={0,0,0};v=read(&m,24);format(out,sizeof(out),0,v);assert(!strcmp(out,"--"));
 v=read(&m,4);assert(v.gain==0);reset();assert(read(&m,8).gain==0);
 TBGCheckData floor={0,2,{.6f,.8f,0}};m.mFloorTriangle=&floor;m.mFloorBelow=100;m.mTranslation.y=125;
 v=read(&m,12);assert(v.height==25&&fabs(v.slope-36.8699f)<.001f);format(out,sizeof(out),5,v);assert(!strcmp(out,"Slippery 0002"));
 floor.mFlags=0x10;v=read(&m,16);format(out,sizeof(out),2,v);assert(!strcmp(out,"--"));
 m.mState=TMario::STATE_WALLJUMP;v=read(&m,20);format(out,sizeof(out),3,v);assert(!strcmp(out,"Wallkick"));
 m.mState=0xdeadbeef;v=read(&m,24);format(out,sizeof(out),3,v);assert(strstr(out,"DEADBEEF"));
 TWaterGun gun={};m.mFludd=&gun;m.mAttributes.mHasFludd=true;
 gun.mCurrentWater=150;gun.mNozzleDeform.mEmitParams.mAmountMax.v=300;gun.mNozzleHover.mEmitParams.mTriggerTime.v=300;
 v=read(&m,28);assert(v.water==50&&v.hover==300);
 gun.mNozzleHover.mSprayState=TNozzleTrigger::ACTIVE;gun.mNozzleHover.mSprayQuarterFramesLeft=137;
 assert(read(&m,32).hover==137);gun.mNozzleHover.mSprayState=TNozzleTrigger::DEAD;assert(read(&m,36).hover==0);
 gun.mNozzleHover.mSprayState=0;gun.mCurrentWater=0;assert(read(&m,40).hover==0);
 m.mAttributes.mHasFludd=false;v=read(&m,44);format(out,sizeof(out),6,v);assert(!strcmp(out,"--"));

 floor.mFlags=0;m.mAttributes.mHasFludd=true;gun.mCurrentWater=150;
 m.mSpeed={3,0,4};reset();atanCalls=0;
 const auto hidden=read(&m,48,0);
 assert(atanCalls==0&&!hidden.ground&&!hidden.fludd);
 m.mSpeed={6,0,8};
 assert(read(&m,52,2).gain==5&&atanCalls==0);
 const auto full=read(&m,52);
 assert(atanCalls==2);
 for(unsigned field=0;field<8;++field) {
  atanCalls=0;
  const auto selected=read(&m,52,1u<<field);
  char expected[80];
  format(expected,sizeof(expected),field,full);
  format(out,sizeof(out),field,selected);
  assert(!strcmp(expected,out)&&atanCalls==(field==0||field==4?1u:0u));
 }
}
"""
        display = ROOT / "src/metadata_display.cpp"
        text = display.read_text()
        native_fields = (ROOT / "include/susamune/metadata_display.hxx").read_text().split("enum Field", 1)[1].split("};", 1)[0]
        native_fields = "class MetadataDisplay { public: enum Field" + native_fields + "}; };"
        values = text[text.index("struct Values {"):]
        values = values[:values.index("};") + 2]
        ids = text[text.index("constexpr char kTokenIds[] ="):text.index("constexpr u8 kMaximumValueSlots[]")]
        template = text[text.index("const char kDefaultFormat[] ="):text.index("static_assert(sizeof(kDefaultFormat)")]
        formatter = "\n".join(function_source(display, signature) for signature in (
            "inline int clampi(", "int fieldPrecision(", "char lower(", "bool tokenEquals(",
            "int tokenField(", "int tokenPrecision(", "void formatValue(char *out, u32 cap, int field, int precision, const Values &v) {",
            "void append(", "void appendRange(", "bool formatCustomLine(",
        ))
        formatter = ('#define SUSAMUNE_GLYPH_A "A"\n' + native_fields +
                     "typedef unsigned char u8; typedef short s16;\n" +
                     values + ids + template + formatter)
        main = main.replace("int main(){", r"""
void checkPrecision() {
 Values v={};v.x=1.125f;v.hSpd=2.125f;v.extra.gain=3.125f;
 v.extra.direction=1.125f;v.extra.slope=4.125f;v.extra.water=5.125f;v.extra.hover=137;
 v.extra.moving=v.extra.ground=v.extra.fludd=true;v.angle=42;v.qf=3;
 v.extra.action=TMario::STATE_WALLJUMP;
 char out[80],expected[80];
 formatValue(out,sizeof(out),MetadataDisplay::FIELD_X,fieldPrecision(MetadataDisplay::FIELD_X,0),v);
 assert(!strcmp(out,"1"));
 formatValue(out,sizeof(out),MetadataDisplay::FIELD_HSPD,fieldPrecision(MetadataDisplay::FIELD_HSPD,0),v);
 assert(!strcmp(out,"2.12"));
 formatValue(out,sizeof(out),MetadataDisplay::FIELD_GAIN,fieldPrecision(MetadataDisplay::FIELD_GAIN,0),v);
 assert(!strcmp(out,"3.12"));
 for(int p=0;p<=5;++p) {
  v.decimalMode=p+1;
  const int fields[]={MetadataDisplay::FIELD_X,MetadataDisplay::FIELD_HSPD,MetadataDisplay::FIELD_GAIN,
    MetadataDisplay::FIELD_DIRECTION,MetadataDisplay::FIELD_SLOPE,MetadataDisplay::FIELD_WATER};
  const double amounts[]={1.125,2.125,3.125,1.125,4.125,5.125};
  const char *suffix[]={"","",""," deg"," deg"," pct"};
  for(int i=0;i<6;++i) {
   std::snprintf(expected,sizeof(expected),"%.*f%s",p,amounts[i],suffix[i]);
   formatValue(out,sizeof(out),fields[i],fieldPrecision(fields[i],v.decimalMode),v);
   assert(!strcmp(out,expected));
  }
  formatValue(out,sizeof(out),MetadataDisplay::FIELD_ANGLE,p,v);assert(!strcmp(out,"42"));
  formatValue(out,sizeof(out),MetadataDisplay::FIELD_QF,p,v);assert(!strcmp(out,"3"));
  formatValue(out,sizeof(out),MetadataDisplay::FIELD_HOVER,p,v);assert(!strcmp(out,"137 QF"));
  formatValue(out,sizeof(out),MetadataDisplay::FIELD_ACTION,p,v);assert(!strcmp(out,"Wallkick"));
 }
 u32 pos=0;
 const char custom[]="<x> <HSpd|.1> <gain|.4> <angle> <action>";
 formatCustomLine(custom,strlen(custom),v,pos,out,sizeof(out));
 assert(!strcmp(out,"1.12500 2.1 3.1250 42 Wallkick"));
 pos=0;
 formatCustomLine(kDefaultFormat,sizeof(kDefaultFormat)-1,v,pos,out,sizeof(out));
 assert(!strcmp(out,"X 1.12500"));
}
int main(){
 checkPrecision();
""")
        with tempfile.TemporaryDirectory(dir=ROOT/'build') as folder:
            folder=pathlib.Path(folder);cpp=folder/'sample.cpp';exe=folder/'sample.exe'
            cpp.write_text(shim+source+formatter+main)
            compiled = subprocess.run(['C:/msys64/mingw64/bin/g++.exe','-std=c++17','-O2','-static','-I',str(ROOT/'include'),str(cpp),'-o',str(exe)],capture_output=True,text=True)
            self.assertEqual(compiled.returncode, 0, compiled.stderr)
            executed = subprocess.run([str(exe)],capture_output=True,text=True)
            self.assertEqual(executed.returncode, 0, executed.stderr)
if __name__=='__main__':unittest.main()
