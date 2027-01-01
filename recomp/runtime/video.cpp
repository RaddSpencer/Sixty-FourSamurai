// HNG64 2D video: background layers ("tilemaps"), sprites, palette/fades and final mixing.
//
// This is a port of MAME's src/mame/snk/hng64_v.cpp and hng64_sprite.ipp (LGPL-2.1+,
// copyright David Haywood, Angelo Salese, ElSemi, Andrew Gardner), rewritten without MAME's
// tilemap/gfx/bitmap classes. Function and variable names follow MAME so the two can be
// compared side by side. Behaviour that MAME marks as a guess is kept as is.
//
// The 3D layer is composited here too (see draw_3d_layer); its renderer lives in video3d.cpp.
#include "video.h"
#include "sprite_art.h"
#include "audio_out.h"
#include "hw.h"
#include "game.h"
#include "jukebox.h"
#include "frontend/frontend.h"
#include "frontend/hd_hook.h"
#include "video_layers.h"
#include "extend2d.h"
#include "models3d.h"
#include "hd3d.h"

#include <algorithm>
#include <map>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <list>
#include <mutex>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
extern int g_backdrop_override;   // hw.cpp: 0xRRGGBB for the picture's empty background (debug menu), or -1
static int g_debug_view = 0;      // game.h debug_view, for this frame
static int g_extra_hide = 0;      // tilemap layers left out of this picture (clean screenshots: video_recompose)
static int g_hide_next = 0;       // ... of the next frame's picture (video_hide_layers_next)

VideoConfig g_video_cfg;

// 3D colour buffer (512x512, MAME format llll appp pppp pppp), filled by video3d.cpp.
extern uint16_t g_color_buffer_3d[512 * 512];
extern uint16_t g_blend_buffer_3d[512 * 512];
uint16_t g_blend_buffer_3d[512 * 512];   // translucent colour over each 3D pixel (video3d.cpp)

// The last frame in which the game drew a stage (video_stage_drawn; 0 = never, or the game doesn't say).
static uint32_t g_stage_drawn_frame = 0;
void video_stage_drawn(void) { g_stage_drawn_frame = hw_frame_number(); }

namespace {

typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef int16_t s16; typedef int32_t s32;

// ---- graphics ROMs ----------------------------------------------------------------------
std::vector<u8> g_scrtile;   // 64 MB tilemap characters (after hng64_reorder)
std::vector<u8> g_sprtile;   // 64 MB sprite characters

struct Layout {
    int w, h, bpp;
    u32 charinc;                // bits per character
    u32 xoffs[16], yoffs[16];   // bit offsets (MAME gfx_layout)
};

const Layout hng64_8x8x4_tilelayout = {8, 8, 4, 8 * 32,
    {24, 28, 8, 12, 16, 20, 0, 4}, {0 * 32, 1 * 32, 2 * 32, 3 * 32, 4 * 32, 5 * 32, 6 * 32, 7 * 32}};
const Layout hng64_8x8x8_tilelayout = {8, 8, 8, 16 * 32,
    {24, 8, 16, 0, 256 + 24, 256 + 8, 256 + 16, 256 + 0}, {0 * 32, 1 * 32, 2 * 32, 3 * 32, 4 * 32, 5 * 32, 6 * 32, 7 * 32}};
const Layout hng64_16x16x4_tilelayout = {16, 16, 4, 32 * 32,
    {24, 28, 8, 12, 16, 20, 0, 4, 256 + 24, 256 + 28, 256 + 8, 256 + 12, 256 + 16, 256 + 20, 256 + 0, 256 + 4},
    {0 * 32, 1 * 32, 2 * 32, 3 * 32, 4 * 32, 5 * 32, 6 * 32, 7 * 32, 16 * 32, 17 * 32, 18 * 32, 19 * 32, 20 * 32, 21 * 32, 22 * 32, 23 * 32}};
const Layout hng64_16x16x8_tilelayout = {16, 16, 8, 64 * 32,
    {24, 8, 16, 0, 256 + 24, 256 + 8, 256 + 16, 256 + 0, 1024 + 24, 1024 + 8, 1024 + 16, 1024 + 0, 1280 + 24, 1280 + 8, 1280 + 16, 1280 + 0},
    {0 * 32, 1 * 32, 2 * 32, 3 * 32, 4 * 32, 5 * 32, 6 * 32, 7 * 32, 16 * 32, 17 * 32, 18 * 32, 19 * 32, 20 * 32, 21 * 32, 22 * 32, 23 * 32}};
const Layout hng64_16x16x4_spritelayout = {16, 16, 4, 16 * 64,
    {56, 60, 24, 28, 48, 52, 16, 20, 40, 44, 8, 12, 32, 36, 0, 4},
    {0 * 64, 1 * 64, 2 * 64, 3 * 64, 4 * 64, 5 * 64, 6 * 64, 7 * 64, 8 * 64, 9 * 64, 10 * 64, 11 * 64, 12 * 64, 13 * 64, 14 * 64, 15 * 64}};
const Layout hng64_16x16x8_spritelayout = {16, 16, 8, 32 * 64,
    {56, 24, 48, 16, 40, 8, 32, 0, 1024 + 56, 1024 + 24, 1024 + 48, 1024 + 16, 1024 + 40, 1024 + 8, 1024 + 32, 1024 + 0},
    {0 * 64, 1 * 64, 2 * 64, 3 * 64, 4 * 64, 5 * 64, 6 * 64, 7 * 64, 8 * 64, 9 * 64, 10 * 64, 11 * 64, 12 * 64, 13 * 64, 14 * 64, 15 * 64}};

struct Gfx {
    const u8* data;
    const Layout* lay;
    u32 elements;
    u32 granularity;   // colours per palette bank
    u32 colors;        // number of banks
};

// MAME gfx_hng64 order: 0-3 tilemap characters, 4-5 sprites.
Gfx g_gfx[6];

inline u8 gfx_pixel(const Gfx& g, u32 code, int x, int y) {
    u32 bit = code * g.lay->charinc + g.lay->yoffs[y] + g.lay->xoffs[x];
    u8 b = g.data[bit >> 3];
    if (g.lay->bpp == 8) return b;
    return (bit & 4) ? (b & 0x0F) : (b >> 4);   // MAME numbers bits from the MSB
}

std::vector<u8> read_file(const std::string& path) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) hw_fatal("can't open %s", path.c_str());
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    std::vector<u8> d((size_t)n);
    if (fread(d.data(), 1, d.size(), f) != d.size()) hw_fatal("can't read %s", path.c_str());
    fclose(f);
    return d;
}

// ROM_LOAD16_BYTE / ROM_LOAD32_BYTE: file bytes go to every `stride`th byte from `offset`.
void load_interleaved(std::vector<u8>& region, const std::string& path, size_t offset, size_t stride) {
    auto d = read_file(path);
    for (size_t i = 0; i < d.size(); i++) region[offset + i * stride] = d[i];
}

// MAME hng64_reorder: two 4bpp tiles share each 8bpp tile; put them next to each other.
void hng64_reorder(std::vector<u8>& r) {
    const size_t tilesize = 4 * 8, half = r.size() / 2;
    std::vector<u8> buffer(r.size());
    for (size_t i = 0; i < half; i += tilesize) {
        memcpy(&buffer[i * 2 + tilesize], &r[i], tilesize);
        memcpy(&buffer[i * 2], &r[i + half], tilesize);
    }
    r.swap(buffer);
}

// ---- hardware state views ---------------------------------------------------------------
u32* m_videoram;    // 0x20100000
u32* m_videoregs;   // 0x20190000
u32* m_tcram;       // 0x20208000
u32* m_paletteram;  // 0x20200000
u32* m_spriteram;   // 0x20000000
u32* m_spriteregs;  // 0x20010000

u8 fbcontrol(int i) { return (u8)(hw_phys_words(0x30000000)[0] >> (24 - 8 * i)); }

// ---- palettes ---------------------------------------------------------------------------
u32 pal_main[0x1000], pal_fade0[0x1000], pal_fade1[0x1000];
u32 pal_3d[0x10000];   // 16 brightness copies of the palette, for the 3D layer
constexpr u32 BLACK = 0;

inline u32 rgb(int r, int g, int b) { return (u32)r << 16 | (u32)g << 8 | (u32)b; }

void set_palette_entry_with_faderegs(u32* pal, int entry, int r, int g, int b, u32 rgbfade, u8 r_mode, u8 g_mode, u8 b_mode) {
    auto apply = [](int c, int fade, u8 mode) {
        if (mode == 1) { c += fade; if (c > 255) c = 255; }        // additive
        else if (mode == 3) { c -= fade; if (c < 0) c = 0; }       // subtractive
        return c;
    };
    pal[entry] = rgb(apply(r, (rgbfade >> 16) & 0xff, r_mode), apply(g, (rgbfade >> 8) & 0xff, g_mode),
                     apply(b, rgbfade & 0xff, b_mode));
}

void set_single_palette_entry(int entry, int r, int g, int b) {
    pal_main[entry] = rgb(r, g, b);
    u32 m = m_tcram[0x14 / 4];
    set_palette_entry_with_faderegs(pal_fade0, entry, r, g, b, m_tcram[0x18 / 4], (m >> 10) & 3, (m >> 8) & 3, (m >> 6) & 3);
    set_palette_entry_with_faderegs(pal_fade1, entry, r, g, b, m_tcram[0x1c / 4], (m >> 4) & 3, (m >> 2) & 3, (m >> 0) & 3);
    for (int intensity = 0; intensity < 0x10; intensity++) {
        int nr = r + (intensity << 2), ng = g + (intensity << 2), nb = b + (intensity << 2);
        if (nr > 255) nr = 255;
        if (ng > 255) ng = 255;
        if (nb > 255) nb = 255;
        set_palette_entry_with_faderegs(pal_3d, intensity * 0x1000 + entry, nr, ng, nb, m_tcram[0x18 / 4], (m >> 10) & 3, (m >> 8) & 3, (m >> 6) & 3);
    }
}

void update_palette_entry(int entry) {
    const u32 data = m_paletteram[entry];
    s16 r = (data >> 16) & 0xff, g = (data >> 8) & 0xff, b = data & 0xff;
    for (int i = 0; i < 8; i++) {
        const u32 tcdata = m_tcram[0x28 / 4 + i];
        if (((tcdata & 0x0f000000) >> 24) == (u32)(entry >> 8)) {
            const u8 bmod = (tcdata >> 16) & 0xff, gmod = (tcdata >> 8) & 0xff, rmod = tcdata & 0xff;
            switch ((m_tcram[0x24 / 4] >> (i << 1)) & 3) {
            case 2: r = r + rmod > 255 ? 255 : r + rmod; g = g + gmod > 255 ? 255 : g + gmod; b = b + bmod > 255 ? 255 : b + bmod; break;
            case 3: r = r - rmod < 0 ? 0 : r - rmod; g = g - gmod < 0 ? 0 : g - gmod; b = b - bmod < 0 ? 0 : b - bmod; break;
            }
        }
    }
    set_single_palette_entry(entry, r, g, b);
}

// MAME updates entries on palette/tcram writes; recomputing everything once a frame gives
// the same result for a whole-frame renderer.
void update_all_palettes() {
    for (int i = 0; i < 0x1000; i++) update_palette_entry(i);
}

// A margin pixel of a full-screen picture (extend2d.h): the palette entry's own colour, relit, then through the same
// palette modifiers and fade register as the picture (which: 0 pal_main, 1 pal_fade0, 2 pal_fade1).
struct PalMods { int n; struct { bool add; int c[3]; } m[8]; };
PalMods g_pal_mods[16];
void update_pal_mods() {
    for (auto& g : g_pal_mods) g.n = 0;
    for (int i = 0; i < 8; i++) {
        const u32 t = m_tcram[0x28 / 4 + i], mode = (m_tcram[0x24 / 4] >> (i << 1)) & 3;
        if (mode < 2) continue;
        PalMods& g = g_pal_mods[(t >> 24) & 15];
        auto& m = g.m[g.n++];
        m.add = mode == 2; m.c[0] = t & 0xff; m.c[1] = (t >> 8) & 0xff; m.c[2] = (t >> 16) & 0xff;
    }
}
// scale: 256 = as is. lift: what a flash has added to the whole palette (red, green, blue): added again after relighting.
u32 relit_colour(u32 entry, const u16* gain, int scale, int which, const int* lift) {
    entry &= 0xfff;
    const u32 raw = m_paletteram[entry];
    const PalMods& g = g_pal_mods[entry >> 8];
    const u32 tm = m_tcram[0x14 / 4], fade = which ? m_tcram[(which == 1 ? 0x18 : 0x1c) / 4] : 0;
    int out[3];
    for (int c = 0; c < 3; c++) {
        const int own = std::max((int)((raw >> (16 - 8 * c)) & 0xff) - lift[c], 0);
        int v = (int)((u32)own * ((u32)gain[c] * (u32)scale >> 8) + 512) >> 10;
        v = std::min(v + lift[c], 255);
        for (int i = 0; i < g.n; i++) v = g.m[i].add ? std::min(v + g.m[i].c[c], 255) : std::max(v - g.m[i].c[c], 0);
        if (which) {
            const int mode = (tm >> ((which == 1 ? 10 : 4) - 2 * c)) & 3, f = (fade >> (16 - 8 * c)) & 0xff;
            if (mode == 1) v = std::min(v + f, 255); else if (mode == 3) v = std::max(v - f, 0);
        }
        out[c] = v;
    }
    return rgb(out[0], out[1], out[2]);
}

inline u32 add_blend_r32(u32 d, u32 s) {
    u32 r = ((d >> 16) & 0xff) + ((s >> 16) & 0xff), g = ((d >> 8) & 0xff) + ((s >> 8) & 0xff), b = (d & 0xff) + (s & 0xff);
    return rgb(r > 255 ? 255 : r, g > 255 ? 255 : g, b > 255 ? 255 : b);
}
inline u32 alpha_blend_r32(u32 d, u32 s, u32 level) {
    auto ch = [&](int sh) { return ((((s >> sh) & 0xff) * level + ((d >> sh) & 0xff) * (256 - level)) >> 8) & 0xff; };
    return rgb(ch(16), ch(8), ch(0));
}

// ---- frame buffers ------------------------------------------------------------------------
u32 g_bitmap[VIDEO_W * VIDEO_H];

// For the high-resolution renderer (video_layers.h): the picture split around the 3D layer.
// g_below = everything drawn before the 3D; g_over = everything drawn after it, recorded with
// how each pixel combines with what's behind (alpha byte: FF opaque, C0 50% blend, 80 add).
u32 g_below[VIDEO_W * VIDEO_H];
u32 g_over[VIDEO_W * VIDEO_H];
bool g_layers_ok = false;
u32* g_draw = g_bitmap;        // where tilemaps and sprites draw
bool g_over_mode = false;      // drawing into g_over

// Widescreen: the same two layers with WIDE_M more columns on each side. The tilemaps are far
// bigger than the screen (1024 pixels or more) and the hardware just shows a 512-pixel window of
// them, so the extra columns come from the same maths carried on past the screen edges. Columns
// WIDE_M .. WIDE_M+511 are exactly the normal picture.
constexpr int WIDE_M = HD_WIDE_MARGIN, WIDE_W = HD_LAYER_MAX_W;
u32 g_below_w[WIDE_W * VIDEO_H];
u32 g_over_w[WIDE_W * VIDEO_H];
bool g_wide_wanted = false;    // set by the high-resolution renderer (video_set_wide_layers)
bool g_layers_wide = false;    // this frame's layers are the wide ones
u8 g_extend_mask = 0;          // tilemap layers whose margins mirror their edge columns (GameInfo::wide_screens)
int g_extend_strip[4] = {};
// Full-screen pictures carried on into the margins (extend2d.h; find_layer_pictures, below), per tilemap layer.
struct LayerPicture {
    const PicExtension* ext = nullptr;   // nullptr: none
    int px = 0, py = 0;                  // the picture's place in the layer's map
    int left = 0, right = PIC_W;         // where it ends, from px
    const u16* pens = nullptr;           // its palette entries, PIC_W per row (0 = transparent)
    int scale = 256;                     // fades in when it was made while the picture was already up
    int lift[3] = {};                    // a flash (relit_colour)
};
LayerPicture g_layer_pic[4];
u8 g_margin_hide[4] = {};            // no margin for this layer on such a screen: bit 0 left, bit 1 right
bool g_pic_wide = false;             // such a picture is up: the screen is shown wide
bool g_arena = false;          // this frame has a perspective ("floor" mode) tilemap
// Geometry of the buffer g_draw points at: row length, the column of screen x = 0, and how many
// columns beyond the visible area are drawn on each side.
int g_stride = VIDEO_W, g_xoff = 0, g_ext = 0;
int g_spr_ext = 0;             // the same margin for the sprite buffer
int g_hud_shift_wanted = 0;    // "HUD at the screen edges": pixels to move the side parts out (0 = off)

constexpr u32 OVER_OPAQUE = 0xFF000000u, OVER_HALF = 0xC0000000u, OVER_ADD = 0x80000000u;

// mode 1 = opaque, 2 = additive, 3 = 50% blend (MAME HNG64_ROZ_PLOT_PIXEL / mixsprites).
inline void plot(u32* d, u32 c, int mode);
// (always WIDE_W columns; screen x = 0 is column WIDE_M)
u16 m_sprite_bitmap[WIDE_W * VIDEO_H];
u16 m_sprite_zbuffer[WIDE_W * VIDEO_H];
// Pictures in place of sprites (game.h sprite_picture): their colours, where m_sprite_bitmap has a picture's pixel.
u32 m_sprite_art[WIDE_W * VIDEO_H];
bool g_sprite_art_on = false;

inline void plot(u32* d, u32 c, int mode) {
    if (!g_over_mode) {
        if (mode == 1) *d = c;
        else if (mode == 2) *d = add_blend_r32(*d, c);
        else *d = alpha_blend_r32(*d, c, 0x80);
        return;
    }
    // In-front layer: combine with what's already in it; anything still depending on the
    // picture behind (3D, background) keeps its blend mode for the GPU compositor.
    const u32 a = *d & 0xFF000000u, rgbv = *d & 0xFFFFFFu;
    if (mode == 1) *d = OVER_OPAQUE | c;
    else if (mode == 2) *d = (a == OVER_OPAQUE || a == OVER_ADD) ? (a | add_blend_r32(rgbv, c))
                           : (a == OVER_HALF) ? (OVER_HALF | add_blend_r32(rgbv, c)) : (OVER_ADD | c);
    else *d = (a == OVER_OPAQUE) ? (OVER_OPAQUE | alpha_blend_r32(rgbv, c, 0x80))
            : (a == 0) ? (OVER_HALF | c) : (OVER_HALF | alpha_blend_r32(rgbv, c, 0x80));
}

struct Rect { int min_x, max_x, min_y, max_y; };
Rect g_visarea = {0, VIDEO_W - 1, 0, VIDEO_H - 1};
bool m_screen_dis = false;

// ---- tilemaps -----------------------------------------------------------------------------
u16 get_tileregs(int tm) { return (m_videoregs[0x02 + ((tm >> 1) & 1)] >> ((tm & 1) ? 0 : 16)) & 0xffff; }
u16 get_scrollbase(int tm) { return (m_videoregs[0x04 + ((tm >> 1) & 1)] >> ((tm & 1) ? 0 : 16)) & 0x3fff; }

int get_blend_mode(int tm) {
    u8 blendmode = 1;
    if ((get_tileregs(tm) >> 5) & 1) { if ((m_tcram[0x0c / 4] >> 2) & 1) blendmode = 2; }
    else { if ((m_tcram[0x0c / 4] >> 26) & 1) blendmode = 2; }
    return blendmode;
}

// One of MAME's 3 tilemaps per layer: 8x8 (128x128 tiles), 16x16 (128x128), 16x16 alt (256x64).
struct TilemapKind { int tile_w, tile_h, cols, rows, size; };
const TilemapKind TM_8x8 = {8, 8, 128, 128, 0}, TM_16x16 = {16, 16, 128, 128, 1}, TM_16x16_ALT = {16, 16, 256, 64, 1};

// The decoded MAME get_tile_info for the last tile looked up. Neighbouring pixels are usually
// in the same tile, so this skips re-decoding the tile entry for each pixel. (Speed only: the
// result is identical.) One per drawing call, so it's safe with lines drawn in parallel.
struct TileCache {
    u32 index = 0xFFFFFFFFu;
    const Gfx* g = nullptr;
    u32 code = 0, colorbase = 0;
    int flip = 0;
};

// MAME get_tile_info + pixmap lookup. Returns false for a transparent pixel.
inline bool tilemap_pixel(int tm, const TilemapKind& k, u32 px, u32 py, u16& pen, TileCache& tc) {
    const u32 col = px / k.tile_w, row = py / k.tile_h;
    const u32 tile_index = row * k.cols + col;
    if (tile_index != tc.index) {
        tc.index = tile_index;
        u32 tileno = m_videoram[tile_index + (tm << 14)];
        const u32 pal = (tileno & 0xff000000) >> 24;
        tc.flip = (tileno & 0x00c00000) >> 22;
        if ((tileno >> 21) & 1)
            if ((m_videoregs[0x01] >> 16) & 1) tileno = (tileno & m_videoregs[0x0b]) | m_videoregs[0x0c];
        tileno &= 0x1fffff;

        const bool bpp8 = (get_tileregs(tm) >> 10) & 1;
        int gfxn; u32 code, color;
        if (k.size == 0) { if (bpp8) { gfxn = 1; code = tileno >> 1; color = pal >> 4; } else { gfxn = 0; code = tileno; color = pal; } }
        else             { if (bpp8) { gfxn = 3; code = tileno >> 3; color = pal >> 4; } else { gfxn = 2; code = tileno >> 2; color = pal; } }
        tc.g = &g_gfx[gfxn];
        tc.code = code % tc.g->elements;
        tc.colorbase = tc.g->granularity * (color % tc.g->colors);
    }
    const Gfx& g = *tc.g;
    int x = px % k.tile_w, y = py % k.tile_h;
    if (tc.flip & 1) x = k.tile_w - 1 - x;    // TILE_FLIPX
    if (tc.flip & 2) y = k.tile_h - 1 - y;    // TILE_FLIPY
    const u8 p = gfx_pixel(g, tc.code, x, y);
    if (p == 0) return false;                  // transparent pen 0
    pen = (u16)(tc.colorbase + p);
    return true;
}

// The palette a tilemap layer is drawn with: plain, or through one of the two fade registers
// (see the note on the fade register choice in tilemap_draw_roz_core_line).
const u32* tilemap_clut(int tm) {
    static const bool mame_fade = getenv("BURIKI_MAME_FADE") != nullptr;
    if ((get_tileregs(tm) >> 7) & 1) {
        const bool l1 = (get_tileregs(tm) >> 5) & 1;
        const u32 sel = mame_fade ? 0x1u : (m_tcram[0x14 / 4] >> 16);
        const bool use_fade1 = l1 ? ((sel >> 1) & 1) : (sel & 1);
        return use_fade1 ? pal_fade1 : pal_fade0;
    }
    return pal_main;
}

// How a layer lies on one screen line: the place in its map (16.16) of screen column 0, and the step per column.
struct RozLine { u32 startx, starty; int incxx, incxy, incyx, incyy; bool per_line; };
RozLine roz_line(int tm, int source_line_to_use, int splitside) {
    int xinc, xinc2, yinc, yinc2;
    s32 xtopleft, ytopleft;
    const u16 scrollbase = get_scrollbase(tm);
    const u16 tileregs = get_tileregs(tm);
    const u8 not_line_mode = (tileregs & 0x0800) >> 11;
    auto vr = [&](u32 byte_off) { return (s32)m_videoram[byte_off / 4]; };

    if (not_line_mode) {
        if (m_videoregs[0x00] & 0x04000000) {
            xtopleft = vr(0x40000 + (scrollbase << 4));
            const s32 xalt = vr(0x40004 + (scrollbase << 4));
            const s32 xmiddle = vr(0x40010 + (scrollbase << 4));
            ytopleft = vr(0x40008 + (scrollbase << 4));
            const s32 yalt = vr(0x40018 + (scrollbase << 4));
            const s32 ymiddle = vr(0x4000c + (scrollbase << 4));
            xinc = (xmiddle - xtopleft) / 512;
            yinc = (ymiddle - ytopleft) / 512;
            xinc2 = (xalt - xtopleft) / 512;
            yinc2 = (yalt - ytopleft) / 512;
        } else {
            s32 xmiddle, ymiddle;
            if (m_videoregs[0x00] & 0x00010000) {
                xtopleft = 0; xmiddle = 256 << 16; ytopleft = 0; ymiddle = 256 << 16;
            } else {
                xtopleft = vr(0x40000 + (scrollbase << 4));
                xmiddle = vr(0x40004 + (scrollbase << 4));
                ytopleft = vr(0x40008 + (scrollbase << 4));
                ymiddle = vr(0x4000c + (scrollbase << 4));
                if (splitside == 1) {
                    xtopleft += ((m_videoregs[0x0a] >> 0) & 0xffff) << 16; ytopleft += ((m_videoregs[0x0a] >> 16) & 0xffff) << 16;
                    xmiddle += ((m_videoregs[0x0a] >> 0) & 0xffff) << 16;  ymiddle += ((m_videoregs[0x0a] >> 16) & 0xffff) << 16;
                } else if (splitside == 2) {
                    xtopleft += ((m_videoregs[0x09] >> 0) & 0xffff) << 16; ytopleft += ((m_videoregs[0x09] >> 16) & 0xffff) << 16;
                    xmiddle += ((m_videoregs[0x09] >> 0) & 0xffff) << 16;  ymiddle += ((m_videoregs[0x09] >> 16) & 0xffff) << 16;
                }
            }
            xinc = (xmiddle - xtopleft) / 512;
            yinc = (ymiddle - ytopleft) / 512;
            xinc2 = 0; yinc2 = 0;
        }
    } else {  // line ("floor") mode
        s32 xmiddle, ymiddle;
        if (m_videoregs[0x00] & 0x00010000) {
            xtopleft = 0; xmiddle = 256 << 16; ytopleft = 0; ymiddle = 256 << 16;
        } else {
            u16 line = (u16)source_line_to_use;
            xtopleft = vr(0x40000 + (scrollbase << 4));
            xmiddle = vr(0x40004 + (scrollbase << 4));
            ytopleft = vr(0x40008 + (scrollbase << 4));
            ymiddle = vr(0x4000c + (scrollbase << 4));
            u32 xtopleft2 = vr(0x40000 + (line * 0x10) + (scrollbase << 4));
            u32 xmiddle2 = vr(0x40004 + (line * 0x10) + (scrollbase << 4));
            u32 ytopleft2 = vr(0x40008 + (line * 0x10) + (scrollbase << 4));
            u32 ymiddle2 = vr(0x4000c + (line * 0x10) + (scrollbase << 4));
            auto apply_line = [](u32 base, u32 value, u32 step) -> u32 {
                return ((value & 0xff) == 0x00) ? value : (base + (value & ~u32(0xff)) + step);
            };
            xtopleft = apply_line(xtopleft, xtopleft2, 0);
            xmiddle = apply_line(xmiddle, xmiddle2, 0);
            ytopleft = apply_line(ytopleft, ytopleft2, u32(line) << 16);
            ymiddle = apply_line(ymiddle, ymiddle2, u32(line) << 16);
        }
        if (m_videoregs[0x00] & 0x04000000) {
            xinc = (xmiddle - xtopleft) / 512; yinc = 0; xinc2 = 0; yinc2 = (ymiddle - ytopleft) / 512;
        } else {
            xinc = (xmiddle - xtopleft) / 512; yinc = (ymiddle - ytopleft) / 512; xinc2 = 0; yinc2 = 0;
        }
    }

    return {(u32)xtopleft, (u32)ytopleft, xinc << 1, yinc2 << 1, xinc2 << 1, yinc << 1, !not_line_mode};
}

void tilemap_draw_roz_core_line(const Rect& cliprect, int tm, const TilemapKind& k, int wraparound,
                                u8 drawformat, u8 alpha, u8 mosaic, int splitside) {
    const int source_line_to_use = (cliprect.min_y / (mosaic + 1)) * (mosaic + 1);
    const RozLine rl = roz_line(tm, source_line_to_use, splitside);
    u32 startx = rl.startx, starty = rl.starty;
    const int incxx = rl.incxx, incxy = rl.incxy, incyx = rl.incyx, incyy = rl.incyy;

    // DEVIATION FROM MAME (fade register choice). For layers with the fade bit (7) set, MAME
    // always sends group L1 (bit 5) through fade 0 (tcram 0x18) and group L0 through fade 1
    // (0x1C), "a complete guess". Buriki shows the choice is made by tcram 0x14 bits 16-17:
    //   bit 16 set: group L0 uses fade 1, else fade 0;  bit 17 set: group L1 uses fade 1, else fade 0.
    // Evidence, from the registers the game writes in attract mode:
    //  - tcram 0x14 high = 0001 (MAME's mapping) on the FIGHTING WITHOUT WEAPON screen, the
    //    character grid and the logo->static crossfade, which all look right MAME's way;
    //  - = 0007 on the style-intro screens ("KARATE"...), where fade 1 is loaded with full black
    //    and fade 0 with zero over L1 backgrounds. MAME's comment expects the backgrounds to go
    //    black there, and with them hidden what's left (title, portrait, 3D fighter: sprites
    //    and 3D) is the intended composition. MAME's mapping leaves the arena showing.
    // With 0001 this is identical to MAME. Env BURIKI_MAME_FADE=1 restores MAME's mapping.
    const u32* clut = tilemap_clut(tm);

    const u32 width = k.cols * k.tile_w, height = k.rows * k.tile_h;
    const u32 xmask = width - 1, ymask = height - 1;
    const u32 widthshifted = width << 16, heightshifted = height << 16;

    // A flat screen shown wide (GameInfo::wide_screens): this layer's margin columns sample the map at the
    // mirrored column inside its outermost `strip` columns, back and forth, instead of the map beyond 512.
    const bool extend = g_ext > 0 && ((g_extend_mask >> tm) & 1);
    const u32 ex0 = startx + (u32)source_line_to_use * (u32)incyx, ey0 = starty + (u32)source_line_to_use * (u32)incyy;
    const int estrip = std::max(1, g_extend_strip[tm]);
    const LayerPicture* pic = g_ext > 0 && g_layer_pic[tm].ext ? &g_layer_pic[tm] : nullptr;
    const int picture_fade = clut == pal_fade0 ? 1 : clut == pal_fade1 ? 2 : 0;
    auto mirror = [&](int x) -> int {
        if (x >= 0 && x < VIDEO_W) return x;
        const int d = x < 0 ? -x - 1 : x - VIDEO_W, k = d % (2 * estrip);
        const int in = k < estrip ? k : 2 * estrip - 1 - k;
        return x < 0 ? in : VIDEO_W - 1 - in;
    };

    // (unsigned: the widescreen margin makes min_x negative, and these wrap like the hardware's counters)
    startx += (u32)cliprect.min_x * (u32)incxx + (u32)source_line_to_use * (u32)incyx;
    starty += (u32)cliprect.min_x * (u32)incxy + (u32)source_line_to_use * (u32)incyy;

    u32* dest = &g_draw[cliprect.min_y * g_stride + g_xoff + cliprect.min_x];
    u32 cx = startx, cy = starty;
    // Mosaic blocks are counted from screen x = 0: when the line starts in the widescreen margin,
    // skip to the first block boundary so the blocks on screen stay where they are.
    int mosaic_counter = cliprect.min_x < 0 ? (-cliprect.min_x) % (mosaic + 1) : 0;
    bool opaque = false;
    u16 datasrc = 0;
    TileCache tc;
    for (int x = cliprect.min_x; x <= cliprect.max_x; x++, dest++, cx += incxx, cy += incxy) {
        if (x == 0 && cliprect.min_x < 0) mosaic_counter = 0;   // on screen: exactly as without the margin
        if (extend) { const u32 xm = (u32)mirror(x); cx = ex0 + xm * (u32)incxx; cy = ey0 + xm * (u32)incxy; }
        u32 sx, sy;
        if (pic) {                                   // past the picture's edge: its continuation
            int mx = ((int)cx >> 16) - pic->px, my = ((int)cy >> 16) - pic->py;
            if (wraparound) { const int m0 = PIC_M - pic->left; mx = ((mx + m0) & (int)xmask) - m0; my &= (int)ymask; }
            const int side = mx < pic->left ? 0 : 1, past = mx < pic->left ? pic->left - 1 - mx : mx - pic->right;
            if (past >= 0 && past < PIC_M && my >= 0 && my < pic->ext->h && ((pic->ext->sides >> side) & 1)) {
                bool own = false;                    // on the 4:3 screen the layer's own pixels win
                if (x >= 0 && x < VIDEO_W) {
                    TileCache t2; u16 d2;
                    if (wraparound) own = tilemap_pixel(tm, k, (cx >> 16) & xmask, (cy >> 16) & ymask, d2, t2);
                    else own = cx < widthshifted && cy < heightshifted && tilemap_pixel(tm, k, cx >> 16, cy >> 16, d2, t2);
                }
                if (!own) {
                    const size_t at = (size_t)my * PIC_M + past;
                    const u32 s = pic->ext->src[side][at];
                    const u16 pen = pic->pens[(size_t)(s >> 16) * PIC_W + (s & 0xFFFF)];
                    if (pen && drawformat >= 1 && drawformat <= 3)
                        plot(dest, relit_colour(pen, &pic->ext->gain[side][at * 3], pic->scale, picture_fade, pic->lift), drawformat);
                    continue;
                }
            }
        }
        if (wraparound) { sx = (cx >> 16) & xmask; sy = (cy >> 16) & ymask; }
        else {
            if (!(cx < widthshifted && cy < heightshifted)) continue;
            sx = cx >> 16; sy = cy >> 16;
        }
        if (mosaic_counter == 0) {
            opaque = tilemap_pixel(tm, k, sx, sy, datasrc, tc);
            mosaic_counter = mosaic;
        } else mosaic_counter--;
        if (opaque) {
            // (alpha is always 0x80 on this hardware: plot's mode 3 is the 50% blend)
            if (drawformat >= 1 && drawformat <= 3) plot(dest, clut[datasrc], drawformat);
        }
    }
}

void draw_tilemap(int tm, int line) {
    const int global_dimensions = (m_videoregs[0x00] & 0x03000000) >> 24;
    const u16 tileregs = get_tileregs(tm);
    const u8 mosaic = (tileregs & 0xf000) >> 12;
    const u8 big = (tileregs >> 9) & 1;
    const u8 enable = (tileregs >> 6) & 1;
    const u8 wrap = (tileregs >> 8) & 1;
    if (!enable) return;
    // Diagnostics: env BURIKI_HIDE_TM = bit mask of tilemap layers (0-3) to skip.
    static const int hide = getenv("BURIKI_HIDE_TM") ? atoi(getenv("BURIKI_HIDE_TM")) : 0;
    if ((hide | g_extra_hide) & (1 << tm)) return;
    if (g_debug_view && tm != 0) return;      // a developers' tool is up: only its text layer (game.h debug_view)

    const TilemapKind& k = global_dimensions == 0 ? (big ? TM_16x16 : TM_8x8) : (big ? TM_16x16_ALT : TM_8x8);
    Rect clip = g_visarea;
    clip.min_y = clip.max_y = line;
    clip.min_x -= g_ext; clip.max_x += g_ext;      // widescreen margins (0 normally)
    if (g_ext > 0 && g_pic_wide) {                 // beside a full-screen picture: only what belongs there
        if (g_margin_hide[tm] & 1) clip.min_x = g_visarea.min_x;
        if (g_margin_hide[tm] & 2) clip.max_x = g_visarea.max_x;
    }
    if (m_videoregs[0x00] & 1) {   // "split" mode: two halves with different scroll offsets
        Rect r = clip; r.min_x = 256; r.max_x = std::min(511, g_visarea.max_x) + g_ext;
        tilemap_draw_roz_core_line(r, tm, k, wrap, get_blend_mode(tm), 0x80, mosaic, 1);
        r.min_x = -g_ext; r.max_x = 255;
        tilemap_draw_roz_core_line(r, tm, k, wrap, get_blend_mode(tm), 0x80, mosaic, 2);
    } else {
        tilemap_draw_roz_core_line(clip, tm, k, wrap, get_blend_mode(tm), 0x80, mosaic, 0);
    }
}

// ---- sprites --------------------------------------------------------------------------------
void get_tile_details(bool chain, u16 spritenum, u8 xtile, u8 ytile, u8 xsize, u8 ysize, bool xflip, bool yflip,
                      u32& tileno, u16& pal, u8& gfxregion) {
    int offset;
    if (!xflip) offset = !yflip ? (xtile + (ytile * (xsize + 1))) : (xtile + ((ysize - ytile) * (xsize + 1)));
    else        offset = !yflip ? ((xsize - xtile) + (ytile * (xsize + 1))) : ((xsize - xtile) + ((ysize - ytile) * (xsize + 1)));
    const u32 s = chain ? (spritenum + offset) : spritenum;
    tileno = m_spriteram[(s * 8) + 4] & 0x0007ffff;
    pal = (m_spriteram[(s * 8) + 3] & 0x00ff0000) >> 16;
    if ((m_spriteregs[0] >> 23) & 1) gfxregion = 4;
    else { gfxregion = 5; tileno >>= 1; pal &= 0xf; }
    if (!chain) tileno += offset;
}

void zoom_transpen(int gfxn, u32 code, u32 color, int flipx, int flipy, s32 xpos, s32 ypos, s32 dx, u32 dstwidth,
                   u32 zval, bool zrev, bool blend, u16 group, bool checkerboard, u8 mosaic, u8& mosaic_count_x,
                   int curyy, u16& srcpix, int fill_edges = 0) {
    const Gfx& g = g_gfx[gfxn];
    code %= g.elements;
    color = g.granularity * (color % g.colors);
    if (blend) color |= 0x8000;
    color |= group;
    if (dstwidth < 1) return;
    if (ypos < g_visarea.min_y || ypos > g_visarea.max_y) return;

    s32 cursrcx = 0;
    if (flipx) { cursrcx = (dstwidth - 1) * dx; dx = -dx; }
    const int row = flipy ? ((15 - curyy) & 0xf) : (curyy & 0xf);
    u16* destptr = &m_sprite_bitmap[ypos * WIDE_W + WIDE_M];
    u16* destzptr = &m_sprite_zbuffer[ypos * WIDE_W + WIDE_M];

    for (s32 curx = 0; curx < (s32)dstwidth; curx++, cursrcx += dx) {
        const int xdrawpos = xpos + curx;
        if (!mosaic) srcpix = gfx_pixel(g, code, (cursrcx >> 16) & 0xf, row);
        else if (mosaic_count_x == 0) { srcpix = gfx_pixel(g, code, (cursrcx >> 16) & 0xf, row); mosaic_count_x = mosaic; }
        else mosaic_count_x--;
        if (checkerboard) {   // like MAME, this overwrites srcpix (matters with mosaic)
            if (curx & 1) { if (!(ypos & 1)) srcpix = 0; }
            else          { if (ypos & 1) srcpix = 0; }
        }
        const u16 pix = srcpix;
        if (xdrawpos > g_visarea.max_x + g_spr_ext || xdrawpos < g_visarea.min_x - g_spr_ext) continue;
        if (zrev ? (zval >= destzptr[xdrawpos]) : (zval < destzptr[xdrawpos])) {
            if (pix != 0) {
                destzptr[xdrawpos] = (u16)zval; destptr[xdrawpos] = (u16)(color + pix);
                if (g_sprite_art_on) m_sprite_art[ypos * WIDE_W + WIDE_M + xdrawpos] = 0;
            }
        }
        // A screen fill in widescreen (draw_sprites_buffer): carry the outermost pixels across the margins.
        if (fill_edges && pix != 0 && ((fill_edges & 1 && curx == 0) || (fill_edges & 2 && curx == (s32)dstwidth - 1))) {
            const int a = (fill_edges & 1 && curx == 0) ? g_visarea.min_x - g_spr_ext : xdrawpos + 1;
            const int b = (fill_edges & 1 && curx == 0) ? xdrawpos - 1 : g_visarea.max_x + g_spr_ext;
            for (int xx = a; xx <= b; xx++)
                if (zrev ? (zval >= destzptr[xx]) : (zval < destzptr[xx])) { destzptr[xx] = (u16)zval; destptr[xx] = (u16)(color + pix); }
        }
    }
}

void draw_sprite_line(s32 curyy, s16 ypos, s16 xpos, int chainx, s32 dx, int ytileblock, int chaini, int currentsprite,
                      int chainy, int xflip, int yflip, u16 zval, bool zsort, bool blend, u16 group, bool checkerboard, u8 mosaic,
                      bool fill = false) {
    u32 srcpix_x = 0;
    u16 srcpix = 0;
    u8 mosaic_count_x = 0;
    for (int xdrw = 0; xdrw <= chainx; xdrw++) {
        u32 dstwidth = 0;
        do { srcpix_x += dx; dstwidth++; } while (srcpix_x < 0x100000);
        srcpix_x &= 0x0fffff;
        u32 tileno; u16 pal; u8 gfxregion;
        get_tile_details(chaini, currentsprite, xdrw, ytileblock, chainx, chainy, xflip, yflip, tileno, pal, gfxregion);
        const int fe = fill ? ((xdrw == 0 ? 1 : 0) | (xdrw == chainx ? 2 : 0)) : 0;
        zoom_transpen(gfxregion, tileno, pal, xflip, yflip, xpos, ypos, dx, dstwidth, zval, zsort, blend, group,
                      checkerboard, mosaic, mosaic_count_x, curyy, srcpix, fe);
        xpos += dstwidth;
    }
}

inline int sext(int v, int bits) { return (int)((unsigned)v << (32 - bits)) >> (32 - bits); }

// Draw lines y0..y1 in parallel (LinePool, below).
void run_lines(int y0, int y1, const std::function<void(int)>& fn);

struct SpriteJob {
    int currentsprite;
    int ystart, xpos, height;
    s32 dx, dy;
    int chainx, chainy, chaini, xflip, yflip;
    u16 zval;
    bool blend;
    u16 group;
    bool checkerboard;
    u8 mosaic;
    bool fill;          // a screen fill in widescreen: its edge pixels are carried across the margins
    const SpritePicture* art;   // a picture drawn in its place (game.h sprite_picture), or nullptr
    u32 art_base;               // the sprite's palette bank (for a picture in its colours)
    int art_lo[3], art_hi[3];   // its black and white in this frame, R G B (sprite_art_shades)
    const PicExtension* ext = nullptr;   // not a sprite: the margins beside a row of a full-screen picture made of
    const u16* ext_pens = nullptr;       // sprites (sprite_pictures_extend), whose first line is the picture's
    int ext_row = 0, ext_scale = 256;    // line ext_row
    int ext_lift[3] = {};
};
std::vector<SpriteJob> g_sprite_jobs;
bool g_sprite_zsort = false;
bool g_sprite_pic_wide = false;     // a full-screen picture made of sprites is up, its margins made (extend2d.h)

// A picture in a sprite's place follows the fades and flashes the game does with that sprite's palette (SS64's select
// screens mix it towards white): the palette's darkest and brightest value of each channel are black and white.
// false: the palette is all greys (the portrait of a character not chosen yet): the game's own sprite then.
bool sprite_art_shades(u16 pal, u8 region, SpriteJob& j) {
    const Gfx& g = g_gfx[region];
    const u32 base = j.art_base = g.granularity * (pal % g.colors);
    for (int c = 0; c < 3; c++) { j.art_lo[c] = 255; j.art_hi[c] = 0; }
    bool grey = true;
    for (u32 i = 1; i < g.granularity; i++) {
        const u32 v = pal_main[(base + i) & 0xfff];
        const int ch[3] = {(int)(v >> 16 & 255), (int)(v >> 8 & 255), (int)(v & 255)};
        grey &= ch[0] == ch[1] && ch[1] == ch[2];
        for (int c = 0; c < 3; c++) { j.art_lo[c] = std::min(j.art_lo[c], ch[c]); j.art_hi[c] = std::max(j.art_hi[c], ch[c]); }
    }
    return !grey || j.art_lo[0] == j.art_hi[0];
}

void draw_sprite_art_line(const SpriteJob& j, int y) {
    const SpritePicture& p = *j.art;
    const int sy = (int)(((int64_t)(y - j.ystart) * j.dy) >> 16);
    if (sy < 0 || sy >= p.h) return;
    const u32* src = &p.px[(size_t)(j.yflip ? p.h - 1 - sy : sy) * p.w];
    const size_t line = (size_t)y * WIDE_W + WIDE_M;
    const int width = (int)(((int64_t)p.w * 0x10000 + j.dx - 1) / j.dx);
    for (int i = 0; i < width; i++) {
        const int x = j.xpos + i, sx = (int)(((int64_t)i * j.dx) >> 16);
        if (x < g_visarea.min_x - g_spr_ext || x > g_visarea.max_x + g_spr_ext || sx >= p.w) continue;
        const u32 c = src[j.xflip ? p.w - 1 - sx : sx];
        if (c < 0x80000000u) continue;
        const u16 z = m_sprite_zbuffer[line + x];
        if (g_sprite_zsort ? j.zval < z : j.zval >= z) continue;
        auto shade = [&](int k, int v) { return (u32)(j.art_lo[k] + v * (j.art_hi[k] - j.art_lo[k]) / 255); };
        m_sprite_zbuffer[line + x] = j.zval;
        const u16 flags = (u16)((j.blend ? 0x8000 : 0) | j.group);
        if (p.indexed) { m_sprite_bitmap[line + x] = (u16)(flags | (j.art_base + (c & 255))); m_sprite_art[line + x] = 0; continue; }
        m_sprite_bitmap[line + x] = (u16)(flags | 1);
        m_sprite_art[line + x] = 0xFF000000u | shade(0, c >> 16 & 255) << 16 | shade(1, c >> 8 & 255) << 8 | shade(2, c & 255);
    }
}

// The margins beside a full-screen picture made of sprites (extend2d.h).
void draw_sprite_margin_line(const SpriteJob& j, int y) {
    const int row = j.ext_row + y - j.ystart;
    if (row < 0 || row >= j.ext->h) return;
    const size_t line = (size_t)y * WIDE_W + WIDE_M;
    for (int side = 0; side < 2; side++) {
        if (!((j.ext->sides >> side) & 1)) continue;
        for (int k = 0; k < g_spr_ext && k < PIC_M; k++) {
            const int x = side ? VIDEO_W + k : -1 - k;
            const u16 z = m_sprite_zbuffer[line + x];
            if (g_sprite_zsort ? j.zval < z : j.zval >= z) continue;
            const size_t at = (size_t)row * PIC_M + k;
            const u32 s = j.ext->src[side][at];
            const u16 pen = j.ext_pens[(size_t)(s >> 16) * PIC_W + (s & 0xFFFF)];
            if (!pen) continue;
            m_sprite_zbuffer[line + x] = j.zval;
            m_sprite_bitmap[line + x] = (u16)((j.blend ? 0x8000 : 0) | j.group | 1);
            m_sprite_art[line + x] = 0xFF000000u | relit_colour(pen, &j.ext->gain[side][at * 3], j.ext_scale, 0, j.ext_lift);
        }
    }
}

// One screen line of every queued sprite, in sprite-list order (MAME's per-sprite row loop).
void draw_sprites_line(int y) {
    for (const SpriteJob& j : g_sprite_jobs) {
        const int curyy = y - j.ystart;
        if (j.art) { draw_sprite_art_line(j, y); continue; }
        if (curyy < 0 || curyy >= j.height) continue;
        if (j.ext) { draw_sprite_margin_line(j, y); continue; }
        // MAME's mosaic row counter: realline repeats each (mosaic + 1) rows.
        const int realline = j.mosaic ? curyy - curyy % (j.mosaic + 1) : curyy;
        const u32 full_srcpix_y2 = realline * j.dy;
        const int used_ysource_pos = full_srcpix_y2 >> 16;
        draw_sprite_line(used_ysource_pos & 0xf, (s16)y, (s16)j.xpos, j.chainx, j.dx, used_ysource_pos / 0x10, j.chaini,
                         j.currentsprite, j.chainy, j.xflip, j.yflip, j.zval, g_sprite_zsort, j.blend, j.group,
                         j.checkerboard, j.mosaic, j.fill);
    }
}

// "HUD at the screen edges" (widescreen): how far to move one front-layer sprite sideways.
// The fight display is all sprites in the front priority groups (0-3): the two monitor boxes and
// the clock along the top, the health bars, names and credit text along the bottom, and the
// "second system" guide beside each fighter. Its left-hand parts move left and its right-hand
// parts move right by `shift`; the clock and anything that sits across the middle of the screen
// (K.O., banners, the coin prompt) stay where they are.
//   top band (ends above line 80):    left / right of the clock's zone (x 192-320)
//   bottom band (starts at line 360): left / right half
//   middle (lines 200-350):           only what lies wholly left of x 208 or right of x 304 (the
//                                     button guides, whose circles wander a little)
int hud_shift_for(int x, int y, int w, int h, int shift) {
    if (x < 256 && x + w > 256) return 0;                 // across the middle
    const int cx = x + w / 2;
    if (y + h <= 80) return cx < 192 ? -shift : cx >= 320 ? shift : 0;
    if (y >= 360) return cx < 256 ? -shift : shift;
    if (y >= 200 && y + h <= 350) return x + w <= 208 ? -shift : x >= 304 ? shift : 0;
    return 0;
}

// ---- full-screen pictures in widescreen (extend2d.h) ----------------------------------------------------------
// A picture's palette entries as they were last seen, and its extension once made.
struct Picture {
    uint64_t key = 0;                    // its tiles
    int h = 0, sides = 0;                // rows; the sides that can be carried on
    int rows = 0;                        // rows drawn (a tilemap's): 400 or more fill the screen
    int left = 0, right = PIC_W;         // where it ends, from its page's first column (it can be wider than a page)
    bool plain = false;                  // all one colour
    std::vector<u16> beside;             // some of the entries beside it in the map (none: nothing there)
    int joined = 0;                      // sides on which the map itself carries the picture on (a panorama)
    std::vector<u16> pens;               // PIC_W per row, 0 = transparent
    std::vector<u16> used;               // the entries near its edges
    uint64_t pal_key = 0, ext_pal = 0;   // colours last seen / those the extension was made for
    std::vector<u32> ext_colours;        // (these, one per entry of `used`)
    u32 pal_since = 0, seen = 0, shown = 0;
    std::shared_ptr<const PicExtension> ext;
};
std::list<Picture> g_pictures;           // most recently used first

Picture* picture_find(uint64_t key) {
    for (auto it = g_pictures.begin(); it != g_pictures.end(); ++it)
        if (it->key == key) { g_pictures.splice(g_pictures.begin(), g_pictures, it); return &g_pictures.front(); }
    return nullptr;
}
Picture* picture_new(uint64_t key) {
    if (g_pictures.size() >= 32) g_pictures.pop_back();
    g_pictures.emplace_front();
    g_pictures.front().key = key;
    return &g_pictures.front();
}

// Which entries its edge columns use, and which sides are wholly drawn.
void picture_edges(Picture& p) {
    constexpr int N = 110;
    std::vector<u8> seen(0x1000, 0);
    p.sides = 0;
    for (int side = 0; side < 2; side++) {
        size_t clear = 0;
        for (int y = 0; y < p.h; y++)
            for (int x = 0; x < N; x++) {
                const u16 v = p.pens[(size_t)y * PIC_W + (side ? PIC_W - 1 - x : x)];
                if (v) seen[v & 0xfff] = 1; else clear++;
            }
        if (clear * 200 < (size_t)p.h * N) p.sides |= 1 << side;
    }
    p.used.clear();
    for (int i = 0; i < 0x1000; i++) if (seen[i]) p.used.push_back((u16)i);
}

// The picture's extension, asked for once its colours have settled (pictures are often loaded before their palette,
// or fade in through it) and again if they change. nullptr: not (yet), or its edges are black: nothing to carry on.
const PicExtension* picture_extension(Picture& p, int* scale, int* lift) {
    const u32 f = hw_frame_number();
    if (!p.sides) return nullptr;
    if (p.plain) {                                            // one colour: simply more of it
        if (!p.ext) {
            auto e = std::make_shared<PicExtension>();
            e->h = p.h; e->sides = p.sides;
            for (int s = 0; s < 2; s++) { e->src[s].assign((size_t)p.h * PIC_M, (uint32_t)(p.h / 2) << 16 | 256u); e->gain[s].assign((size_t)p.h * PIC_M * 3, 1024); }
            p.ext = e;
        }
        *scale = 256;
        return p.ext.get();
    }
    // A flash through the palette lifts all of it, its darkest colours too.
    for (int c = 0; c < 3; c++) {
        int now = 255, then = 255;
        for (u16 e : p.used) now = std::min(now, (int)(m_paletteram[e] >> (16 - 8 * c) & 255));
        for (u32 e : p.ext_colours) then = std::min(then, (int)(e >> (16 - 8 * c) & 255));
        lift[c] = p.ext_colours.empty() ? 0 : std::max(now - then, 0);
    }
    auto own = [&](u16 e) {                                    // an entry without it
        const u32 v = m_paletteram[e];
        return rgb(std::max((int)(v >> 16 & 255) - lift[0], 0), std::max((int)(v >> 8 & 255) - lift[1], 0), std::max((int)(v & 255) - lift[2], 0));
    };
    uint64_t h = 0xcbf29ce484222325ull; u32 bright = 0;
    for (u16 e : p.used) {
        const u32 c = own(e);
        h = (h ^ c) * 0x100000001b3ull;
        bright = std::max(bright, std::max(c >> 16, std::max(c >> 8 & 255, c & 255)));
    }
    if (h != p.pal_key) { p.pal_key = h; p.pal_since = f; }
    if (f - p.seen > 2) p.shown = f;                          // it has just come up
    p.seen = f;
    // The first time as soon as it is bright enough to tell its colours; again only if they become others, not when
    // they just get lighter or darker (a fade through the palette).
    bool make = false;
    if (!p.ext) make = bright >= 48 || (bright > 12 && f - p.pal_since >= 6);
    else if (p.ext_pal != h && bright > 12 && lift[0] + lift[1] + lift[2] < 24 && f - p.pal_since >= 2) {
        u32 old = 1; double off = 0;
        for (u32 c : p.ext_colours) old = std::max(old, std::max(c >> 16, std::max(c >> 8 & 255, c & 255)));
        for (size_t i = 0; i < p.used.size(); i++)
            for (int s = 0; s < 24; s += 8)
                off += std::abs((double)(own(p.used[i]) >> s & 255) / bright - (double)(p.ext_colours[i] >> s & 255) / old);
        make = off > 0.05 * 3 * p.used.size() || old * 5 < bright * 2;
    }
    if (make) {
        std::vector<u32> px((size_t)PIC_W * p.h);
        for (size_t i = 0; i < px.size(); i++) px[i] = p.pens[i] ? m_paletteram[p.pens[i] & 0xfff] & 0xffffff : 0;
        if (auto e = pic_extension(p.key ^ h * 31, px.data(), p.h, p.sides, f)) {
            p.ext = e; p.ext_pal = h;
            p.ext_colours.clear();
            for (u16 u : p.used) p.ext_colours.push_back(m_paletteram[u] & 0xffffff);
        }
    }
    if (!p.ext) return nullptr;
    // made in time: there from the start; late: it fades in over a fifth of a second
    const u32 since = f - p.ext->ready_frame;
    *scale = p.ext->ready_frame > p.shown + 1 && since < 12 ? (int)(since + 1) * 256 / 13 : 256;
    return p.ext.get();
}

// The picture a tilemap layer shows: the 512-column page of its map that fills most of the screen.
Picture* layer_picture(int tm, uint64_t map_hash, const TilemapKind& k, LayerPicture* out) {
    const u16 regs = get_tileregs(tm);
    const int base = 0x40000 / 4 + (get_scrollbase(tm) << 4) / 4;
    auto vr = [&](int i) { return (int64_t)(s32)m_videoram[base + i]; };
    // the map position of a screen position (as tilemap_draw_roz_core_line)
    int64_t x0 = vr(0), y0 = vr(2), xx, yx = 0, xy = 0, yy;
    if (m_videoregs[0] & 0x04000000) { xx = vr(4) - x0; xy = vr(1) - x0; yy = vr(3) - y0; yx = vr(6) - y0; }
    else { xx = vr(1) - x0; yy = vr(3) - y0; }
    if (!((regs >> 11) & 1) && (m_videoregs[0] & 0x04000000)) return nullptr;    // (line mode with rotation: a floor)
    const int w = k.cols * k.tile_w, hh = k.rows * k.tile_h;
    int votes[8][8] = {}, best = 0, bx = 0, by = 0;
    for (int j = 0; j < 9; j++)
        for (int i = 0; i < 9; i++) {
            const int sx = 16 + i * 60, sy = 8 + j * 54;
            const int64_t mx = (x0 + (xx * sx + xy * sy) / 256) >> 16, my = (y0 + (yx * sx + yy * sy) / 256) >> 16;
            if (!((regs >> 8) & 1) && (mx < 0 || my < 0 || mx >= w || my >= hh)) continue;
            const int c = (int)(mx & (w - 1)), r = (int)(my & (hh - 1));
            TileCache t; u16 pen;
            if (!tilemap_pixel(tm, k, c, r, pen, t)) continue;
            int& v = votes[(r >> 9) & 7][(c >> 9) & 7];
            if (++v > best) { best = v; bx = c >> 9; by = r >> 9; }
        }
    if (best < 9) return nullptr;
    const int px = bx * PIC_W, py = by * 512;
    // Rows: the page's, unless the screen shows past them (a picture lying across two pages of the map).
    const int top = (int)((y0 + (yx * 256) / 256) >> 16), bottom = (int)((y0 + (yx * 256 + yy * 447) / 256) >> 16);
    int oy = 0;
    if (bottom > top && bottom - top <= 480) {
        const int t = ((top - py) & (hh - 1)) >= hh / 2 ? ((top - py) & (hh - 1)) - hh : (top - py) & (hh - 1);
        if (t < 0 || t + bottom - top >= 512) oy = (int)std::floor((t - (512 - (bottom - top)) / 2) / 64.0 + 0.5) * 64;
    }
    const uint64_t key = (map_hash ^ (uint64_t)(bx + by * 8 + tm * 64 + ((regs >> 9) & 3) * 256 + (oy + 1024) * 1024 + 1)) * 0x100000001b3ull;
    out->px = px; out->py = py + oy;
    if (Picture* p = picture_find(key)) return p;
    // settle first: some screens are written over several frames
    static uint64_t pending[4]; static u32 pending_since[4];
    if (pending[tm] != key) {
        const bool quiet = hw_frame_number() - pending_since[tm] > 8;     // (the first change is taken at once)
        pending[tm] = key; pending_since[tm] = hw_frame_number();
        if (!quiet) return nullptr;
    } else if (hw_frame_number() == pending_since[tm]) return nullptr;
    Picture* p = picture_new(key);
    // The map around the page, PIC_M more columns each side.
    constexpr int AW = PIC_W + 2 * PIC_M;
    const bool wraps = (regs >> 8) & 1;
    std::vector<u16> area((size_t)AW * 512, 0);
    TileCache t;
    int first = 512, last = 0;
    for (int y = 0; y < 512; y++) {
        int n = 0;
        const int my = py + oy + y;
        if (!wraps && (my < 0 || my >= hh)) continue;
        for (int x = 0; x < AW; x++) {
            const int mx = px - PIC_M + x;
            if (!wraps && (mx < 0 || mx >= w)) continue;
            u16 pen;
            if (!tilemap_pixel(tm, k, (u32)mx & (w - 1), (u32)my & (hh - 1), pen, t)) continue;
            area[(size_t)y * AW + x] = pen;
            n += x >= PIC_M && x < PIC_M + PIC_W;
        }
        if (n > 40) { first = std::min(first, y); last = y + 1; }
    }
    p->h = last;
    p->rows = last - first;
    if (p->rows < 160) return p;                              // (sides 0: no picture)
    bool one = area[(size_t)first * AW + PIC_M] != 0;         // a plain sheet of one colour
    for (int y = first; y < last && one; y++) for (int x = 0; x < PIC_W; x++) one = one && area[(size_t)y * AW + PIC_M + x] == area[(size_t)first * AW + PIC_M];
    p->plain = one;
    // Where the picture ends on each side: at the page's edge, or where the map stops carrying it on (its columns are
    // no longer drawn, or there is a break). One that goes on past what a margin shows is a panorama: it is its own margin.
    auto diff = [&](int p1, int p2) { const u32 u = m_paletteram[p1 & 0xfff], v = m_paletteram[p2 & 0xfff];
        return std::abs((int)(u >> 16 & 255) - (int)(v >> 16 & 255)) + std::abs((int)(u >> 8 & 255) - (int)(v >> 8 & 255)) + std::abs((int)(u & 255) - (int)(v & 255)); };
    int end[2] = {0, 0};
    for (int side = 0; side < 2 && !one; side++) {
        auto at = [&](int k2, int y) { return (int)area[(size_t)y * AW + (side ? PIC_M + PIC_W + k2 : PIC_M - 1 - k2)]; };   // k2 columns past the page
        while (end[side] < PIC_M) {
            int64_t step = 0, own = 0; int n = 0, there = 0;
            for (int y = first; y < last; y += 2) {
                const int a = at(end[side] - 2, y), b = at(end[side] - 1, y), c = at(end[side], y);
                if (!b) continue;
                n++;
                if (!c || !a) continue;
                there++;
                step += diff(b, c); own += diff(a, b);
            }
            // (a tile's edge is where a break can be)
            const bool goes_on = n && there * 20 > n * 19 && ((end[side] & 7) || step <= own * 2 + there * 6);
            if (!goes_on) break;
            end[side]++;
        }
        if (end[side] >= PIC_M) { p->joined |= 1 << side; end[side] = 0; }
    }
    p->left = -end[0]; p->right = PIC_W + end[1];
    for (int y = first; y < last; y += 8)
        for (int d = 2; d < 64; d += 12)
            for (int side = 0; side < 2; side++) {
                const int x = side ? PIC_M + p->right + d : PIC_M + p->left - 1 - d;
                const u16 v = x >= 0 && x < AW ? area[(size_t)y * AW + x] : 0;
                if (v && std::find(p->beside.begin(), p->beside.end(), v) == p->beside.end()) p->beside.push_back(v);
            }
    p->pens.assign((size_t)PIC_W * last, 0);                  // each half as it lies at its own edge
    for (int y = 0; y < last; y++)
        for (int x = 0; x < PIC_W; x++)
            p->pens[(size_t)y * PIC_W + x] = area[(size_t)y * AW + PIC_M + x + (x < PIC_W / 2 ? -end[0] : end[1])];
    picture_edges(*p);
    p->sides &= ~p->joined;
    static const bool log = getenv("SAMS_PICLOG") != nullptr;
    if (log) fprintf(stderr, "[pic] frame %u: layer %d page %d,%d+%d rows %d-%d columns %d..%d sides %d joined %d%s key %016llX\n", hw_frame_number(),
                     tm, bx, by, oy, first, last, p->left, p->right, p->sides, p->joined, one ? " plain" : "", (unsigned long long)key);
    return p;
}

// Before the layers are drawn wide: which of them show a full-screen picture whose margins are to be made.
void find_layer_pictures(const uint64_t hash[4], const bool on[4]) {
    g_pic_wide = false;
    for (int tm = 0; tm < 4; tm++) { g_layer_pic[tm] = {}; g_margin_hide[tm] = 0; }
    if (m_videoregs[0] & 0x00010001) return;                  // (split screens)
    const Picture* pic[4] = {};
    for (int tm = 0; tm < 4; tm++) {
        if (!on[tm] || ((g_extend_mask >> tm) & 1)) continue;      // (a listed screen's layer has its own way)
        const int dims = (m_videoregs[0x00] & 0x03000000) >> 24;
        const bool big = (get_tileregs(tm) >> 9) & 1;
        const TilemapKind& k = dims == 0 ? (big ? TM_16x16 : TM_8x8) : (big ? TM_16x16_ALT : TM_8x8);
        LayerPicture at;
        if (g_arena && !((get_tileregs(tm) >> 11) & 1)) continue;             // (a stage's floor)
        Picture* p = layer_picture(tm, hash[tm], k, &at);
        // with a stage up: only a plain cover over it, or a picture behind it (SS64's title: the cherry trees)
        if (!p || (p->rows < 400 && (!g_arena || p->plain))) continue;
        if (g_arena && !p->plain) {
            bool alone = p->sides == 3;
            for (u16 v : p->beside) alone = alone && !(m_paletteram[v & 0xfff] & 0xf0f0f0);      // (nothing or black beside it)
            if (!alone) continue;
        }
        pic[tm] = p;
        if (const PicExtension* e = picture_extension(*p, &at.scale, at.lift)) {
            at.ext = e; at.left = p->left; at.right = p->right; at.pens = p->pens.data();
            g_layer_pic[tm] = at;
            if (!p->plain && !g_arena) g_pic_wide = true;
        } else if (p->sides && !g_arena) {                   // not made yet, or its edges are black: black
            static const std::vector<PicExtension> black = [] {      // (one for each combination of sides)
                std::vector<PicExtension> v(4);
                for (int i = 0; i < 4; i++) {
                    v[i].h = 512; v[i].sides = i;
                    for (int s = 0; s < 2; s++) if (i >> s & 1) { v[i].src[s].assign((size_t)512 * PIC_M, 0); v[i].gain[s].assign((size_t)512 * PIC_M * 3, 0); }
                }
                return v;
            }();
            static const u16 pen0 = 1;
            at.ext = &black[p->sides & 3]; at.left = p->left; at.right = p->right;
            at.pens = &pen0; at.scale = 0;
            g_layer_pic[tm] = at;
        } else if (p->joined == 3 && !p->plain) g_pic_wide = true;            // a panorama that fills the screen
    }
    if (!g_pic_wide || g_extend_mask || g_arena) return;
    for (int tm = 0; tm < 4; tm++)
        if (on[tm]) g_margin_hide[tm] = (u8)(3 & ~((g_layer_pic[tm].ext ? g_layer_pic[tm].ext->sides : 0) | (pic[tm] ? pic[tm]->joined : 0)));
}

// Full-screen pictures made of sprites (unmagnified, side by side across the 512 columns; Warriors Rage's card before
// a match, two halves that part): queue their margins right after each row of them.
void sprite_pictures_extend() {
    struct Row { size_t first, last; int y, h; };
    std::vector<Row> rows;
    for (size_t i = 0; i < g_sprite_jobs.size(); i++) {
        const SpriteJob& a = g_sprite_jobs[i];
        auto plain = [](const SpriteJob& j) { return !j.art && !j.fill && !j.checkerboard && !j.mosaic && j.dx == 0x10000 && j.dy == 0x10000; };
        if (a.xpos != 0 || !plain(a) || a.height < 64) continue;
        int x = (a.chainx + 1) * 16; size_t last = i;
        while (x < PIC_W && last + 1 < g_sprite_jobs.size()) {
            const SpriteJob& b = g_sprite_jobs[last + 1];
            if (!plain(b) || b.xpos != x || b.ystart != a.ystart || b.height != a.height || b.zval != a.zval || b.group != a.group) break;
            x += (b.chainx + 1) * 16; last++;
        }
        if (x < PIC_W) continue;
        rows.push_back({i, last, a.ystart, a.height});
        i = last;
    }
    if (rows.empty()) return;
    std::vector<SpriteJob> margins;                 // (inserted from the back, so the indexes stay right)
    std::vector<size_t> after;
    for (size_t r0 = 0; r0 < rows.size();) {
        size_t r1 = r0; int h = rows[r0].h;         // rows of one picture: one after another in the list, same depth
        while (r1 + 1 < rows.size() && rows[r1 + 1].first == rows[r1].last + 1 && h + rows[r1 + 1].h <= 512 &&
               g_sprite_jobs[rows[r1 + 1].first].zval == g_sprite_jobs[rows[r0].first].zval) h += rows[++r1].h;
        if (h >= 400) {
            uint64_t key = 0x100000001b3ull;
            auto each_tile = [&](auto&& fn) {
                int top = 0;
                for (size_t r = r0; r <= r1; top += rows[r].h, r++)
                    for (size_t n = rows[r].first; n <= rows[r].last; n++) {
                        const SpriteJob& j = g_sprite_jobs[n];
                        for (int ty = 0; ty <= j.chainy; ty++)
                            for (int tx = 0; tx <= j.chainx; tx++) {
                                u32 tile; u16 pal; u8 region;
                                get_tile_details(j.chaini, (u16)j.currentsprite, (u8)tx, (u8)ty, (u8)j.chainx, (u8)j.chainy, j.xflip, j.yflip, tile, pal, region);
                                fn(j, j.xpos + tx * 16, top + ty * 16, tile, pal, region);
                            }
                    }
            };
            each_tile([&](const SpriteJob&, int x, int y, u32 tile, u16 pal, u8 region) {
                key = (key ^ (tile | (uint64_t)pal << 20 | (uint64_t)region << 28 | (uint64_t)(x + y * 512) << 32)) * 0x100000001b3ull; });
            Picture* p = picture_find(key);
            if (!p) {
                p = picture_new(key);
                p->h = h; p->pens.assign((size_t)PIC_W * h, 0);
                each_tile([&](const SpriteJob& j, int x, int y, u32 tile, u16 pal, u8 region) {
                    const Gfx& g = g_gfx[region];
                    const u32 code = tile % g.elements, base = g.granularity * (pal % g.colors);
                    for (int b = 0; b < 16; b++)
                        for (int a = 0; a < 16; a++) {
                            const u8 c = gfx_pixel(g, code, j.xflip ? 15 - a : a, j.yflip ? 15 - b : b);
                            if (c && x + a < PIC_W && y + b < h) p->pens[(size_t)(y + b) * PIC_W + x + a] = (u16)((base + c) & 0xfff);
                        }
                });
                picture_edges(*p);
            }
            int scale, lift[3] = {};
            if (const PicExtension* e = picture_extension(*p, &scale, lift)) {
                int top = 0;
                for (size_t r = r0; r <= r1; top += rows[r].h, r++) {
                    SpriteJob j = g_sprite_jobs[rows[r].first];
                    j.ext = e; j.ext_pens = p->pens.data(); j.ext_row = top; j.ext_scale = scale; std::copy(lift, lift + 3, j.ext_lift);
                    margins.push_back(j); after.push_back(rows[r].last + 1);
                }
                g_sprite_pic_wide = true;
            }
        }
        r0 = r1 + 1;
    }
    if (margins.empty()) return;
    for (size_t n = margins.size(); n-- > 0;) g_sprite_jobs.insert(g_sprite_jobs.begin() + (ptrdiff_t)after[n], margins[n]);
    if (!g_sprite_art_on) memset(m_sprite_art, 0, sizeof m_sprite_art);
    g_sprite_art_on = true;
}

void draw_sprites_buffer(int hud_shift = 0) {
    memset(m_sprite_bitmap, 0, sizeof(m_sprite_bitmap));
    if (g_debug_view) { g_sprite_jobs.clear(); return; }   // (no sprites behind a developers' tool)
    const int spriteoffsx = (m_spriteregs[1] >> 0) & 0xffff;
    const int spriteoffsy = (m_spriteregs[1] >> 16) & 0xffff;
    const bool zsort = !((m_spriteregs[0] >> 24) & 1);
    for (auto& z : m_sprite_zbuffer) z = zsort ? 0x0000 : 0x07ff;
    g_sprite_jobs.clear();
    g_sprite_zsort = zsort;
    g_sprite_art_on = false;

    int nextsprite = 0, currentsprite = 0;
    while (currentsprite < (0xc000 / 4) / 8) {
        const u32* s = &m_spriteram[currentsprite * 8];
        const u16 zval = (s[2] & 0x07ff0000) >> 16;
        s16 ypos = (s[0] & 0xffff0000) >> 16;
        s16 xpos = (s[0] & 0x0000ffff) >> 0;
        xpos += spriteoffsx;
        ypos += spriteoffsy;
        xpos = sext(xpos, 10);
        ypos = sext(ypos, 10);

        const bool blend = s[4] & 0x00800000;
        const u16 group = (s[4] & 0x00700000) >> 8;
        const bool checkerboard = s[4] & 0x04000000;
        const u8 mosaic = (s[4] & 0xf0000000) >> 28;
        const int yflip = (s[4] & 0x01000000) >> 24;
        const int xflip = (s[4] & 0x02000000) >> 25;
        const int chainy = s[2] & 0x0000000f;
        const int chainx = (s[2] & 0x000000f0) >> 4;
        const int chaini = s[2] & 0x00000100;
        nextsprite = !chaini ? currentsprite + 1 : currentsprite + ((chainx + 1) * (chainy + 1));

        const u32 zoomy = (s[1] & 0xffff0000) >> 16;
        const u32 zoomx = (s[1] & 0x0000ffff) >> 0;
        const u8 zoom_shift = ((m_spriteregs[0] >> 27) & 1) ? 4 : 8;
        if (!zoomx || !zoomy || (zsort && zval == 0)) { currentsprite = nextsprite; continue; }

        const s32 dx = zoomx << zoom_shift;
        const s32 dy = zoomy << zoom_shift;
        u32 full_srcpix_y = 0, full_dstheight = 0;
        do { full_srcpix_y += dy; full_dstheight++; } while (full_srcpix_y < (u32)((chainy + 1) * 0x100000) && full_dstheight < 4096);

        // MAME draws each sprite's rows here, top to bottom. We queue the sprite and draw all
        // sprites line by line below (in parallel); per line they're still drawn in this order,
        // so the z-buffer results are identical.
        if (hud_shift && group < 0x4000) {                // a front-layer sprite: part of the fight display?
            const int width = (int)(((int64_t)(chainx + 1) * 0x100000 + dx - 1) / dx);
            xpos = (s16)(xpos + hud_shift_for(xpos, ypos, width, (int)full_dstheight, hud_shift));
        }
        // Widescreen: a sprite magnified at least 4x that spans the whole 4:3 width is a screen fill (Warriors
        // Rage's black chapter-card cover, 2 sprites of one tile at zoom 0x12 x 0x08): without this the stage
        // shows in the margins beside it. Full-screen pictures (portraits, title) aren't magnified like that.
        bool fill = false;
        if (g_spr_ext > 0 && dx <= 0x4000 && !checkerboard && !mosaic) {   // dx 0x10000 = 1:1
            const int width = (int)(((int64_t)(chainx + 1) * 0x100000 + dx - 1) / dx);
            fill = xpos <= g_visarea.min_x && xpos + width > g_visarea.max_x;
        }
        // Widescreen: positions have 10 bits, so a sprite moving off to the right comes back at -512 the moment it is
        // past column 511, though the right margin should still show it (WR's flags by the torii jumped away there).
        // One too far to the left to reach the left margin belongs on the right.
        if (g_spr_ext > 0 && !fill && xpos + 1024 <= g_visarea.max_x + g_spr_ext) {
            const int width = (int)(((int64_t)(chainx + 1) * 0x100000 + dx - 1) / dx);
            if (xpos + width <= g_visarea.min_x - g_spr_ext) xpos += 1024;
        }
        if (g_game.hide_sprite) {                         // the game's own filter (game.h hide_sprite)
            u32 first; u16 pal; u8 region;
            get_tile_details(chaini, (u16)currentsprite, 0, 0, (u8)chainx, (u8)chainy, false, false, first, pal, region);
            if (g_game.hide_sprite(first, chainx + 1, chainy + 1)) { currentsprite = nextsprite; continue; }
        }
        g_sprite_jobs.push_back({currentsprite, ypos, xpos, (int)full_dstheight, dx, dy, chainx, chainy, chaini,
                                 xflip, yflip, zval, blend, group, checkerboard, mosaic, fill});
        if (g_game.sprite_picture) {                      // a picture in its place (game.h sprite_picture)
            u32 first; u16 pal; u8 region;
            get_tile_details(chaini, (u16)currentsprite, 0, 0, (u8)chainx, (u8)chainy, false, false, first, pal, region);
            SpriteJob& j = g_sprite_jobs.back();
            const SpritePicture* p = g_game.sprite_picture(first, chainx + 1, chainy + 1, xpos, pal);
            if (p && sprite_art_shades(pal, region, j)) {
                if (!p->h) g_sprite_jobs.pop_back();
                else {
                    j.art = p;
                    if (!g_sprite_art_on) memset(m_sprite_art, 0, sizeof m_sprite_art);
                    g_sprite_art_on = true;
                }
            }
        }
        currentsprite = nextsprite;
    }
    g_sprite_pic_wide = false;
    if (g_spr_ext > 0 && g_game.stage_flag_ram) sprite_pictures_extend();
    run_lines(g_visarea.min_y, g_visarea.max_y, draw_sprites_line);
}

// Diagnostics (env SAMS_GFXEXPORT=dir): resource export. Every distinct sprite picture drawn (a chain of
// (chainx+1) x (chainy+1) characters, unzoomed and unflipped, in this frame's colours) is written once to
// dir/spr_<tile>_<pal>_<size>_<hash>.bmp (32-bit, alpha = 0 where colour 0); a brighter copy replaces it
// (pictures fade in). dir/sprites.txt lists frame, file, position, chain size, first tile, palette.
// SAMS_GFXEXPORT_LAYER=1 also writes the whole sprite layer of each frame (no tilemaps or 3D) to
// dir/layer_NNNNN.bmp when it differs from the last one written: text screens without the scenery.
void save_bmp32(const std::string& path, const u32* px, int w, int h) {
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return;
    const u32 img = (u32)(w * h * 4);
    u8 hd[54] = {'B', 'M'};
    auto put32 = [&](int at, u32 v) { memcpy(hd + at, &v, 4); };
    put32(2, 54 + img); put32(10, 54); put32(14, 40); put32(18, (u32)w); put32(22, (u32)-h);
    hd[26] = 1; hd[28] = 32; put32(34, img);
    fwrite(hd, 1, 54, f);
    fwrite(px, 1, img, f);
    fclose(f);
}

void export_sprite_pictures() {
    static const char* dir = getenv("SAMS_GFXEXPORT");
    if (!dir || !*dir) return;
    static const bool layer = getenv("SAMS_GFXEXPORT_LAYER") && atoi(getenv("SAMS_GFXEXPORT_LAYER"));
    static FILE* list = fopen((std::string(dir) + "/sprites.txt").c_str(), "a");
    static std::vector<std::pair<uint64_t, uint64_t>> seen;   // key, brightness
    static uint64_t last_layer_hash = 0;
    const u32 frame = hw_frame_number();
    static unsigned tm_kinds = 0;   // tilemap character layouts seen: bit (size << 1 | 8bpp)
    for (int tm = 0; tm < 4; tm++) {
        const u16 r = get_tileregs(tm);
        if (!((r >> 6) & 1)) continue;
        const unsigned kind = 1u << (((r >> 9) & 1) << 1 | ((r >> 10) & 1));
        if (!(tm_kinds & kind) && list)
            fprintf(list, "%u tilemap %d uses %s characters, %d bpp\n", frame, tm, (r >> 9) & 1 ? "16x16" : "8x8", (r >> 10) & 1 ? 8 : 4);
        tm_kinds |= kind;
    }
    std::vector<u32> px;
    for (const SpriteJob& j : g_sprite_jobs) {
        const int cols = j.chainx + 1, rows = j.chainy + 1, w = cols * 16, h = rows * 16;
        px.assign((size_t)w * h, 0);
        uint64_t key = 1469598103934665603ull, bright = 0;
        u32 tile0 = 0; u16 pal0 = 0; u8 region0 = 0;
        for (int ty = 0; ty < rows; ty++)
            for (int tx = 0; tx < cols; tx++) {
                u32 tileno; u16 pal; u8 region;
                get_tile_details(j.chaini, (u16)j.currentsprite, (u8)tx, (u8)ty, (u8)j.chainx, (u8)j.chainy, false, false,
                                 tileno, pal, region);
                if (!tx && !ty) { tile0 = tileno; pal0 = pal; region0 = region; }
                key = (key ^ (tileno | (uint64_t)pal << 20 | (uint64_t)region << 28)) * 1099511628211ull;
                const Gfx& g = g_gfx[region];
                const u32 code = tileno % g.elements, base = g.granularity * (pal % g.colors);
                for (int y = 0; y < 16; y++)
                    for (int x = 0; x < 16; x++) {
                        const u8 c = gfx_pixel(g, code, x, y);
                        if (!c) continue;
                        const u32 rgbv = pal_main[(base + c) & 0xfff] & 0xFFFFFF;
                        bright += (rgbv >> 16) + ((rgbv >> 8) & 255) + (rgbv & 255) + 1;
                        px[(size_t)(ty * 16 + y) * w + tx * 16 + x] = 0xFF000000u | rgbv;
                    }
            }
        if (!bright) continue;
        auto it = std::find_if(seen.begin(), seen.end(), [&](const std::pair<uint64_t, uint64_t>& s) { return s.first == key; });
        char name[96];
        snprintf(name, sizeof name, "spr_%05X_%02X_%dx%d_%08X.bmp", tile0, pal0, cols, rows, (u32)(key ^ (key >> 32)));
        if (it == seen.end()) {
            if (seen.size() >= 50000) continue;
            seen.push_back({key, bright});
            if (list) fprintf(list, "%u %s x=%d y=%d chain=%dx%d tile=%05X pal=%02X region=%d zoom=%X/%X\n", frame, name,
                              j.xpos, j.ystart, cols, rows, tile0, pal0, region0, (u32)j.dx >> 8, (u32)j.dy >> 8);
        } else if (bright > it->second) it->second = bright;
        else continue;
        save_bmp32(std::string(dir) + "/" + name, px.data(), w, h);
    }
    if (list) fflush(list);
    if (layer) {
        std::vector<u32> img((size_t)VIDEO_W * VIDEO_H, 0);
        uint64_t hsh = 1469598103934665603ull;
        for (int y = 0; y < VIDEO_H; y++)
            for (int x = 0; x < VIDEO_W; x++) {
                const u16 p = m_sprite_bitmap[y * WIDE_W + WIDE_M + x];
                if (!(p & 0x0fff)) continue;
                img[(size_t)y * VIDEO_W + x] = 0xFF000000u | (pal_main[p & 0x0fff] & 0xFFFFFF);
                hsh = (hsh ^ ((uint64_t)(y * VIDEO_W + x) << 32 | img[(size_t)y * VIDEO_W + x])) * 1099511628211ull;
            }
        if (hsh != last_layer_hash) {
            last_layer_hash = hsh;
            char name[64];
            snprintf(name, sizeof name, "/layer_%05u.bmp", frame);
            save_bmp32(std::string(dir) + name, img.data(), VIDEO_W, VIDEO_H);
        }
    }
}

void mixsprites_test(u16 priority, int y) {
    const u8 spriteblendtype = (m_tcram[0x4c / 4] >> 16) & 1;
    const u16* src = &m_sprite_bitmap[y * WIDE_W + WIDE_M];
    u32* dst = &g_draw[y * g_stride + g_xoff];
    for (int x = g_visarea.min_x - g_ext; x <= g_visarea.max_x + g_ext; x++) {
        const u16 srcpix = src[x];
        if ((srcpix & 0x0fff) && (srcpix & 0x7000) == priority) {
            if (g_sprite_art_on) if (const u32 art = m_sprite_art[y * WIDE_W + WIDE_M + x]) {
                plot(&dst[x], art & 0xFFFFFF, !(srcpix & 0x8000) ? 1 : spriteblendtype ? 3 : 2);
                continue;
            }
            if (srcpix & 0x8000) plot(&dst[x], pal_main[srcpix & 0x0fff], spriteblendtype ? 3 : 2);
            else plot(&dst[x], pal_main[srcpix & 0x0fff], 1);
        }
    }
}

// ---- 3D layer composite (MAME screen_update middle part) ----------------------------------
u32 m_fbscroll0() { return hw_phys_words(0x30000008)[0]; }

void draw_3d_layer() {
    if (g_debug_view == 1) return;            // the debug menu: no 3D behind it
    const u16 palbase = ((m_tcram[0x4c / 4] >> 16) & 1) ? 0x800 : 0x000;
    const int ysize = g_visarea.max_y - g_visarea.min_y;
    if (!ysize || (fbcontrol(0) & 0x01)) return;
    const int yinc = (512 << 16) / ysize;
    int xscroll = (m_fbscroll0() >> 21);
    if (xscroll & 0x400) xscroll -= 0x800;
    xscroll += 256;
    for (int y = g_visarea.min_y; y <= g_visarea.max_y; y++) {
        const int realy = ((y - g_visarea.min_y) * yinc) >> 16;
        const u16* src = &g_color_buffer_3d[(realy & 0x1ff) * 512];
        const u16* over = &g_blend_buffer_3d[(realy & 0x1ff) * 512];
        u32* dst = &g_bitmap[y * VIDEO_W + g_visarea.min_x];
        for (int x = g_visarea.min_x; x <= g_visarea.max_x; x++, dst++) {
            const int bx = ((g_visarea.min_x + x) + xscroll) & 0x1ff;
            const u16 srcpix = src[bx];
            if (srcpix & 0x07ff) {
                if (srcpix & 0x0800) *dst = alpha_blend_r32(*dst, pal_3d[(srcpix & 0xf7ff) | palbase], 0x80);
                else *dst = pal_3d[(srcpix & 0xf7ff) | palbase];
            }
            // a translucent 3D pixel over the 3D, or over the 2D picture where no 3D is drawn: 50% of each. A black
            // one adds nothing (WR's shadow meshes past the floor's edge; video3d.cpp).
            if (over[bx]) {
                const u32 c = pal_3d[(over[bx] & 0xf7ff) | palbase];
                if (c & 0x00ffffff) *dst = alpha_blend_r32(*dst, c, 0x80);
            }
        }
    }
}

// ---- whole frame (MAME screen_update) ----------------------------------------------------------
void update_visarea() {
    const u16 min_x = (m_tcram[1] & 0xffff0000) >> 16, min_y = m_tcram[1] & 0xffff;
    const u16 max_x = (m_tcram[2] & 0xffff0000) >> 16, max_y = m_tcram[2] & 0xffff;
    if (max_x == 0 || max_y == 0) { m_screen_dis = true; return; }
    m_screen_dis = false;
    g_visarea = {min_x, std::min<int>(min_x + max_x - 1, VIDEO_W - 1), min_y, std::min<int>(min_y + max_y - 1, VIDEO_H - 1)};
}

// ---- drawing lines in parallel -----------------------------------------------------------------
// Each screen line only reads shared state and writes its own line, so lines can be drawn on
// several CPU cores at once with exactly the same result.
class LinePool {
public:
    void run(int y0, int y1, const std::function<void(int)>& fn) {
        if (y1 < y0) return;
        start_workers();
        if (m_workers.empty()) { for (int y = y0; y <= y1; y++) fn(y); return; }
        {
            std::lock_guard<std::mutex> lk(m_mu);
            m_fn = &fn; m_next = y0; m_last = y1; m_busy = (int)m_workers.size(); m_gen++;
        }
        m_cv.notify_all();
        work();
        std::unique_lock<std::mutex> lk(m_mu);
        m_done_cv.wait(lk, [&] { return m_busy == 0; });
        m_fn = nullptr;
    }
    ~LinePool() {
        { std::lock_guard<std::mutex> lk(m_mu); m_quit = true; m_gen++; }
        m_cv.notify_all();
        for (auto& t : m_workers) t.join();
    }
private:
    void start_workers() {
        if (m_started) return;
        m_started = true;
        unsigned n = std::thread::hardware_concurrency();
        n = n > 1 ? std::min(n - 1, 7u) : 0;    // the calling thread works too
        for (unsigned i = 0; i < n; i++) m_workers.emplace_back([this] { loop(); });
    }
    void work() {
        for (;;) {
            const int y = m_next.fetch_add(1);
            if (y > m_last) break;
            (*m_fn)(y);
        }
    }
    void loop() {
        uint64_t seen = 0;
        for (;;) {
            {
                std::unique_lock<std::mutex> lk(m_mu);
                m_cv.wait(lk, [&] { return m_gen != seen; });
                seen = m_gen;
                if (m_quit) return;
            }
            work();
            std::lock_guard<std::mutex> lk(m_mu);
            if (--m_busy == 0) m_done_cv.notify_one();
        }
    }
    std::vector<std::thread> m_workers;
    std::mutex m_mu;
    std::condition_variable m_cv, m_done_cv;
    const std::function<void(int)>* m_fn = nullptr;
    std::atomic<int> m_next{0};
    int m_last = 0, m_busy = 0;
    uint64_t m_gen = 0;
    bool m_quit = false, m_started = false;
};
LinePool g_lines;
void run_lines(int y0, int y1, const std::function<void(int)>& fn) { g_lines.run(y0, y1, fn); }


// ---- the 2D picture several times as fine (the high-resolution renderer) ---------------------------------------------
// The hardware shows one texel per screen pixel, so what it magnifies, turns or moves by less than a pixel steps from one
// arcade pixel to the next. Its registers are finer than that (layers 16.16, sprite steps 8.16): the same layers and
// sprites, looked up at g_fine_k places per pixel each way. Only for frames with something that isn't one texel to one
// pixel; the arcade picture (g_bitmap) never uses this. Things drawn 1:1 come out exactly as they are otherwise.
int g_fine_wanted = 0, g_fine_ext_wanted = 0;      // how fine and how many columns each side (hd3d.cpp); 0 = not
bool g_fine_epx = false;                           // smoothed edges (Scale2x) in the lookup
int g_fine_k = 0, g_fine_ext = 0, g_fine_w = 0;    // this frame's; 0 = none
std::vector<u32> g_below_f, g_over_f, g_sprart_f;
std::vector<u16> g_spr_f, g_sprz_f;
u8 g_spr_has[VIDEO_H * 8];                         // the sprite priorities there are on a line: a bit each

// Scale2x: what the quarter of a texel (right, low) shows, from the texel and its four neighbours.
struct Epx {                                        // (keeps the pixel and its four neighbours: a line goes through each once)
    int x = -99999, y = -99999; u16 p = 0, a = 0, b = 0, c = 0, d = 0;
    template <class At> inline u16 operator()(At& at, int nx, int ny, bool right, bool low) {
        if (nx != x || ny != y) {
            if (ny == y && nx == x + 1) { c = p; p = b; b = at(nx + 1, ny); }
            else if (ny == y && nx == x - 1) { b = p; p = c; c = at(nx - 1, ny); }
            else { p = at(nx, ny); b = at(nx + 1, ny); c = at(nx - 1, ny); }
            a = at(nx, ny - 1); d = at(nx, ny + 1);
            x = nx; y = ny;
        }
        if (!right && !low) return c == a && c != d && a != b ? a : p;
        if (right && !low) return a == b && a != c && b != d ? b : p;
        if (!right) return d == c && d != b && c != a ? c : p;
        return b == d && b != a && d != c ? d : p;
    }
};

void fine_tilemap_part(int tm, const TilemapKind& k, int Y, int x0, int x1, bool wrap, int format, int mosaic, int splitside, u32* row) {
    const int K = g_fine_k, y = Y / K, sub = Y % K, line = y - y % (mosaic + 1);
    RozLine a = roz_line(tm, line, splitside);
    // the map's place at column x + s/K: base + x * step + s * step / K
    int64_t bx = (s32)(a.startx + (u32)line * (u32)a.incyx), by = (s32)(a.starty + (u32)line * (u32)a.incyy);
    int64_t ix = a.incxx, iy = a.incxy;
    if (!mosaic && sub) {
        if (!a.per_line) { bx += (int64_t)a.incyx * sub / K; by += (int64_t)a.incyy * sub / K; }
        else if (y < g_visarea.max_y) {            // a floor: between this line's and the next's, where they go on from each other
            const RozLine n = roz_line(tm, line + 1, splitside);
            const int64_t nx = (s32)(n.startx + (u32)(line + 1) * (u32)n.incyx), ny = (s32)(n.starty + (u32)(line + 1) * (u32)n.incyy);
            const int64_t reach = 48ll << 16;
            if (std::llabs(nx - bx) < reach && std::llabs(ny - by) < reach && std::llabs(nx + 511ll * n.incxx - bx - 511 * ix) < reach && std::llabs(ny + 511ll * n.incxy - by - 511 * iy) < reach) {
                bx += (nx - bx) * sub / K; by += (ny - by) * sub / K; ix += (n.incxx - ix) * sub / K; iy += (n.incxy - iy) * sub / K;
            }
        }
    }
    const u32* clut = tilemap_clut(tm);
    const u32 width = k.cols * k.tile_w, height = k.rows * k.tile_h, xmask = width - 1, ymask = height - 1;
    const bool extend = (g_extend_mask >> tm) & 1;
    const int strip = std::max(1, g_extend_strip[tm]);
    const LayerPicture* pic = g_layer_pic[tm].ext ? &g_layer_pic[tm] : nullptr;
    const int fade = clut == pal_fade0 ? 1 : clut == pal_fade1 ? 2 : 0;
    TileCache tc, tn; Epx epx;
    u32 last_x = ~0u, last_y = ~0u; u16 last_pen = 0;
    auto pen_at = [&](int px, int py) -> u16 {     // 0: nothing there
        if (wrap) { px &= (int)xmask; py &= (int)ymask; }
        else if (px < 0 || py < 0 || px >= (int)width || py >= (int)height) return 0;
        u16 pen; return tilemap_pixel(tm, k, (u32)px, (u32)py, pen, px >> 3 == (int)last_x >> 3 && py >> 3 == (int)last_y >> 3 ? tc : tn) ? pen : (u16)0;
    };
    int64_t px_in[8], py_in[8]; for (int q = 0; q < K; q++) { px_in[q] = ix * q / K; py_in[q] = iy * q / K; }
    u32* dest = row + (size_t)(x0 + g_fine_ext) * K;
    for (int x = x0; x <= x1; x++) for (int s = 0; s < K; s++, dest++) {
        int xs = x, ss = mosaic ? 0 : s;
        if (mosaic) xs = x >= 0 ? x - x % (mosaic + 1) : x;
        if (extend && (x < 0 || x >= VIDEO_W)) {
            const int d = x < 0 ? -x - 1 : x - VIDEO_W, q = d % (2 * strip); const bool back = q < strip; const int in = back ? q : 2 * strip - 1 - q;
            xs = x < 0 ? in : VIDEO_W - 1 - in; ss = back ? K - 1 - s : s;
        }
        const u32 cx = (u32)(bx + ix * xs + px_in[ss]), cy = (u32)(by + iy * xs + py_in[ss]);
        if (pic) {                                 // (as tilemap_draw_roz_core_line)
            int mx = ((int)cx >> 16) - pic->px, my = ((int)cy >> 16) - pic->py;
            if (wrap) { const int m0 = PIC_M - pic->left; mx = ((mx + m0) & (int)xmask) - m0; my &= (int)ymask; }
            const int side = mx < pic->left ? 0 : 1, past = mx < pic->left ? pic->left - 1 - mx : mx - pic->right;
            if (past >= 0 && past < PIC_M && my >= 0 && my < pic->ext->h && ((pic->ext->sides >> side) & 1)) {
                bool own = false;
                if (x >= 0 && x < VIDEO_W) own = pen_at((int)(cx >> 16), (int)(cy >> 16)) != 0;
                if (!own) {
                    const size_t at = (size_t)my * PIC_M + past; const u32 src = pic->ext->src[side][at]; const u16 pen = pic->pens[(size_t)(src >> 16) * PIC_W + (src & 0xFFFF)];
                    if (pen) plot(dest, relit_colour(pen, &pic->ext->gain[side][at * 3], pic->scale, fade, pic->lift), format);
                    continue;
                }
            }
        }
        const u32 px = cx >> 16, py = cy >> 16;
        u16 pen;
        if (g_fine_epx) pen = epx(pen_at, (int)px, (int)py, cx >> 15 & 1, cy >> 15 & 1);
        else {
            if (px != last_x || py != last_y) { last_pen = pen_at((int)px, (int)py); last_x = px; last_y = py; }
            pen = last_pen;
        }
        if (pen) plot(dest, clut[pen], format);
    }
}

void fine_tilemap(int tm, int Y, u32* row) {
    const int dims = (m_videoregs[0x00] & 0x03000000) >> 24, mosaic = get_tileregs(tm) >> 12;
    const u16 regs = get_tileregs(tm);
    static const int hide = getenv("BURIKI_HIDE_TM") ? atoi(getenv("BURIKI_HIDE_TM")) : 0;
    if (!(regs >> 6 & 1) || ((hide | g_extra_hide) >> tm & 1) || (g_debug_view && tm != 0)) return;
    const bool big = regs >> 9 & 1, wrap = regs >> 8 & 1;
    const TilemapKind& k = dims == 0 ? (big ? TM_16x16 : TM_8x8) : (big ? TM_16x16_ALT : TM_8x8);
    int x0 = -g_fine_ext, x1 = VIDEO_W - 1 + g_fine_ext;
    if (g_fine_ext > 0 && g_pic_wide) { if (g_margin_hide[tm] & 1) x0 = 0; if (g_margin_hide[tm] & 2) x1 = VIDEO_W - 1; }
    if (m_videoregs[0x00] & 1) {
        fine_tilemap_part(tm, k, Y, 256, x1, wrap, get_blend_mode(tm), mosaic, 1, row);
        fine_tilemap_part(tm, k, Y, x0, 255, wrap, get_blend_mode(tm), mosaic, 2, row);
    } else fine_tilemap_part(tm, k, Y, x0, x1, wrap, get_blend_mode(tm), mosaic, 0, row);
}

void fine_sprites_line(int Y) {
    const int K = g_fine_k, y = Y / K, W = g_fine_w, left = -g_fine_ext * K, right = (VIDEO_W + g_fine_ext) * K;
    u16* bm = &g_spr_f[(size_t)Y * W + g_fine_ext * K]; u16* zb = &g_sprz_f[(size_t)Y * W + g_fine_ext * K]; u32* art = g_sprite_art_on ? &g_sprart_f[(size_t)Y * W + g_fine_ext * K] : nullptr;
    memset(bm + left, 0, W * sizeof(u16)); if (art) memset(art + left, 0, W * sizeof(u32));
    std::fill(zb + left, zb + right, (u16)(g_sprite_zsort ? 0x0000 : 0x07ff));
    g_spr_has[Y] = 0;
    for (const SpriteJob& j : g_sprite_jobs) {
        const int fy = Y - j.ystart * K;
        if (fy < 0 || (!j.art && fy >= j.height * K)) continue;
        const u16 flags = (u16)((j.blend ? 0x8000 : 0) | j.group);
        g_spr_has[Y] |= (u8)(1 << (j.group >> 12 & 7));
        auto front = [&](int X) { return g_sprite_zsort ? j.zval >= zb[X] : j.zval < zb[X]; };
        if (j.ext) {
            const int r = j.ext_row + fy / K;
            if (r < 0 || r >= j.ext->h) continue;
            for (int side = 0; side < 2; side++) for (int c = 0; c < g_fine_ext && c < PIC_M && (j.ext->sides >> side & 1); c++) {
                const size_t at = (size_t)r * PIC_M + c; const u32 s = j.ext->src[side][at]; const u16 pen = j.ext_pens[(size_t)(s >> 16) * PIC_W + (s & 0xFFFF)];
                if (!pen) continue;
                const u32 colour = 0xFF000000u | relit_colour(pen, &j.ext->gain[side][at * 3], j.ext_scale, 0, j.ext_lift);
                for (int q = 0, X = (side ? VIDEO_W + c : -1 - c) * K; q < K; q++, X++) if (front(X)) { zb[X] = j.zval; bm[X] = (u16)(flags | 1); art[X] = colour; }
            }
            continue;
        }
        const int pw = j.art ? j.art->w : (j.chainx + 1) * 16, ph = j.art ? j.art->h : (j.chainy + 1) * 16;
        const int width = (int)(((int64_t)pw * 0x10000 + j.dx - 1) / j.dx);
        // (the last pixel's rest shows the last texel: pieces of one picture are placed whole pixels apart)
        int sy2 = j.mosaic ? (int)((int64_t)(fy / K - fy / K % (j.mosaic + 1)) * j.dy >> 15) : (int)((int64_t)fy * j.dy / K >> 15);
        if (j.art && sy2 >> 1 >= ph) continue;
        sy2 = std::min(sy2, ph * 2 - 1);
        const int sy = sy2 >> 1;
        const int a = j.fill ? left : std::max(j.xpos * K, left), b = j.fill ? right : std::min((j.xpos + width) * K, right);
        if (a >= b) continue;
        int tile_at = -1; const Gfx* g = nullptr; u32 code = 0, base = 0;
        auto pen_at = [&](int sx, int r) -> u16 {
            if (sx < 0 || r < 0 || sx >= pw || r >= ph) return 0;
            const int t = (r >> 4) * 16 + (sx >> 4);
            if (t != tile_at) {
                tile_at = t; u32 no; u16 pal; u8 region;
                get_tile_details(j.chaini, (u16)j.currentsprite, (u8)(sx >> 4), (u8)(r >> 4), (u8)j.chainx, (u8)j.chainy, j.xflip, j.yflip, no, pal, region);
                g = &g_gfx[region]; code = no % g->elements; base = g->granularity * (pal % g->colors);
            }
            const u8 p = gfx_pixel(*g, code, j.xflip ? 15 - (sx & 15) : sx & 15, j.yflip ? 15 - (r & 15) : r & 15);
            return p ? (u16)(base + p) : (u16)0;
        };
        const u32* line = j.art ? &j.art->px[(size_t)(j.yflip ? ph - 1 - sy : sy) * pw] : nullptr;
        int last = -1; u16 pen = 0; Epx epx;
        int64_t in[8]; for (int q = 0; q < K; q++) in[q] = (int64_t)q * j.dx / K;
        int fx = a - j.xpos * K - 1, n = fx >= 0 ? fx / K : -((K - 1 - fx) / K), q = fx - n * K;
        for (int X = a; X < b; X++) {
            fx++; if (++q == K) { q = 0; n++; }
            if (!front(X)) continue;
            int sx2;
            if (j.mosaic) { sx2 = (int)((int64_t)(n - n % (j.mosaic + 1)) * j.dx >> 15); }
            else sx2 = (int)(((int64_t)n * j.dx + in[q]) >> 15);
            sx2 = std::clamp(sx2, 0, pw * 2 - 1);
            const int sx = sx2 >> 1;
            if (j.checkerboard && ((n ^ y) & 1)) continue;
            if (line) {
                const u32 c = line[j.xflip ? pw - 1 - sx : sx];
                if (c < 0x80000000u) continue;
                auto shade = [&](int q, int v) { return (u32)(j.art_lo[q] + v * (j.art_hi[q] - j.art_lo[q]) / 255); };
                zb[X] = j.zval;
                if (j.art->indexed) { bm[X] = (u16)(flags | (j.art_base + (c & 255))); art[X] = 0; }
                else { bm[X] = (u16)(flags | 1); art[X] = 0xFF000000u | shade(0, c >> 16 & 255) << 16 | shade(1, c >> 8 & 255) << 8 | shade(2, c & 255); }
                continue;
            }
            if (g_fine_epx) pen = epx(pen_at, sx, sy, sx2 & 1, sy2 & 1);
            else if (sx != last) { pen = pen_at(sx, sy); last = sx; }
            if (!(pen & 0x0fff) || (!pen)) continue;
            zb[X] = j.zval; bm[X] = (u16)(flags | pen); if (art) art[X] = 0;
        }
    }
}

void fine_mix_sprites(u16 priority, int Y, u32* row) {
    if (!(g_spr_has[Y] >> (priority >> 12 & 7) & 1)) return;
    const int blended = (m_tcram[0x4c / 4] >> 16) & 1 ? 3 : 2;
    const u16* src = &g_spr_f[(size_t)Y * g_fine_w]; const u32* art = g_sprite_art_on ? &g_sprart_f[(size_t)Y * g_fine_w] : nullptr;
    for (int x = 0; x < g_fine_w; x++) {
        const u16 p = src[x];
        if (!(p & 0x0fff) || (p & 0x7000) != priority) continue;
        plot(row + x, art && art[x] ? art[x] & 0xFFFFFF : pal_main[p & 0x0fff], p & 0x8000 ? blended : 1);
    }
}

// Whether anything on screen isn't one texel to one pixel.
bool fine_needed() {
    for (const SpriteJob& j : g_sprite_jobs)
        if (!j.fill && !j.ext && (j.dx != 0x10000 || j.dy != 0x10000) && j.xpos < VIDEO_W + g_fine_ext_wanted && j.ystart <= g_visarea.max_y) return true;
    if (m_videoregs[0x00] & 0x00010000) return false;
    for (int tm = 0; tm < 4; tm++) {
        if (!(get_tileregs(tm) >> 6 & 1)) continue;
        for (int y : {g_visarea.min_y, (g_visarea.min_y + g_visarea.max_y) / 2}) {
            const RozLine r = roz_line(tm, y, m_videoregs[0x00] & 1 ? 1 : 0);
            // (a hair from 1:1, by the registers' rounding, is 1:1)
            auto off = [](int v, int to) { return std::abs(v - to) > 4; };
            if (r.per_line || off(r.incxx, 0x10000) || off(r.incyy, 0x10000) || off(r.incxy, 0) || off(r.incyx, 0) || (r.startx & 0xF000) || (r.starty & 0xF000)) return true;
        }
    }
    return false;
}

// The two layers for the high-resolution renderer, this much finer. (g_sprite_jobs: those of the picture's front layer.)
void draw_fine(u32 backdrop) {
    struct Clock {                                 // diagnostics (SAMS_FINELOG=1): the time taken, or 0 for a frame that needs none
        std::chrono::steady_clock::time_point t = std::chrono::steady_clock::now();
        ~Clock() { static const bool log = getenv("SAMS_FINELOG") != nullptr; if (log && g_fine_wanted) fprintf(stderr, "[fine] %u x%d margin %d us %lld\n", hw_frame_number(), g_fine_k, g_fine_ext, g_fine_k ? (long long)std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t).count() : 0ll); }
    } clock;
    g_fine_k = 0;
    if (!g_fine_wanted || g_visarea.min_x != 0 || g_visarea.max_x != VIDEO_W - 1 || !fine_needed()) return;
    g_fine_k = g_fine_wanted; g_fine_ext = g_spr_ext ? std::min(g_fine_ext_wanted, WIDE_M) : 0; g_fine_w = (VIDEO_W + 2 * g_fine_ext) * g_fine_k;
    const size_t n = (size_t)g_fine_w * VIDEO_H * g_fine_k;
    if (g_spr_f.size() < n) { g_spr_f.resize(n); g_sprz_f.resize(n); g_below_f.resize(n); g_over_f.resize(n); }
    if (g_sprite_art_on && g_sprart_f.size() < n) g_sprart_f.resize(n);
    auto layers = [](int Y, int from, int to, u32* row) {
        for (int i = from; i >= to; i--) {
            for (int j = 0; j < 4; j++) if ((get_tileregs(j) & 0x1f) == i) fine_tilemap(j, Y, row);
            if ((i & 3) == 0) fine_mix_sprites((u16)((i / 4) << 12), Y, row);
        }
    };
    auto each = [&](const std::function<void(int)>& fn) {
        // (a few lines a turn: the lines are many and short)
        g_lines.run(0, VIDEO_H - 1, [&](int y) { for (int q = 0; q < g_fine_k; q++) fn(y * g_fine_k + q); });
    };
    each([&](int Y) {
        u32* row = &g_below_f[(size_t)Y * g_fine_w];
        std::fill(row, row + g_fine_w, backdrop);
        fine_sprites_line(Y);
        if (Y / g_fine_k >= g_visarea.min_y && Y / g_fine_k <= g_visarea.max_y) layers(Y, 0x1f, 0x10, row);
    });
    g_over_mode = true;
    each([&](int Y) {
        u32* row = &g_over_f[(size_t)Y * g_fine_w];
        memset(row, 0, g_fine_w * sizeof(u32));
        if (Y / g_fine_k >= g_visarea.min_y && Y / g_fine_k <= g_visarea.max_y) layers(Y, 0x0f, 0x00, row);
    });
    g_over_mode = false;
}

void draw_back_line(int y) {
    for (int i = 0x1f; i >= 0x10; i--) {
        for (int j = 0; j < 4; j++) if ((get_tileregs(j) & 0x1f) == i) draw_tilemap(j, y);
        if ((i & 3) == 0) mixsprites_test((u16)((i / 4) << 12), y);
    }
}

void draw_front_line(int y) {
    for (int i = 0x0f; i >= 0x00; i--) {
        for (int j = 0; j < 4; j++) if ((get_tileregs(j) & 0x1f) == i) draw_tilemap(j, y);
        if ((i & 3) == 0) mixsprites_test((u16)((i / 4) << 12), y);
    }
}

void draw_front_layers() { g_lines.run(g_visarea.min_y, g_visarea.max_y, draw_front_line); }

// Draw into one of the wide layers / back into the normal picture.
void draw_to_wide(u32* buf) { g_draw = buf; g_stride = WIDE_W; g_xoff = WIDE_M; g_ext = WIDE_M; }
void draw_to_picture() { g_draw = g_bitmap; g_stride = VIDEO_W; g_xoff = 0; g_ext = 0; g_over_mode = false; }

void screen_update(bool split) {
    if (g_hide_next) { g_extra_hide = g_hide_next; g_hide_next = 0; }
    struct Unhide { ~Unhide() { g_extra_hide = 0; } } unhide;
    g_layers_ok = false; g_fine_k = 0;
    g_debug_view = g_game.debug_view ? g_game.debug_view() : 0;
    update_visarea();
    update_all_palettes();
    u32 fill = (fbcontrol(0) & 0x01) ? pal_main[0] : BLACK;
    if (g_backdrop_override >= 0) fill = (u32)g_backdrop_override;   // the debug menu's background (fe_menu_host)
    for (auto& p : g_bitmap) p = fill;
    if (m_screen_dis) return;

    // Widescreen layers: only when the picture uses the whole screen width.
    const bool wide = split && g_wide_wanted && g_visarea.min_x == 0 && g_visarea.max_x == VIDEO_W - 1;
    g_layers_wide = wide;
    g_spr_ext = wide ? WIDE_M : 0;
    // An arena scene: a perspective floor (an enabled tilemap in line mode) that isn't faded to
    // black. (On the style-intro screens the arena is there but blacked out, and the opponent
    // waits just off screen: those keep the arcade shape.)
    g_arena = false;
    if (g_game.stage_flag_ram) {
        // Games with a stage flag in RAM (game.h). It drops to 0 for a few frames between rounds; stay wide
        // until it has been 0 for half a second, so the picture doesn't jump to 4:3 and back.
        // It must also have been set for stage_flag_settle frames first (Warriors Rage's flips on for a frame
        // or two on its game-over screen).
        static int zero_frames = 1000, on_frames = 0;
        static bool wide_now = false;
        const uint8_t* ram = (const uint8_t*)hw_phys_words(0);
        const bool on = ram[(g_game.stage_flag_ram & 0x00FFFFFFu) ^ 3] != 0;
        zero_frames = on ? 0 : std::min(zero_frames + 1, 1000);
        on_frames = on ? std::min(on_frames + 1, 1000) : 0;
        if (on_frames > g_game.stage_flag_settle) wide_now = true;
        if (zero_frames >= (g_game.stage_flag_off ? g_game.stage_flag_off : 30)) wide_now = false;
        // The flag isn't the whole story in SS64: it stays 0 after a fight moves to another area of the stage and
        // can drop to 0 early in a fight (2 then 0 in a second battle), so the picture went 4:3 mid-fight. A frame
        // in which the game ran its stage-drawing loop (video_stage_drawn, games/sams64.cpp) is a stage scene too;
        // 10 frames' grace covers the KO slow motion, which draws the stage every 4th frame. NOTES.md, "Widescreen".
        const bool stage = g_stage_drawn_frame && hw_frame_number() - g_stage_drawn_frame <= 10;
        g_arena = wide_now || stage;
        static const bool wlog = getenv("SAMS_WIDE_LOG") != nullptr;   // diagnostics (with hd3d.cpp's)
        if (wlog) {
            static int last_v = -1, last_s = -1;
            const int v = ram[(g_game.stage_flag_ram & 0x00FFFFFFu) ^ 3];
            if (v != last_v || (int)stage != last_s)
                fprintf(stderr, "[wide] frame %u: stage flag %d, stage drawn %d\n", hw_frame_number(), v, (int)stage);
            last_v = v; last_s = stage;
        }
    } else
    for (int j = 0; j < 4; j++) {
        const u16 r = get_tileregs(j);
        if (!((r >> 6) & 1) || ((r >> 11) & 1) || (m_videoregs[0x00] & 0x00010000)) continue;
        const u32* clut = tilemap_clut(j);
        for (int i = 0; i < 0x1000 && !g_arena; i++) if (clut[i]) g_arena = true;
    }

    // Flat screens shown wide (GameInfo::wide_screens): which enabled layers are one of the listed pictures.
    g_extend_mask = 0;
    g_pic_wide = false;
    for (auto& p : g_layer_pic) p = {};
    if (g_wide_wanted && g_game.n_wide_screens > 0) {
        uint64_t hash[4] = {};
        bool on[4] = {};
        update_pal_mods();
        for (int tm = 0; tm < 4; tm++) {
            if (!((get_tileregs(tm) >> 6) & 1)) continue;
            on[tm] = true;
            uint64_t h = 0xcbf29ce484222325ull;
            const u32* w = &m_videoram[tm << 14];
            for (int i = 0; i < 0x4000; i++) h = (h ^ w[i]) * 0x100000001b3ull;
            hash[tm] = h;
        }
        // Primary entries first (they decide, and say which groups' helpers apply), then the helpers.
        bool primary = false;
        uint32_t groups = 0;
        u8 mask = 0;
        for (int pass = 0; pass < 2; pass++)
            for (int i = 0; i < g_game.n_wide_screens; i++) {
                const WideScreen& e = g_game.wide_screens[i];
                if (e.primary != (pass == 0) || e.layer < 0 || e.layer > 3 || !on[e.layer]) continue;
                if (!(e.hash == hash[e.layer] || (!e.primary && !e.hash))) continue;
                if (!e.primary && e.group && !((groups >> (e.group & 31)) & 1)) continue;
                mask |= (u8)(1 << e.layer); g_extend_strip[e.layer] = e.strip;
                if (e.primary) { primary = true; groups |= 1u << (e.group & 31); }
            }
        // A helper that matches any content (hash 0) stays on, as if its screen's primary still matched, while its
        // layer shows what it showed when the primary last matched: SS64's Issen empties its paper layer (the
        // primary) halfway through, while the victim's picture (the helper) stays up.
        static uint64_t kept_hash[4];
        static u8 kept = 0;
        const u8 any_helpers = [&] {
            u8 m = 0;
            for (int i = 0; i < g_game.n_wide_screens; i++) {
                const WideScreen& e = g_game.wide_screens[i];
                if (!e.primary && !e.hash && e.layer >= 0 && e.layer < 4) m |= (u8)(1 << e.layer);
            }
            return m;
        }();
        if (primary) {
            kept = mask & any_helpers;
            for (int tm = 0; tm < 4; tm++) kept_hash[tm] = hash[tm];
        } else if (kept) {
            for (int tm = 0; tm < 4; tm++)
                if (((kept >> tm) & 1) && (!on[tm] || hash[tm] != kept_hash[tm])) kept = 0;
            if (kept) { mask = kept; primary = true; }
        }
        if (primary) g_extend_mask = mask;      // helper entries alone never make a screen wide
        if (wide) find_layer_pictures(hash, on);
    }

    draw_sprites_buffer();
    export_sprite_pictures();
    if ((m_tcram[0x24 / 4] >> 17) & 1) return;

    if (wide) {
        // The back layers once, wide; the normal picture starts as their middle 512 columns.
        for (auto& p : g_below_w) p = fill;
        draw_to_wide(g_below_w);
        g_lines.run(g_visarea.min_y, g_visarea.max_y, draw_back_line);
        draw_to_picture();
        for (int y = 0; y < VIDEO_H; y++) memcpy(&g_bitmap[y * VIDEO_W], &g_below_w[y * WIDE_W + WIDE_M], VIDEO_W * sizeof(u32));
        draw_3d_layer();
        draw_front_layers();
        // HUD at the screen edges: the sprites once more, with the fight display's side parts moved
        // out, for the wide front layer only (the normal picture above is finished and untouched).
        if (g_hud_shift_wanted > 0 && g_arena) draw_sprites_buffer(std::min(g_hud_shift_wanted, WIDE_M));
        memset(g_over_w, 0, sizeof(g_over_w));
        draw_to_wide(g_over_w); g_over_mode = true;
        draw_front_layers();
        draw_to_picture();
        draw_fine(fill);
        g_layers_ok = true;
        return;
    }

    g_lines.run(g_visarea.min_y, g_visarea.max_y, draw_back_line);
    if (split) memcpy(g_below, g_bitmap, sizeof(g_below));
    draw_3d_layer();
    draw_front_layers();

    if (split) {
        // Same front layers again, into the separate layer for the high-resolution compositor.
        memset(g_over, 0, sizeof(g_over));
        g_draw = g_over; g_over_mode = true;
        draw_front_layers();
        g_draw = g_bitmap; g_over_mode = false;
        draw_fine(fill);
        g_layers_ok = true;
    }
}

// ---- output: frame dumps (the window, Direct3D and the menu are in frontend/) ----------------------------------------------------------
void save_bmp(const std::string& path) {
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) { fprintf(stderr, "[video] can't write %s\n", path.c_str()); return; }
    const u32 img = VIDEO_W * VIDEO_H * 4;
    u8 h[54] = {'B', 'M'};
    auto put32 = [&](int at, u32 v) { memcpy(h + at, &v, 4); };
    put32(2, 54 + img); put32(10, 54); put32(14, 40); put32(18, VIDEO_W); put32(22, (u32)-VIDEO_H);
    h[26] = 1; h[28] = 32; put32(34, img);
    fwrite(h, 1, 54, f);
    fwrite(g_bitmap, 1, img, f);
    fclose(f);
}


} // namespace

uint16_t g_color_buffer_3d[512 * 512];
const uint32_t* video_framebuffer() { return g_bitmap; }

// Assemble a picture from blocks of 16x16 8bpp sprite tiles, the way the sprite hardware draws a
// chained sprite without per-tile entries (tile = first + column + row * columns). Pixels are
// 0xAARRGGBB; colour 0 is transparent. Used for the menu art (menu_art.cpp).
bool video_build_sprite_picture(const SpritePiece* pieces, int count, const uint32_t* pal256,
                                std::vector<uint32_t>& out, int& w, int& h) {
    if (count <= 0 || g_sprtile.empty()) return false;
    int minx = 1 << 30, miny = 1 << 30, maxx = -(1 << 30), maxy = -(1 << 30);
    for (int i = 0; i < count; i++) {
        minx = std::min(minx, pieces[i].x); miny = std::min(miny, pieces[i].y);
        maxx = std::max(maxx, pieces[i].x + pieces[i].cols * 16); maxy = std::max(maxy, pieces[i].y + pieces[i].rows * 16);
    }
    w = maxx - minx; h = maxy - miny;
    if (w <= 0 || h <= 0 || w > 4096 || h > 4096) return false;
    out.assign((size_t)w * h, 0);
    const Gfx& g = g_gfx[5];   // 16x16, 8 bits per pixel
    for (int i = 0; i < count; i++) {
        const SpritePiece& p = pieces[i];
        const u32 first = (p.raw_tile & 0x7ffff) >> 1;   // MAME get_tile_details, 8bpp
        for (int ty = 0; ty < p.rows; ty++)
            for (int tx = 0; tx < p.cols; tx++) {
                const u32 code = (first + tx + ty * p.cols) % g.elements;
                for (int y = 0; y < 16; y++)
                    for (int x = 0; x < 16; x++) {
                        const u8 c = gfx_pixel(g, code, x, y);
                        if (!c) continue;
                        const int ox = p.x - minx + tx * 16 + x, oy = p.y - miny + ty * 16 + y;
                        out[(size_t)oy * w + ox] = 0xFF000000u | (pal256[c] & 0xFFFFFFu);
                    }
            }
    }
    return true;
}

extern "C" void video_init(const char* rom_dir) {
    // The game's tile and sprite ROMs (game.h): MAME ROM_LOAD16_BYTE / ROM_LOAD32_BYTE.
    std::string d = std::string(rom_dir) + "/" + g_game.rom_folder + "/";
    g_scrtile.assign(g_game.scrtile_size, 0);
    for (const GameRom& r : g_game.scrtile)
        if (r.file) load_interleaved(g_scrtile, d + r.file, r.offset, 2);
    hng64_reorder(g_scrtile);

    g_sprtile.assign(g_game.sprtile_size, 0);
    for (const GameRom& r : g_game.sprtile)
        if (r.file) load_interleaved(g_sprtile, d + r.file, r.offset, 4);

    auto mk = [](const std::vector<u8>& r, const Layout& l, u32 gran, u32 colors) {
        return Gfx{r.data(), &l, (u32)((uint64_t)r.size() * 8 / l.charinc), gran, colors};
    };
    g_gfx[0] = mk(g_scrtile, hng64_8x8x4_tilelayout, 16, 0x100);
    g_gfx[1] = mk(g_scrtile, hng64_8x8x8_tilelayout, 256, 0x10);
    g_gfx[2] = mk(g_scrtile, hng64_16x16x4_tilelayout, 16, 0x100);
    g_gfx[3] = mk(g_scrtile, hng64_16x16x8_tilelayout, 256, 0x10);
    g_gfx[4] = mk(g_sprtile, hng64_16x16x4_spritelayout, 16, 0x100);
    g_gfx[5] = mk(g_sprtile, hng64_16x16x8_spritelayout, 256, 0x10);

    m_videoram = hw_phys_words(0x20100000);
    m_videoregs = hw_phys_words(0x20190000);
    m_tcram = hw_phys_words(0x20208000);
    m_paletteram = hw_phys_words(0x20200000);
    m_spriteram = hw_phys_words(0x20000000);
    m_spriteregs = hw_phys_words(0x20010000);

    video3d_init(rom_dir);

    if (!g_video_cfg.headless) { fe_window_open(); hd3d_install(); }
    fprintf(stderr, "[video] graphics ROMs loaded, %s\n", g_video_cfg.headless ? "headless" : "window open");
}

uint32_t g_paldump_until = 0, g_paldump_step = 2;   // SAMS_PALDUMP_TRIGGER (set in hw.cpp access_read)

// Frame lists of the dump switches: frame numbers, or "*N" for every Nth frame (a list entry *N is stored as
// 0x80000000 | N), for long captures played by hand.
static bool frame_listed(const std::vector<uint32_t>& v, uint32_t f) {
    for (uint32_t x : v) {
        if (x & 0x80000000u) { if (f % (x & 0x7FFFFFFFu) == 0) return true; }
        else if (x == f) return true;
    }
    return false;
}
static uint32_t frame_entry(const std::string& t) {
    return t.size() > 1 && t[0] == '*' ? 0x80000000u | (uint32_t)std::max(1, atoi(t.c_str() + 1)) : (uint32_t)atoi(t.c_str());
}

// Diagnostics (env BURIKI_SPRITES=frame,frame,...): dump the sprite list and sprite registers
// on those frames, to find which sprites make up a picture.
// Diagnostics (env SAMS_PALDUMP=dir:frame,frame,...): write palette RAM (0x20200000, 16 KB) as
// big-endian words to dir/pal_NNNNN.bin on those frames, the same layout as MAME's (work/mame*/snap.lua).
// SAMS_PALDUMP_NOVRAM=1 leaves out the tilemap RAM dumps (512 KB each).
void dump_palette() {
    static std::string dir;
    static std::vector<uint32_t> frames = [] {
        std::vector<uint32_t> v;
        if (const char* e = getenv("SAMS_PALDUMP")) {
            std::string s = e;
            const size_t colon = s.rfind(':');
            dir = s.substr(0, colon);
            for (size_t p = colon + 1; p < s.size();) {
                size_t c = s.find(',', p); if (c == std::string::npos) c = s.size();
                v.push_back(frame_entry(s.substr(p, c - p))); p = c + 1;
            }
        }
        return v;
    }();
    const uint32_t f = hw_frame_number();
    const bool triggered = f <= g_paldump_until && f % g_paldump_step == 0;   // SAMS_PALDUMP_TRIGGER
    if (!triggered && !frame_listed(frames, f)) return;
    char name[32];
    snprintf(name, sizeof name, "/pal_%05u.bin", f);
    if (FILE* out = fopen((dir + name).c_str(), "wb")) {
        for (int i = 0; i < 0x1000; i++) {
            const u32 w = m_paletteram[i];
            const u8 be[4] = {(u8)(w >> 24), (u8)(w >> 16), (u8)(w >> 8), (u8)w};
            fwrite(be, 1, 4, out);
        }
        fclose(out);
    }
    // Also the tilemap RAM (0x20100000, 512 KB) and video registers (0x20190000, 256 bytes), big-endian
    // words, to read which characters a text screen is made of.
    static const bool no_vram = getenv("SAMS_PALDUMP_NOVRAM") != nullptr;
    if (no_vram && !triggered) return;
    snprintf(name, sizeof name, "/vram_%05u.bin", f);
    if (FILE* out = fopen((dir + name).c_str(), "wb")) {
        for (int i = 0; i < 0x20000 + 0x40; i++) {
            const u32 w = i < 0x20000 ? m_videoram[i] : m_videoregs[i - 0x20000];
            const u8 be[4] = {(u8)(w >> 24), (u8)(w >> 16), (u8)(w >> 8), (u8)w};
            fwrite(be, 1, 4, out);
        }
        fclose(out);
    }
}

void dump_sprites() {
    dump_palette();
    static std::vector<uint32_t> frames = [] {
        std::vector<uint32_t> v;
        if (const char* e = getenv("BURIKI_SPRITES")) {
            std::string s = e;
            size_t p = 0;
            while (p < s.size()) { size_t c = s.find(',', p); if (c == std::string::npos) c = s.size(); v.push_back(frame_entry(s.substr(p, c - p))); p = c + 1; }
        }
        return v;
    }();
    const uint32_t f = hw_frame_number();
    if (!frame_listed(frames, f)) return;
    fprintf(stderr, "[spr %u] regs %08X %08X %08X tc4C %08X\n", f, m_spriteregs[0], m_spriteregs[1], m_spriteregs[2], m_tcram[0x4c / 4]);
    // where in the 128 KB sprite area anything is written: non-zero words per 4 KB block
    fprintf(stderr, "[spr %u] non-zero words per 4 KB of sprite RAM:", f);
    for (int b = 0; b < 0x20000 / 0x1000; b++) {
        int n = 0;
        for (int i = 0; i < 0x1000 / 4; i++) n += m_spriteram[b * 0x400 + i] != 0;
        fprintf(stderr, " %d", n);
    }
    fprintf(stderr, "\n");
    // palette bank 4 (0x400-0x4FF), as raw palette RAM words
    fprintf(stderr, "[pal %u]", f);
    for (int i = 0x400; i < 0x500; i++) fprintf(stderr, " %08X", m_paletteram[i]);
    fprintf(stderr, "\n");
    for (int i = 0; i < (0xc000 / 4) / 8; i++) {
        const u32* s = &m_spriteram[i * 8];
        if (!(s[1] & 0xffff) || !(s[1] >> 16)) continue;   // zero zoom: not drawn
        if (!s[0] && !s[4]) continue;
        fprintf(stderr, "[spr %u] #%4d pos %08X zoom %08X ctl %08X pal %08X tile %08X\n", f, i, s[0], s[1], s[2], s[3], s[4]);
        if (s[2] & 0x100) {                                // its tiles, one list entry each (8bpp numbers), row by row
            const int n = (int)((s[2] >> 4 & 15) + 1) * (int)((s[2] & 15) + 1);
            fprintf(stderr, "[spr %u]   tiles", f);
            for (int k = 0; k < n && i + k < (0xc000 / 4) / 8; k++) fprintf(stderr, " %05X", (s[k * 8 + 4] & 0x7ffff) >> 1);
            fprintf(stderr, "\n");
        }
    }
}

// Diagnostics (env BURIKI_LOGVID): print the video/transition registers whenever they change,
// to see what the game asks the hardware for on a given screen.
void log_video_state() {
    static bool on = getenv("BURIKI_LOGVID") != nullptr;
    if (!on) return;
    static u32 last[0x18 + 0x0e] = {};
    u32 cur[0x18 + 0x0e];
    for (int i = 0; i < 0x18; i++) cur[i] = m_tcram[i];
    for (int i = 0; i < 0x0e; i++) cur[0x18 + i] = m_videoregs[i];
    if (!memcmp(cur, last, sizeof(cur))) return;
    fprintf(stderr, "[vid %u]", hw_frame_number());
    for (int i = 0; i < 0x18 + 0x0e; i++)
        if (cur[i] != last[i]) {
            if (i < 0x18) fprintf(stderr, " tc%02X=%08X", i * 4, cur[i]);
            else fprintf(stderr, " vr%X=%08X", i - 0x18, cur[i]);
        }
    fprintf(stderr, "\n");
    memcpy(last, cur, sizeof(cur));
}

// Clean screenshots (front end): the picture again without the given tilemap layers (the developers' text), or
// as it was (0). Only for the high-resolution renderer: its 3D comes from the frame's snapshot, while the 512x448
// picture's 3D buffer has already been cleared for the next frame. Game state is untouched.
void video_recompose(int hide_mask) {
    g_extra_hide = hide_mask;
    screen_update(true);
}
// ... or leave them out of the next frame the game draws (the 512x448 picture).
void video_hide_layers_next(int hide_mask) { g_hide_next = hide_mask; }

void video_set_wide_layers(bool on, int hud_shift) { g_wide_wanted = on; g_hud_shift_wanted = on ? hud_shift : 0; }

// Diagnostics (env SAMS_GLOWLOG=N): every Nth frame, the kinds of sprites and of 3D polygons that aren't fighters there are.
void glow_log() {
    static const int every = getenv("SAMS_GLOWLOG") ? atoi(getenv("SAMS_GLOWLOG")) : 0;
    if (!every || hw_frame_number() % every) return;
    for (const SpriteJob& j : g_sprite_jobs) {
        if (j.art || j.ext) continue;
        double s[3] = {}; int n = 0;
        for (int ty = 0; ty <= j.chainy; ty++) for (int tx = 0; tx <= j.chainx; tx++) {
            u32 no; u16 pal; u8 region; get_tile_details(j.chaini, (u16)j.currentsprite, (u8)tx, (u8)ty, (u8)j.chainx, (u8)j.chainy, j.xflip, j.yflip, no, pal, region);
            const Gfx& g = g_gfx[region];
            for (int y = 1; y < 16; y += 3) for (int x = 1; x < 16; x += 3) { const u8 q = gfx_pixel(g, no % g.elements, x, y); if (!q) continue; const u32 v = pal_main[(g.granularity * (pal % g.colors) + q) & 0xfff]; s[0] += v >> 16 & 255; s[1] += v >> 8 & 255; s[2] += v & 255; n++; }
        }
        u32 no; u16 pal; u8 region; get_tile_details(j.chaini, (u16)j.currentsprite, 0, 0, (u8)j.chainx, (u8)j.chainy, j.xflip, j.yflip, no, pal, region);
        fprintf(stderr, "[glow] %u spr tile %X pal %X at %d,%d size %dx%d step %X blend %d group %X z %X chain %d colour %.0f %.0f %.0f n %d\n", hw_frame_number(), no, pal, j.xpos, j.ystart, (j.chainx + 1) * 16, (j.chainy + 1) * 16, j.dx, j.blend, j.group >> 12, j.zval, j.chaini, s[0] / std::max(n, 1), s[1] / std::max(n, 1), s[2] / std::max(n, 1), n);
    }
    size_t nt; const HdTri* t = video3d_hd_tris(&nt);
    struct G { int n = 0; float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f, w = 0, s0 = 1e9f, s1 = -1e9f, t0 = 1e9f, t1 = -1e9f, deep = 0; }; std::map<std::array<u32, 6>, G> k;
    for (size_t i = 0; i < nt; i++) {
        G& g = k[{t[i].cel, (u32)t[i].tex4bpp | (u32)t[i].flat << 1 | (u32)t[i].blend << 2, t[i].texIndex, t[i].texPageSmall, t[i].palOffset, t[i].colorIndex}]; g.n++;
        g.deep = std::max(g.deep, std::max({t[i].v[0].w, t[i].v[1].w, t[i].v[2].w}) / std::max(std::min({t[i].v[0].w, t[i].v[1].w, t[i].v[2].w}), 1e-9f) - 1);
        for (auto& v : t[i].v) { const float s_ = v.s * 1024 + (float)((t[i].texscrolly & 0x3fff) >> 5), t_ = v.t * 1024 + (float)((t[i].texscrollx & 0x3fff) >> 5); g.s0 = std::min(g.s0, s_); g.s1 = std::max(g.s1, s_); g.t0 = std::min(g.t0, t_); g.t1 = std::max(g.t1, t_); g.x0 = std::min(g.x0, v.x); g.x1 = std::max(g.x1, v.x); g.y0 = std::min(g.y0, v.y); g.y1 = std::max(g.y1, v.y); g.w = v.w; }
    }
    for (auto& [q, g] : k) if (!q[0]) fprintf(stderr, "[glow] %u tri 4bpp %u flat %u blend %u tex %X page %X pal %X colour %X n %d box %.0f,%.0f..%.0f,%.0f w %.3f deep %.4f st %.0f..%.0f,%.0f..%.0f\n", hw_frame_number(), q[1] & 1, q[1] >> 1 & 1, q[1] >> 2, q[2], q[3], q[4], q[5], g.n, g.x0, g.y0, g.x1, g.y1, g.w, g.deep, g.s0, g.s1, g.t0, g.t1);
}

// ---- the light of slashes and powers ----
// The sprites and polygons of a fight that are neither the stage, the fighters nor the fight display, as far as they
// are bright: spread out, it is the glow round them, and, further out, the light they throw on the fighters.
struct GlowAt { float r, g, b, a; };
GlowAt g_glow[2 * HD_GLOW_W * HD_GLOW_H];
float g_fire[HD_GLOW_W * HD_GLOW_H];                                 // how much of each place is fire
void glow_add(GlowAt* to, float x, float y, u32 c, float area, bool fire = false) {     // x: from the first column there can be
    const int cx = (int)floorf(x / HD_GLOW_CELL), cy = (int)floorf(y / HD_GLOW_CELL);
    if (cx < 0 || cy < 0 || cx >= HD_GLOW_W || cy >= HD_GLOW_H) return;
    const float r = (c >> 16 & 255) / 255.0f, g = (c >> 8 & 255) / 255.0f, b = (c & 255) / 255.0f, top = std::max({r, g, b});
    // Blood and maple leaves are bright red, but nothing like a light: fire has yellow in it.
    float k = std::clamp((top - 0.5f) / 0.4f, 0.0f, 1.0f) * std::clamp((std::max(g, b) / std::max(top, 0.01f) - (fire ? 0.0f : 0.25f)) / 0.25f, 0.0f, 1.0f);
    k *= area / (HD_GLOW_CELL * HD_GLOW_CELL);
    GlowAt& t = to[cy * HD_GLOW_W + cx];
    t.r += r * k; t.g += g * k; t.b += b * k; t.a += k;
    if (fire) g_fire[cy * HD_GLOW_W + cx] += k;
}
void glow_spread(GlowAt* p, GlowAt* tmp, int r) {                     // three running means of 2r + 1: as good as a bell curve
    const float by = 1.0f / (2 * r + 1);
    auto line = [&](const GlowAt* s, GlowAt* d, int n, int step) {
        GlowAt a{};
        auto put = [&](int i, float k) { if (i >= 0 && i < n) { const GlowAt& q = s[i * step]; a.r += q.r * k; a.g += q.g * k; a.b += q.b * k; } };
        for (int i = 0; i < r; i++) put(i, by);
        for (int i = 0; i < n; i++) { put(i + r, by); d[i * step] = {std::max(a.r, 0.0f), std::max(a.g, 0.0f), std::max(a.b, 0.0f), 0}; put(i - r, -by); }
    };
    for (int pass = 0; pass < 3; pass++) {
        for (int y = 0; y < HD_GLOW_H; y++) line(p + y * HD_GLOW_W, tmp + y * HD_GLOW_W, HD_GLOW_W, 1);
        for (int x = 0; x < HD_GLOW_W; x++) line(tmp + x, p + x, HD_GLOW_H, HD_GLOW_W);
    }
}
// What each player's own effects are made of. The games give a player palettes for them (sprites 1 or 3, polygons from
// 100 or 300; the sparks of a hit have others): Sogetsu's are water and Genjuro's opaque ones flower cards, which don't shine.
// Of Hanzo's, the fire does, but not the smoke he vanishes in; of Hanma's too, and the white flash of his cannon.
enum { OWN_SHINES, OWN_WATER, OWN_CARDS, OWN_SMOKE };
int own_effects(int player) {
    const int id = g_game.movelist_id ? g_game.movelist_id(player) : g_game.char_id_ram[player] ? hw_read8(g_game.char_id_ram[player]) : -1;
    if (id < 0) return OWN_SHINES;
    const int who = g_game.movelist_id ? (id < 0x16 ? id >> 1 : -1) : id < 0x1B ? id & 15 : -1;      // (either style)
    return who == 7 ? OWN_WATER : who == 2 ? OWN_CARDS : who == 5 || who == 8 ? OWN_SMOKE : OWN_SHINES;
}
const float* glow_build() {
    static GlowAt src[HD_GLOW_W * HD_GLOW_H], tmp[HD_GLOW_W * HD_GLOW_H], wide[HD_GLOW_W * HD_GLOW_H], light[HD_GLOW_W * HD_GLOW_H], far_[HD_GLOW_W * HD_GLOW_H];
    static u32 made = ~0u; static bool any = false;
    if (!fe_setting_glow()) return nullptr;
    const u32 now = hw_frame_number();
    if (now == made) return any ? &g_glow[0].r : nullptr;             // (paused, or drawn again)
    struct Clock {                                 // diagnostics (SAMS_FINELOG=1): the time taken
        std::chrono::steady_clock::time_point t = std::chrono::steady_clock::now();
        ~Clock() { static const bool log = getenv("SAMS_FINELOG") != nullptr; if (log && any) fprintf(stderr, "[glowtime] %u us %lld\n", hw_frame_number(), (long long)std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t).count()); }
    } clock;
    const bool next = now == made + 1;
    made = now;
    size_t nt; const HdTri* tri = video3d_hd_tris(&nt);
    size_t nm; video3d_hd_models(&nm);
    if (!nm && !std::any_of(tri, tri + nt, [](const HdTri& t) { return t.cel != 0; })) { any = false; memset(light, 0, sizeof light); return nullptr; }
    memset(src, 0, sizeof src); memset(g_fire, 0, sizeof g_fire);
    const int n_cell = HD_GLOW_W * HD_GLOW_H;
    const int own[2] = {own_effects(0), own_effects(1)};
    // Polygons: with the fighters' palettes, but not lit as they are: the arcs of their swings, and Kazuki's fireballs (in Warriors
    // Rage of 256 colours).
    size_t rn; const u8* rom = video3d_texture_rom(&rn);
    const u32 palbase = ((m_tcram[0x4c / 4] >> 16) & 1) ? 0x800 : 0x000;
    int xscroll = (int)(m_fbscroll0() >> 21); if (xscroll & 0x400) xscroll -= 0x800;
    xscroll += 256;
    for (size_t i = 0; i < nt; i++) {
        const HdTri& t = tri[i];
        if (t.cel || t.flat || t.palOffset >= 0x400) continue;
        const HdVert* v = t.v;
        if (!t.tex4bpp && !(t.palOffset & 0x1ff)) continue;             // the fighter's own colours: a body, though SS64 draws it unlit (Galford's dog)
        if ((t.palOffset & 0x180) == 0x100 && own[t.palOffset >> 9] == OWN_WATER) continue;
        if (!t.tex4bpp && t.palOffset == 0x100) {                      // Ukyo's apple: red and yellow, but no fire. Known by its place in the textures.
            const bool second = !strcmp(g_game.name, "sams64_2"); const float from = second ? 909.0f : 781.0f;
            const auto s_ = std::minmax({v[0].s, v[1].s, v[2].s}), t_ = std::minmax({v[0].t, v[1].t, v[2].t}); const float ds = (float)((t.texscrolly & 0x3fff) >> 5), dt = (float)((t.texscrollx & 0x3fff) >> 5);
            if ((t.texIndex & 15) == (second ? 0xE : 6) && s_.first * 1024 + ds >= from - 1.5f && s_.second * 1024 + ds <= from + 93.5f && t_.first * 1024 + dt >= -1.5f && t_.second * 1024 + dt <= 113.5f) continue;
        }
        const float ox = HD_WIDE_MARGIN - (float)xscroll, all = (v[1].x - v[0].x) * (v[2].y - v[0].y) - (v[2].x - v[0].x) * (v[1].y - v[0].y);
        if (fabsf(all) < 0.01f) continue;
        const float xa = std::max(std::min({v[0].x, v[1].x, v[2].x}) + ox, 0.0f), xb = std::min(std::max({v[0].x, v[1].x, v[2].x}) + ox, (float)HD_LAYER_MAX_W);
        const float ya = std::max(std::min({v[0].y, v[1].y, v[2].y}), 0.0f), yb = std::min(std::max({v[0].y, v[1].y, v[2].y}), 512.0f);
        const u32 bits = ((u32)std::clamp(v[0].light / 16.0f, 0.0f, 15.0f) & 15) << 12;
        const float hoff = (float)(t.texPageSmall >> 7 & 0x7f), voff = (float)(t.texPageSmall & 0x7f);
        const bool sub = (t.texPageSmall & 0x8000) != 0;
        const float iw[3] = {1 / std::max(v[0].w, 1e-6f), 1 / std::max(v[1].w, 1e-6f), 1 / std::max(v[2].w, 1e-6f)};
        static std::vector<std::array<float, 2>> at_; static std::vector<u32> col; at_.clear(); col.clear(); double red = 0, green = 0, blue = 0;
        for (float y = floorf(ya / 2) * 2 + 1; y < yb; y += 2) for (float x = floorf(xa / 2) * 2 + 1; x < xb; x += 2) {
            const float X = x - ox, b1 = ((X - v[0].x) * (v[2].y - v[0].y) - (v[2].x - v[0].x) * (y - v[0].y)) / all;
            const float b2 = ((v[1].x - v[0].x) * (y - v[0].y) - (X - v[0].x) * (v[1].y - v[0].y)) / all, b0 = 1 - b1 - b2;
            if (b0 < 0 || b1 < 0 || b2 < 0) continue;
            const float w0 = b0 * iw[0], w1 = b1 * iw[1], w2 = b2 * iw[2], ws = w0 + w1 + w2;
            float S = (w0 * v[0].s + w1 * v[1].s + w2 * v[2].s) / ws * 1024 + (float)((t.texscrolly & 0x3fff) >> 5);
            float T = (w0 * v[0].t + w1 * v[1].t + w2 * v[2].t) / ws * 1024 + (float)((t.texscrollx & 0x3fff) >> 5);
            if (sub) { T = fmodf(T, (float)std::max<int>(t.tex_mask_x, 1)) + 8 * hoff; S = fmodf(S, (float)std::max<int>(t.tex_mask_y, 1)) + 8 * voff; }
            const u32 ti = (u32)(int)T & 1023, si = (u32)(int)S & 1023, at = ((u32)t.texIndex & 15) << 20 | (t.tex4bpp ? si * 512 + (ti >> 1) : si * 1024 + ti);
            if (at >= rn) continue;
            const u32 e = !t.tex4bpp ? rom[at] : ti & 1 ? rom[at] >> 4 : rom[at] & 15;
            if (!e) continue;
            const u32 c = pal_3d[(((t.palOffset + e) & 0x7ff) | bits | palbase) & 0xffff];
            at_.push_back({x, y * 448 / 512}); col.push_back(c); red += c >> 16 & 255; green += c >> 8 & 255; blue += c & 255;
        }
        const bool fire = xb - xa < 200 && yb - ya < 200 && ((!t.tex4bpp && blue < red) || (blue < 0.45 * red && green > 0.2 * red && green < red));      // (not Shiki's great seal)
        for (size_t k = 0; k < col.size(); k++) glow_add(src, at_[k][0], at_[k][1], col[k], 3.5f * (t.blend ? 0.5f : 1.0f), fire);
    }
    // Sprites: the backdrop's lie deeper than the fight's effects, the fight display and the menus' in front of them.
    // They come after the polygons and from the back to the front, as what a solid one covers sends out no light (Taizan's
    // ink over the spark of his stroke, the black at the foot of Galford's lightning over the crater).
    static std::vector<const SpriteJob*> deep; deep.clear();
    for (const SpriteJob& j : g_sprite_jobs) if (!(j.art || j.ext || j.fill || j.zval < 0x40 || j.zval >= 0x7c0 || j.dx <= 0 || j.dy <= 0)) deep.push_back(&j);
    std::stable_sort(deep.begin(), deep.end(), [](const SpriteJob* a, const SpriteJob* b) { return a->zval < b->zval; });
    struct Lit { float x, y; u32 c; }; static std::vector<Lit> lit; static float cover[HD_GLOW_W * HD_GLOW_H];
    for (const SpriteJob* job : deep) {
        const SpriteJob& j = *job;
        const float px = 65536.0f / j.dx, py = 65536.0f / j.dy;        // how big a pixel of it comes out
        if (px > 16 || py > 16 || px < 0.05f || py < 0.05f) continue;
        const int sx = px > 1.5f ? 1 : px > 0.75f ? 2 : 4, sy = py > 1.5f ? 1 : py > 0.75f ? 2 : 4;
        const float x0 = (float)(s16)j.xpos + HD_WIDE_MARGIN, y0 = (float)(s16)j.ystart, w = (j.chainx + 1) * 16 * px, h = (j.chainy + 1) * 16 * py;
        if (x0 + w < 0 || y0 + h < 0 || x0 >= HD_LAYER_MAX_W || y0 >= 448) continue;
        const float area = px * sx * py * sy * (j.blend ? 0.7f : 1.0f);
        lit.clear(); if (!j.blend) memset(cover, 0, sizeof cover);
        for (int ty = 0; ty <= j.chainy; ty++) for (int tx = 0; tx <= j.chainx; tx++) {
            u32 no; u16 pal; u8 region;
            get_tile_details(j.chaini, (u16)j.currentsprite, (u8)tx, (u8)ty, (u8)j.chainx, (u8)j.chainy, j.xflip, j.yflip, no, pal, region);
            const Gfx& g = g_gfx[region];
            const u32 bank = g.granularity * (pal % g.colors);
            if (bank >= 0x800) continue;                               // (writing, pictures, the menus' colours)
            bool dull = false;                                         // (sends out no light, but covers)
            if ((pal == 1 || pal == 3) && (!g_game.movelist_id || no < 0x1C000)) {      // (SS64 has the flash of a hit there too)
                const int o = own[pal >> 1]; if (o == OWN_WATER || (o == OWN_CARDS && !j.blend)) dull = true;
                if (o == OWN_SMOKE && !dull) {                                  // smoke: hardly any colour in the whole tile
                    float c[3] = {}; int hits = 0;
                    for (int y = 1; y < 16; y += 3) for (int x = 1; x < 16; x += 3) if (const u8 q = gfx_pixel(g, no % g.elements, x, y)) { hits++; const u32 v = pal_main[(bank + q) & 0xfff]; for (int k = 0; k < 3; k++) c[k] += (float)(v >> (16 - 8 * k) & 255); }
                    if (std::min({c[0], c[1], c[2]}) > 0.7f * std::max({c[0], c[1], c[2]}) && std::min({c[0], c[1], c[2]}) < 238.0f * hits) dull = true;
                }
            }
            for (int y = sy / 2; y < 16; y += sy) for (int x = sx / 2; x < 16; x += sx) {
                const u8 q = gfx_pixel(g, no % g.elements, j.xflip ? 15 - x : x, j.yflip ? 15 - y : y);
                if (!q) continue;
                const float X = x0 + (tx * 16 + x + 0.5f) * px, Y = y0 + (ty * 16 + y + 0.5f) * py;
                if (!dull) lit.push_back({X, Y, pal_main[(bank + q) & 0xfff]});
                const int cx = (int)floorf(X / HD_GLOW_CELL), cy = (int)floorf(Y / HD_GLOW_CELL);
                if (!j.blend && cx >= 0 && cy >= 0 && cx < HD_GLOW_W && cy < HD_GLOW_H) cover[cy * HD_GLOW_W + cx] += area / (HD_GLOW_CELL * HD_GLOW_CELL);
            }
        }
        if (!j.blend) for (int i = 0; i < n_cell; i++) if (cover[i] > 0) {
            const float k = std::max(1 - cover[i], 0.0f); GlowAt& t = src[i]; t.r *= k; t.g *= k; t.b *= k; t.a *= k; g_fire[i] *= k;
        }
        for (const Lit& l : lit) glow_add(src, l.x, l.y, l.c, area);
    }
    float most = 0;
    for (int i = 0; i < n_cell; i++) {                                 // (one over another: no brighter than one)
        GlowAt& s = src[i];
        if (s.a > 1) { s.r /= s.a; s.g /= s.a; s.b /= s.a; }
        const float hot = 1 + 1.5f * std::min(g_fire[i], 1.0f); s.r *= hot; s.g *= hot; s.b *= hot;      // (a fire is brighter than it can be drawn)
        most = std::max({most, s.r, s.g, s.b});
    }
    static float usual = 0;                                            // (what burns all the time, as Rimururu's crystal does, tinges her but little: a flash, fully, and a fire nearly so)
    float all_light = 0, burns = 0; for (int i = 0; i < n_cell; i++) { all_light += src[i].r + src[i].g + src[i].b; burns += (src[i].r + src[i].g + src[i].b) * std::min(g_fire[i], 1.0f); }
    if (!next) usual = 0;
    const float fresh = all_light > 1e-4f ? 1 - (0.7f - 0.55f * burns / all_light) * std::min(usual / all_light, 1.0f) : 1;
    usual += (all_light - usual) / 90;
    float left = 0;
    if (!next) memset(light, 0, sizeof light);
    if (most > 0) {
        memcpy(g_glow, src, sizeof src); glow_spread(g_glow, tmp, 1);
        memcpy(wide, src, sizeof src); glow_spread(wide, tmp, 4);
        memcpy(src, wide, sizeof src); glow_spread(src, tmp, 7);
        memcpy(far_, src, sizeof src); glow_spread(far_, tmp, 15);
        for (int i = 0; i < n_cell; i++) { src[i].r = fresh * (src[i].r + 3.0f * far_[i].r); src[i].g = fresh * (src[i].g + 3.0f * far_[i].g); src[i].b = fresh * (src[i].b + 3.0f * far_[i].b); }
        for (int i = 0; i < n_cell; i++) { GlowAt& a = g_glow[i]; const GlowAt& b = wide[i]; a = {0.45f * a.r + 0.75f * b.r, 0.45f * a.g + 0.75f * b.g, 0.45f * a.b + 0.75f * b.b, 1}; }
    } else { memset(g_glow, 0, sizeof src); memset(src, 0, sizeof src); }
    for (int i = 0; i < n_cell; i++) {                                 // the light dies down over a few frames
        GlowAt& l = light[i]; const GlowAt& s = src[i];
        l = {std::max(s.r, l.r * 0.72f), std::max(s.g, l.g * 0.72f), std::max(s.b, l.b * 0.72f), 1};
        left = std::max({left, l.r, l.g, l.b});
    }
    memcpy(g_glow + n_cell, light, sizeof light);
    any = left > 0.004f;
    return any ? &g_glow[0].r : nullptr;
}

void video_set_fine_layers(int times, int margin, bool smoothed) { g_fine_wanted = times; g_fine_ext_wanted = std::clamp(margin, 0, WIDE_M); g_fine_epx = smoothed; }

bool video_hd_layers(HdLayers* out) {
    if (!g_layers_ok || jukebox_active()) return false;   // (jukebox mode shows no game picture)
    out->width = g_layers_wide ? WIDE_W : VIDEO_W;
    out->margin = g_layers_wide ? WIDE_M : 0;
    out->arena = g_arena;
    out->wide2d = g_extend_mask != 0 || g_pic_wide || g_sprite_pic_wide;
    out->below = g_layers_wide ? g_below_w : g_below;
    out->over = g_layers_wide ? g_over_w : g_over;
    glow_log();
    out->glow = glow_build();
    out->fine = g_fine_k; out->fine_w = g_fine_w; out->fine_margin = g_fine_ext; out->below_f = g_below_f.data(); out->over_f = g_over_f.data();
    out->pal_3d = pal_3d;
    for (int i = 0; i < 3; i++) {      // (as set_palette_entry_with_faderegs)
        const u32 mode = m_tcram[0x14 / 4] >> (10 - 2 * i) & 3, by = m_tcram[0x18 / 4] >> (16 - 8 * i) & 0xff;
        out->add3d[i] = mode == 1 ? by / 255.0f : mode == 3 ? by / -255.0f : 0.0f;
    }
    out->palbase = ((m_tcram[0x4c / 4] >> 16) & 1) ? 0x800 : 0x000;
    int xscroll = (m_fbscroll0() >> 21);
    if (xscroll & 0x400) xscroll -= 0x800;
    out->xscroll = xscroll + 256;
    out->enable3d = !(fbcontrol(0) & 0x01) && (g_visarea.max_y - g_visarea.min_y) > 0 && g_debug_view != 1;
    return true;
}

static uint32_t g_turbo_until = 0;
static bool g_turbo_on = false;
void video_set_turbo(uint32_t until_frame) {
    g_turbo_until = until_frame;
    if (until_frame > hw_frame_number() && !g_turbo_on && !g_video_cfg.headless) {
        g_turbo_on = true;
        audio_out_pause(true);
        fe_toast("Starting...");
        fprintf(stderr, "[video] running to frame %u unseen\n", until_frame);
    }
}
bool video_turbo_active(void) { return g_turbo_on; }

extern "C" void video_frame(void) {
    if (g_turbo_on) {
        if (hw_frame_number() < g_turbo_until) {
            // the vblank's 3D clear still happens, so the first frame shown has only its own triangles
            if ((m_tcram[0x50 / 4] >> 16) & 1) video3d_clear();
            if (hw_frame_number() % 20 == 0) fe_turbo_tick();   // window messages, the "Starting..." card
            return;
        }
        g_turbo_on = false;
        audio_out_pause(false);
        fprintf(stderr, "[video] frame %u: shown again\n", hw_frame_number());
    }
    // The high-resolution renderer needs the picture split around the 3D layer, plus this
    // frame's 3D triangles (taken before the vblank clear below). Rendering only: game state
    // and the 512x448 picture are unchanged either way.
    const bool hd = !g_video_cfg.headless && fe_setting_enhanced();
    log_video_state();
    dump_sprites();
    {
        // Diagnostics: average time per frame for the 2D/3D picture, and how many 3D triangles
        // were drawn since the last 3D clear, every 600 frames.
        static double t_total = 0; static uint64_t tris_total = 0;
        auto t0 = std::chrono::steady_clock::now();
        screen_update(hd);
        t_total += std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        size_t n = 0; video3d_live_tri_count(&n); tris_total += n;
        if (hw_frame_number() % 600 == 0) {
            fprintf(stderr, "[perf] picture %.2f ms/frame, 3D triangles %llu/frame\n", t_total * 1000 / 600, (unsigned long long)(tris_total / 600));
            t_total = 0; tris_total = 0;
        }
    }
    if (hd) video3d_hd_snapshot();
    // MAME screen_vblank: at the start of vblank, clear the 3D buffers if tcram 0x50 bit 16 is set.
    if ((m_tcram[0x50 / 4] >> 16) & 1) video3d_clear();

    const uint32_t frame = hw_frame_number();
    bool dump = g_video_cfg.dump_dir && ((g_video_cfg.dump_every && frame % g_video_cfg.dump_every == 0) ||
        std::find(g_video_cfg.dump_frames.begin(), g_video_cfg.dump_frames.end(), frame) != g_video_cfg.dump_frames.end());
    if (dump) {
        char name[64];
        snprintf(name, sizeof(name), "/frame_%05u.bmp", frame);
        save_bmp(std::string(g_video_cfg.dump_dir) + name);
    }

    // Jukebox mode: the game runs on behind the jukebox (its sound board plays), but isn't shown.
    if (jukebox_active()) std::fill(std::begin(g_bitmap), std::end(g_bitmap), 0u);
    // Show it (paced to ~59.43 Hz). While the pause menu is open this doesn't return, so the game stops.
    if (!g_video_cfg.headless) fe_present_frame(g_bitmap, VIDEO_W, VIDEO_H);
}
