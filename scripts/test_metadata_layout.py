"""Check metadata label spacing, packing, colour slots and config migration."""

import ctypes as C
from pathlib import Path
import subprocess
import tempfile
import unittest

from test_practice_tape import function_source

ROOT = Path(__file__).resolve().parents[1]


class MetadataLayoutTests(unittest.TestCase):
    def test_custom_format_uses_one_draw_pass_when_background_is_hidden(self):
        def trace(alpha, padding):
            self.assertEqual(self.lib.renderCustom(alpha, padding), 2)
            rows = [(self.lib.drawnText(i), self.lib.get(i, 1), self.lib.get(i, 3))
                    for i in range(2)]
            background = [self.lib.get(-1, i) for i in range(4)]
            return rows, background, self.lib.work(0)

        rows = [(b"1", 8, 0), (b"--", 26, 4)]
        self.assertEqual(trace(0, 2), (rows, [0, 0, 0, 0], 4))
        self.assertEqual(trace(100, 255), (rows, [0, 0, 0, 0], 4))
        self.assertEqual(trace(100, 2), (rows, [2, 6, 34, 40], 6))

    def test_order_round_trips_all_fields_and_rejects_out_of_range(self):
        import random
        rng = random.Random(86)
        data = (C.c_ubyte * 19)(*range(19))
        packed = (C.c_ubyte * 8)()
        restored = (C.c_ubyte * 19)()
        self.lib.packOrder(data, packed)
        self.assertEqual(bytes(packed), bytes(8))
        for _ in range(256):
            order = list(range(19))
            rng.shuffle(order)
            self.lib.packOrder((C.c_ubyte * 19)(*order), packed)
            self.lib.unpackOrder(packed, restored)
            self.assertEqual(list(restored), order)
        self.lib.unpackOrder((C.c_ubyte * 8)(*([255] * 8)), restored)
        self.assertEqual(list(restored), list(range(19)))

    def test_reorder_keeps_field_colours_in_both_layouts(self):
        for vertical in (0, 1):
            args = (7, 0, 1, 2, 6, 0, 12, 0, 0, 2, 2, vertical, 0, 255, 0, 0xffff)
            self.lib.render(*args)
            original = [self.lib.get(i,3) for i in (0,2,4)]
            self.lib.reverseOrder(1)
            try:
                self.lib.render(*args)
                self.assertEqual([self.lib.get(i,3) for i in (0,2,4)], original[::-1])
            finally:
                self.lib.reverseOrder(0)

    @classmethod
    def setUpClass(cls):
        compiler = ROOT / "toolchain/clang++.exe"
        if not compiler.exists():
            raise unittest.SkipTest("Bundled Windows compiler required")
        cls.folder = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.folder.cleanup)
        path = ROOT / "src/metadata_display.cpp"
        source = path.read_text(encoding="utf-8")
        pools = source[source.index("constexpr u8 kTextOffsets[]"):
                       source.index("template <unsigned N>")]
        structs = "\n".join(source[source.index(s):source.index("};", source.index(s)) + 2] for s in (
            "struct LayoutOptions {", "struct HorizontalMetrics {"))
        funcs = "\n".join(function_source(path, s) for s in (
            "inline int clampi(", "u16 packDisplayFields(", "u8 unpackDecimalMode(",
            "LayoutOptions layoutOptions(", "int lineHeight(",
            "int fieldPrecision(", "const char *fieldLabel(",
            "bool hasBackground(", "void drawBackground(", "void drawCustom(", "int labelValueOffset(", "void fieldSlots(", "void drawFieldValue(", "void drawStandard(",
            "bool horizontalWrap(", "void wrapHorizontalRows(",
            "HorizontalMetrics horizontalMetrics(", "void drawStandardHorizontal("))
        methods = "\n".join(function_source(path, s) for s in (
            "void MetadataDisplay::adoptStyle(", "void MetadataDisplay::stageStyleInto("))
        kernel = ROOT / "launcher/kernel/SusamuneCfg.c"
        persistence = "\n".join(function_source(kernel, s) for s in (
            "static bool ParseQftU8(", "static bool ParseQftRgb(",
            "static bool ParseMetadataRgbKey(", "static void ApplyMetadataStyleKey(",
            "static void EmitInputU8(", "static void EmitInputU16(",
            "static void EmitMetadataStyleU8(", "static void EmitMetadataDisplaySection("))
        shim = r'''
#include "susamune/susamune_cfg.h"
#include "susamune/metadata_order.hxx"
typedef unsigned char u8;typedef unsigned short u16;typedef unsigned u32;
struct Color { Color(int,int,int,int) {} };
struct CreationStyle { u16 x,y;u8 scale,textA,bgR,bgG,bgB,bgA,textBrightness,padding; };
struct MetadataDisplayLiveCfg { unsigned fieldMask,labelMode; unsigned char order[19],decimalMode; };
struct Values { char text[19][32]; };
namespace MetadataValues { const char *label(unsigned,bool) {return "Extra";} }
static const int kSafeRight=624,kSafeBottom=456;
extern "C" void *memcpy(void *d,const void *s, unsigned long long n) {
    for(unsigned long long i=0;i<n;i++)((char*)d)[i]=((const char*)s)[i];return d;
}
extern "C" void *memset(void *d,int v,unsigned long long n) {
    for(unsigned long long i=0;i<n;i++)((char*)d)[i]=(char)v;return d;
}
int length(const char *s) { int n=0;while(s[n])n++;return n; }
unsigned strlen(const char *s) { return length(s); }
int strcmp(const char *a,const char *b) {
    while(*a&&*a==*b){a++;b++;}return (u8)*a-(u8)*b;
}
int memcmp(const void *a,const void *b,unsigned n) {
    const u8 *p=(const u8*)a,*q=(const u8*)b;while(n--){if(*p!=*q)return *p-*q;p++;q++;}return 0;
}
char *number(char *out,unsigned v) {
    char digits[10];int n=0;do{digits[n++]=(char)('0'+v%10);v/=10;}while(v);
    while(n)*out++=digits[--n];return out;
}
int _sprintf(char *out,const char *format,...) {
    char *start=out;__builtin_va_list args;__builtin_va_start(args,format);
    while(*format) {
        if(*format!='%'){*out++=*format++;continue;}format++;
        if(*format=='s'){const char *s=__builtin_va_arg(args,const char*);while(*s)*out++=*s++;}
        else if(*format=='u')out=number(out,__builtin_va_arg(args,unsigned));
        format++;
    }
    *out=0;__builtin_va_end(args);return out-start;
}
struct FIL { char text[16384];unsigned length; };
void Emit(FIL *f,int *,const char *s,u32 length) {
    memcpy(f->text+f->length,s,length);f->length+=length;f->text[f->length]=0;
}
void EmitStr(FIL *f,int *err,const char *s) { Emit(f,err,s,length(s)); }
static char MetadataDisplaySection[32];
static unsigned formats, prefixes;
static SusamuneCfg iniCfg;
int snprintf(char *out,unsigned cap,const char *,...) {
    ++prefixes;
    __builtin_va_list a;__builtin_va_start(a,cap);
    const char *s=__builtin_va_arg(a,const char*);unsigned n=0;
    while(*s && n+1<cap)out[n++]=*s++;
    if(n+1<cap)out[n++]=':';if(n+1<cap)out[n++]=' ';out[n]=0;
    __builtin_va_end(a);return n;
}
struct Draw { int x,y,width,slot,limit,selected,size; char text[48]; };
static Draw calls[64];static int count,bgx,bgy,bgw,bgh;static bool reversed;
struct Menu {
    static int textWidth(const char *s,int size) {
        int w=0;while(*s) { w+=*s=='1'?size/3:(*s==' '||*s==':'?size/2:size);s++; }return w;
    }
    void fillBox(int x,int y,int w,int h,Color) { bgx=x;bgy=y;bgw=w;bgh=h; }
};
namespace Creation {
int glyphCount(const char *s) { return length(s); }
void drawTextLine(Menu*,const CreationStyle&,const u8(*)[3],int limit,
    const char *s,int x,int y,int size,u16 slot,bool,u16 selected) {
    auto &draw = calls[count++];
    draw={x,y,Menu::textWidth(s,size),slot,limit,selected,size,{}};
    for(int i=0;s[i]&&i<47;i++)draw.text[i]=s[i];
}
}
class MetadataDisplay {
public:
enum {FIELD_X,FIELD_Y,FIELD_Z,FIELD_ANGLE,FIELD_HSPD,FIELD_VSPD,
      FIELD_QF,FIELD_CANGLE,FIELD_INVINC,FIELD_GOOP,FIELD_SPIN,FIELD_DIRECTION,FIELD_GAIN,FIELD_HEIGHT,FIELD_ACTION,FIELD_SLOPE,FIELD_FLOOR,FIELD_WATER,FIELD_HOVER,FIELD_COUNT};
MetadataDisplayLiveCfg mCfg;CreationStyle mStyle;u8 mTextRgb[SUSAMUNE_METADATA_STYLE_TEXT_SLOTS][3];
u8 mFieldGap,mRowGap,mColumns,mValueGap;bool mCompact,mDirty;
void clampLayout();
void adoptStyle(const volatile SusamuneMetadataStyleCfg*);
void stageStyleInto(volatile SusamuneMetadataStyleCfg*)const;
};
unsigned fieldBit(int i) { return 1u<<i; }
Values editorValues();
void formatValue(char *out,u32 cap,int field,int,const Values &v) {
    ++formats;
    unsigned n=0;while(v.text[field][n]&&n+1<cap) { out[n]=v.text[field][n];n++; }out[n]=0;
}
bool formatCustomLine(const char *,u32 n,const Values &values,u32 &pos,char *out,int cap) {
    formatValue(out,cap,pos++,0,values);
    return pos<n;
}
'''
        # This printf shim needs only the prefix format used by layout functions.
        shim = shim.replace('const char *,...)', 'const char *format,...)').replace(
            '__builtin_va_start(a,cap)', '__builtin_va_start(a,format)')
        more = r'''
Values editorValues() {
    Values v={};for(int i=0;i<19;i++)for(int j=0;j<kMaximumValueSlots[i];j++)v.text[i][j]='9';return v;
}
void MetadataDisplay::clampLayout() {
    mFieldGap=(u8)clampi(mFieldGap,0,32);mRowGap=(u8)clampi(mRowGap,0,16);
    mColumns=(u8)clampi(mColumns,0,19);
    mValueGap=(u8)clampi(mValueGap,0,32);
}
extern "C" __declspec(dllexport) int render(unsigned mask,int editing,int compact,
    int columns,int gap,int rowGap,int size,int x,int y,int digits,
    int valueGap,int vertical,int labels,int alpha,int padding,int selected) {
    Values v=editing?editorValues():Values{};
    if(!editing)for(int i=0;i<19;i++) {
        if(digits<0){v.text[i][0]='-';v.text[i][1]='-';}
        else for(int j=0;j<digits;j++)v.text[i][j]='1';
    }
    MetadataDisplayLiveCfg cfg={mask,(unsigned)labels};CreationStyle style={};
    for (int i=0;i<19;++i)cfg.order[i]=reversed?18-i:i;
    style.x=(u16)x;style.y=(u16)y;style.padding=(u8)padding;style.bgA=(u8)alpha;
    LayoutOptions options=layoutOptions((u8)gap,(u8)rowGap,(u8)columns,compact!=0,(u8)valueGap);
    count=bgx=bgy=bgw=bgh=formats=prefixes=0;Menu menu;
    if(vertical)drawStandard(&menu,cfg,style,0,v,editing!=0,size,size+3,(u16)selected,options.valueGap);
    else drawStandardHorizontal(&menu,cfg,style,0,v,editing!=0,size,size+3,(u16)selected,options);
    return count;
}
extern "C" __declspec(dllexport) int renderCustom(int alpha,int padding) {
    Values live={},max={};
    memcpy(live.text[0],"1",2);memcpy(live.text[1],"--",3);
    memcpy(max.text[0],"9999",5);memcpy(max.text[1],"999",4);
    CreationStyle style={};style.x=4;style.y=8;style.padding=padding;style.bgA=alpha;
    count=bgx=bgy=bgw=bgh=formats=prefixes=0;Menu menu;
    drawCustom(&menu,style,0,"",2,live,max,15,18,0xffff);
    return count;
}
extern "C" __declspec(dllexport) void reverseOrder(unsigned active) { reversed=active!=0; }
extern "C" __declspec(dllexport) void packOrder(const u8 *from,u8 *bytes){MetadataOrder::store(from,bytes);}
extern "C" __declspec(dllexport) void unpackOrder(const u8 *bytes,u8 *to){MetadataOrder::load(to,bytes);}
extern "C" __declspec(dllexport) int get(int index,int field) {
    if(index<0) { int b[]={bgx,bgy,bgw,bgh};return b[field]; }
    const auto &draw=calls[index];
    int v[]={draw.x,draw.y,draw.width,draw.slot,draw.limit,draw.selected,draw.size};return v[field];
}
extern "C" __declspec(dllexport) const char *drawnText(int index) { return calls[index].text; }
extern "C" __declspec(dllexport) unsigned work(int prefix) { return prefix ? prefixes : formats; }
extern "C" __declspec(dllexport) unsigned packFields(unsigned fields,unsigned precision) {return packDisplayFields(fields,precision);}
extern "C" __declspec(dllexport) unsigned unpackPrecision(unsigned fields) {return unpackDecimalMode(fields);}
extern "C" __declspec(dllexport) unsigned persist(unsigned flags,unsigned a,unsigned b,
    unsigned c,unsigned d,unsigned valueGap,unsigned *out) {
    MetadataDisplay display={};display.mFieldGap=12;display.mValueGap=7;
    SusamuneMetadataStyleCfg src={},dst={};
    src.magic=SUSAMUNE_METADATA_STYLE_MAGIC;src.version=SUSAMUNE_METADATA_STYLE_VERSION;
    src.present=(unsigned short)flags;src.reserved0[0]=(u8)a;src.reserved0[1]=(u8)b;
    src.reserved0[2]=(u8)c;src.reserved0[3]=(u8)d;
    src.reserved0[4]=(u8)valueGap;
    display.adoptStyle(&src);display.stageStyleInto(&dst);
    for(int i=0;i<14;i++)out[i]=dst.reserved0[i];
    return dst.present;
}
extern "C" __declspec(dllexport) void iniReset(const char *region) {
    memset(&iniCfg,0,sizeof(iniCfg));_sprintf(MetadataDisplaySection,"metadata_display_%s",region);
    iniCfg.metadataStyle.magic=SUSAMUNE_METADATA_STYLE_MAGIC;
    iniCfg.metadataStyle.version=SUSAMUNE_METADATA_STYLE_VERSION;
}
extern "C" __declspec(dllexport) void iniKey(const char *key,const char *text) {
    ApplyMetadataStyleKey(&iniCfg.metadataStyle,key,text);
}
extern "C" __declspec(dllexport) const char *iniText() {
    static FIL out;out.length=0;int err=0;
    EmitMetadataDisplaySection(&out,&err,&iniCfg);return out.text;
}
'''
        file = Path(cls.folder.name) / "metadata.cpp"
        file.write_text(shim + pools + structs + funcs + methods + persistence + more, encoding="ascii")
        dll = file.with_suffix(".dll")
        subprocess.run([str(compiler), "--target=x86_64-pc-windows-msvc", "-shared",
                        "-nostdlib", "-fuse-ld=lld", "-Wl,/noentry", "-O1",
                        "-fno-builtin", "-I", str(ROOT / "include"), str(file), "-o", str(dll)],
                       check=True, text=True)
        cls.lib = C.CDLL(str(dll))
        cls.addClassCleanup(lambda: C.windll.kernel32.FreeLibrary(C.c_void_p(cls.lib._handle)))
        cls.lib.render.argtypes = [C.c_int] * 16
        cls.lib.drawnText.argtypes = [C.c_int]
        cls.lib.drawnText.restype = C.c_char_p
        cls.lib.work.argtypes = [C.c_int]
        cls.lib.get.argtypes = [C.c_int, C.c_int]
        cls.lib.persist.argtypes = [C.c_uint] * 6 + [C.POINTER(C.c_uint)]
        cls.lib.iniReset.argtypes = [C.c_char_p]
        cls.lib.iniKey.argtypes = [C.c_char_p, C.c_char_p]
        cls.lib.iniText.restype = C.c_char_p

    def render(self, mask=2047, editing=0, compact=1, columns=0, gap=12,
               rowGap=0, size=14, x=16, y=112, digits=1, valueGap=7,
               vertical=0, labels=0, alpha=255, padding=0, selected=0xffff):
        count = self.lib.render(mask, editing, compact, columns, gap, rowGap,
                                size, x, y, digits, valueGap, vertical, labels,
                                alpha, padding, selected)
        return ([tuple(self.lib.get(i, j) for j in range(4)) for i in range(count)],
                tuple(self.lib.get(-1, j) for j in range(4)))

    def test_invisible_vertical_background_skips_measurement(self):
        reference, _ = self.render(mask=0x203, vertical=1)
        self.assertEqual((self.lib.work(0), self.lib.work(1)), (6, 6))
        for alpha, padding in ((0, 0), (255, 255)):
            transparent, bounds = self.render(mask=0x203, vertical=1, alpha=alpha, padding=padding)
            self.assertEqual(transparent, reference)
            self.assertEqual(bounds, (0, 0, 0, 0))
            self.assertEqual((self.lib.work(0), self.lib.work(1)), (3, 3))
        self.render(mask=0, vertical=1, alpha=0)
        self.assertEqual((self.lib.work(0), self.lib.work(1)), (0, 0))

    def test_horizontal_x_clamp_reflows_measured_cells(self):
        for compact in (0, 1):
            for columns in (0, 2):
                calls, bounds = self.render(mask=0x203, x=620, compact=compact,
                                            columns=columns, size=28)
                self.assertLess(bounds[0], 620)
                expected, expected_bounds = self.render(mask=0x203, x=bounds[0], compact=compact,
                                                        columns=columns, size=28)
                self.assertEqual((calls, bounds), (expected, expected_bounds))
                self.assertEqual(self.lib.work(0), 6 if compact else 9)
                self.assertEqual(self.lib.work(1), 6)

    def test_precision_uses_only_previous_unused_field_mask_bits(self):
        for flags in (0, 1, 0b10101010101, 0x7ff, 0x7ffff):
            for mode in range(7):
                packed = self.lib.packFields(flags, mode)
                self.assertEqual(packed & 0x7ff, flags & 0x7ff)
                self.assertEqual(self.lib.unpackPrecision(packed), mode)
                if not mode:
                    self.assertEqual(packed, flags & 0x7ff)
        for invalid in (0xffff, 0x8001, 0x7800):
            self.assertEqual(self.lib.unpackPrecision(invalid), 0)

    def test_overlong_value_cannot_read_a_neighbor_fields_color(self):
        for vertical in (0, 1):
            calls, _ = self.render(mask=0b11, digits=13, size=7, vertical=vertical)
            self.assertEqual(calls[2][3], self.lib.get(1, 4))
            self.assertEqual(calls[1][3] + 7, self.lib.get(1, 4))
            self.assertLess(self.lib.get(1, 4), self.lib.get(3, 4))

    def test_requested_columns_and_screen_width_both_wrap(self):
        for columns in range(1, 12):
            calls, bg = self.render(columns=columns, size=7)
            rows = {}
            for item in calls[::2]:rows[item[1]] = rows.get(item[1], 0) + 1
            self.assertLessEqual(max(rows.values()), columns)
            self.assertGreaterEqual(len(rows), math_ceil(11, columns))
            self.assertLessEqual(bg[0] + bg[2], 624)
        calls, bg = self.render(columns=11, size=28, x=600)
        self.assertGreater(len({v[1] for v in calls}), 1)
        self.assertLessEqual(bg[0] + bg[2], 624)

    def test_field_and_row_gaps_match_actual_draw_positions(self):
        for gap in (0, 4, 12, 32):
            calls, bg = self.render(columns=3, gap=gap, rowGap=7, size=7)
            self.assertEqual(calls[2][0] - (calls[1][0] + calls[1][2]), gap)
            self.assertEqual(calls[6][1] - calls[0][1], 17)
            self.assertEqual(max(v[0] + v[2] for v in calls), bg[0] + bg[2])

    def test_compact_widths_preserve_stable_numeric_colour_slots(self):
        compact, compact_bg = self.render(mask=7, columns=3)
        stable, stable_bg = self.render(mask=7, compact=0, columns=3)
        self.assertLess(compact_bg[2], stable_bg[2])
        self.assertEqual([v[3] for v in compact], [v[3] for v in stable])
        hidden, _ = self.render(mask=6, columns=3)
        self.assertEqual([v[3] for v in hidden], [v[3] for v in compact[2:]])
        wider, _ = self.render(mask=7, columns=3, digits=2)
        self.assertEqual(wider[1][3] + 1, compact[1][3])
        self.assertEqual(wider[3][3] + 1, compact[3][3])

    def test_value_gap_follows_colon_in_both_layouts_without_digit_padding(self):
        for vertical in (0, 1):
            for compact in (0, 1):
                for labels in (0, 1):
                    for size in (7, 14, 28):
                        for gap in (0, 7, 32):
                            with self.subTest(vertical=vertical, compact=compact,
                                              labels=labels, size=size, gap=gap):
                                calls, _ = self.render(
                                    mask=1 << 4, vertical=vertical, compact=compact,
                                    labels=labels, size=size, valueGap=gap)
                                colon_end = calls[0][0] + calls[0][2] - size // 2
                                self.assertEqual(calls[1][0] - colon_end, gap)

    def test_stable_cells_leave_spare_digit_space_after_the_value(self):
        single, single_bg = self.render(mask=7, compact=0, columns=3, size=7, digits=1)
        longer, longer_bg = self.render(mask=7, compact=0, columns=3, size=7, digits=2)
        self.assertEqual(single_bg, longer_bg)
        self.assertEqual([c[:2] for c in single], [c[:2] for c in longer])
        compact, compact_bg = self.render(mask=7, compact=1, columns=3, size=7)
        self.assertEqual(single[1][0], compact[1][0])
        self.assertGreater(single[2][0], compact[2][0])
        self.assertGreater(single_bg[2], compact_bg[2])

    def test_editor_uses_maximum_values_and_reveals_disabled_fields(self):
        compact = self.render(mask=1, editing=1, compact=1)
        stable = self.render(mask=1, editing=1, compact=0)
        self.assertEqual(compact, stable)
        self.assertEqual(len(compact[0]), 38)

    def test_large_actual_values_still_fit_reserved_cells_and_background(self):
        calls, bg = self.render(compact=0, columns=2, digits=20, size=7)
        for i in range(0, len(calls), 2):
            self.assertGreaterEqual(calls[i+1][0], calls[i][0] + calls[i][2])
        self.assertLessEqual(max(v[0] + v[2] for v in calls), bg[0] + bg[2])

    def test_extreme_row_gap_fits_all_standard_fields_and_empty_mask_is_safe(self):
        calls, bg = self.render(columns=1, rowGap=16, size=28, y=450)
        self.assertEqual(len({v[1] for v in calls}), 11)
        self.assertLessEqual(bg[1] + bg[3], 456)
        calls, bg = self.render(mask=0)
        self.assertEqual(calls, [])
        self.assertEqual(bg[2], 0)

    def test_legacy_presence_defaults_and_new_reserved_bytes_round_trip(self):
        out = (C.c_uint * 14)()
        flags = self.lib.persist(0, 99, 99, 99, 99, 99, out)
        self.assertEqual(list(out[:5]), [12, 0, 0, 0, 7])
        self.assertEqual(flags & 0x7c00, 0x7c00)
        self.lib.persist(0x3c00, 32, 16, 11, 1, 99, out)
        self.assertEqual(list(out[:5]), [32, 16, 11, 1, 7])
        for gap in (0, 7, 32):
            self.lib.persist(0x7c00, 32, 16, 11, 1, gap, out)
            self.assertEqual(list(out[:5]), [32, 16, 11, 1, gap])
        self.assertEqual(list(out[5:]), [0] * 9)
        self.lib.persist(0x7c00, 255, 255, 255, 255, 255, out)
        self.assertEqual(list(out[:5]), [32, 16, 19, 1, 32])


    def test_value_gap_ini_roundtrip_keeps_existing_controls(self):
        for region in (b'jp', b'us', b'pal'):
            for gap in (0, 7, 32):
                with self.subTest(region=region, gap=gap):
                    self.lib.iniReset(region)
                    fields = {b'field_gap': b'12', b'row_gap': b'4', b'columns': b'3',
                              b'compact': b'1', b'value_gap': str(gap).encode(),
                              b'char_7_rgb': b'17,23,241', b'extra_fields': b'173'}
                    for key, value in fields.items():
                        self.lib.iniKey(key, value)
                    first = self.lib.iniText()
                    self.assertTrue(first.startswith(b'[metadata_display_' + region + b']\r\n'))
                    for key, value in fields.items():
                        self.assertIn(key + b' = ' + value + b'\r\n', first)
                    self.lib.iniReset(region)
                    for line in first.splitlines():
                        if b' = ' in line:
                            self.lib.iniKey(*line.split(b' = ', 1))
                    self.assertEqual(self.lib.iniText(), first)

    def test_absent_or_invalid_gap_does_not_publish_a_value_override(self):
        for gap in (b'', b'-1', b'33', b'256', b'999999999999999999', b'1x'):
            with self.subTest(gap=gap):
                self.lib.iniReset(b'pal')
                self.assertNotIn(b'value_gap =', self.lib.iniText())
                self.lib.iniKey(b'value_gap', gap)
                self.assertNotIn(b'value_gap =', self.lib.iniText())


def math_ceil(value, divisor):
    return (value + divisor - 1) // divisor


if __name__ == "__main__":
    unittest.main()
