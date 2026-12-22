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
#include "hd3d.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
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

void tilemap_draw_roz_core_line(const Rect& cliprect, int tm, const TilemapKind& k, int wraparound,
                                u8 drawformat, u8 alpha, u8 mosaic, int splitside) {
    int source_line_to_use = cliprect.min_y;
    source_line_to_use = (source_line_to_use / (mosaic + 1)) * (mosaic + 1);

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

    u32 startx = xtopleft, starty = ytopleft;
    const int incxx = xinc << 1, incxy = yinc2 << 1, incyx = xinc2 << 1, incyy = yinc << 1;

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
};
std::vector<SpriteJob> g_sprite_jobs;
bool g_sprite_zsort = false;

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

// One screen line of every queued sprite, in sprite-list order (MAME's per-sprite row loop).
void draw_sprites_line(int y) {
    for (const SpriteJob& j : g_sprite_jobs) {
        const int curyy = y - j.ystart;
        if (j.art) { draw_sprite_art_line(j, y); continue; }
        if (curyy < 0 || curyy >= j.height) continue;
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
    g_layers_ok = false;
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
    if (g_wide_wanted && g_game.n_wide_screens > 0) {
        uint64_t hash[4] = {};
        bool on[4] = {};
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

bool video_hd_layers(HdLayers* out) {
    if (!g_layers_ok || jukebox_active()) return false;   // (jukebox mode shows no game picture)
    out->width = g_layers_wide ? WIDE_W : VIDEO_W;
    out->margin = g_layers_wide ? WIDE_M : 0;
    out->arena = g_arena;
    out->wide2d = g_extend_mask != 0;
    out->below = g_layers_wide ? g_below_w : g_below;
    out->over = g_layers_wide ? g_over_w : g_over;
    out->pal_3d = pal_3d;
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
