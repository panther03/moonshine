"""Exercise the native playlist journal against an in-memory Slot B file."""
import ctypes as C
import subprocess
import tempfile
import unittest
from pathlib import Path

from test_iling_attempt_lifecycle import function

ROOT = Path(__file__).resolve().parents[1]


class DolphinPlaylistTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory(prefix="moonshine-playlists-")
        cls.addClassCleanup(cls.temp.cleanup)
        stage = (ROOT / "src/stage_loader.cpp").read_text()
        driver = (ROOT / "src/stage_playlist_dolphin.inc").read_text()
        driver = driver.replace(
            '#define sDolphinPlaylists (*reinterpret_cast<DolphinPlaylistStorage *>(SUSAMUNE_DOLPHIN_SPLIT_STATS_PPC_BASE))',
            'static DolphinPlaylistStorage sDolphinPlaylists;')
        code = r"""
#include "susamune/stage_playlist_extra.h"
using u8=unsigned char;using u32=unsigned int;using s32=int;
using size_t=__SIZE_TYPE__;
extern "C" void *memset(void *p,int c,size_t n){
 auto *a=static_cast<volatile u8*>(p);for(size_t i=0;i<n;++i)a[i]=u8(c);return p;
}
extern "C" void *memcpy(void *out,const void *in,size_t n){
 auto *a=static_cast<volatile u8*>(out);auto *b=static_cast<const u8*>(in);
 for(size_t i=0;i<n;++i)a[i]=b[i];return out;
}
extern "C" int memcmp(const void *a,const void *b,size_t n){
 auto *left=static_cast<const u8*>(a);auto *right=static_cast<const u8*>(b);
 for(size_t i=0;i<n;++i)if(left[i]!=right[i])return int(left[i])-right[i];
 return 0;
}
namespace StageLoader {
constexpr int QUEUE_CAPACITY=120;
constexpr int BUILTIN_PLAYLIST_COUNT=SUSAMUNE_STAGE_PLAYLIST_BUILTIN_COUNT;
constexpr int CUSTOM_PLAYLIST_COUNT=SUSAMUNE_STAGE_PLAYLIST_COUNT;
}
namespace ILing {int count(){return 134;}}
enum {kInvalidPlaylistId=0xff,CARD_ERROR_NOFILE=-4};
struct { void toast(const char*){} } *gMenu=nullptr;
struct {SusamunePlaylistExtra mailbox;bool extras;} sPlaylist;
struct {u8 draftPlaylistId,draftCount,state;u32 draftPlaylistHash;} sRuntime;
struct {u8 draft[SUSAMUNE_STAGE_PLAYLIST_CAPACITY],draftActions[SUSAMUNE_STAGE_PLAYLIST_ACTION_BYTES];} sQueues;
enum {STATE_INACTIVE};
enum PlaylistSaveKind{PLAYLIST_SAVE_NONE,PLAYLIST_SAVE_MAINTENANCE,PLAYLIST_SAVE_CUSTOM,PLAYLIST_SAVE_BEST,PLAYLIST_SAVE_READ};
static bool sPlaylistsAvailable,sPlaylistSavePending;
static u32 sPlaylistLastError,sPlaylistPendingDraftHash,lastSplit;
static u8 sPlaylistSaveKind,sPlaylistPendingDraftId;
void invalidateDraftIdentity(){sRuntime.draftPlaylistId=kInvalidPlaylistId;}
void acceptPlaylistSplits(){lastSplit=sPlaylist.mailbox.splits.qf[0];}
bool reconcileBuiltinHashes(volatile SusamuneStagePlaylistsCfg*){return false;}
namespace DolphinFiles {
struct Result{int error;u32 bytes;};
static u8 card[0x8000];
static bool exists;
static Result result;
bool available(){return true;}
u32 read(const char*,void *p,u32 size,u32 offset) {
  result={CARD_ERROR_NOFILE,0};if(exists){memcpy(p,card+offset,size);result={0,size};}
  return 1;
}
u32 create(const char*,u32 size) {
  exists=true;memset(card,0xff,sizeof(card));result={0,size};return 1;
}
u32 write(const char*,const void *p,u32 size,u32 offset) {
  memcpy(card+offset,p,size);result={0,size};return 1;
}
bool take(u32,Result *out){*out=result;return true;}
}
"""
        for name in ("playlistHashWord", "actionAt", "playlistContentHash", "validPlaylistMailbox"):
            code += function(stage, name) + "\n"
        code += driver
        code += r"""
#define PLAYLIST_CFG_PTR (&sDolphinPlaylists.live.cfg)
bool publishPlaylistSave(PlaylistSaveKind kind){return publishDolphinPlaylist(kind);}
namespace StageLoader {
"""
        code += function(stage, "saveCustomPlaylist")
        code += r"""
}
#define API extern "C" __declspec(dllexport)
API void reboot() {
 memset(&sDolphinPlaylists,0,sizeof(sDolphinPlaylists));
 memset(&sPlaylist,0,sizeof(sPlaylist));
 sPlaylistsAvailable=sPlaylistSavePending=false;
 for(int i=0;i<5;++i)pollDolphinPlaylists();
}
API void eraseCard(){DolphinFiles::exists=false;}
API bool ready(){return sPlaylistsAvailable;}
API void setNameAndBest(int letter,u32 qf) {
 sPlaylist.mailbox.labels.names[0][0]=char(letter);
 sPlaylist.mailbox.index=6;
 sPlaylist.mailbox.operation=SUSAMUNE_PLAYLIST_EXTRA_BEST;
 sPlaylist.mailbox.splits.qf[0]=qf;
 publishDolphinPlaylist(PLAYLIST_SAVE_BEST);
 for(int i=0;i<5;++i)pollDolphinPlaylists();
}
API void corruptNewest(){DolphinFiles::card[sDolphinPlaylists.generationSlot * 0x4000+8]^=1;}
API int nameByte(){return sPlaylist.mailbox.labels.names[0][0];}
API bool saveDraft(int count,int first,int second,int action){
 sRuntime.draftCount=u8(count);sRuntime.draftPlaylistId=kInvalidPlaylistId;
 sRuntime.draftPlaylistHash=0;
 sQueues={};
 sQueues.draft[0]=u8(first);sQueues.draft[1]=u8(second);sQueues.draftActions[0]=u8(action);
 return StageLoader::saveCustomPlaylist(0);
}
API void settle(){for(int i=0;i<5;++i)pollDolphinPlaylists();}
API bool pending(){return sPlaylistSavePending;}
API u32 revision(){return sDolphinPlaylists.live.cfg.revisions[0];}
API u32 identity(){return sRuntime.draftPlaylistHash;}
API u32 regionalBest(int region){return sDolphinPlaylists.live.cfg.bestQf[region][3];}
API void publishRegionalBest(){
 for(int region=0;region<3;++region)sDolphinPlaylists.live.cfg.bestQf[region][3]=3600+region;
 publishDolphinPlaylist(PLAYLIST_SAVE_MAINTENANCE);settle();
}
API u32 best(){
 sPlaylist.mailbox.index=6;
 publishDolphinPlaylist(PLAYLIST_SAVE_READ);return lastSplit;
}
"""
        target = Path(cls.temp.name) / "driver.cpp"
        library = target.with_suffix(".dll")
        target.write_text(code)
        subprocess.run([str(ROOT / "toolchain/clang++.exe"), "--target=x86_64-pc-windows-msvc",
                        "-shared", "-nostdlib", "-fuse-ld=lld", "-Wl,/noentry", "-O2",
                        "-std=c++17", "-fno-builtin", "-I", str(ROOT / "include"),
                        str(target), "-o", str(library)], check=True)
        cls.lib = C.CDLL(str(library))
        cls.addClassCleanup(lambda: C.windll.kernel32.FreeLibrary(C.c_void_p(cls.lib._handle)))
        cls.lib.ready.restype = C.c_bool
        cls.lib.saveDraft.restype = C.c_bool
        cls.lib.pending.restype = C.c_bool
        for name in ("revision", "identity", "regionalBest"):
            getattr(cls.lib, name).restype = C.c_uint32

    def test_names_and_comparison_splits_survive_reboot_and_latest_generation_damage(self):
        self.lib.eraseCard()
        self.lib.reboot()
        self.assertTrue(self.lib.ready())
        self.lib.setNameAndBest(ord("A"), 3600)
        self.lib.reboot()
        self.assertTrue(self.lib.ready())
        self.assertEqual((self.lib.nameByte(), self.lib.best()), (ord("A"), 3600))
        self.lib.setNameAndBest(ord("B"), 3480)
        self.lib.reboot()
        self.assertEqual((self.lib.nameByte(), self.lib.best()), (ord("B"), 3480))
        self.lib.corruptNewest()
        self.lib.reboot()
        self.assertTrue(self.lib.ready())
        self.assertEqual((self.lib.nameByte(), self.lib.best()), (ord("A"), 3600))


    def test_resaving_identical_routes_keeps_bests_and_skips_card_write(self):
        self.lib.eraseCard()
        self.lib.reboot()
        self.assertTrue(self.lib.saveDraft(2, 0, 57, 0))
        self.assertTrue(self.lib.pending())
        self.lib.settle()
        self.lib.publishRegionalBest()
        identity = self.lib.identity()
        revision = self.lib.revision()

        self.lib.reboot()
        self.assertTrue(self.lib.saveDraft(2, 0, 57, 0))
        self.assertFalse(self.lib.pending())
        self.assertEqual((self.lib.identity(), self.lib.revision()), (identity, revision))
        self.assertEqual([self.lib.regionalBest(i) for i in range(3)], [3600, 3601, 3602])

        self.assertTrue(self.lib.saveDraft(2, 0, 57, 1))
        self.assertTrue(self.lib.pending())
        self.assertEqual(self.lib.revision(), revision + 1)
        self.assertNotEqual(self.lib.identity(), identity)
        self.assertEqual([self.lib.regionalBest(i) for i in range(3)], [0xFFFFFFFF] * 3)
        self.lib.settle()
        self.assertTrue(self.lib.saveDraft(0, 0, 0, 0))
        self.assertTrue(self.lib.pending())
        self.lib.settle()
        self.lib.reboot()
        self.assertTrue(self.lib.saveDraft(0, 0, 0, 0))
        self.assertFalse(self.lib.pending())


if __name__ == "__main__":
    unittest.main()
