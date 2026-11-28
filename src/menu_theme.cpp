#include "susamune/menu_theme.hxx"
#include "susamune/menu_palette.hxx"
#include "susamune/menu_theme_assets.hxx"
#include "susamune/menu.hxx"
#include "susamune/build_branding.hxx"
#include "susamune/creation_extras.hxx"
#include "susamune/settings.hxx"
#include "susamune/glyphs.hxx"
#include "susamune/retail_input.hxx"
#include "SMS/System/MarDirector.hxx"
#include "Dolphin/string.h"

namespace {
using Color = JUtility::TColor;
J2DOrthoGraph *sOrtho;
bool sPage;
bool sDarkPaper;
s16 sSelectedX, sSelectedY, sSelectedH;
s16 sRowX, sRowTop, sRowWidth;
bool sRowSelected;
u16 sPatternFrame;
u32 sLastTick;

const u8 *paperColour() {
    static const u8 original[] = {230, 230, 190};
    if (!gSettings.get(SETTING_MENU_CUSTOM_BACKGROUND)) return original;
    const auto &palette = *MOONSHINE_MENU_PALETTE_LIVE;
    return (palette.custom & (1u << MENU_PAPER)) ? palette.rgb[MENU_PAPER] : gCreationExtras.menuBackground();
}

unsigned pose(unsigned interval) {
    return (sPatternFrame / interval) % 2 == 0;
}

bool rgb(Color c, int r, int g, int b) {
    return c.r == r && c.g == g && c.b == b;
}

Color ink(Color c) {
    switch ((u32(c.r) << 16) | (u32(c.g) << 8) | c.b) {
    case 0xFFFFFF: case 0xEEF2FC: case 0xE6EEFA: case 0xDCE6F0: case 0xEBF0FF:
        return MenuPalette::colour(MENU_TEXT, sDarkPaper ? Color(255, 249, 219, c.a) : Color(65, 48, 25, c.a));
    case 0xC8CEDC: case 0xC8D2E1: case 0xBED2E1:
        return MenuPalette::colour(MENU_TEXT, sDarkPaper ? Color(233, 225, 194, c.a) : Color(84, 64, 32, c.a));
    case 0x788296: case 0xBECDE1: case 0xBECDDC:
    case 0x687288:
        return MenuPalette::colour(MENU_MUTED_TEXT, sDarkPaper ? Color(207, 205, 178, c.a) : Color(108, 88, 48, c.a));
    case 0x5AAAFF: case 0xFFE164: case 0x78DC96:
        return MenuPalette::colour(MENU_VALUE_TEXT, sDarkPaper ? Color(153, 235, 181, c.a) : Color(36, 107, 78, c.a));
    }
    if (c.r > 200 && c.g < 130 && c.b < 130)
        return sDarkPaper ? Color(255, 152, 139, c.a) : Color(158, 42, 35, c.a);
    return c;
}

Color spine(Color original) {
    const Color custom = MenuPalette::colour(MENU_SPINE, Color(143,85,40,255));
    if (rgb(custom,143,85,40)) return original;
    const int light = (int(original.r) + original.g + original.b - 268) / 3;
    auto channel = [light](int v) -> u8 { v += light; return v < 0 ? 0 : v > 255 ? 255 : v; };
    return Color(channel(custom.r),channel(custom.g),channel(custom.b),original.a);
}

void vertex(s16 x, s16 y, u32 color, float u, float v) {
    volatile u16 *h = reinterpret_cast<volatile u16 *>(0xCC008000);
    volatile u32 *w = reinterpret_cast<volatile u32 *>(0xCC008000);
    volatile float *f = reinterpret_cast<volatile float *>(0xCC008000);
    *h = x; *h = y; *h = 0; *w = color; *f = u; *f = v;
}
}

namespace MenuTheme {
void image(const ResTIMG *t, int x, int y, int w, int h, u8 alpha, ImageMode mode) {
    if (!t || !sOrtho || w <= 0 || h <= 0) return;
    const bool paper = mode == PaperTile || mode == HeaderTile;
    const bool right = mode == PointRight;
    if (!paper) {
        const int tw = right ? t->mHeight : t->mWidth;
        const int th = right ? t->mWidth : t->mHeight;
        int fitW = w, fitH = h;
        if (w * th > h * tw) fitW = h * tw / th;
        else fitH = w * th / tw;
        x += (w - fitW) / 2; y += (h - fitH) / 2;
        w = fitW; h = fitH;
    }
    sOrtho->setup2D();
    GXTexObj object;
    const u8 *data = reinterpret_cast<const u8 *>(t);
    const u8 wrap = paper ? GX_REPEAT : GX_CLAMP;
    if (t->mHasPalette) {
        GXTlutObj palette;
        GXInitTlutObj(&palette, const_cast<u8 *>(data + t->mPaletteOffset),
                      static_cast<GXTlutFmt>(t->mPaletteFormat), t->mPaletteColors);
        GXLoadTlut(&palette, GX_TLUT0);
        GXInitTexObjCI(&object, const_cast<u8 *>(data + t->mTextureOffset),
                       t->mWidth, t->mHeight, t->mFormat,
                       wrap, wrap, GX_FALSE, GX_TLUT0);
    } else {
        GXInitTexObj(&object, const_cast<u8 *>(data + t->mTextureOffset),
                     t->mWidth, t->mHeight, static_cast<GXTexFmt>(t->mFormat),
                     wrap, wrap, GX_FALSE);
    }
    GXInitTexObjLOD(&object, GX_LINEAR, GX_LINEAR, 0, 0, 0,
                    GX_FALSE, GX_FALSE, GX_ANISO_1);
    GXLoadTexObj(&object, GX_TEXMAP0);
    GXSetNumChans(1);
    GXSetNumTevStages(1);
    GXSetNumTexGens(1);
    GXSetTexCoordGen2(GX_TEXCOORD0, GX_TG_MTX2x4, GX_TG_TEX0,
                      GX_IDENTITY, GX_FALSE, GX_DTTIDENTITY);
    GXSetTevOrder(GX_TEVSTAGE0, GX_TEXCOORD0, GX_TEXMAP0, GX_COLOR0A0);
    GXSetTevOp(GX_TEVSTAGE0, GX_MODULATE);
    if (paper) {
        // guide_1.blo remaps this opaque I4 tile through its parchment colours.
        const u8 *rgb = paperColour();
        const Color header = MenuPalette::colour(MENU_HEADER, Color(rgb[0],rgb[1],rgb[2],255));
        const u8 headerRgb[] = {header.r,header.g,header.b};
        if (mode == HeaderTile) rgb = headerRgb;
        GXColor low = {0, 0, 0, 0};
        u8 *channels = &low.r;
        for (int i = 0; i < 3; ++i)
            channels[i] = rgb[i] > 170 + i * 10 ? rgb[i] - 170 - i * 10 : 0;
        GXSetTevColor(GX_TEVREG0, low);
        GXSetTevColor(GX_TEVREG1, GXColor{rgb[0], rgb[1], rgb[2], 255});
        GXSetTevColorIn(GX_TEVSTAGE0, GX_CC_C0, GX_CC_C1, GX_CC_TEXC, GX_CC_ZERO);
        GXSetTevAlphaIn(GX_TEVSTAGE0, GX_CA_ZERO, GX_CA_ZERO, GX_CA_ZERO, GX_CA_A1);
    }
    GXSetBlendMode(GX_BM_BLEND, GX_BL_SRCALPHA, GX_BL_INVSRCALPHA, GX_LO_SET);
    GXClearVtxDesc();
    GXSetVtxDesc(GX_VA_POS, GX_DIRECT);
    GXSetVtxDesc(GX_VA_CLR0, GX_DIRECT);
    GXSetVtxDesc(GX_VA_TEX0, GX_DIRECT);
    GXSetVtxAttrFmt(GX_VTXFMT0, GX_VA_POS, GX_POS_XYZ, GX_S16, 0);
    GXSetVtxAttrFmt(GX_VTXFMT0, GX_VA_CLR0, GX_CLR_RGBA, GX_RGBA8, 0);
    GXSetVtxAttrFmt(GX_VTXFMT0, GX_VA_TEX0, GX_TEX_ST, GX_F32, 0);
    GXBegin(GX_QUADS, GX_VTXFMT0, 4);
    const Color tint=mode==TitleInk?MenuPalette::colour(MENU_TITLE_TEXT,ink(Color(90,170,255,alpha))):mode==SidebarInk?MenuPalette::colour(MENU_SIDEBAR_TEXT,Color(255,255,255,alpha)):Color(255,255,255,alpha);
    const u32 rgba=(u32(tint.r)<<24)|(u32(tint.g)<<16)|(u32(tint.b)<<8)|alpha;
    const float u = paper ? float(w) / t->mWidth : 1.0f;
    const float v = paper ? float(h) / t->mHeight : 1.0f;
    const int lean = mode == LeanLeft ? -2 : mode == LeanRight ? 2 : 0;
    const float leftU = mode == Mirror ? u : 0.0f;
    const float rightU = mode == Mirror ? 0.0f : u;
    vertex(x, y + lean, rgba, leftU, right ? 1.0f : 0.0f);
    vertex(x + w, y - lean, rgba, right ? 0.0f : rightU, 0);
    vertex(x + w, y + h - lean, rgba, rightU, right ? 0.0f : v);
    vertex(x, y + h + lean, rgba, right ? 1.0f : leftU, v);
}

void rowBreak() { sRowWidth = 0; }

void listRow(Menu *menu, int x, int top, int width, bool selected) {
    // Wait for the next row so descriptions remain above their separator.
    if (sRowWidth == width && sRowX == x && top > sRowTop &&
        top - sRowTop <= 56 && !sRowSelected && !selected) {
        Color rule = textColor(true); rule.a = 45;
        menu->fillBox(x + 12, top, width - 24, 1, rule);
    }
    sRowX = x; sRowTop = top; sRowWidth = width; sRowSelected = selected;
}

void page(bool active) {
    sPage = active;
    sSelectedH = 0;
    rowBreak();
}

Color paperColor() { const u8 *rgb = paperColour(); return Color(rgb[0], rgb[1], rgb[2], 255); }

Color footerColor() { return ink(Color(104, 114, 136, 255)); }

Color textColor(bool muted) { return muted ? footerColor() : ink(Color(255, 255, 255, 255)); }

void hand(int x, int y, int w, int h) {
    image(MenuThemeAssets::get(MenuThemeAssets::Hand, pose(45)), x, y, w, h, 255, PointRight);
}

__attribute__((noinline)) void selectionFrame(Menu *menu, int x, int y, int w, int h,
                                             Color fill, u8 trimAlpha, u8 lightAlpha) {
    const Color colours[] = {
        MenuPalette::colour(MENU_TRIM, Color(187, 133, 37, trimAlpha)),
        MenuPalette::colour(MENU_TRIM_LIGHT, Color(255, 236, 162, lightAlpha)), fill};
    for (int i = 0; i < 3; ++i) {
        const s16 l = x + i, r = x + w - i, t = y + i, b = y + h - i;
        const s16 points[] = {(s16)(l+3),t,(s16)(r-3),t,r,(s16)(t+3),r,(s16)(b-3),
                             (s16)(r-3),b,(s16)(l+3),b,l,(s16)(b-3),l,(s16)(t+3)};
        menu->fillPoly(points, 8, colours[i]);
    }
}

void selection(Menu *menu, int x, int y, int w, int h, bool showHand) {
    selectionFrame(menu, x, y, w, h,
        MenuPalette::colour(MENU_SELECTED_TAB, Color(49, 110, 76, 255)), 255, 255);
    if (showHand) hand(x + 3, y + 4, 23, 22);
}

void panel(Menu *menu, int x, int y, int w, int h, const char *title,
           MenuThemeAssets::Asset icon) {
    rowBreak();
    const u8 *background = paperColour();
    menu->fillBox(x + 4, y + 4, w, h, Color(29, 65, 50, 180));
    menu->fillBox(x, y, w, h, MenuPalette::colour(MENU_TRIM, Color(187, 133, 37, 255)));
    menu->fillBox(x + 2, y + 2, w - 4, h - 4, Color(background[0], background[1], background[2], 255));
    image(MenuThemeAssets::get(MenuThemeAssets::Paper), x + 3, y + 3, w - 6, h - 6, 255, PaperTile);
    if (!title) return;
    menu->fillBox(x + 3, y + 3, w - 6, 28, MenuPalette::colour(MENU_SELECTED_TAB, Color(49, 110, 76, 255)));
    const unsigned alternate = pose(90);
    image(MenuThemeAssets::get(icon, alternate), x + 11, y + 6, 24, 22, 255,
          alternate && (icon == MenuThemeAssets::TabGhost || icon == MenuThemeAssets::TabGlasses) ? LeanLeft : Fit);
    menu->drawText(title, x + 45, y + 8, 16, 16, MenuPalette::colour(MENU_SELECTED_TEXT, Color(255, 248, 209, 255)));
    menu->fillBox(x + 3, y + h - 23, w - 6, 20, MenuPalette::colour(MENU_FOOTER, Color(77, 139, 91, 47)));
}

}

void Menu::drawMenuText(const char *text, int x, int y, int sx, int sy, Color color) {
    if (sPage) {
        if (sSelectedH && y >= sSelectedY && y < sSelectedY + sSelectedH &&
            x < sSelectedX + 22 && text[0] == '>' && !text[1])
            return;
        color = sSelectedH && y >= sSelectedY && y < sSelectedY + sSelectedH
            ? MenuPalette::colour(MENU_SELECTED_TEXT,Color(255,248,209,color.a)) : ink(color);
        const int height = sy;
        while (sx > 11 && x + Menu::textWidth(text, sx) > 594) {
            --sx;
            if (sy > 11) --sy;
        }
        y += (height - sy) / 2;
    }
    drawText(text, x, y, sx, sy, color);
}

void Menu::fillMenuBox(int x, int y, int w, int h, Color color) {
    if (sPage) {
        if (rgb(color, 90, 170, 255) && color.a == 60) {
            color = MenuPalette::colour(MENU_HIGHLIGHT, Color(49, 110, 76, 255));
            if (w >= 100 && h >= 18 && h <= 40) {
                sSelectedX = x; sSelectedY = y;
                sSelectedH = h;
                MenuTheme::selectionFrame(this, x, y, w, h, color, 230, 240);
                // The rotated fingertip sits above the sprite's centre.
                MenuTheme::hand(x - 23, y + 6, 28, 26);
                return;
            }
        } else if (color.a >= 220 && color.r < 80 && color.g < 80 && color.b < 100) {
            if (w > 200 && h > 64) {
                MenuTheme::panel(this, x, y, w, h, nullptr);
                return;
            }
            const u8 *rgb = paperColour();
            color = Color(rgb[0], rgb[1], rgb[2], 255);
        } else {
            color = ink(color);
        }
    }
    fillBox(x, y, w, h, color);
}

namespace MenuTheme {
void begin(J2DOrthoGraph *ortho) {
    sOrtho = ortho;
    page(false);
    const u8 *background = paperColour();
    sDarkPaper = 3 * background[0] + 6 * background[1] + background[2] < 1400;
    // The retail Guide advances on UI ticks, including while gameplay is held.
    if (TMarDirector *director = RetailInput::stageDirector()) {
        const u32 elapsed = director->unk5C - sLastTick;
        sLastTick = director->unk5C;
        if (elapsed <= 8) sPatternFrame = (sPatternFrame + elapsed) % 720;
    }
    MenuThemeAssets::service();
}

void frame(Menu *menu, J2DOrthoGraph *ortho, bool sidebar) {
    begin(ortho);
    const u8 *background = paperColour();
    menu->fillBox(0, 0, 640, 480, Color(4, 19, 21, 155));
    menu->fillBox(20, 19, 600, 422, Color(54, 85, 60, 255));
    for (int page = 3; page > 0; --page) {
        menu->fillBox(24 + page * 2, 18 + page * 3, 588, 412, Color(150, 127, 83, 255));
        menu->fillBox(25 + page * 2, 18 + page * 3, 586, 411, Color(234, 226, 191, 255));
    }
    menu->fillBox(24, 18, 588, 412, Color(background[0], background[1], background[2], 255));
    image(MenuThemeAssets::get(MenuThemeAssets::Paper), 24, 18, 588, 412,
          255, PaperTile);
    image(MenuThemeAssets::get(MenuThemeAssets::Paper), 24, 18, 588, 56, 255, HeaderTile);
    const s16 binding[] = {3,19, 8,13, 21,13, 26,18, 26,434, 21,441, 8,441, 3,433};
    menu->fillPoly(binding, 8, spine(Color(83, 47, 26, 255)));
    menu->fillBox(6, 20, 17, 413, spine(Color(143, 85, 40, 255)));
    menu->fillBox(9, 16, 10, 421, spine(Color(191, 133, 65, 255)));
    menu->fillBox(10, 18, 3, 417, spine(Color(222, 173, 96, 255)));
    menu->fillBox(22, 20, 3, 413, spine(Color(105, 63, 33, 255)));
    for (int i = 0; i < 5; ++i) {
        const s16 y = 66 + i * 66;
        const s16 grain[] = {16,y, 18,(s16)(y+16), 16,(s16)(y+40),
                             15,(s16)(y+49), 16,(s16)(y+18), 15,y};
        menu->fillPoly(grain, 6, spine(Color(133, 82, 39, 180)));
    }
    for (int y = 40; y <= 410; y += 370) {
        menu->fillBox(5, y, 20, 9, spine(Color(82, 48, 27, 255)));
        menu->fillBox(6, y + 1, 18, 6, spine(Color(205, 159, 69, 255)));
        menu->fillBox(9, y + 1, 5, 2, spine(Color(255, 221, 136, 255)));
    }
    menu->fillBox(26, 18, 3, 414, Color(80, 53, 31, 75));
    menu->fillBox(24, 75, 588, 60, MenuPalette::colour(MENU_CATEGORIES, Color(77, 139, 91, 47)));
    menu->fillBox(24, 74, 588, 1, MenuPalette::colour(MENU_TRIM, Color(164, 131, 64, 255)));
    menu->fillBox(24, 135, 588, 1, MenuPalette::colour(MENU_TRIM, Color(164, 131, 64, 255)));
    image(MenuThemeAssets::get(MenuThemeAssets::Shine), 38, 25, 39, 39, 255,
          pose(90) ? LeanLeft : LeanRight);
    if(const ResTIMG *heading=MenuThemeAssets::get(MenuThemeAssets::MoonshineTitle))
        image(heading,88,32,192,24,255,TitleInk);
    else menu->drawText("MOONSHINE",88,28,24,24,MenuPalette::colour(MENU_TITLE_TEXT,ink(Color(90,170,255,255))));
    menu->drawText(BuildBranding::version(nullptr), 90, 56, 12, 12,
                   footerColor());
    image(MenuThemeAssets::get(MenuThemeAssets::Palm, pose(90)), 551, 22, 45, 48);
    if (sidebar) {
        menu->fillBox(24, 136, 124, 266, MenuPalette::colour(MENU_SIDEBAR, Color(61, 135, 113, 255)));
        menu->fillBox(148, 136, 2, 266, Color(145, 140, 79, 255));
        if (const ResTIMG *postcard = MenuThemeAssets::get(MenuThemeAssets::Postcard))
            image(postcard, 31, 178, 110, 110 * postcard->mHeight / postcard->mWidth);
        if (const ResTIMG *title = MenuThemeAssets::get(MenuThemeAssets::WorldTitle)) {
            const int height = 110 * title->mHeight / title->mWidth;
            image(title, 31, 156 - height / 2, 110, height, 255, SidebarInk);
        } else for (unsigned line = 0; line < 2; ++line) {
            const char *title = MenuThemeAssets::worldTitle(line);
            menu->drawText(title, 86 - Menu::textWidth(title, 16) / 2,
                           141 + line * 17, 16, 16, MenuPalette::colour(MENU_SIDEBAR_TEXT, Color(255, 249, 219, 255)));
        }
        image(MenuThemeAssets::get(MenuThemeAssets::Fish, pose(90)), 42, 334, 37, 48);
        image(MenuThemeAssets::get(MenuThemeAssets::Boat, pose(90)), 87, 339, 48, 36);
    }
    if (gSettings.get(SETTING_MENU_CUSTOM_BACKGROUND) && (MOONSHINE_MENU_PALETTE_LIVE->custom & (1u << MENU_FOOTER)))
        menu->fillBox(24,403,588,27,MenuPalette::colour(MENU_FOOTER,Color(77,139,91,255)));
    menu->fillBox(24, 402, 588, 1, MenuPalette::colour(MENU_TRIM, Color(164, 131, 64, 255)));
}

void shoulder(Menu *menu, bool right) {
    selection(menu, right ? 574 : 29, 88, 34, 36);
    menu->drawText(right ? SUSAMUNE_GLYPH_R : SUSAMUNE_GLYPH_L,
                   right ? 578 : 33, 93, 26, 26, Color(255, 255, 255, 255));
}

void category(Menu *menu, const char *name, int index, int x, int width, bool selected) {
    using namespace MenuThemeAssets;
    static const Asset icons[] = {
        TabShine, TabPad, TabMario, TabGhost, TabCoin, TabGlasses, TabPianta, Boat
    };
    if (selected) {
        for (int inset = 0; inset < 3; ++inset) {
            const int left = x - 2 + inset * 2, right = x + width + 2 - inset * 2;
            const int top = 77 + inset * 2, bottom = 133 - inset * 2;
            const s16 border[] = {
                (s16)(left + 5), (s16)top, (s16)(right - 5), (s16)top,
                (s16)right, (s16)(top + 5), (s16)right, (s16)(bottom - 5),
                (s16)(right - 5), (s16)bottom, (s16)(left + 5), (s16)bottom,
                (s16)left, (s16)(bottom - 5), (s16)left, (s16)(top + 5)
            };
            menu->fillPoly(border, 8, inset == 0 ? MenuPalette::colour(MENU_TRIM, Color(213, 145, 31, 255)) :
                inset == 1 ? MenuPalette::colour(MENU_TRIM_LIGHT, Color(255, 237, 153, 255)) : MenuPalette::colour(MENU_SELECTED_TAB, Color(49, 110, 76, 255)));
        }
    }
    const Asset asset = icons[index >= 0 && index < 8 ? index : 0];
    const unsigned frame = selected ? pose(90) : 0;
    const bool lean = asset == TabGhost || asset == TabGlasses || asset == TabMario;
    const int start = x + (width - 46 - Menu::textWidth(name, 20)) / 2;
    image(get(asset, asset == TabMario ? 0 : frame), start, 86, 38, 38,
          selected ? 255 : 210, selected && asset == TabPianta &&
          ((sPatternFrame / 90) & 3) == 2 ? Mirror : lean && frame ? LeanLeft : Fit);
    menu->drawText(name, start + 46, 95, 20, 20,
                   selected ? MenuPalette::colour(MENU_SELECTED_TEXT, Color(255, 248, 209, 255)) : ink(Color(255, 255, 255, 255)));
}
}

