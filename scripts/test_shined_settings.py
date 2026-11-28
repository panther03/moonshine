"""Exercise packed favourites, including old saves and newly named settings."""
import ctypes as C
from pathlib import Path
import re
import subprocess
import tempfile
import unittest
from test_nested_menu_focus import function
from test_practice_tape import function_source

ROOT = Path(__file__).resolve().parents[1]


class ShinedSettingsTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        compiler = ROOT / "toolchain/clang++.exe"
        if not compiler.exists():
            raise unittest.SkipTest("Bundled Windows compiler required")
        cls.tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.tmp.cleanup)
        cls.ids = re.findall(r"X\((SETTING_\w+),", (ROOT / "include/susamune/settings_list.h").read_text())
        cls.names = re.findall(r'^S(?:BOOL|CHOICE)\("([^"]*)"', (ROOT / "src/settings_descs.inc").read_text(), re.M)
        production = ROOT / "src/settings.cpp"
        methods = "\n".join(function_source(production, signature) for signature in (
            "int rngFavoriteBit(", "static constexpr int extraFavoriteIndex(", "static SettingId extraFavoriteBank(", "static unsigned favoriteLocation(", "void Settings::set(", "bool Settings::favoriteable(",
            "bool Settings::favorite(", "void Settings::toggleFavorite(", "const char *Settings::name(",
            "void Settings::cycle("))
        definitions = (
            function_source(production, "constexpr auto buildNamedSettingMask(")
            + "\nconstexpr auto kNamedSettings = buildNamedSettingMask();\n"
        )
        menu = (ROOT / "src/menu.cpp").read_text(encoding="utf-8")
        display = menu[menu.index("namespace DisplayFavorites {"):]
        display_methods = "\n".join(function(display, signature) for signature in (
            "static SettingId bank(", "bool favorite(", "void toggle(",
        ))
        display_enum = re.search(r"enum Item \{[^}]*\};", display, re.S).group()
        list_methods = "\n".join(function(menu, signature) for signature in (
            "bool displayFavoriteId(", "bool menuFavoriteable(", "bool menuFavorite(",
        ))
        shined_build = function(menu, "int buildList(u8 *out) const")
        source = Path(cls.tmp.name) / "shined.cpp"
        source.write_text(r'''
#include "susamune/settings.hxx"
#include "susamune/extra_hud_styles.h"
static MoonshineHudStyles extraHud;
#undef MOONSHINE_HUD_STYLES_LIVE
#define MOONSHINE_HUD_STYLES_LIVE (&extraHud)
#include "susamune/packed_text.hxx"
extern "C" { int _fltused; }
static Settings settings;
static Settings &gSettings = settings;
static const int kSettingDescs[SETTING_COUNT]={};
static u8 choiceCount(int){return 2;}
static bool replayLocksSetting(SettingId){return false;}
namespace ILing { void toggleSirenaPineapple() {} }
#define SBOOL(name,def,cat) name "\0"
#define SCHOICE(name,def,choices,cat) name "\0"
static const char kSettingNames[]=
#include "settings_descs.inc"
;
#undef SBOOL
#undef SCHOICE
''' + definitions + methods + '\nnamespace DisplayFavorites {\n' + display_enum + '\n' + display_methods + r'''
}
const int kDisplayFavoriteFirst = SETTING_COUNT + 1;
const int kMenuSettingCount = kDisplayFavoriteFirst + DisplayFavorites::COUNT;
''' + list_methods + r'''
struct ShinedRows {
    u8 mMode = 0;
    SettingCategory mCat = SETTING_CAT_HIDDEN;
    struct SettingPage { const u8 *ids; u8 count; };
    bool hasPages() const { return false; }
    bool isStarred() const { return true; }
    SettingPage currentPage() const { return {}; }
''' + shined_build + r'''
};
SettingCategory Settings::category(SettingId) { return SETTING_CAT_HIDDEN; }
extern "C" __declspec(dllexport) void reset(){for(int i=0;i<SETTING_COUNT;++i)settings.set((SettingId)i,0);}
extern "C" __declspec(dllexport) void set(unsigned id,unsigned value){settings.set((SettingId)id,(u8)value);}
extern "C" __declspec(dllexport) unsigned get(unsigned id){return settings.get((SettingId)id);}
extern "C" __declspec(dllexport) unsigned enabled(unsigned id){return settings.overlayEnabled((SettingId)id);}
extern "C" __declspec(dllexport) unsigned eligible(int id){return Settings::favoriteable((SettingId)id);}
extern "C" __declspec(dllexport) unsigned favorite(int id){return settings.favorite((SettingId)id);}
extern "C" __declspec(dllexport) void toggle(int id){settings.toggleFavorite((SettingId)id);}
extern "C" __declspec(dllexport) void cyclePrecision(){settings.cycle(SETTING_TIMER_DECIMALS, 1);}
extern "C" __declspec(dllexport) int twoDecimals(){return settings.twoDecimalTimers();}
extern "C" __declspec(dllexport) int firstDisplayId(){return kDisplayFavoriteFirst;}
extern "C" __declspec(dllexport) int displayCount(){return DisplayFavorites::COUNT;}
extern "C" __declspec(dllexport) void toggleDisplay(unsigned item){DisplayFavorites::toggle(item);}
extern "C" __declspec(dllexport) int shinedRows(u8 *out){return ShinedRows{}.buildList(out);}
''', encoding="ascii")
        dll = source.with_suffix(".dll")
        subprocess.run([str(compiler), "--target=x86_64-pc-windows-msvc", "-shared",
                        "-nostdlib", "-fuse-ld=lld", "-Wl,/noentry", "-O2",
                        "-I", str(ROOT / "include"), "-I", str(ROOT / "src"),
                        str(source), str(ROOT / "src/packed_text.cpp"), "-o", str(dll)], check=True)
        cls.lib = C.CDLL(str(dll))
        cls.lib.shinedRows.argtypes = [C.POINTER(C.c_ubyte)]
        cls.addClassCleanup(lambda: C.windll.kernel32.FreeLibrary(C.c_void_p(cls.lib._handle)))

    def setUp(self):
        self.lib.reset()

    def shined_rows(self):
        out = (C.c_ubyte * 256)()
        count = self.lib.shinedRows(out)
        return list(out[:count])

    def test_shined_rows_follow_setting_display_and_manual_order(self):
        base = self.lib.firstDisplayId()
        display = self.lib.displayCount()
        buttslide = len(self.names)
        first = next(i for i, name in enumerate(self.names) if name)
        last = max(i for i, name in enumerate(self.names) if name)
        unnamed = self.names.index("")
        self.assertEqual(self.shined_rows(), [])
        for setting in (255, last, 253, buttslide, 252, unnamed, first, 254):
            self.lib.toggle(setting)
        for item in (display - 1, 0):
            self.lib.toggleDisplay(item)
        self.assertEqual(self.shined_rows(),
                         [first, last, buttslide, base, base + display - 1, 253, 254, 255])
        self.lib.toggle(254)
        self.lib.toggleDisplay(0)
        self.assertEqual(self.shined_rows(),
                         [first, last, buttslide, base + display - 1, 253, 255])

    def test_every_named_setting_can_be_shined_without_changing_its_value(self):
        for i, name in enumerate(self.names):
            self.assertEqual(bool(self.lib.eligible(i)), bool(name), self.ids[i])
            if not name:
                continue
            self.lib.set(i, 1)
            self.lib.toggle(i)
            self.assertTrue(self.lib.favorite(i), self.ids[i])
            self.assertEqual(self.lib.get(i), 1, self.ids[i])
        for i, name in enumerate(self.names):
            self.assertEqual(bool(self.lib.favorite(i)), bool(name), self.ids[i])

    def test_extra_switches_and_pineapple_have_independent_shined_bits(self):
        for control in (253,254,255):
            self.assertTrue(self.lib.eligible(control))
            self.lib.toggle(control)
        self.assertTrue(all(self.lib.favorite(id) for id in (253,254,255)))
        self.assertFalse(self.lib.enabled(253))
        self.assertFalse(self.lib.enabled(254))
        for name, mask in (("SETTING_FAVORITES_EXTRA_6",64),("SETTING_FAVORITES_EXTRA_7",1)):
            index=self.ids.index(name)
            self.lib.set(index,self.lib.get(index)|mask)
        self.assertTrue(self.lib.enabled(253))
        self.assertTrue(self.lib.enabled(254))
        self.lib.toggle(255)
        self.assertFalse(self.lib.favorite(255))
        self.assertTrue(self.lib.favorite(253))
        self.assertTrue(self.lib.favorite(254))

    def test_timer_precision_round_trips_without_reusing_any_visible_favorite(self):
        bank = self.ids.index("SETTING_FAVORITES_EXTRA_8")
        self.assertFalse(self.lib.twoDecimals())
        self.assertFalse(self.lib.eligible(252))
        self.lib.set(bank, 0x15)
        baseline = [self.lib.favorite(i) for i in range(len(self.ids))]
        self.lib.cyclePrecision()
        saved = self.lib.get(bank)
        self.assertEqual(saved, 0x55)
        self.assertTrue(self.lib.twoDecimals())
        self.assertEqual([self.lib.favorite(i) for i in range(len(self.ids))], baseline)
        self.lib.reset()
        self.lib.set(bank, saved)
        self.assertTrue(self.lib.twoDecimals())
        self.lib.cyclePrecision()
        self.assertEqual(self.lib.get(bank), 0x15)
        self.assertFalse(self.lib.twoDecimals())

    def test_packed_bytes_restore_all_favourites_independently(self):
        wanted = {i for i, name in enumerate(self.names) if name and i % 3 != 1}
        for i in wanted:
            self.lib.toggle(i)
        banks = [i for i, name in enumerate(self.ids) if "FAVORITES" in name]
        saved = {i: self.lib.get(i) for i in banks}
        self.lib.reset()
        for i, value in saved.items():
            self.lib.set(i, value)
        self.assertEqual({i for i in range(len(self.ids)) if self.lib.favorite(i)}, wanted)
        for i in wanted:
            self.lib.toggle(i)
        self.assertTrue(all(self.lib.get(i) == 0 for i in banks))

    def test_existing_favourite_bank_indices_keep_their_meaning(self):
        first = self.ids.index("SETTING_FAVORITES_0")
        self.assertEqual(first, 77)
        self.assertEqual(self.ids.index("SETTING_RNG_FAVORITES"), 117)
        for i in range(first):
            if not self.names[i]:
                continue
            self.lib.reset()
            self.lib.set(first + i // 7, 1 << (i % 7))
            self.assertEqual([j for j in range(len(self.ids)) if self.lib.favorite(j)], [i])
        rng = ["SETTING_KING_BOO_ALWAYS_FRUIT", "SETTING_PETEY_NO_TORNADO", "SETTING_PETEY_ROUTE",
               "SETTING_RICCO_CRANE_SPEED", "SETTING_RICCO_FRUIT_MACHINE",
               "SETTING_GELATO_RED_COIN_FISH_PATTERN", "SETTING_GELATO_BLUE_BIRD_PATTERN"]
        for bit, name in enumerate(rng):
            self.lib.reset()
            self.lib.set(117, 1 << bit)
            self.assertEqual([j for j in range(len(self.ids)) if self.lib.favorite(j)], [self.ids.index(name)])

    def test_internal_and_out_of_range_ids_cannot_modify_storage(self):
        before = [self.lib.get(i) for i in range(len(self.ids))]
        for i in [-1, len(self.ids) + 1, 999] + [i for i, name in enumerate(self.names) if not name]:
            self.assertFalse(self.lib.eligible(i))
            self.assertFalse(self.lib.favorite(i))
            self.lib.toggle(i)
        self.assertEqual([self.lib.get(i) for i in range(len(self.ids))], before)

    def test_jump_and_buttslide_have_independent_persisted_favourite_bits(self):
        jump, buttslide = self.ids.index('SETTING_JUMP_DISPLAY'), len(self.ids)
        self.assertTrue(self.lib.eligible(buttslide))
        banks = [i for i, name in enumerate(self.ids) if 'FAVORITES' in name]
        for chosen in (jump, buttslide):
            self.lib.reset()
            self.lib.toggle(chosen)
            self.assertEqual([i for i in (jump, buttslide) if self.lib.favorite(i)], [chosen])
            saved = {i:self.lib.get(i) for i in banks}
            self.lib.reset()
            for i,value in saved.items():self.lib.set(i,value)
            self.assertEqual([i for i in (jump, buttslide) if self.lib.favorite(i)], [chosen])
            self.lib.toggle(jump if chosen == buttslide else buttslide)
            self.assertTrue(self.lib.favorite(jump))
            self.assertTrue(self.lib.favorite(buttslide))
            self.assertEqual(self.lib.get(jump), 0)


if __name__ == "__main__":
    unittest.main()
