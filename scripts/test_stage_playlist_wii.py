"""Exercise the Wii playlist journal with checked FAT read/write fixtures."""
import ctypes as C
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


class WiiPlaylistJournalTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory(prefix="moonshine-wii-playlist-")
        cls.addClassCleanup(cls.temp.cleanup)
        kernel = (ROOT / "launcher/kernel/SusamuneCfg.c").read_text()
        start = kernel.index("static bool StagePlaylistBytesZero(")
        end = kernel.index("// Per-level Stage Loader target binary files", start)
        code = r"""
#include "susamune/stage_playlist_extra.h"
using u8=unsigned char;using u16=unsigned short;using u32=unsigned int;
using s32=int;using UINT=unsigned int;using size_t=__SIZE_TYPE__;
extern "C" void *memset(void *p,int c,size_t n){
 auto *a=static_cast<volatile u8*>(p);for(size_t i=0;i<n;++i)a[i]=u8(c);return p;
}
extern "C" void *memcpy(void *out,const void *in,size_t n){
 auto *a=static_cast<volatile u8*>(out);auto *b=static_cast<const u8*>(in);
 for(size_t i=0;i<n;++i)a[i]=b[i];return out;
}
static u32 hash(u32 h,u32 value){return (h^value)*16777619u;}
static u32 PbHashWord(u32 h,u32 value){return hash(h,value);}
static bool PbGenerationIsNewer(u32 a,u32 b){return (s32)(a-b)>0;}
static SusamunePlaylistExtra extraBlock;
#undef SUSAMUNE_PLAYLIST_EXTRA_PHYS_PTR
#define SUSAMUNE_PLAYLIST_EXTRA_PHYS_PTR (&extraBlock)
#define NULL nullptr
#define SUSAMUNE_PB_FILE_COUNT 2
#define SUSAMUNE_PB_PATH_SIZE 64
enum PbReadResult{PB_READ_INVALID,PB_READ_UNSAFE,PB_READ_VALID};
static bool StagePlaylistActiveV3,StagePlaylistReady;
static s32 StagePlaylistActiveFile;
static u32 StagePlaylistGeneration,StagePlaylistAckSeq;
static u32 StagePlaylistCommittedRevisions[SUSAMUNE_STAGE_PLAYLIST_COUNT];
static u32 StagePlaylistCommittedHashes[SUSAMUNE_STAGE_PLAYLIST_TOTAL_COUNT];
static u16 StagePlaylistCommittedBestMask;
static int _sprintf(char *dst,const char*,const char*,u32 version,u32 bank){
 dst[0]='_';dst[1]='v';dst[2]='0'+version;dst[3]='_';dst[4]=bank;dst[5]=0;return 5;
}
static const char *SusamuneCfgStoragePrefix(){return "";}
static void dbgprintf(const char*,...){}
static void sync_after_write(void*,size_t){}
enum {FR_OK,FR_NO_FILE,FR_NO_PATH,FR_DISK_ERR,FR_INVALID_PARAMETER,
      FA_READ=1,FA_OPEN_EXISTING=0,FA_WRITE=2,FA_CREATE_ALWAYS=4};
struct Slot {u32 bytes;u8 data[SUSAMUNE_PLAYLIST_V3_FILE_SIZE];} slots[6];
struct FIL {Slot *slot;u32 pos;};
static Slot &select(const char *path){
 while(path[0] && !(path[0]=='_' && path[1]=='v' && path[3]=='_'))++path;
 return slots[(path[2]-'1')*2+(path[4]=='b')];
}
static int f_open_char(FIL *f,const char *path,int flags){
 Slot &s=select(path);
 if(flags&FA_CREATE_ALWAYS)s.bytes=0;
 else if(!s.bytes)return FR_NO_FILE;
 *f={&s,0};return FR_OK;
}
static u32 f_size(FIL *f){return f->slot->bytes;}
static int f_read(FIL *f,void *p,u32 n,UINT *out){
 if(f->pos>f->slot->bytes)return FR_DISK_ERR;
 const u32 remain=f->slot->bytes-f->pos;
 *out=n<remain?n:remain;memcpy(p,f->slot->data+f->pos,*out);f->pos+=*out;return FR_OK;
}
static int f_write(FIL *f,const void *p,u32 n,UINT *out){
 if(n>sizeof(f->slot->data)-f->pos)return FR_DISK_ERR;
 memcpy(f->slot->data+f->pos,p,n);f->pos+=n;f->slot->bytes=f->pos;*out=n;return FR_OK;
}
static int f_lseek(FIL *f,u32 pos){f->pos=pos;return FR_OK;}
static int f_sync(FIL*){return FR_OK;}
static int f_close(FIL*){return FR_OK;}
""" + kernel[start:end] + r"""
#define API extern "C" __declspec(dllexport)
static SusamuneStagePlaylistsCfg cfg;
API bool resetLegacy(){
 memset(slots,0,sizeof(slots));
 if(!InitStagePlaylistFiles(&cfg))return false;
 cfg.counts[0]=2;
 cfg.entries[0][0]=132;cfg.entries[0][1]=133;
 cfg.revisions[0]=1;
 cfg.contentHashes[3]=StagePlaylistContentHash(3,1,2,cfg.entries[0],cfg.actions[0]);
 cfg.bestQf[0][3]=4000;
 SusamuneStagePlaylistsFile legacy{};
 legacy.magic=SUSAMUNE_STAGE_PLAYLIST_FILE_MAGIC;
 legacy.version=cfg.version;legacy.slotCount=cfg.slotCount;legacy.capacity=cfg.capacity;
 legacy.generation=1;legacy.builtinCount=cfg.builtinCount;legacy.regionCount=cfg.regionCount;
 legacy.actionBytes=cfg.actionBytes;legacy.actionSchema=cfg.actionSchema;
 memcpy(legacy.counts,cfg.counts,sizeof(legacy)-__builtin_offsetof(SusamuneStagePlaylistsFile,counts));
 legacy.checksum=StagePlaylistChecksum(&legacy);
 Slot &old=slots[2];old.bytes=sizeof(legacy);memcpy(old.data,&legacy,sizeof(legacy));
 return InitStagePlaylistFiles(&cfg);
}
API bool save(int name,u32 split,u32 finish){
 extraBlock.labels.names[0][0]=name;extraBlock.key=3;extraBlock.count=2;extraBlock.index=6;
 extraBlock.operation=SUSAMUNE_PLAYLIST_EXTRA_BEST;
 extraBlock.splits.key=3;extraBlock.splits.count=2;
 extraBlock.splits.qf[0]=split;extraBlock.splits.qf[1]=finish;
 extraBlock.splits.checksum=SusamunePlaylistSplitChecksum(&extraBlock.splits);
 cfg.bestQf[0][3]=finish;
 return WriteStagePlaylistFile(&cfg)==FR_OK;
}
API bool rename(int name){
 extraBlock.operation=SUSAMUNE_PLAYLIST_EXTRA_SAVE;
 extraBlock.labels.names[0][0]=name;
 return WriteStagePlaylistFile(&cfg)==FR_OK;
}
API bool clear(){
 cfg.counts[0]=0;
 memset(cfg.entries[0],0,sizeof(cfg.entries[0]));
 cfg.revisions[0]++;
 cfg.contentHashes[3]=StagePlaylistContentHash(3,cfg.revisions[0],0,cfg.entries[0],cfg.actions[0]);
 for(u32 region=0;region<SUSAMUNE_STAGE_PLAYLIST_REGION_COUNT;++region)
   cfg.bestQf[region][3]=SUSAMUNE_STAGE_PLAYLIST_BEST_UNSET;
 extraBlock.labels.names[0][0]=0;
 extraBlock.operation=SUSAMUNE_PLAYLIST_EXTRA_SAVE;
 return WriteStagePlaylistFile(&cfg)==FR_OK;
}
API bool reopen(){return InitStagePlaylistFiles(&cfg);}
API int routeCount(){return cfg.counts[0];}
API void truncateNewest(){slots[4+StagePlaylistActiveFile].bytes-=4;}
API int name(){return extraBlock.labels.names[0][0];}
API u32 best(){return cfg.bestQf[0][3];}
API int lastRoute(){return cfg.entries[0][1];}
API u32 splitKey(u32 key){
 extraBlock.key=key;extraBlock.count=2;extraBlock.index=6;
 return ReadStagePlaylistSplits(&extraBlock)==FR_OK?extraBlock.splits.qf[0]:0xffffffffu;
}
API u32 split(){return splitKey(3);}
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
        for name in ("resetLegacy", "save", "reopen", "rename", "clear"):
            getattr(cls.lib, name).restype = C.c_bool

    def test_v2_migration_new_splits_and_truncated_generation_fallback(self):
        self.assertTrue(self.lib.resetLegacy())
        self.assertEqual((self.lib.lastRoute(), self.lib.best(), self.lib.split()), (133, 4000, 0))
        self.assertTrue(self.lib.save(ord("A"), 1950, 3900))
        self.assertTrue(self.lib.reopen())
        self.assertEqual((self.lib.name(), self.lib.best(), self.lib.split()), (ord("A"), 3900, 1950))
        self.assertTrue(self.lib.save(ord("B"), 1900, 3800))
        self.lib.truncateNewest()
        self.assertTrue(self.lib.reopen())
        self.assertEqual((self.lib.name(), self.lib.best(), self.lib.split()), (ord("A"), 3900, 1950))

    def test_interrupted_rename_and_interrupted_clear_keep_the_previous_route_and_splits(self):
        self.assertTrue(self.lib.resetLegacy())
        self.assertTrue(self.lib.save(ord("A"), 1950, 3900))
        self.assertTrue(self.lib.rename(ord("B")))
        self.lib.truncateNewest()
        self.assertTrue(self.lib.reopen())
        self.assertEqual((self.lib.name(), self.lib.routeCount(), self.lib.split()), (ord("A"), 2, 1950))

        self.assertTrue(self.lib.rename(ord("C")))
        self.assertTrue(self.lib.reopen())
        self.assertEqual((self.lib.name(), self.lib.routeCount(), self.lib.split()), (ord("C"), 2, 1950))
        self.assertEqual(self.lib.splitKey(31), 0)

        self.assertTrue(self.lib.clear())
        self.lib.truncateNewest()
        self.assertTrue(self.lib.reopen())
        self.assertEqual((self.lib.name(), self.lib.routeCount(), self.lib.split()), (ord("C"), 2, 1950))
        self.assertTrue(self.lib.clear())
        self.assertTrue(self.lib.reopen())
        self.assertEqual((self.lib.name(), self.lib.routeCount()), (0, 0))


if __name__ == "__main__":
    unittest.main()
