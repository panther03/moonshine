"""Run Dolphin's Records save/reset state machine with a controllable card."""
import ctypes as C
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = r'''
#define IS_EMULATOR 1
#define SUSAMUNE_VERSION_JP 1
#include "susamune/records_persistence.hxx"
#include "susamune/emulator_persistence.hxx"
extern "C" void *memcpy(void *out, const void *in, __SIZE_TYPE__ size) {
    auto *d=static_cast<u8 *>(out);auto *s=static_cast<const u8 *>(in);
    while(size--)*d++=*s++;return out;
}
extern "C" void *memset(void *out,int byte,__SIZE_TYPE__ size) {
    auto *d=static_cast<u8 *>(out);while(size--)*d++=byte;return out;
}
namespace Records {
u8 bits[ACHIEVEMENT_BYTES];
u32 stats[STAT_CAPACITY];
bool changed,newUnlock;
void adopt(const u8 *a,const u32 *s){memcpy(bits,a,sizeof(bits));memcpy(stats,s,sizeof(stats));}
void stageInto(u8 *a,u32 *s){memcpy(a,bits,sizeof(bits));memcpy(s,stats,sizeof(stats));}
void reconcileRegionalStats(const u32 (*)[STAT_CAPACITY],u8){}
bool dirty(){return changed;}
bool achievementDirty(){return newUnlock;}
void clearDirty(){changed=newUnlock=false;}
u32 stat(StatId id){return stats[id];}
void resetProgress(){memset(bits,0,sizeof(bits));memset(stats,0,sizeof(stats));changed=newUnlock=true;}
}
namespace EmulatorPersistence {
static Progress staged;
static u32 requests,completed,errorCode;
static bool ready;
Progress *lockProgress(){return ready?&staged:nullptr;}
void unlock(){}
u32 commitProgress(){return ++requests;}
SaveResult poll(u32 ticket,u32 *error){
    if(ticket!=completed)return SAVE_PENDING;
    *error=errorCode;return errorCode?SAVE_ERROR:SAVE_OK;
}
}
static u32 regions[SUSAMUNE_PROGRESS_REGION_COUNT-1][Records::STAT_CAPACITY];
#undef SUSAMUNE_MEM2_REGIONAL_RUNTIME_PPC_BASE
#define SUSAMUNE_MEM2_REGIONAL_RUNTIME_PPC_BASE (&regions)
'''
EXPORTS = r'''
#define API extern "C" __declspec(dllexport)
API void start(int haveCard){
    EmulatorPersistence::ready=haveCard;
    EmulatorPersistence::staged={};
    EmulatorPersistence::staged.stats[0][0]=5;
    EmulatorPersistence::staged.stats[1][0]=9;
    EmulatorPersistence::staged.achievements[0]=1;
    EmulatorPersistence::requests=EmulatorPersistence::completed=EmulatorPersistence::errorCode=0;
    Records::resetProgress();Records::clearDirty();
    RecordsPersistence::init();RecordsPersistence::onPersistenceReady();
}
API void modify(unsigned bit,unsigned stat){
    Records::bits[0]|=bit;Records::stats[0]+=stat;Records::changed=true;
    if(bit)Records::newUnlock=true;
}
API void tick(unsigned n){while(n--)RecordsPersistence::update();}
API void checkpoint(){RecordsPersistence::checkpoint();}
API void reset(){RecordsPersistence::resetAll();}
API void acknowledge(unsigned error){
    EmulatorPersistence::completed=EmulatorPersistence::requests;
    EmulatorPersistence::errorCode=error;
}
API unsigned issued(){return EmulatorPersistence::requests;}
API unsigned bits(){return EmulatorPersistence::staged.achievements[0];}
API unsigned stat(){return RecordsPersistence::stat(RecordsPersistence::SCOPE_GLOBAL,static_cast<Records::StatId>(0));}
API unsigned saved(bool all){return EmulatorPersistence::staged.stats[0][0]+(all?EmulatorPersistence::staged.stats[1][0]:0);}
API bool persistent(){return RecordsPersistence::persistent();}
API unsigned error(){return RecordsPersistence::lastError();}
'''


class DolphinRecordsPersistenceTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        compiler = ROOT / "toolchain/clang++.exe"
        if not compiler.exists():
            raise unittest.SkipTest("Bundled Windows compiler required")
        folder = tempfile.TemporaryDirectory(prefix="ms-records-")
        cls.addClassCleanup(folder.cleanup)
        source = (ROOT / "src/records_persistence.cpp").read_text(encoding="utf-8")
        source = source[source.index("namespace {"):]
        cpp = Path(folder.name) / "fixture.cpp"
        cpp.write_text(FIXTURE + source + EXPORTS, encoding="ascii")
        dll = cpp.with_suffix(".dll")
        command = [str(compiler), "--target=x86_64-pc-windows-msvc", "-shared", "-nostdlib",
                   "-fno-builtin", "-fuse-ld=lld", "-Wl,/noentry", "-I", str(ROOT / "include"),
                   str(cpp), "-o", str(dll)]
        result = subprocess.run(command, capture_output=True, text=True)
        if result.returncode:
            raise AssertionError(result.stderr)
        cls.lib = C.CDLL(str(dll))
        cls.addClassCleanup(lambda: C.windll.kernel32.FreeLibrary(C.c_void_p(cls.lib._handle)))
        cls.lib.persistent.restype = C.c_bool
        cls.lib.saved.argtypes = [C.c_bool]

    def setUp(self):
        self.lib.start(1)

    def test_slot_b_adopts_regional_stats_and_absent_card_remains_session_only(self):
        self.assertTrue(self.lib.persistent())
        self.assertEqual(self.lib.stat(), 14)
        self.lib.start(0)
        self.assertFalse(self.lib.persistent())
        self.lib.modify(2, 1)
        self.lib.tick(1)
        self.assertEqual((self.lib.issued(), self.lib.stat()), (0, 1))

    def test_unlock_saves_immediately_and_pending_payload_is_not_mutated(self):
        self.lib.modify(2, 2)
        self.lib.tick(1)
        self.assertEqual((self.lib.issued(), self.lib.bits(), self.lib.saved(True)), (1, 3, 16))
        self.lib.modify(4, 1)
        self.lib.tick(1)
        self.assertEqual((self.lib.issued(), self.lib.bits(), self.lib.saved(True)), (1, 3, 16))
        self.lib.acknowledge(0)
        self.lib.tick(1)
        self.assertEqual((self.lib.issued(), self.lib.bits(), self.lib.saved(True)), (2, 7, 17))

    def test_checkpoint_write_retries_after_a_card_error(self):
        self.lib.modify(0, 2)
        self.lib.tick(1)
        self.assertEqual(self.lib.issued(), 0)
        self.lib.checkpoint()
        self.lib.tick(1)
        self.assertEqual(self.lib.issued(), 1)
        self.lib.acknowledge(5)
        self.lib.tick(300)
        self.assertEqual((self.lib.issued(), self.lib.error()), (1, 5))
        self.lib.tick(1)
        self.assertEqual((self.lib.issued(), self.lib.saved(False)), (2, 7))

    def test_reset_updates_both_sectors_even_during_an_older_pending_save(self):
        self.lib.modify(2, 1)
        self.lib.tick(1)
        self.lib.reset()
        self.lib.acknowledge(0)
        self.lib.tick(1)
        self.assertEqual((self.lib.issued(), self.lib.bits(), self.lib.saved(True)), (2, 0, 0))
        self.lib.acknowledge(0)
        self.lib.tick(1)
        self.assertEqual(self.lib.issued(), 3)
        self.lib.acknowledge(0)
        self.lib.tick(1)
        self.assertEqual(self.lib.issued(), 3)

if __name__ == "__main__":
    unittest.main()
