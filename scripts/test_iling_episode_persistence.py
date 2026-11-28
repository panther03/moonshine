"""Execute episode choice parsing and regional INI copy-through with host storage."""
import ctypes as C
from pathlib import Path
import re
import subprocess
import tempfile
import unittest

from test_native_timer_creation import function

ROOT = Path(__file__).resolve().parents[1]


class Episodes(C.Structure):
    _fields_ = [("magic", C.c_uint), ("version", C.c_ushort), ("count", C.c_ushort),
                ("episodes", C.c_ubyte * 28), ("starts", C.c_ubyte * 17),
                ("reserved", C.c_ubyte * 11)]


class EpisodePersistenceTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        compiler = ROOT / "toolchain/clang++.exe"
        if not compiler.exists():
            raise unittest.SkipTest("Bundled Windows compiler required")
        cls.temp = tempfile.TemporaryDirectory(prefix="moonshine-episodes-")
        cls.addClassCleanup(cls.temp.cleanup)
        kernel = (ROOT / "launcher/kernel/SusamuneCfg.c").read_text()
        loader = (ROOT / "launcher/loader/source/SusamuneIni.c").read_text()
        iling = (ROOT / "src/iling.cpp").read_text()
        cls.keys = re.findall(r'X\(\d+, "([^"]+)"\)',
                             (ROOT / "include/susamune/iling_episodes.h").read_text())
        code = r'''
#include "susamune/susamune_cfg.h"
#include "susamune/failure_banner_style.h"
#include "susamune/layout_profile.h"
#include "susamune/gradient_options.h"
#include "susamune/menu_palette.h"
const unsigned char MoonshineMenuDefaults[MENU_COLOUR_COUNT][3]=MOONSHINE_MENU_DEFAULT_VALUES;
static MoonshineMenuPalette menuPalette;
static MoonshineHudStyles hudStyles;
#undef MOONSHINE_HUD_STYLES_PHYS
#define MOONSHINE_HUD_STYLES_PHYS (&hudStyles)
#undef MOONSHINE_MENU_PALETTE_PHYS_PTR
#define MOONSHINE_MENU_PALETTE_PHYS_PTR (&menuPalette)
typedef unsigned char u8;typedef unsigned short u16;typedef unsigned u32;typedef int s32;
typedef unsigned UINT;typedef unsigned FSIZE_t;
#define API extern "C" __declspec(dllexport)
#define NULL 0
extern "C" void *memcpy(void*d,const void*s,__SIZE_TYPE__ n){u8*a=(u8*)d;const u8*b=(const u8*)s;while(n--)*a++=*b++;return d;}
extern "C" void *memset(void*d,int v,__SIZE_TYPE__ n){u8*a=(u8*)d;while(n--)*a++=(u8)v;return d;}
int strcmp(const char*a,const char*b){while(*a&&*a==*b){a++;b++;}return (u8)*a-(u8)*b;}
int strncmp(const char*a,const char*b,unsigned n){while(n&&*a&&*a==*b){a++;b++;n--;}return n?(u8)*a-(u8)*b:0;}
unsigned strlen(const char*s){unsigned n=0;while(s[n])n++;return n;}
char*strchr(char*s,int c){while(*s&&*s!=c)s++;return *s==c?s:0;}
const char*strchr(const char*s,int c){return strchr(const_cast<char*>(s),c);}
const void*memchr(const void*p,int c,unsigned n){const u8*s=static_cast<const u8*>(p);while(n--){if(*s==c)return s;++s;}return 0;}
char*number(char*out,unsigned v){char d[10];unsigned n=0;do{d[n++]='0'+v%10;v/=10;}while(v);while(n)*out++=d[--n];return out;}
int _sprintf(char*out,const char*fmt,...){char*start=out;__builtin_va_list a;__builtin_va_start(a,fmt);
 while(*fmt){if(*fmt!='%'){*out++=*fmt++;continue;}fmt++;if(*fmt=='s'){const char*s=__builtin_va_arg(a,const char*);while(*s)*out++=*s++;}
 else if(*fmt=='u')out=number(out,__builtin_va_arg(a,unsigned));fmt++;}__builtin_va_end(a);*out=0;return out-start;}
#define SUSAMUNE_INI_BUF_SIZE MOONSHINE_INI_BUFFER_LIMIT
#define SUSAMUNE_SECTION_NAME_MAX 24
#define SUSAMUNE_INI_TRANSACTION_PATH_MAX 128
static char SettingsSection[24],BindsSection[24],InputDisplaySection[24],MetadataDisplaySection[24],QftDisplaySection[24],CreationSection[24];
static SusamuneILEpisodesCfg episodes;
#undef SUSAMUNE_IL_EPISODES_PHYS_PTR
#define SUSAMUNE_IL_EPISODES_PHYS_PTR (&episodes)
static union {SusamuneCfg value;u8 bytes[0x1A20];} cfgStorage;
static SusamuneCfg &cfg=cfgStorage.value;
static SusamuneFinishBreakdownCfg breakdown;
#undef SUSAMUNE_FINISH_BREAKDOWN_PHYS_PTR
#define SUSAMUNE_FINISH_BREAKDOWN_PHYS_PTR (&breakdown)
static SusamuneOnlineContacts contactsFixture;
#undef SUSAMUNE_ONLINE_CONTACTS_PHYS_PTR
#define SUSAMUNE_ONLINE_CONTACTS_PHYS_PTR (&contactsFixture)
static SusamuneOnlineNameCfg onlineName;
#undef SUSAMUNE_ONLINE_NAME_PHYS_PTR
#define SUSAMUNE_ONLINE_NAME_PHYS_PTR (&onlineName)
static SusamunePracticeDisplayStyleCfg practiceStyles;
#undef SUSAMUNE_PRACTICE_DISPLAY_STYLE_PHYS_PTR
#define SUSAMUNE_PRACTICE_DISPLAY_STYLE_PHYS_PTR (&practiceStyles)
static SusamuneMarioColorsCfg mario;static SusamuneFluddColorsCfg fludd;
SusamuneMarioColorsCfg*MarioColorsBlock(){return &mario;}SusamuneFluddColorsCfg*FluddColorsBlock(){return &fludd;}
static bool SawSettingsSection;
int FindBindKey(const char*){return -1;}
bool ParseBindMask(const char*,u16*){return false;}
enum {FR_OK=0,FR_DISK_ERR=1,FR_INT_ERR=2,FR_NOT_READY=3,FR_NO_FILE=4,FR_NO_PATH=5,FR_DENIED=7,FR_NOT_ENOUGH_CORE=17,FR_INVALID_NAME=6,AM_RDO=1,FA_READ=1,FA_WRITE=2,FA_OPEN_EXISTING=0,FA_CREATE_ALWAYS=8};
struct FIL {struct {unsigned attr;}obj;char*text;unsigned length;};
struct FILINFO {unsigned fattrib;};
static char original[131072],output[131072],scratch[65536];static unsigned originalLength,outputLength,allocatedBytes;
static unsigned attrPoison,realAttr,tempOpens,sourceCloses,commits;static int statError,closeError;
static unsigned failAllocation,shortRead,readRequests,oversizedRead;
void*malloc(unsigned n){allocatedBytes=n;return failAllocation?0:scratch;}
void*malloca(unsigned n,unsigned){return malloc(n);}void free(void*){}
const char*SusamuneCfgIniPath(){return "settings.ini";}
bool BuildIniSiblingPath(char*out,unsigned,const char*,const char*){out[0]='t';out[1]=0;return true;}
int RecoverIniFile(const char*){return 0;}
int f_open_char(FIL*f,const char*,unsigned mode){f->obj.attr=attrPoison;f->text=mode&FA_WRITE?output:original;f->length=mode&FA_WRITE?0:originalLength;if(mode&FA_WRITE)tempOpens++;return 0;}
int f_stat_char(const char*,FILINFO*info){info->fattrib=realAttr;return statError;}
unsigned f_size(FIL*f){return f->length;}
int f_read(FIL*f,void*out,unsigned n,UINT*read){readRequests++;if(n>=allocatedBytes)oversizedRead++;*read=f->length<n?f->length:n;if(shortRead&&*read)--*read;memcpy(out,f->text,*read);return 0;}
int f_write(FIL*f,const void*in,unsigned n,UINT*written){if(f->length+n>=sizeof(output))return 1;memcpy(f->text+f->length,in,n);f->length+=n;*written=n;return 0;}
int f_close(FIL*f){if(f->text==output){outputLength=f->length;output[outputLength]=0;return 0;}sourceCloses++;return closeError;}
int CommitIniFile(const char*,const char*,const char*,bool){memcpy(original,output,outputLength+1);originalLength=outputLength;commits++;return 0;}
static const char kIniBanner[]="; test\r\n";
#define SUSA_INI_BUF_SIZE MOONSHINE_INI_BUFFER_LIMIT
#define SUSA_INI_TRANSACTION_PATH_MAX 128
#define SUSA_SECTION_NAME_MAX 24
static bool LoadSafe=true;
static bool SawSection;
struct SusamuneIni{unsigned version;};static SusamuneIni gIni,kIniDefaults;
void ApplyKey(const char*key,const char*value){if(strcmp(key,"version")==0)gIni.version=strcmp(value,"pal")==0?2:1;}
#define gprintf(...) ((void)0)
void BuildPath(char*out,unsigned,const char*){memcpy(out,"settings.ini",13);}
unsigned DeviceForName(const char*){return 0;}void RemountDevice(unsigned){}
'''
        code += kernel[kernel.index("#define SUSAMUNE_SETTING_KEY"):kernel.index("// Same, for the running disc") ]
        code += function(kernel, "FindSettingKey")
        for name in re.findall(r"\b(Apply\w+)\(", function(kernel, "ParseIni")):
            if name not in ("ApplyILEpisodeKey", "ApplyPracticeDisplayStyleKey", "ApplyWallkickStyleKey", "ApplyFailureBannerStyleKey", "ApplyFinishBreakdownKey", "ApplyMenuColourKey", "ApplyOnlineNameKey"):
                code += f"template<class... T>void {name}(T...){{}}\n"
        code += kernel[kernel.index("enum IniSection {"):kernel.index("static enum IniSection ClassifySection")]
        code += kernel[kernel.index("#define IL_EPISODE_KEY"):kernel.index("static void ApplyILEpisodeKey")]
        palette_keys=kernel[kernel.index("static const char *const MenuColourKeys"):];code+=palette_keys[:palette_keys.index("};")+2]
        keys = kernel[kernel.index("static const char *const CreationColorKeys"):]
        code += keys[:keys.index("};") + 2]
        code += kernel[kernel.index("static const char *const PracticeDisplayKeys"):kernel.index("static u8 ApplyPracticeDisplayStyleKey")]
        for name in ("BuildSectionName", "IsSpace", "SkipIniPrefix", "Trim", "ParseU8", "ParseU16", "ParseQftU8", "ParseQftRgb", "ClassifySection",
                     "ApplyMenuColourKey", "ApplyILEpisodeKey", "ApplyWallkickStyleKey", "ApplyMovementOverlayStyleKey", "ApplyFinishBreakdownKey", "OnlineNameValid", "ParseOnlineList", "ApplyOnlineContactKey", "ApplyOnlineKey", "ApplyOnlineNameKey", "ApplyPracticeDisplayStyleKey", "InheritPracticeDisplayStyles", "ApplyFailureBannerStyleKey",
                     "ParseIni", "Emit", "EmitStr", "EmitQftU8", "EmitILEpisodes", "EmitMovementOverlayStyle", "EmitPracticeDisplayStyles", "EmitFailureBannerStyle", "EmitFinishBreakdown", "EmitOnline"):
            code += function(kernel, name)
        for name in ("EmitNativeTimerStyle", "EmitMarioColors", "EmitFluddColors"):
            code += f"template<class... T>void {name}(T...){{}}\n"
        code += function(kernel, "EmitSettingsSection")
        for name in ("Binds", "InputDisplay", "MetadataDisplay", "QftDisplay"):
            code += f'void Emit{name}Section(FIL*f,int*e,const SusamuneCfg*){{EmitStr(f,e,"[");EmitStr(f,e,{name}Section);EmitStr(f,e,"]\\r\\n");}}\n'
        code += function(kernel, "EmitCreationSection") + function(kernel, "WriteIniFile")
        code += 'void EmitNintendontSection(FIL*f,int*e){EmitStr(f,e,"[nintendont]\\r\\ngame_version = 2\\r\\n");}\n'
        code += function(loader, "ParseIni") + function(loader, "SusamuneIniLoad")
        code += function(loader, "SusamuneIniSave")
        # Execute the real kernel startup's INI read/parse block without
        # constructing unrelated journals and fixed-address IPC mailboxes.
        startup = function(kernel, "SusamuneCfgInit")
        read_block = startup[startup.index("settingsReadSafe = false;"):startup.index("if (settingsReadSafe)")]
        code += 'bool kernelReadIni(){FIL f;FSIZE_t fileSize;char*buf;UINT read=0;int ret,closeRet;bool settingsReadSafe,noConfig;SusamuneCfg*cfg=&::cfg;\n'
        code += read_block + '\nreturn settingsReadSafe;}\n'
        code += 'static u8 sEpisodeChoices[SUSAMUNE_IL_EPISODE_COUNT];static u8 sStartChoices[SUSAMUNE_IL_START_BYTES];\n'
        for name in ("resetEpisodeChoices", "adoptEpisodes", "stageEpisodes"):
            code += function(iling, name)
        code += r'''
API void selectRegion(const char*region){
 BuildSectionName(SettingsSection,SUSAMUNE_INI_SECTION_SETTINGS,region);
 BuildSectionName(BindsSection,SUSAMUNE_INI_SECTION_BINDS,region);
 BuildSectionName(InputDisplaySection,SUSAMUNE_INI_SECTION_INPUT_DISPLAY,region);
 BuildSectionName(MetadataDisplaySection,SUSAMUNE_INI_SECTION_METADATA_DISPLAY,region);
 BuildSectionName(QftDisplaySection,SUSAMUNE_INI_SECTION_QFT_DISPLAY,region);
 BuildSectionName(CreationSection,SUSAMUNE_INI_SECTION_CREATION,region);
 resetEpisodeChoices();stageEpisodes(&episodes);memset(&cfg,0,sizeof(cfg));
 SusamunePracticeDisplayStyleInit(&practiceStyles);
 MoonshineMenuPaletteInit(&menuPalette);MoonshineHudStylesInit(&hudStyles);SusamuneFinishBreakdownInit(&breakdown);
 memset(&onlineName,0,sizeof(onlineName));onlineName.magic=SUSAMUNE_ONLINE_NAME_MAGIC;
 memset(&contactsFixture,0,sizeof(contactsFixture));contactsFixture.magic=SUSAMUNE_ONLINE_CONTACTS_MAGIC;
 cfg.wallkickStyle.magic=SUSAMUNE_WALLKICK_STYLE_MAGIC;cfg.wallkickStyle.version=SUSAMUNE_WALLKICK_STYLE_VERSION;
 cfg.flags|=SUSAMUNE_CFG_FLAG_SETTINGS_TAIL;
 cfg.count=SETTING_KEY_COUNT;for(unsigned i=0;i<SUSAMUNE_CFG_TOTAL_SETTINGS;i++)SusamuneCfgSetSetting(&cfg,i,SUSAMUNE_CFG_UNSET);
 attrPoison=0xa5;realAttr=0x20;statError=closeError=0;tempOpens=sourceCloses=commits=0;
 allocatedBytes=failAllocation=shortRead=readRequests=oversizedRead=0;LoadSafe=true;
}
API void parse(const char*text){static char input[65536];memcpy(input,text,strlen(text)+1);ParseIni(input,&cfg);}
API unsigned getSetting(unsigned index){return SusamuneCfgGetSetting(&cfg,index);}
API void settingCount(unsigned count){cfg.count=count;}
API void getEpisodes(SusamuneILEpisodesCfg*out){*out=episodes;}
API const void*styles(){return &practiceStyles;}
API void hudStyleBlock(MoonshineHudStyles *out){*out=hudStyles;}
API void menuColours(MoonshineMenuPalette*out){*out=menuPalette;}
API void finishBreakdown(SusamuneFinishBreakdownCfg*out){*out=breakdown;}
API SusamuneOnlineNameCfg*onlineNameBlock(){return &onlineName;}
API const void*unrelated(){return &cfg.movementStyle;}
API void failure(MoonshineFailureStyle*out){MoonshineFailureStyleRead(out,&cfg.wallkickStyle,&practiceStyles);}
API int layoutFailure(unsigned old,MoonshineFailureStyle*out){
 MoonshineLayoutFile file={};file.magic=MOONSHINE_LAYOUT_MAGIC;file.version=old?1:MOONSHINE_LAYOUT_VERSION;
 file.bytes=old?MOONSHINE_LAYOUT_V1_FILE_SIZE:sizeof(file);file.generation=1;
 file.layout.wallkick=cfg.wallkickStyle;file.layout.practiceDisplays=practiceStyles;
 file.checksum=MoonshineLayoutChecksum(&file);if(!MoonshineLayoutValid(&file))return 0;
 MoonshineLayoutUpgrade(&file);MoonshineFailureStyleRead(out,&file.layout.wallkick,&file.layout.practiceDisplays);
 return MoonshineLayoutValid(&file);
}
API void setEpisodes(const SusamuneILEpisodesCfg*in){episodes=*in;}
API void adopt(const SusamuneILEpisodesCfg*in,SusamuneILEpisodesCfg*out){adoptEpisodes(in);stageEpisodes(out);}
API const char*rewrite(const char*input){originalLength=strlen(input);memcpy(original,input,originalLength+1);return WriteIniFile(&cfg)?0:original;}
API void attributes(unsigned poison,unsigned actual,int stat,int close){attrPoison=poison;realAttr=actual;statError=stat;closeError=close;tempOpens=sourceCloses=commits=0;}
API int attemptRewrite(unsigned loader,const char*input){originalLength=strlen(input);memcpy(original,input,originalLength+1);return loader?SusamuneIniSave("sd"):WriteIniFile(&cfg);}
API const char*readOriginal(){return original;}
API void setOriginalBytes(const char*input,unsigned length){originalLength=length;memcpy(original,input,length);original[length]=0;}
API const void*readOriginalBytes(){return original;}
API int rewriteCurrent(unsigned loader){return loader?SusamuneIniSave("sd"):WriteIniFile(&cfg);}
API unsigned loadCurrent(unsigned loader){if(!loader)return kernelReadIni();SusamuneIniLoad("sd");return LoadSafe;}
API unsigned operations(){return tempOpens|(sourceCloses<<8)|(commits<<16);}
API unsigned allocation(){return allocatedBytes;}
API unsigned readStatus(){return readRequests|(oversizedRead<<16);}
API void faults(unsigned allocation,unsigned read){failAllocation=allocation;shortRead=read;}
API unsigned load(const char*input){originalLength=strlen(input);memcpy(original,input,originalLength+1);SusamuneIniLoad("sd");return (LoadSafe?1:0)|(SawSection?2:0)|(gIni.version<<8);}
API unsigned loadKernel(const char*input){originalLength=strlen(input);memcpy(original,input,originalLength+1);return kernelReadIni();}
'''
        source = Path(cls.temp.name) / "episodes.cpp"
        source.write_text(code, encoding="ascii")
        dll = source.with_suffix(".dll")
        subprocess.run([str(compiler), "--target=x86_64-pc-windows-msvc", "-shared", "-nostdlib",
                        "-fno-builtin", "-fuse-ld=lld", "-Wl,/noentry", "-O2", "-I", str(ROOT / "include"),
                        str(source), "-o", str(dll)], check=True)
        cls.lib = C.CDLL(str(dll))
        cls.addClassCleanup(lambda: C.windll.kernel32.FreeLibrary(C.c_void_p(cls.lib._handle)))
        cls.lib.selectRegion.argtypes = [C.c_char_p]
        cls.lib.parse.argtypes = [C.c_char_p]
        cls.lib.getEpisodes.argtypes = cls.lib.setEpisodes.argtypes = [C.POINTER(Episodes)]
        cls.lib.adopt.argtypes = [C.POINTER(Episodes), C.POINTER(Episodes)]
        cls.lib.rewrite.argtypes = [C.c_char_p]
        cls.lib.rewrite.restype = C.c_char_p
        cls.lib.attributes.argtypes = [C.c_uint, C.c_uint, C.c_int, C.c_int]
        cls.lib.attemptRewrite.argtypes = [C.c_uint, C.c_char_p]
        cls.lib.readOriginal.restype = C.c_char_p
        cls.lib.setOriginalBytes.argtypes = [C.c_char_p, C.c_uint]
        cls.lib.readOriginalBytes.restype = C.c_void_p
        cls.lib.loadCurrent.argtypes = cls.lib.rewriteCurrent.argtypes = [C.c_uint]
        cls.lib.load.argtypes = [C.c_char_p]
        cls.lib.loadKernel.argtypes = [C.c_char_p]
        cls.lib.styles.restype = cls.lib.unrelated.restype = C.c_void_p

    def test_independent_display_styles_roundtrip_and_leave_other_regions_unchanged(self):
        for region in (b'jp', b'us', b'pal'):
            self.lib.selectRegion(region)
            other = b'[creation_other]\r\ngb_timing_x = 619\r\n'
            source = other + b'[creation_' + region + b']\r\n'
            for i, prefix in enumerate((b'gb_timing', b'jump_timing', b'buttslide')):
                fields = {b'x': str(30+i*100).encode(), b'y': str(40+i*100).encode(),
                          b'scale': b'125', b'text_alpha': b'127', b'background_rgb': b'1,2,3',
                          b'background_alpha': b'201', b'text_brightness': b'150', b'padding': b'9'}
                fields.update({f'{c+1}_rgb'.encode(): f'{i*30+c},50,240'.encode() for c in range(7)})
                source += b''.join(prefix+b'_'+key+b' = '+value+b'\r\n' for key,value in fields.items())
            neighbors = C.string_at(self.lib.unrelated(), 96)
            self.lib.parse(source)
            before = C.string_at(self.lib.styles(), 128)
            self.assertEqual(C.string_at(self.lib.unrelated(), 96), neighbors)
            self.assertEqual([int.from_bytes(before[8+i*36:10+i*36], 'little') for i in range(3)], [30,130,230])
            self.assertEqual([before[20+i*36] for i in range(3)], [0,30,60])
            output = self.lib.rewrite(source)
            self.assertIn(other, output)
            self.lib.selectRegion(region)
            self.lib.parse(output)
            self.assertEqual(C.string_at(self.lib.styles(), 128), before)

    def test_old_ini_inherits_wallkick_but_new_display_keys_do_not_cross_targets(self):
        self.lib.selectRegion(b'jp')
        source = b'[creation_jp]\r\nwallkick_x = 123\r\nwallkick_y = 234\r\n'
        source += b''.join(f'wallkick_{i+1}_rgb = {i*10},20,30\r\n'.encode() for i in range(7))
        self.lib.parse(source)
        old = C.string_at(self.lib.styles(), 128)
        self.assertEqual([int.from_bytes(old[8+i*36:10+i*36], 'little') for i in range(3)], [123]*3)
        self.assertEqual([old[20+i*3] for i in range(4)], [10,0,60,60])
        self.lib.selectRegion(b'jp')
        self.lib.parse(source+b'jump_timing_x = 456\r\n')
        result = C.string_at(self.lib.styles(),128)
        self.assertEqual(result[8:44], old[8:44])
        self.assertEqual(result[80:116], old[80:116])
        self.assertEqual(int.from_bytes(result[44:46], 'little'),456)

    def test_extra_hud_styles_default_then_roundtrip_separately(self):
        self.lib.selectRegion(b'jp')
        current = (C.c_ubyte * 96)()
        self.lib.hudStyleBlock(current)
        # Header is followed by two 36-byte styles (swim, Stageloader).
        self.assertEqual(current[4], 0)
        self.assertEqual(bytes(current[20:41]), bytes([255]) * 21)
        self.assertEqual(bytes(current[56:68]), bytes([245,95,85,245,248,255,120,220,150,255,196,40]))
        self.lib.parse(b"[creation_jp]\nstage_delta_enabled = 1\nswim_jump_x = 321\n"
                       b"stage_delta_3_rgb = 11,22,33\nswim_jump_7_rgb = 44,55,66\n")
        self.lib.hudStyleBlock(current)
        self.assertEqual(current[4],1)
        self.assertEqual(int.from_bytes(current[8:10],"little"),321)
        self.assertEqual(bytes(current[38:41]),bytes([44,55,66]))
        self.assertEqual(bytes(current[62:65]),bytes([11,22,33]))
        saved = self.lib.rewrite(b"[creation_jp]\n")
        self.assertIn(b"stage_delta_enabled = 1", saved)
        self.assertIn(b"swim_jump_7_rgb = 44,55,66", saved)
        self.assertIn(b"stage_delta_3_rgb = 11,22,33", saved)
        expected = bytes(current)
        self.lib.selectRegion(b'jp')
        self.lib.parse(saved)
        self.lib.hudStyleBlock(current)
        self.assertEqual(bytes(current), expected)

    def test_embedded_nul_is_rejected_on_boot_and_before_either_rewrite(self):
        original = b"[nintendont]\nversion = pal\n\0[settings_pal]\n; keep these bytes"
        for loader in (0, 1):
            with self.subTest(loader=loader):
                self.lib.selectRegion(b"pal")
                self.lib.setOriginalBytes(original, len(original))
                self.assertEqual(self.lib.rewriteCurrent(loader), 2)
                self.assertEqual(self.lib.operations(), 0x100)
                self.assertEqual(
                    C.string_at(self.lib.readOriginalBytes(), len(original)), original
                )
                self.assertEqual(self.lib.loadCurrent(loader), 0)

    def test_foreign_settings_remain_byte_exact_and_duplicate_owned_sections_collapse(self):
        foreign = b"\xef\xbb\xbf  ; comment  \n\t[foreign]  \r\n  x = 1\t\n\n"
        for loader, owned in ((0, b"[creation_pal]"), (1, b"[nintendont]")):
            with self.subTest(loader=loader):
                self.lib.selectRegion(b"pal")
                original = (
                    foreign + owned + b"\n old=1\n" + owned + b"\r\nold=2\r\n"
                    b"[creation_jp]\r\n   keep = 5  \r\n"
                )
                self.assertEqual(self.lib.attemptRewrite(loader, original), 0)
                result = self.lib.readOriginal()
                self.assertTrue(result.startswith(foreign))
                self.assertIn(b"[creation_jp]\r\n   keep = 5  \r\n", result)
                self.assertEqual(result.count(owned), 1)

    def test_both_writers_use_real_attributes_despite_poisoned_file_object(self):
        original = b"[creation_jp]\r\nkeep = 77\r\n[creation_us]\r\nkeep = 88\r\n"
        for loader in (0, 1):
            for poison in (0, 1, 0x20, 0xa5, 0xff):
                with self.subTest(loader=loader, poison=poison):
                    self.lib.attributes(poison, 0x20, 0, 0)
                    self.assertEqual(self.lib.attemptRewrite(loader, original), 0)
                    self.assertTrue(self.lib.readOriginal().startswith(original))
                    self.assertEqual(self.lib.operations(), 0x10101)

    def test_appended_settings_parse_and_write_without_touching_other_regions(self):
        for region in (b'jp', b'us', b'pal'):
            with self.subTest(region=region):
                self.lib.selectRegion(region)
                source = b''.join(b'[settings_' + r + b']\r\nfree_camera_sensitivity = ' +
                    (b'4' if r == region else b'2') + b'\r\nfree_camera_hide_hud = 1\r\n'
                    for r in (b'jp', b'us', b'pal'))
                self.lib.parse(source)
                self.assertEqual([self.lib.getSetting(i) for i in (128, 129)], [4, 1])
                output = self.lib.rewrite(source)
                self.assertIsNotNone(output)
                self.lib.selectRegion(region)
                self.lib.parse(output)
                self.assertEqual([self.lib.getSetting(i) for i in (128, 129)], [4, 1])
                for other in (b'jp', b'us', b'pal'):
                    if other != region:
                        self.assertIn(b'[settings_' + other +
                            b']\r\nfree_camera_sensitivity = 2\r\nfree_camera_hide_hud = 1\r\n', output)

    def test_appended_settings_missing_invalid_or_unpublished_stay_absent(self):
        self.lib.parse(b'[settings_pal]\r\nfree_camera_sensitivity = 255\r\n'
                       b'free_camera_hide_hud = -1\r\n')
        self.assertEqual([self.lib.getSetting(i) for i in (128, 129)], [255, 255])
        self.lib.parse(b'[settings_pal]\r\nfree_camera_sensitivity = 4\r\n')
        self.lib.settingCount(128)
        output = self.lib.rewrite(b'[settings_pal]\r\n')
        self.assertNotIn(b'free_camera_sensitivity', output)

    def test_both_writers_preserve_readonly_source_and_attribute_errors(self):
        original = b"[creation_pal]\r\nil_episode_bianco_100 = 4\r\n"
        for loader in (0, 1):
            for actual, stat_error, close_error, expected in (
                    (0x21, 0, 0, 7), (0x20, 1, 0, 1), (0x20, 4, 0, 4),
                    (0x21, 0, 1, 1), (0x20, 0, 1, 1), (0x20, 1, 7, 1)):
                with self.subTest(loader=loader, actual=actual, stat=stat_error, close=close_error):
                    self.lib.attributes(0, actual, stat_error, close_error)
                    self.assertEqual(self.lib.attemptRewrite(loader, original), expected)
                    self.assertEqual(self.lib.readOriginal(), original)
                    self.assertEqual(self.lib.operations(), 0x100)

    def test_large_ini_loader_reads_settings_after_old_limits(self):
        for length in (32899,49160,60000,65535):
            with self.subTest(length=length):
                tail=b'\r\n[nintendont]\r\nversion = pal\r\n'
                source=b';'+b'x'*(length-len(tail)-1)+tail
                self.assertEqual(self.lib.load(source),0x203)
                self.assertEqual(self.lib.allocation(),length+1)
                self.assertEqual(self.lib.readStatus()>>16,0)
                self.assertEqual(self.lib.readOriginal(),source)

    def test_both_writers_preserve_large_other_region_sections(self):
        for loader in (0,1):
            for length in (32899,49160,56000):
                with self.subTest(loader=loader,length=length):
                    self.lib.selectRegion(b'pal')
                    prefix=b'[creation_jp]\r\n;'+b'x'*(length-200)+b'\r\n'
                    tail=b'[creation_us]\r\nil_episode_pinna_100 = 7\r\n'
                    source=prefix+tail+b'[nintendont]\r\nversion = pal\r\n[creation_pal]\r\nil_episode_bianco_100 = 4\r\n'
                    self.assertEqual(self.lib.attemptRewrite(loader,source),0)
                    self.assertIn(prefix+tail,self.lib.readOriginal())
                    self.assertEqual(self.lib.allocation(),len(source)+1)
                    self.assertEqual(self.lib.readStatus()>>16,0)

    def test_large_ini_kernel_reads_tail_and_allocates_only_input_size(self):
        for length in (32899,49160,60000,65535):
            with self.subTest(length=length):
                self.lib.selectRegion(b'pal')
                tail=b'\r\n[creation_pal]\r\nil_episode_bianco_100 = 8\r\n'
                source=b';'+b'x'*(length-len(tail)-1)+tail
                self.assertEqual(self.lib.loadKernel(source),1)
                self.assertEqual(self.snapshot().episodes[0],8)
                self.assertEqual(self.lib.allocation(),length+1)
                self.assertEqual(self.lib.readStatus()>>16,0)
                self.assertEqual(self.lib.readOriginal(),source)

    def test_oversized_input_never_reads_or_overwrites_original(self):
        source=b';'+b'x'*65535
        self.assertEqual(self.lib.load(source),0)
        self.assertEqual(self.lib.readOriginal(),source)
        self.assertEqual(self.lib.readStatus(),0)
        self.assertEqual(self.lib.loadKernel(source),0)
        self.assertEqual(self.lib.readStatus(),0)
        for loader in (0,1):
            self.lib.selectRegion(b'pal')
            self.assertEqual(self.lib.attemptRewrite(loader,source),17)
            self.assertEqual(self.lib.readOriginal(),source)
            self.assertEqual(self.lib.operations(),0x100)
            self.assertEqual(self.lib.allocation(),0)

    def test_generated_oversized_output_cannot_publish(self):
        source=b'[other]\r\n;'+b'x'*65500+b'\r\n'
        for loader in (0,1):
            self.lib.selectRegion(b'pal')
            self.assertEqual(self.lib.attemptRewrite(loader,source),17)
            self.assertEqual(self.lib.readOriginal(),source)
            self.assertEqual(self.lib.operations()>>16,0)

    def test_failed_allocation_or_short_read_preserves_large_file(self):
        source=b';'+b'x'*33000+b'\r\n[nintendont]\r\nversion = pal\r\n'
        for allocation,read in ((1,0),(0,1)):
            self.lib.selectRegion(b'pal');self.lib.faults(allocation,read)
            self.assertEqual(self.lib.load(source),0)
            self.assertEqual(self.lib.readOriginal(),source)
            for loader in (0,1):
                self.lib.selectRegion(b'pal');self.lib.faults(allocation,read)
                self.assertEqual(self.lib.attemptRewrite(loader,source),17 if allocation else 1)
                self.assertEqual(self.lib.readOriginal(),source)
                self.assertEqual(self.lib.operations(),0x100)

    def setUp(self):
        self.lib.selectRegion(b"pal")

    def snapshot(self):
        result = Episodes()
        self.lib.getEpisodes(C.byref(result))
        return result

    def test_all_stable_choices_roundtrip_without_touching_other_regions(self):
        other = "[nintendont]\r\ngame_version = 1\r\n[creation_jp]\r\nil_episode_bianco_100 = 2\r\n[creation_us]\r\nil_episode_pinna_100 = 7\r\n"
        source = other + "[creation_pal]\r\n" + "".join(
            f"il_episode_{key} = {i % 9}\r\n" for i, key in enumerate(self.keys))
        self.lib.parse(source.encode())
        expected = bytes(self.snapshot())
        self.assertEqual(list(self.snapshot().episodes), [i % 9 for i in range(28)])
        rewritten = self.lib.rewrite(source.encode()).decode()
        self.assertTrue(rewritten.startswith(other))
        self.lib.selectRegion(b"pal")
        self.lib.parse(rewritten.encode())
        self.assertEqual(bytes(self.snapshot()), expected)
        for region, index, value in ((b"jp", 0, 2), (b"us", 3, 7)):
            self.lib.selectRegion(region)
            self.lib.parse(rewritten.encode())
            self.assertEqual(self.snapshot().episodes[index], value)

    def test_bad_values_and_wrong_sections_leave_existing_choice(self):
        prefix = b"[creation_pal]\nil_episode_bianco_100 = 4\n"
        for text in ("", "9", "255", "256", "-1", "+1", "1.0", "1x", "999999999999999999999"):
            with self.subTest(text=text):
                self.lib.parse(prefix + f"il_episode_bianco_100 = {text}\n".encode())
                self.assertEqual(self.snapshot().episodes[0], 4)
        for section in ("settings_pal", "creation_jp", "creation_us", "creation", "unknown"):
            self.lib.parse(prefix + f"[{section}]\nil_episode_bianco_100 = 8\n".encode())
            self.assertEqual(self.snapshot().episodes[0], 4)
        self.lib.parse(prefix + b"il_episode_bianco_100 =  8 \r\n")
        self.assertEqual(self.snapshot().episodes[0], 8)

    def test_adoption_rejects_bad_headers_and_limits_partial_or_bad_entries(self):
        valid = self.snapshot()
        valid.episodes[:] = range(28)
        valid.starts[:] = [0x21] * 17
        valid.reserved[:] = [0xa5] * 11
        out = Episodes()
        self.lib.adopt(C.byref(valid), C.byref(out))
        self.assertEqual(list(out.episodes), list(range(9)) + [0] * 19)
        self.assertEqual(bytes(out.reserved), bytes(11))
        self.assertEqual(bytes(out.starts), bytes([0x21] * 17))
        valid.count = 3
        self.lib.adopt(C.byref(valid), C.byref(out))
        self.assertEqual(list(out.episodes), [0, 1, 2] + [0] * 25)
        for field, value in (("magic", 0), ("version", 2), ("count", 29)):
            broken = Episodes.from_buffer_copy(valid)
            setattr(broken, field, value)
            self.lib.adopt(C.byref(broken), C.byref(out))
            self.assertEqual(bytes(out.episodes), bytes(28))
        self.lib.adopt(None, C.byref(out))
        self.assertEqual(bytes(out.episodes), bytes(28))

    def test_wii_handoff_flush_and_read_are_explicit(self):
        kernel = (ROOT / "launcher/kernel/SusamuneCfg.c").read_text()
        init = function(kernel, "SusamuneCfgInit")
        self.assertIn("sync_after_write(SUSAMUNE_IL_EPISODES_PHYS_PTR", init[init.index("ParseIni(buf, cfg)"):])
        self.assertIn("sync_before_read(SUSAMUNE_IL_EPISODES_PHYS_PTR", function(kernel, "SusamuneCfgService"))


if __name__ == "__main__":
    unittest.main()
