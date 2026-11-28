"""Exercise the forced dialogue fallback without relying on heap addresses."""
import ctypes as C
from pathlib import Path
import subprocess
import tempfile
import unittest

from test_iling_attempt_lifecycle import function

ROOT=Path(__file__).resolve().parents[1]


class FastTextMessageTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp=tempfile.TemporaryDirectory(prefix='moonshine-fast-text-')
        cls.addClassCleanup(cls.temp.cleanup)
        source=(ROOT/'src/features.cpp').read_text()
        # PPC pointers are 32 bits; use the host pointer width only for the
        # address arithmetic while leaving the retail entry offset 32-bit.
        body=function(source,'setupFastTextBox').replace(
            'reinterpret_cast<u32>(message)','reinterpret_cast<uintptr_t>(message)')
        scene_source = (ROOT/'src/ghost_stage_context.cpp').read_text()
        runtime_source = (ROOT/'src/ghost_world_runtime.cpp').read_text()
        fixtures = r'''
using u32=unsigned;
using uintptr_t=__UINTPTR_TYPE__;
enum SettingId { SETTING_FAST_TEXT, OTHER_SETTING, SETTING_COUNT };
struct Settings {
    bool enabled, other;
    bool getBool(SettingId id) const { return id == SETTING_FAST_TEXT ? enabled : other; }
} gSettings;
struct TMarDirector { unsigned mAreaID, mEpisodeID; };
struct TGameSequence { enum { AREA_MONTE=0x8, AREA_MONTEEX0=0x2a }; };
static TMarDirector retailStage;
static TMarDirector *currentStage, *sDirector;
static unsigned sArea, sEpisode;
namespace RetailInput { TMarDirector *stageDirector() { return currentStage; } }
namespace GhostSimulation { enum { EFFECTIVE_FAST_TEXT=40 }; }
namespace GhostWorldRuntime {
    bool enabled;
    struct {
        bool active, error;
        struct { bool active; } settingsLease;
        struct {
            struct { unsigned scene; } stage;
            unsigned char settings[64];
        } replay;
    } s;
'''
        fixtures += function(runtime_source, 'active') + function(runtime_source, 'recordedFastText')
        fixtures += '\n}\nnamespace GhostStageContext {' + function(scene_source, 'fastTextSuppressed') + '\n}\n'
        fixtures += function(source, 'featureEnabled')
        fixtures += r'''
struct Patch { u32 addrState, value; };
constexpr u32 kPatchFeatureMask=0x1f000000, kPatchEarly=0x20000000,
    kPatchCaptured=0x40000000, kPatchOn=0x80000000;
constexpr int kNumFeaturePatches=5;
Patch gFeaturePatches[kNumFeaturePatches] = {
    {0x22000001, 0x21}, {0x01000002, 0x22}, {3, 0x23}, {4, 0x24}, {0x02000005, 0x25}
};
u32 gPatchOrig[4], gameWords[]={0, 0x11, 0x12, 0x13, 0x14, 0x15};
u32 patchAddr(Patch p) { return p.addrState & 0xffff; }
u32 patchMask(Patch) { return ~0u; }
void writeGameCode(u32 addr, u32 word) { gameWords[addr] = word; }
int calls;
const void *seenTalk;
const u32 *seenEntry;
const char *seenText;
void retailSetupTextBox(void *talk, const void *data, const u32 *entry) {
    ++calls;
    seenTalk=talk;
    seenEntry=entry;
    seenText=reinterpret_cast<const char*>(reinterpret_cast<uintptr_t>(data)+*entry);
}
'''
        fixtures += function(source, 'applyPatches').replace('*reinterpret_cast<volatile u32 *>(addr)', 'gameWords[addr]')
        fixtures += function(source, 'featuresApplyStageFastText')
        exports=r'''
#define API extern "C" __declspec(dllexport)
API void scene(int area, unsigned episode, int setupArea=-1, unsigned setupEpisode=0) {
    currentStage=area < 0 ? nullptr : &retailStage;
    retailStage={unsigned(area), episode};
    sDirector=setupArea < 0 ? nullptr : currentStage;
    sArea=unsigned(setupArea);
    sEpisode=setupEpisode;
}
API void apply(int on,int skip,void*talk,const void*text,const u32*entry){
    gSettings.enabled=on;
    scene(skip ? 0x8 : 1, skip ? 4 : 0);
    calls=0;
    const void*base=reinterpret_cast<const void*>(reinterpret_cast<uintptr_t>(text)-*entry);
    setupFastTextBox(talk,base,entry);
}
API void configure(unsigned preference, unsigned other) { gSettings={preference!=0,other!=0}; }
API int preference(){return gSettings.enabled;}
API int effective(){return featureEnabled(SETTING_FAST_TEXT);}
API void patches(int stageOnly){if(stageOnly) featuresApplyStageFastText(); else applyPatches(false);}
API unsigned word(unsigned slot){return gameWords[slot];}
API void replay(unsigned sceneId,unsigned state,unsigned recorded){
    using namespace GhostWorldRuntime;
    enabled=state&1;
    s.active=state&2;
    s.settingsLease.active=state&4;
    s.error=state&8;
    s.replay.stage.scene=sceneId;
    s.replay.settings[GhostSimulation::EFFECTIVE_FAST_TEXT]=recorded;
}
API const char*text(){return seenText;}
API const void*talk(){return seenTalk;}
API const u32*entry(){return seenEntry;}
API int count(){return calls;}
'''
        cls.libs={}
        for region in ('JP','US','PAL'):
            path=Path(cls.temp.name)/(region+'.cpp');path.write_text(fixtures+body+exports)
            result=subprocess.run([str(ROOT/'toolchain/clang++.exe'),
                '--target=x86_64-pc-windows-msvc','-shared','-nostdlib','-fuse-ld=lld',
                '-Wl,/noentry','-O2','-DSUSAMUNE_VERSION_'+region+'=1',str(path),
                '-o',str(path.with_suffix('.dll'))],capture_output=True,text=True)
            if result.returncode:raise RuntimeError(result.stdout+result.stderr)
            lib=C.CDLL(str(path.with_suffix('.dll')))
            lib.apply.argtypes=[C.c_int,C.c_int,C.c_void_p,C.c_void_p,C.c_void_p]
            lib.scene.argtypes=[C.c_int,C.c_uint,C.c_int,C.c_uint]
            lib.configure.argtypes=[C.c_uint,C.c_uint]
            lib.replay.argtypes=[C.c_uint,C.c_uint,C.c_uint]
            lib.patches.argtypes=[C.c_int]
            lib.word.argtypes=[C.c_uint]
            lib.word.restype=C.c_uint
            lib.text.restype=C.c_char_p
            lib.talk.restype=lib.entry.restype=C.c_void_p
            cls.libs[region]=lib
            cls.addClassCleanup(lambda lib=lib:C.windll.kernel32.FreeLibrary(C.c_void_p(lib._handle)))

    def invoke(self,lib,on,suppress,offset):
        entry=(C.c_uint*3)(offset,0x12345678,0x90abcdef)
        text=C.create_string_buffer(b'!!!ERROR!!! Message could not be loaded')
        original=bytes(entry)
        lib.apply(on,suppress,0x1234,text,entry)
        self.assertEqual(lib.count(),1)
        self.assertEqual(lib.talk(),0x1234)
        self.assertEqual(lib.entry(),C.addressof(entry))
        self.assertEqual(bytes(entry),original,'Live message attributes were modified')
        self.assertEqual(text.value,b'!!!ERROR!!! Message could not be loaded')
        return lib.text()

    def test_enabled_uses_short_literal_for_any_live_resource_offset(self):
        for region,lib in self.libs.items():
            for offset in (0,1,0x3e,0x400,0x1247,0x20000):
                expected={'JP':b'\x81\x49'*3,'PAL':b'!!!','US':b'!'}[region]
                self.assertEqual(self.invoke(lib,1,0,offset),expected,(region,offset))

    def test_off_passes_the_real_message_through(self):
        for lib in self.libs.values():
            self.assertEqual(self.invoke(lib,0,0,0x7e),b'!!!ERROR!!! Message could not be loaded')

    def test_pianta_five_suppression_keeps_retail_dialogue(self):
        for lib in self.libs.values():
            self.assertEqual(self.invoke(lib,1,1,0x122),b'!!!ERROR!!! Message could not be loaded')

    def test_pianta_five_parent_and_secret_restore_the_live_preference_on_exit(self):
        for region,lib in self.libs.items():
            lib.replay(0,0,0)
            for preference in (0,1):
                lib.configure(preference,0)
                for area,episode in [(1,0),(8,3),(8,4),(0x2a,0),(0x2a,1),(8,4),(-1,0),(8,5),(8,7),(0x28,0)]:
                    with self.subTest(region=region,preference=preference,area=area,episode=episode):
                        lib.scene(area,episode,-1,0)
                        pianta_five = area == 0x2a or (area == 8 and episode == 4)
                        self.assertEqual(lib.effective(), preference and not pianta_five)
                        self.assertEqual(lib.preference(), preference)

    def test_setup_and_departure_only_sync_the_fast_text_patch_words(self):
        for lib in self.libs.values():
            lib.replay(0,0,0)
            lib.configure(1,0)
            lib.scene(1,0,-1,0)
            lib.patches(0)
            self.assertEqual([lib.word(slot) for slot in range(1,6)], [0x11,0x22,0x23,0x24,0x15])

            lib.configure(1,1)
            # Right after the retail Director is published its fields may be stale.
            lib.scene(1,0,8,4)
            lib.patches(1)
            self.assertEqual([lib.word(slot) for slot in range(1,6)], [0x11,0x12,0x13,0x14,0x15])
            # The loaded director then owns episode 5 through the outgoing warp.
            lib.scene(8,4,8,4)
            lib.patches(0)
            self.assertEqual([lib.word(slot) for slot in range(1,6)], [0x11,0x12,0x13,0x14,0x25])
            # The next stage restores Fast Text before retail setup.
            lib.scene(8,4,8,5)
            lib.patches(1)
            self.assertEqual([lib.word(slot) for slot in range(1,6)], [0x11,0x22,0x23,0x24,0x25])

    def test_existing_watch_uses_recorded_fast_text_for_its_own_scene(self):
        for lib in self.libs.values():
            lib.configure(1,0)
            for area,episode in [(8,4),(0x2a,0)]:
                with self.subTest(area=area):
                    live_scene = (area << 8) | episode
                    lib.scene(1,0,area,episode)
                    lib.replay(live_scene,7,0)
                    self.assertEqual(lib.effective(),0)
                    lib.replay(live_scene,7,1)
                    self.assertEqual(lib.effective(),1)
                    for state in (3,5,6,15):
                        lib.replay(live_scene,state,1)
                        self.assertEqual(lib.effective(),0)
                    lib.replay(0x0805,7,1)
                    self.assertEqual(lib.effective(),0)
            lib.replay(0,0,0)

    def test_pianta_fast_text_applies_before_the_retail_setup_worker(self):
        source = (ROOT/'src/ghost_stage_context.cpp').read_text()
        setup = function(source, 'susamuneGhostStageSetup')
        self.assertLess(setup.index('sArea = area'), setup.index('GhostWorldRuntime::stageSetup'))
        self.assertLess(setup.index('GhostWorldRuntime::stageSetup'), setup.index('featuresApplyStageFastText'))
        self.assertLess(setup.index('featuresApplyStageFastText'), setup.index('director->setup'))

    def test_only_the_audited_fallback_call_is_replaced(self):
        source=(ROOT/'src/features.cpp').read_text()
        early=function(source,'featuresApplyEarly')
        self.assertIn('SUSAMUNE_MEM1_ADDR(0x8021530cu, 0x80153e1cu, 0x80148d9cu)',early)
        self.assertEqual(early.count('&setupFastTextBox'),1)
        self.assertNotIn('resolveFastTextPalMsg',source)
        self.assertNotIn('FHEAP',source)
        self.assertNotIn('FAST_TEXT_PAL_LANG_ADDR',source)


if __name__=='__main__':unittest.main()
