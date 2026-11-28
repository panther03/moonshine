"""Run production state-load queue code with controlled binds, prompts and card IO."""

import ctypes as C
from pathlib import Path
import subprocess
import tempfile
import unittest

from test_practice_tape import function_source

ROOT = Path(__file__).resolve().parents[1]


class SavestateQueueTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        compiler = ROOT / "toolchain/clang++.exe"
        if not compiler.exists():
            raise unittest.SkipTest("Bundled Windows compiler required")
        cls.folder = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.folder.cleanup)
        source = r'''
#define STORAGE_TEXT(wii,other) wii
typedef unsigned int u32;
typedef long long OSTime;
extern "C" void *memset(void*d,int c,__SIZE_TYPE__ n){unsigned char*p=(unsigned char*)d;while(n--)*p++=(unsigned char)c;return d;}
extern "C" char *strncpy(char*d,const char*s,__SIZE_TYPE__ n){char*out=d;while(n--)*d++=*s?*s++:0;return out;}
static int snprintf(char*d,__SIZE_TYPE__ n,const char*,...){if(n)*d=0;return 0;}
enum BindId { BIND_SAVESTATE_SAVE, BIND_SAVESTATE_LOAD, BIND_SAVESTATE_CYCLE,
       BIND_ATTEMPT_SHOW, BIND_ATTEMPT_ADD, BIND_SAVESTATE_CYCLE_SAVE,
       BIND_SAVESTATE_CYCLE_LOAD, BIND_SAVESTATE_SAVE_2, BIND_SAVESTATE_LOAD_2,
       BIND_SAVESTATE_SAVE_3, BIND_SAVESTATE_LOAD_3, BIND_COUNT };
enum { SETTING_ATTEMPT_COUNTER, SETTING_ATTEMPT_IN_STAGE_CONTROLS };
enum { CARD_ERROR_BUSY = -1 };
static u32 sActiveSlot, sLoadSlot, sPendingSlot, sPendingGeneration;
static bool sAwaitingLoadApproval, sBusy;
struct Selection {u32 id,headerCrc,packedSize;char name[32];};
static Selection sSelectedSD,sPendingSD;
static bool diskOwned,sDiskLoadReady,sDiskRecovered,restoreSucceeds,importSucceeds,archiveRestore;
static u32 deferredSaveMask;
namespace StateStorage {
struct ResultToken {u32 generation;};
static bool borrowed;static u32 consumed,released,ownershipErrors;
static bool consumeResult(ResultToken token){if(!borrowed||token.generation!=123){++ownershipErrors;return false;}borrowed=false;++consumed;return true;}
static bool releaseOwner(){if(borrowed){++ownershipErrors;return false;}++released;return true;}
}
static StateStorage::ResultToken sDiskBorrow;
namespace PracticeSession {
static u32 heldMask,cancelled;
void armLoadHold(u32 mask){heldMask=mask;}
void cancelLoadHold(){heldMask=0;++cancelled;}
}
static OSTime sDiskStarted;
static const char*sDiskStatus;
static u32 imports,importId,importCrc,importSize,rebased,savedSlot;
static void rebaseMissionStopwatch(OSTime){++rebased;}
enum {SUSAMUNE_STATE_MAX_ARCHIVE_ID=9999};
static u32 poolCapacity(){return 100000;}
struct Menu{void toast(const char*){}}menu;static Menu*gMenu=&menu;
static u32 storeChecks, saveCalls, loadCalls, cycleCalls, feedbackCalls;
static u32 loadedSlot, loadedGeneration, pendingAtLoad;
static const char *lastFeedback;
enum {kSnapshotMagic=0x53555341,kSnapshotVersion=99,SUSAMUNE_GAME_VERSION=3};
struct SavestateHeader {u32 magic,version,game_version,heap_addr,area_id,episode_id;};
struct Trace {u32 magic;};
struct GhostData {u32 unused;};
struct StoredState {SavestateHeader header;Trace trace;u32 generation,metadataTag,parentEpisode;GhostData ghost;};
namespace Ghost {static int rngStatus=1;static int savestateRngStatus(const GhostData&){return rngStatus;}}
static StoredState sSlots[3],sCandidate;
static bool validStateStore,transition,sMetadataReady;
static u32 liveParent;
static struct App {void*mCurrentHeap;struct {u32 mAreaID,mEpisodeID;}mCurrentScene;}gpApplication;
static u32 metadataTag(const StoredState&s){return s.generation^s.trace.magic^0x519ab12u;}
static bool validStore(){
    ++storeChecks;
    if(!validStateStore || !sMetadataReady)return false;
    for(const auto &slot:sSlots)
        if(slot.header.magic&&slot.metadataTag!=metadataTag(slot))return false;
    return true;
}
static bool inLoadTransition(){return transition;}
static u32 parentEpisode(){return liveParent;}
namespace GhostRecording {
static int fastStatus,slowStatus;
static int barrierStatus;
static u32 barrierCalls;
static bool handoffPosted;
static bool checkpointLoadPending(){return handoffPosted;}
static bool capturing(){return false;}static bool managed;static bool recordingAllowed(){return true;}static bool ownsSession(){return managed;}
static u32 fastCalls,slowCalls,cancelCalls,lastSlot,lastGeneration;
static int prepareFastCheckpointLoad(const Trace&,u32 slot,u32 gen){++fastCalls;lastSlot=slot;lastGeneration=gen;return fastStatus;}
static int prepareCheckpointLoad(const Trace&,u32 slot,u32 gen){++slowCalls;lastSlot=slot;lastGeneration=gen;return slowStatus;}
static void cancelCheckpointLoad(){++cancelCalls;}
static void abandonCheckpoint(){}
}
namespace GhostTrace {
static bool continuationPending(){return false;}
static u32 ticks, acknowledgement;
static u32 OSGetTick(){return ticks;}
static u32 OSMillisecondsToTicks(u32 ms){return ms;}
static void service(){++ticks;++GhostRecording::barrierCalls;}
static int continuationStatus(){return ticks>=acknowledgement?GhostRecording::barrierStatus:0;}
}
struct Settings {
    bool values[2];
    bool getBool(int id) { return values[id]; }
} gSettings;
struct Binds {
    u32 pressed, values[BIND_COUNT];
    u32 get(int id) { return values[id]; }
    bool wasPressed(int id) { return (pressed & (1u << id)) != 0; }
    bool wasPressedSubsetRaw(int id) { return wasPressed(id); }
    bool recording() { return false; }
    void suppressUntilRelease() {}
} gBinds;
struct Card {
    bool busy;
    int getLastStatus() { return busy ? CARD_ERROR_BUSY : 0; }
} card;
static Card *gpCardManager;
namespace WarpWheel {
bool prompt, approved, requestNeedsPrompt;
bool takeSavestateLoadApproval() { bool out = approved; approved = false; return out; }
bool promptPending() { return prompt; }
bool requestSavestateLoad() { prompt = requestNeedsPrompt; return !prompt; }
}
#define SET_STATUS(text) ((void)0)
namespace JUTGamePad {enum {A=0x100,B=0x200};}
class SavestateManager {
public:
    enum{kSlotCount=3};
    bool mLoadPending;
    static bool diskBusy() { return diskOwned || sDiskLoadReady; }
    u32 mLoadWaitFrames;
    struct SlotInfo { u32 generation; bool valid; };
    SlotInfo slotInfo(u32 slot) { return slot<kSlotCount&&validStore()?SlotInfo{sSlots[slot].generation,true}:SlotInfo{}; }
    bool saveState() {return saveSlotManual(sActiveSlot);}
    bool saveSlotManual(u32 slot){
        if(mLoadPending || archiveRestore || sDiskLoadReady || sAwaitingLoadApproval || diskOwned || sBusy){deferredSaveMask|=1u<<slot;return true;}
        ++saveCalls;savedSlot=slot;return true;
    }
    bool loadOrdinarySlot(u32 slot,u32 generation){
        if(!checkLoadSlot(slot,generation,false)||Ghost::rngStatus<0){GhostRecording::cancelCheckpointLoad();return false;}
        return loadSlot(slot,generation);
    }
    bool loadSlot(u32 slot, u32 generation) {
        if(slot==kSlotCount&&!StateStorage::borrowed)++StateStorage::ownershipErrors;
        ++loadCalls; loadedSlot = slot; loadedGeneration = generation;
        pendingAtLoad = mLoadPending; return restoreSucceeds;
    }
    bool cycleSlot() { ++cycleCalls; return selectSlot((sActiveSlot + 1) % 3); }
    bool cycleSaveSlot();bool cycleLoadSlot();
    bool selectSlot(u32);bool selectSaveSlot(u32);bool selectLoadSlot(u32);
    bool selectSDForLoad(u32,u32,u32,const char*);
    bool sdAvailable()const{return true;}
    bool beginSDLoad(u32 id,u32 crc,u32 size,bool restore){
        ++imports;importId=id;importCrc=crc;importSize=size;
        if(importSucceeds)diskOwned=archiveRestore=restore;return importSucceeds;}
    void feedback(const char *, const char *message) { ++feedbackCalls; lastFeedback=message; }
    void updateHook(bool movie = false,bool rememberOnly = false);
    bool checkLoadSlot(u32,u32,bool);
    void processPendingLoad();
} manager;
'''
        path = ROOT / "src/savestate.cpp"
        host_pointer = lambda text:text.replace('reinterpret_cast<u32>(gpApplication.mCurrentHeap)',
            'static_cast<u32>(reinterpret_cast<__UINTPTR_TYPE__>(gpApplication.mCurrentHeap))')
        source += host_pointer(function_source(path, "int prepareRamCheckpointLoad("))
        source += host_pointer(function_source(path, "bool SavestateManager::checkLoadSlot("))
        source += function_source(path, "void SavestateManager::updateHook(")
        source += function_source(path, "void finishDiskBorrow()")
        source += host_pointer(function_source(path, "void SavestateManager::processPendingLoad()"))
        for method in ("selectSlot", "selectSaveSlot", "selectLoadSlot", "cycleSaveSlot",
                       "cycleLoadSlot", "selectSDForLoad"):
            source += function_source(path, f"bool SavestateManager::{method}(")
        source += r'''
#define API extern "C" __declspec(dllexport)
API void managedSession(int enabled){GhostRecording::managed=enabled!=0;}
API void barrier(int result,unsigned delay){GhostTrace::acknowledgement=GhostTrace::ticks+delay;GhostRecording::barrierStatus=result;GhostRecording::handoffPosted=true;}
API unsigned barrierCalls(){return GhostRecording::barrierCalls;}
API void reset() {
    sActiveSlot = sLoadSlot = sPendingSlot = sPendingGeneration = 0;
    sAwaitingLoadApproval = sBusy = manager.mLoadPending = false;
    sSelectedSD={};sPendingSD={};sDiskStatus="";
    StateStorage::borrowed=false;StateStorage::consumed=StateStorage::released=StateStorage::ownershipErrors=0;sDiskBorrow={};
    diskOwned = sDiskLoadReady = sDiskRecovered = archiveRestore = false;deferredSaveMask=0;restoreSucceeds=importSucceeds=true;
    PracticeSession::heldMask=PracticeSession::cancelled=0;
    imports=importId=importCrc=importSize=rebased=savedSlot=0;sDiskStarted=123;
    manager.mLoadWaitFrames = 0;
    storeChecks = saveCalls = loadCalls = cycleCalls = feedbackCalls = 0;
    loadedSlot = loadedGeneration = pendingAtLoad = 0;
    gBinds.pressed = 0;
    for (u32 i = 0; i < BIND_COUNT; ++i) gBinds.values[i] = 1u << i;
    Ghost::rngStatus=1;
    validStateStore=sMetadataReady=true;transition=false;liveParent=0;lastFeedback=nullptr;
    gpApplication={(void*)0x1000,{6,1}};
    GhostRecording::fastStatus=GhostRecording::slowStatus=1;
    GhostRecording::managed=false;GhostRecording::handoffPosted=false;GhostRecording::barrierCalls=0;GhostRecording::barrierStatus=0;
    GhostRecording::fastCalls=GhostRecording::slowCalls=GhostRecording::cancelCalls=0;
    GhostRecording::lastSlot=GhostRecording::lastGeneration=0;
    for (u32 i = 0; i < 3; ++i) {
        sSlots[i]={{kSnapshotMagic,kSnapshotVersion,SUSAMUNE_GAME_VERSION,0x1000,6,1},{0},101+i,0,0};
        sSlots[i].metadataTag=metadataTag(sSlots[i]);
    }
    sCandidate=sSlots[0];
    gSettings.values[0] = gSettings.values[1] = false;
    WarpWheel::prompt = WarpWheel::approved = WarpWheel::requestNeedsPrompt = false;
    card.busy = false; gpCardManager = &card;
}
API void rngStatus(int value){Ghost::rngStatus=value;}
API void traceMode(u32 slot,int fast,int slow) {
    sSlots[slot].trace.magic=1;sSlots[slot].metadataTag=metadataTag(sSlots[slot]);sCandidate=sSlots[slot];
    GhostRecording::fastStatus=fast;GhostRecording::slowStatus=slow;
}
API u32 traceValue(u32 id){switch(id){case 0:return GhostRecording::fastCalls;case 1:return GhostRecording::slowCalls;
case 3:return GhostRecording::cancelCalls;
case 4:return GhostRecording::lastSlot;case 5:return GhostRecording::lastGeneration;}return 0;}
API void damage(u32 slot,u32 kind){switch(kind){case 0:sSlots[slot].metadataTag^=1;break;
case 1:++sSlots[slot].generation;sSlots[slot].metadataTag=metadataTag(sSlots[slot]);break;
case 2:sSlots[slot].header.heap_addr+=32;break;
case 3:++sSlots[slot].header.episode_id;break;case 4:++sSlots[slot].header.game_version;break;
case 5:transition=true;break;case 6:validStateStore=false;break;
case 7:++liveParent;break;}}
API void scene(unsigned episode,unsigned parent){gpApplication.mCurrentScene.mEpisodeID=episode;liveParent=parent;transition=false;}
API void blockedFrame(unsigned inMovie){transition=!inMovie;manager.updateHook(inMovie!=0);gBinds.pressed=0;}
API const char *feedbackText(){return lastFeedback;}
API void press(u32 value) { gBinds.pressed = value; }
API void select(u32 value) { sActiveSlot = sLoadSlot = value; }
API bool selectSave(u32 value) { return manager.selectSaveSlot(value); }
API bool selectLoad(u32 value) { return manager.selectLoadSlot(value); }
API bool selectSD(u32 id) { return manager.selectSDForLoad(id,id+100,id+1000,"named"); }
API void replaceSD(u32 id) { sSelectedSD.id=id;sSelectedSD.headerCrc=id+100;sSelectedSD.packedSize=id+1000; }
API void transferReady(u32 generation) { diskOwned=archiveRestore=false;sDiskLoadReady=manager.mLoadPending=true;
    StateStorage::borrowed=true;sDiskBorrow={123};sPendingSlot=3;sPendingGeneration=generation;
    sCandidate.generation=generation;sCandidate.metadataTag=metadataTag(sCandidate);manager.mLoadWaitFrames=0; }
API void restoreResult(u32 value) { restoreSucceeds=value!=0; }
API void importResult(u32 value) { importSucceeds=value!=0; }
API void generation(u32 slot, u32 value) { sSlots[slot].generation=value;sSlots[slot].metadataTag=metadataTag(sSlots[slot]); }
API u32 storeCheckCount(){return storeChecks;}
API void promptMode(u32 value) { WarpWheel::requestNeedsPrompt = value != 0; }
API void approve() { WarpWheel::prompt = false; WarpWheel::approved = true; }
API void cancel() { WarpWheel::prompt = WarpWheel::approved = false; }
API void busy(u32 value) { card.busy = value != 0; }
API u32 savedDuringTransfer(){return deferredSaveMask;}
API void disk(u32 value) { diskOwned = value != 0; }
API void noCard() { gpCardManager = 0; }
API void counter(u32 value) { gSettings.values[0] = gSettings.values[1] = value != 0; }
API void binding(u32 id, u32 value) { gBinds.values[id] = value; }
API void update() {
 if(!manager.mLoadPending&&!sAwaitingLoadApproval&&!SavestateManager::diskBusy()&&deferredSaveMask){
  for(u32 slot=0;slot<3;++slot)if(deferredSaveMask&(1u<<slot)){
   deferredSaveMask&=~(1u<<slot);manager.saveSlotManual(slot);break;
  }
 }
 manager.updateHook(false,true);manager.updateHook();gBinds.pressed=0;
}
API void process() { manager.processPendingLoad(); }
API u32 get(u32 key) {
    switch (key) {
    case 0: return sActiveSlot;
    case 1: return manager.mLoadPending;
    case 2: return sAwaitingLoadApproval;
    case 3: return manager.mLoadWaitFrames;
    case 4: return saveCalls;
    case 5: return loadCalls;
    case 6: return cycleCalls;
    case 7: return feedbackCalls;
    case 8: return loadedSlot;
    case 9: return loadedGeneration;
    case 10: return pendingAtLoad;
    case 11: return sLoadSlot;
    case 12: return sSelectedSD.id;
    case 13: return imports;
    case 14: return importId;
    case 15: return importCrc;
    case 16: return importSize;
    case 17: return sDiskLoadReady;
    case 18: return rebased;
    case 19: return sPendingSD.id;
    case 20: return savedSlot;
    case 21: return SavestateManager::diskBusy();
    case 22: return PracticeSession::heldMask;
    case 23: return PracticeSession::cancelled;
    case 24:return StateStorage::borrowed;case 25:return StateStorage::consumed;case 26:return StateStorage::ownershipErrors;
    }
    return 0;
}
'''
        shim = Path(cls.folder.name) / "queue.cpp"
        shim.write_text(source, encoding="ascii")
        library = shim.with_suffix(".dll")
        subprocess.run([str(compiler), "--target=x86_64-pc-windows-msvc", "-shared",
                        "-nostdlib", "-fuse-ld=lld", "-Wl,/noentry", "-O2",
                        str(shim), "-o", str(library)], check=True)
        cls.lib = C.CDLL(str(library))
        cls.addClassCleanup(lambda: C.windll.kernel32.FreeLibrary(C.c_void_p(cls.lib._handle)))
        for name in ("reset", "approve", "cancel", "noCard", "update", "process"):
            getattr(cls.lib, name).argtypes = []
            getattr(cls.lib, name).restype = None
        for name in ("press", "select", "promptMode", "busy", "counter", "disk", "replaceSD",
                     "transferReady", "restoreResult", "importResult", "blockedFrame"):
            getattr(cls.lib, name).argtypes = [C.c_uint]
            getattr(cls.lib, name).restype = None
        for name in ("selectSave", "selectLoad", "selectSD"):
            getattr(cls.lib,name).argtypes=[C.c_uint]
            getattr(cls.lib,name).restype=C.c_bool
        for name in ("generation", "binding", "scene"):
            getattr(cls.lib, name).argtypes = [C.c_uint, C.c_uint]
            getattr(cls.lib, name).restype = None
        cls.lib.feedbackText.restype=C.c_char_p
        cls.lib.rngStatus.argtypes=[C.c_int]
        cls.lib.traceMode.argtypes=[C.c_uint,C.c_int,C.c_int]
        cls.lib.traceValue.argtypes=[C.c_uint];cls.lib.traceValue.restype=C.c_uint
        cls.lib.damage.argtypes=[C.c_uint,C.c_uint]
        cls.lib.get.argtypes = [C.c_uint]
        cls.lib.get.restype = C.c_uint

    def setUp(self):
        self.lib.reset()

    def assert_loaded(self, slot, generation):
        self.assertEqual(self.lib.get(5), 1)
        self.assertEqual(self.lib.get(8), slot)
        self.assertEqual(self.lib.get(9), generation)
        self.assertEqual(self.lib.get(10), 0, "Queue must clear before the restore callback")
        self.lib.process()
        self.assertEqual(self.lib.get(5), 1, "A request must restore only once")

    def test_fixed_save_ignores_both_slot_selections_and_sd_source(self):
        for bind, slot in ((7, 1), (9, 2)):
            self.lib.reset();self.lib.selectSave(0);self.lib.selectLoad(2);self.lib.selectSD(81)
            self.lib.press(1 << bind);self.lib.update()
            self.assertEqual([self.lib.get(i) for i in (0, 4, 11, 12, 20)], [0, 1, 2, 81, slot])

    def test_fixed_load_pins_ram_generation_across_prompt_and_card_wait(self):
        for bind, slot in ((8, 1), (10, 2)):
            self.lib.reset();self.lib.selectSave(0);self.lib.selectLoad(0);self.lib.selectSD(81)
            self.lib.promptMode(1);self.lib.press(1 << bind);self.lib.update()
            self.assertEqual([self.lib.get(i) for i in (0, 2, 11, 12, 19)], [0, 1, 0, 81, 0])
            self.lib.generation((slot + 1) % 3, 999);self.lib.replaceSD(82);self.lib.approve();self.lib.update()
            self.lib.busy(1);self.lib.process();self.assertEqual(self.lib.get(5), 0)
            self.lib.busy(0);self.lib.process()
            self.assertEqual([self.lib.get(i) for i in (0, 5, 8, 9, 11, 12, 13)],
                             [0, 1, slot, 101 + slot, 0, 82, 0])

    def test_selection_and_post_draw_validate_the_pool_once(self):
        self.lib.traceMode(0, 0, 0)
        self.lib.press(2); self.lib.update()
        self.assertEqual(self.lib.storeCheckCount(), 1)
        self.lib.process()
        self.assertEqual(self.lib.storeCheckCount(), 2)
        self.lib.traceMode(0, 1, 0); self.lib.process()
        self.assertEqual(self.lib.storeCheckCount(), 2)
        self.assert_loaded(0, 101)

    def test_changed_slot_after_prompt_never_primes_a_recorder_handoff(self):
        self.lib.traceMode(1, 0, 0)
        self.lib.promptMode(1); self.lib.press(1 << 8); self.lib.update()
        self.assertEqual(self.lib.storeCheckCount(), 1)
        self.lib.generation(1, 999); self.lib.approve(); self.lib.update()
        self.assertEqual(self.lib.storeCheckCount(), 2)
        self.assertEqual(self.lib.feedbackText(), b"That state changed - choose it again")
        self.assertEqual(self.lib.traceValue(0), 0)
        self.assertEqual([self.lib.get(i) for i in (1, 2, 5, 22)], [0, 0, 0, 0])

    def test_direct_load_pins_slot_and_generation_until_post_render(self):
        self.lib.select(1)
        self.lib.press(2)
        self.lib.update()
        self.assertEqual(self.lib.get(1), 1)
        self.assertEqual(self.lib.get(5), 0)
        self.lib.select(2)
        self.lib.generation(2, 999)
        self.lib.noCard()
        self.lib.process()
        self.assert_loaded(1, 102)

    def test_load_hold_pins_original_mask_across_prompt_and_sd_wait(self):
        self.lib.binding(1,0x123)
        self.lib.selectSD(73)
        self.lib.promptMode(1)
        self.lib.press(2);self.lib.update()
        self.assertEqual(self.lib.get(22),0x123)
        self.lib.binding(1,0x456)
        self.lib.approve();self.lib.update();self.lib.process()
        self.assertEqual(self.lib.get(22),0x123)
        self.lib.transferReady(18);self.lib.process()
        self.assertEqual(self.lib.get(22),0x123)
        self.assertEqual(self.lib.get(23),0)

    def test_load_hold_is_cancelled_when_prompt_import_or_restore_fails(self):
        for failure in ('prompt','import','restore'):
            with self.subTest(failure=failure):
                self.lib.reset()
                if failure=='prompt':self.lib.promptMode(1)
                if failure=='import':self.lib.selectSD(73);self.lib.importResult(0)
                if failure=='restore':self.lib.restoreResult(0)
                self.lib.press(2);self.lib.update()
                if failure=='prompt':self.lib.cancel();self.lib.update()
                self.lib.process()
                self.assertEqual(self.lib.get(22),0)
                self.assertEqual(self.lib.get(23),1)

    def test_prompt_and_card_wait_keep_original_request(self):
        self.lib.select(2)
        self.lib.promptMode(1)
        self.lib.press(2)
        self.lib.update()
        self.assertEqual(self.lib.get(2), 1)
        self.assertEqual(self.lib.get(1), 0)
        self.lib.select(0)
        self.lib.press(7)
        self.lib.update()
        self.lib.process()
        self.assertEqual([self.lib.get(i) for i in (4, 5, 6)], [0, 0, 0])
        self.lib.approve()
        self.lib.press(7)
        self.lib.update()
        self.assertEqual(self.lib.get(2), 0)
        self.assertEqual(self.lib.get(1), 1)
        self.lib.busy(1)
        for _ in range(8):
            self.lib.press(7)
            self.lib.update()
            self.lib.process()
        self.assertEqual(self.lib.get(3), 8)
        self.assertEqual([self.lib.get(i) for i in (4, 5, 6)], [0, 0, 0])
        self.lib.select(1)
        self.lib.busy(0)
        self.lib.process()
        self.assert_loaded(2, 103)

    def test_cancelled_prompt_cannot_load_later_or_block_new_save(self):
        self.lib.promptMode(1)
        self.lib.press(2)
        self.lib.update()
        self.lib.cancel()
        self.lib.update()
        self.lib.process()
        self.assertEqual([self.lib.get(i) for i in (1, 2, 5)], [0, 0, 0])
        self.lib.approve()  # A stale approval has no owning request.
        self.lib.press(1)
        self.lib.update()
        self.lib.process()
        self.assertEqual(self.lib.get(4), 1)
        self.assertEqual(self.lib.get(5), 0)

    def test_card_timeout_drops_request_exactly_at_600_rendered_frames(self):
        self.lib.press(2)
        self.lib.update()
        self.lib.busy(1)
        for _ in range(599):
            self.lib.process()
        self.assertEqual(self.lib.get(1), 1)
        self.assertEqual(self.lib.get(7), 0)
        self.lib.process()
        self.assertEqual([self.lib.get(i) for i in (1, 3, 5, 7)], [0, 0, 0, 1])
        self.assertEqual(self.lib.get(22),0)
        self.assertEqual(self.lib.get(23),1)
        self.lib.busy(0)
        self.lib.process()
        self.assertEqual(self.lib.get(5), 0)

    def test_collision_priority_is_save_then_load_then_cycle(self):
        for pressed, calls in ((7, (1, 0, 0)), (6, (0, 1, 0)), (4, (0, 0, 1))):
            with self.subTest(pressed=pressed):
                self.lib.reset()
                self.lib.press(pressed)
                self.lib.update()
                self.lib.process()
                self.assertEqual(tuple(self.lib.get(i) for i in (4, 5, 6)), calls)

    def test_attempt_counter_owns_only_nonzero_colliding_binds(self):
        self.lib.counter(1)
        self.lib.binding(3, 1)  # Counter Show owns Save's combo.
        self.lib.press(7)
        self.lib.update()
        self.lib.process()
        self.assertEqual([self.lib.get(i) for i in (4, 5, 6)], [0, 1, 0])
        self.lib.reset()
        self.lib.counter(1)
        self.lib.binding(4, 2)  # Counter Add owns Load's combo.
        self.lib.press(6)
        self.lib.update()
        self.lib.process()
        self.assertEqual([self.lib.get(i) for i in (4, 5, 6)], [0, 0, 1])
        self.lib.reset()
        self.lib.counter(1)
        self.lib.binding(0, 0)
        self.lib.binding(3, 0)
        self.lib.press(1)
        self.lib.update()
        self.assertEqual(self.lib.get(4), 1)

    def test_disk_ownership_defers_manual_save_and_preserves_a_queued_load(self):
        self.lib.disk(1)
        self.lib.press(7); self.lib.update(); self.lib.process()
        self.assertEqual([self.lib.get(i) for i in (4, 5, 6)], [0, 0, 0])
        self.assertEqual(self.lib.savedDuringTransfer(),1)
        self.lib.disk(0); self.lib.press(2); self.lib.update()
        self.assertEqual((self.lib.get(4),self.lib.savedDuringTransfer()),(1,0))
        self.lib.disk(1); self.lib.process()
        self.assertEqual([self.lib.get(i) for i in (1, 3, 5)], [1, 0, 0])
        self.lib.disk(0); self.lib.process()
        self.assert_loaded(0, 101)

    def test_confirm_buttons_do_not_save_but_a_distinct_save_edge_waits_for_the_restore(self):
        self.lib.promptMode(1)
        self.lib.press(2);self.lib.update()
        self.assertEqual(self.lib.get(2),1)
        self.lib.binding(0,0x100)
        self.lib.press(1);self.lib.update()
        self.assertEqual(self.lib.savedDuringTransfer(),0)
        self.lib.binding(0,1)
        self.lib.press(1);self.lib.update()
        self.assertEqual((self.lib.get(4),self.lib.savedDuringTransfer()),(0,1))
        self.lib.approve();self.lib.update()
        self.assertEqual(self.lib.get(4),0)
        self.lib.process()
        self.assert_loaded(0,101)
        self.lib.update()
        self.assertEqual((self.lib.get(4),self.lib.savedDuringTransfer()),(1,0))

    def test_save_load_and_cycle_binds_use_independent_sources(self):
        self.assertTrue(self.lib.selectSave(2))
        self.assertTrue(self.lib.selectLoad(1))
        self.lib.press(1); self.lib.update()
        self.assertEqual(self.lib.get(20), 2)
        self.lib.press(2); self.lib.update(); self.lib.process()
        self.assert_loaded(1, 102)
        self.lib.press(1 << 5); self.lib.update()
        self.assertEqual([self.lib.get(i) for i in (0, 11)], [0, 1])
        self.lib.selectSD(51)
        self.lib.press(1 << 5); self.lib.update()
        self.assertEqual([self.lib.get(i) for i in (0, 11, 12)], [1, 1, 51])
        self.lib.press(1 << 6); self.lib.update()
        self.assertEqual([self.lib.get(i) for i in (0, 11, 12)], [1, 2, 0])
        self.lib.selectSD(52)
        self.lib.press(4); self.lib.update()
        self.assertEqual([self.lib.get(i) for i in (0, 11, 12)], [2, 2, 0])

    def test_selection_refuses_bounds_and_queued_or_disk_owned_changes(self):
        for slot in (3, 0xffffffff):
            self.assertFalse(self.lib.selectSave(slot))
            self.assertFalse(self.lib.selectLoad(slot))
        for selected in (0, 10000):
            self.assertFalse(self.lib.selectSD(selected))
        self.lib.selectSD(41)
        self.lib.press(2); self.lib.update()
        self.assertFalse(self.lib.selectSave(1))
        self.assertFalse(self.lib.selectLoad(1))
        self.assertFalse(self.lib.selectSD(42))
        self.lib.process()
        self.assertFalse(self.lib.selectSave(1))
        self.assertFalse(self.lib.selectLoad(1))
        self.assertFalse(self.lib.selectSD(42))
        self.assertEqual([self.lib.get(i) for i in (0, 11, 12)], [0, 0, 41])

    def test_sd_source_is_pinned_through_prompt_and_read_starts_only_post_draw(self):
        self.lib.selectSD(51); self.lib.promptMode(1)
        self.lib.press(2); self.lib.update()
        self.assertEqual(self.lib.get(13), 0)
        self.lib.replaceSD(99)  # Simulate a changed catalog/selection after confirmation opened.
        self.lib.approve(); self.lib.update()
        self.assertEqual(self.lib.get(13), 0)
        self.lib.process()
        self.assertEqual([self.lib.get(i) for i in (5, 13, 14, 15, 16, 19)],
                         [0, 1, 51, 151, 1051, 0])
        self.lib.press(127); self.lib.update(); self.lib.process()
        self.assertEqual([self.lib.get(i) for i in (4, 5, 6, 13)], [0, 0, 0, 1])
        self.assertEqual(self.lib.savedDuringTransfer(),1)
        self.lib.transferReady(876)
        self.lib.process()
        self.assert_loaded(3, 876)
        self.assertEqual([self.lib.get(i) for i in (17, 18, 21)], [0, 0, 0])
        self.lib.update()
        self.assertEqual((self.lib.get(4),self.lib.savedDuringTransfer()),(1,0))

    def test_failed_sd_start_is_not_retried_and_cancelled_prompt_does_not_read(self):
        self.lib.selectSD(51); self.lib.importResult(0)
        self.lib.press(2); self.lib.update(); self.lib.process(); self.lib.process()
        self.assertEqual([self.lib.get(i) for i in (1, 5, 13, 19, 21)], [0, 0, 1, 0, 0])
        self.lib.reset(); self.lib.selectSD(51); self.lib.promptMode(1)
        self.lib.press(2); self.lib.update(); self.lib.cancel(); self.lib.update()
        self.lib.process()
        self.assertEqual([self.lib.get(i) for i in (1, 2, 5, 13)], [0, 0, 0, 0])

    def test_sd_ready_waits_for_card_and_releases_storage_on_timeout_or_failed_restore(self):
        for failure in (False, True):
            with self.subTest(failed_restore=failure):
                self.lib.reset(); self.lib.transferReady(456); self.lib.busy(1)
                self.lib.restoreResult(not failure)
                for _ in range(7): self.lib.process()
                self.assertEqual([self.lib.get(i) for i in (1, 3, 5, 17, 21, 24, 25, 26)], [1, 7, 0, 1, 1, 1, 0, 0])
                self.lib.busy(0); self.lib.process()
                self.assert_loaded(3, 456)
                self.assertEqual([self.lib.get(i) for i in (17, 18, 21, 24, 25, 26)], [0, int(failure), 0, 0, 1, 0])
        self.lib.reset(); self.lib.transferReady(456); self.lib.busy(1)
        for _ in range(599): self.lib.process()
        self.assertEqual([self.lib.get(i) for i in (1, 17, 18, 21, 24, 25, 26)], [1, 1, 0, 1, 1, 0, 0])
        self.lib.process()
        self.assertEqual([self.lib.get(i) for i in (1, 3, 5, 7, 17, 18, 21, 24, 25, 26)], [0, 0, 0, 1, 0, 1, 0, 0, 1, 0])
        self.lib.busy(0); self.lib.process()
        self.assertTrue(self.lib.selectSave(1))
        self.assertEqual(self.lib.get(5), 0)



    def test_stopped_or_rejecting_recorder_never_delays_a_ram_bind(self):
        for slot,bind in ((0,1),(1,8),(2,10)):
            for storage in (0,-1,1):
                with self.subTest(slot=slot,storage=storage):
                    self.lib.reset();self.lib.traceMode(slot,storage,0)
                    self.lib.press(1 << bind);self.lib.update()
                    self.lib.barrier(1,0xffffffff)
                    self.lib.process()
                    self.assert_loaded(slot,101+slot)
                    self.assertEqual(self.lib.barrierCalls(),0)
                    self.assertEqual(self.lib.get(3),0)

    def test_ready_ram_trace_keeps_recording_without_a_wait(self):
        self.lib.traceMode(0, 1, 0)
        self.lib.press(1 << 1); self.lib.update(); self.lib.process()
        self.assertEqual(self.lib.get(3), 0)
        self.assert_loaded(0, 101)

    def test_invalid_ram_metadata_never_becomes_unrecorded_permission(self):
        for damage in range(7):
            with self.subTest(damage=damage):
                self.lib.reset(); self.lib.traceMode(0, 0, 0)
                self.lib.press(1 << 1); self.lib.update()
                self.lib.damage(0, damage); self.lib.process()
                self.assertEqual(self.lib.get(5), 0)
                self.assertEqual(self.lib.get(1), 0)
                self.assertGreater(self.lib.traceValue(3), 0)

    def test_incompatible_episode_parent_and_late_transition_report_the_real_cause(self):
        for scenario, message in (
            (3, b"Savestate belongs to another area"),
            (7, b"Savestate belongs to another area"),
            (5, b"Can't load during stage loading"),
        ):
            with self.subTest(scenario=scenario):
                self.lib.reset(); self.lib.traceMode(0, 1, 1)
                self.lib.busy(1); self.lib.press(1 << 1); self.lib.update()
                self.lib.damage(0, scenario)
                self.lib.busy(0); self.lib.process()
                self.assertEqual(self.lib.feedbackText(), message)
                self.assertEqual([self.lib.get(i) for i in (1, 5, 22)], [0, 0, 0])
                self.assertEqual([self.lib.traceValue(i) for i in (0, 1)], [0, 0])
                self.lib.scene(2 if scenario == 3 else 1, 0)
                self.lib.press(1 << 1); self.lib.update(); self.lib.process()
                self.assert_loaded(0, 101)

    def test_wrong_parent_refuses_before_unsaved_ghost_confirmation(self):
        self.lib.traceMode(0, 1, 1); self.lib.promptMode(1)
        self.lib.scene(1, 2)
        self.lib.press(1 << 1); self.lib.update()
        self.assertEqual(self.lib.feedbackText(), b"Savestate belongs to another area")
        self.assertEqual([self.lib.get(i) for i in (1, 2, 5, 22)], [0, 0, 0, 0])
        self.assertEqual(self.lib.traceValue(0), 0)

    def test_intro_and_movie_shortcuts_leave_slots_and_recording_alone(self):
        for movie in (0, 1):
            for bind in (0, 1, 7, 8, 9, 10):
                with self.subTest(movie=movie, bind=bind):
                    self.lib.reset(); self.lib.traceMode(0, 0, 0)
                    self.lib.press(1 << bind); self.lib.blockedFrame(movie)
                    expected = b"Can't use savestates during movies" if movie else (
                        b"Can't save during stage loading" if bind in (0, 7, 9) else
                        b"Can't load during stage loading")
                    self.assertEqual(self.lib.feedbackText(), expected)
                    self.assertEqual([self.lib.get(i) for i in (1, 2, 4, 5, 22)], [0]*5)
                    self.assertEqual([self.lib.traceValue(i) for i in (0, 1)], [0]*2)

    def test_load_reports_recording_interrupted_even_for_slots_without_a_checkpoint(self):
        load = function_source(ROOT / "src/savestate.cpp", "bool SavestateManager::loadSlot(")
        self.assertLess(load.index("wasRecording = GhostRecording::capturing()"),
                        load.index("Ghost::restoreSavestate(saved.ghost)"))
        self.assertIn("(saved.trace.magic || wasRecording) && !GhostRecording::checkpointLoadRecorded()", load)

    def test_ghost_refusal_does_not_block_valid_game_state(self):
        self.lib.traceMode(0, -1, 0)
        self.lib.press(1 << 1); self.lib.update(); self.lib.process()
        self.assert_loaded(0, 101)
        self.assertEqual(self.lib.get(1), 0)

    def test_sd_trace_still_waits_for_its_durable_continuation(self):
        self.lib.traceMode(0, 0, 0); self.lib.transferReady(101)
        self.lib.process(); self.lib.process()
        self.assertEqual(self.lib.get(5), 0)
        self.assertEqual(self.lib.get(3), 2)
        self.assertEqual(self.lib.traceValue(0), 0)
        self.assertEqual(self.lib.traceValue(1), 2)
        self.lib.traceMode(0, 1, 1); self.lib.process()
        self.assert_loaded(3, 101)

    def test_card_busy_does_not_prime_a_recorder_handoff(self):
        self.lib.traceMode(0, 1, 0); self.lib.busy(1)
        self.lib.press(1 << 1); self.lib.update(); self.lib.process()
        self.assertEqual(self.lib.traceValue(0), 0)
        self.assertEqual(self.lib.get(5), 0)
        self.lib.busy(0); self.lib.process()
        self.assert_loaded(0, 101)

    def test_managed_pb_never_auto_saves_or_prompts_before_ram_bind(self):
        self.lib.managedSession(1);self.lib.promptMode(1);self.lib.traceMode(0,0,0)
        self.lib.press(1<<1);self.lib.update()
        self.assertEqual(self.lib.get(2),0)
        self.lib.process();self.assert_loaded(0,101)
        self.lib.reset();self.lib.managedSession(1);self.lib.selectSD(51);self.lib.promptMode(1)
        self.lib.press(1<<1);self.lib.update()
        self.assertEqual(self.lib.get(2),1);self.assertEqual(self.lib.get(13),0)

    def test_ghost_prompt_must_be_approved_before_ram_handoff(self):
        self.lib.traceMode(0, 0, 0); self.lib.promptMode(1)
        self.lib.press(1 << 1); self.lib.update()
        self.assertEqual(self.lib.traceValue(0), 0)
        self.lib.approve(); self.lib.update()
        self.assertEqual(self.lib.traceValue(0), 1)
        self.lib.traceMode(0, 1, 0); self.lib.process(); self.assert_loaded(0, 101)

    def test_fixed_slot_primes_the_exact_bound_snapshot(self):
        self.lib.traceMode(1, 0, 0); self.lib.selectLoad(2)
        self.lib.press(1 << 8); self.lib.update(); self.lib.process()
        self.assertEqual(self.lib.traceValue(4), 1)
        self.assertEqual(self.lib.traceValue(5), 102)
        self.lib.traceMode(1, 1, 0); self.lib.process()
        self.assert_loaded(1, 102)

    def test_unrecorded_legacy_rng_state_still_restores(self):
        self.lib.rngStatus(0)
        self.lib.press(1 << 1); self.lib.update(); self.lib.process()
        self.assert_loaded(0, 101)

    def test_missing_rng_metadata_loads_untracked_but_invalid_rng_is_rejected(self):
        for status in (0,-1):
            with self.subTest(status=status):
                self.lib.reset();self.lib.traceMode(0,1,1);self.lib.rngStatus(status)
                self.lib.press(1<<1);self.lib.update();self.lib.process()
                self.assertEqual(self.lib.traceValue(0),0)
                self.assertEqual(self.lib.get(5),int(status==0))

if __name__ == "__main__":
    unittest.main()
