// Direct3D 11 backend for the overlay UI (ui.h): rounded rectangles drawn as signed-distance shapes in the
// pixel shader (crisp at any size, soft shadows for free) and text from a glyph atlas rasterised with GDI at
// the exact pixel size of the current window, so it is always sharp.
//
// Adapted from ReLayer (port/pc/ui_d3d11.c), Copyright (c) 2026 The ReLayer project, MIT License
// (see LICENSE-ReLayer.txt in this folder). Converted to C++; the menu art is looked for next to the exe.
#include "fe_internal.h"
#include "ui.h"
#include <unordered_map>
#include <wincodec.h>
#include "../menu_art.h"
#include <algorithm>
#include <random>
#include <vector>
#include <cmath>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <string>

struct UVtx {
    float x, y;          // pixels
    float u, v;
    uint32_t col;        // RGBA8
    float lx, ly;        // position relative to the rectangle centre, pixels
    float hx, hy;        // half size
    float radius, border, feather, mode;   // mode 0 = shape, 1 = text, 2 = art, 3 = the game's lettering, 4 = an icon
    uint32_t bcol;
};

template <class T> static void rel(T*& p) { if (p) { p->Release(); p = nullptr; } }

// ---------------------------------------------------------------- fonts
// The atlas holds printable ASCII and a few symbols from the start; any other character (Japanese track names,
// for one) is drawn into it the first time it is needed and uploaded before the next draw. A character the
// menu's font doesn't have comes from a Japanese UI font at the same size, on the same baseline.
// Devanagari (Bust Shiki's move names on the Moves page) can't be drawn a character at a time: its vowel signs
// and conjuncts change shape and order with their neighbours. So each run of it (a word: spaces end a run) is
// drawn whole by GDI, which shapes it, in an Indic UI font, and kept in the atlas as one glyph.
struct Glyph { float u0, v0, u1, v1, w, h, xoff, adv, yoff; };
struct Font { Glyph g[128 + 32]; float line_h, ascent; int extra_cp[32]; int nextra; };

static const int k_extra[] = {0x00D7, 0x203A, 0x2039, 0x2022, 0x25CF, 0x2014, 0x00B7, 0x2026, 0x2190, 0x2192,
                              0x2191, 0x2193, 0x2713};
static Font g_fonts[UI_FONT_COUNT];
static std::unordered_map<int, Glyph> g_dyn[UI_FONT_COUNT];   // characters added on demand
static std::unordered_map<std::wstring, Glyph> g_runs[UI_FONT_COUNT];   // shaped Devanagari runs, added on demand
static float g_font_scale;               // pixels per virtual unit the atlas was built for
static ID3D11Texture2D* atlas_tex;
static ID3D11ShaderResourceView* atlas_srv;
static ID3D11SamplerState* usamp_point;      // the game's lettering: crisp pixels
static ID3D11Texture2D* gfont_tex;
static ID3D11ShaderResourceView* gfont_srv;

struct FontSpec { const char *face, *fallback; int weight; float size; };
static const FontSpec k_font_spec[UI_FONT_COUNT] = {
    {"Segoe UI Semibold", "Segoe UI", FW_SEMIBOLD, 25},          // UI_FONT_BODY
    {"Segoe UI", "Segoe UI", FW_NORMAL, 23},                     // UI_FONT_VALUE
    {"Segoe UI Semibold", "Segoe UI", FW_SEMIBOLD, 19},          // UI_FONT_SMALL
    {"Bahnschrift SemiBold", "Segoe UI Semibold", FW_SEMIBOLD, 25},   // UI_FONT_HEAD
    {"Bahnschrift Bold", "Segoe UI Black", FW_BOLD, 50},         // UI_FONT_TITLE
};
// For characters the fonts above lack (Japanese): the first of these that is installed.
static const char* const k_cjk_faces[] = {"Yu Gothic UI", "Meiryo UI", "MS UI Gothic"};
// For Devanagari: the first of these that is installed (Nirmala UI comes with Windows 8 and later).
static const char* const k_indic_faces[] = {"Nirmala UI", "Mangal", "Aparajita"};
static bool is_indic(int cp) { return (cp >= 0x0900 && cp <= 0x097F) || (cp >= 0xA8E0 && cp <= 0xA8FF) || cp == 0x200C || cp == 0x200D; }

// The atlas and the GDI objects that draw into it, kept so characters can be added later.
static const int AW = 2048, AH = 2048;
static std::vector<uint8_t> g_atlas_pix;
static bool g_atlas_dirty;
static int g_pen_x, g_pen_y, g_row_h;
static HDC g_dc;
static HBITMAP g_bmp;
static HGDIOBJ g_oldbmp;
static void* g_bits;
static const int BW = 1024, BH = 256;   // the GDI bitmap one glyph (or Devanagari run) is drawn into
static HFONT g_hfont[UI_FONT_COUNT], g_hcjk[UI_FONT_COUNT], g_hindic[UI_FONT_COUNT];

static void gdi_release() {
    for (int i = 0; i < UI_FONT_COUNT; i++) {
        if (g_hfont[i]) { DeleteObject(g_hfont[i]); g_hfont[i] = nullptr; }
        if (g_hcjk[i]) { DeleteObject(g_hcjk[i]); g_hcjk[i] = nullptr; }
        if (g_hindic[i]) { DeleteObject(g_hindic[i]); g_hindic[i] = nullptr; }
        g_dyn[i].clear();
        g_runs[i].clear();
    }
    if (g_dc) { SelectObject(g_dc, g_oldbmp); DeleteDC(g_dc); g_dc = nullptr; }
    if (g_bmp) { DeleteObject(g_bmp); g_bmp = nullptr; }
    g_bits = nullptr;
}

// exact: only if that face is installed (else nullptr)
static HFONT make_font(int px, int weight, const char* face, bool exact) {
    HFONT font = CreateFontA(-px, 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS,
                             CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, face);
    if (!font || !exact) return font;
    HGDIOBJ old = SelectObject(g_dc, font);
    char got[64] = {0};
    GetTextFaceA(g_dc, sizeof got, got);
    SelectObject(g_dc, old);
    if (_stricmp(got, face) == 0) return font;
    DeleteObject(font);
    return nullptr;
}

// Draw one character of font fi into the atlas. false when the atlas is full.
static bool raster(int fi, int cp, Glyph* g) {
    Font* f = &g_fonts[fi];
    WCHAR wc = (WCHAR)cp;
    HFONT use = g_hfont[fi];
    SelectObject(g_dc, use);
    WORD idx = 0;
    if (g_hcjk[fi] && GetGlyphIndicesW(g_dc, &wc, 1, &idx, GGI_MARK_NONEXISTING_GLYPHS) != GDI_ERROR && idx == 0xFFFF)
        use = g_hcjk[fi];                     // not in the menu font: the Japanese one
    if (g_hcjk[fi] && cp >= 0x2190 && cp <= 0x21FF)
        use = g_hcjk[fi];                     // arrows: all from one font, so ↓ and ↘ match (the Moves page)
    SelectObject(g_dc, use);
    ABC abc;
    if (!GetCharABCWidthsW(g_dc, (UINT)cp, (UINT)cp, &abc)) { SIZE sz; GetTextExtentPoint32W(g_dc, &wc, 1, &sz); abc.abcA = 0; abc.abcB = (UINT)sz.cx; abc.abcC = 0; }
    const int pad = 2, left = abc.abcA < 0 ? -abc.abcA : 0;
    int cw = left + (int)abc.abcB + (abc.abcA > 0 ? abc.abcA : 0) + 2 * pad;
    const int ch = (int)f->line_h;
    if (cw > BW - 6) cw = BW - 6;
    memset(g_bits, 0, BW * BH * 4);
    SetTextAlign(g_dc, TA_BASELINE | TA_LEFT);
    TextOutW(g_dc, pad + left, (int)f->ascent, &wc, 1);   // the menu font's baseline, whichever font draws it
    GdiFlush();
    if (g_pen_x + cw >= AW) { g_pen_x = 1; g_pen_y += g_row_h + 1; g_row_h = 0; }
    if (g_pen_y + ch >= AH) return false;
    for (int y = 0; y < ch && y < BH; y++)
        for (int x = 0; x < cw; x++)
            g_atlas_pix[(size_t)(g_pen_y + y) * AW + g_pen_x + x] = ((uint8_t*)g_bits)[(y * BW + x) * 4 + 1];
    g->u0 = (float)g_pen_x / AW; g->v0 = (float)g_pen_y / AH;
    g->u1 = (float)(g_pen_x + cw) / AW; g->v1 = (float)(g_pen_y + ch) / AH;
    g->w = (float)cw; g->h = (float)ch;
    g->xoff = (float)(-pad - left);
    g->adv = (float)(abc.abcA + (int)abc.abcB + abc.abcC);
    g_pen_x += cw + 1;
    if (ch > g_row_h) g_row_h = ch;
    return true;
}

// A run of Devanagari, shaped by GDI: drawn in a cell taller than the line (its marks reach above and below the
// menu font's), on the menu font's baseline.
static bool raster_run(int fi, const std::wstring& run, Glyph* g) {
    Font* f = &g_fonts[fi];
    SelectObject(g_dc, g_hindic[fi] ? g_hindic[fi] : g_hfont[fi]);
    SIZE sz = {};
    GetTextExtentPoint32W(g_dc, run.c_str(), (int)run.size(), &sz);
    const int padx = (int)(f->line_h * 0.3f) + 2, pady = (int)(f->line_h * 0.3f);
    int cw = (int)sz.cx + 2 * padx;
    const int ch = (int)f->line_h + 2 * pady;
    if (cw > BW - 6) cw = BW - 6;
    if (ch > BH) return false;
    memset(g_bits, 0, BW * BH * 4);
    SetTextAlign(g_dc, TA_BASELINE | TA_LEFT);
    TextOutW(g_dc, padx, pady + (int)f->ascent, run.c_str(), (int)run.size());
    GdiFlush();
    if (g_pen_x + cw >= AW) { g_pen_x = 1; g_pen_y += g_row_h + 1; g_row_h = 0; }
    if (g_pen_y + ch >= AH) return false;
    for (int y = 0; y < ch; y++)
        for (int x = 0; x < cw; x++)
            g_atlas_pix[(size_t)(g_pen_y + y) * AW + g_pen_x + x] = ((uint8_t*)g_bits)[(y * BW + x) * 4 + 1];
    g->u0 = (float)g_pen_x / AW; g->v0 = (float)g_pen_y / AH;
    g->u1 = (float)(g_pen_x + cw) / AW; g->v1 = (float)(g_pen_y + ch) / AH;
    g->w = (float)cw; g->h = (float)ch;
    g->xoff = (float)-padx;
    g->yoff = (float)-pady;
    g->adv = (float)sz.cx;
    g_pen_x += cw + 1;
    if (ch > g_row_h) g_row_h = ch;
    return true;
}

static Glyph* glyph_for(Font* f, int cp) {
    if (cp >= 32 && cp < 127) return &f->g[cp];
    for (int i = 0; i < f->nextra; i++) if (f->extra_cp[i] == cp) return &f->g[128 + i];
    const int fi = (int)(f - g_fonts);
    auto it = g_dyn[fi].find(cp);
    if (it != g_dyn[fi].end()) return &it->second;
    Glyph g = {};
    if (cp >= 0x80 && cp < 0x10000 && g_dc && raster(fi, cp, &g)) {   // (unordered_map keeps element addresses)
        g_atlas_dirty = true;
        return &(g_dyn[fi][cp] = g);
    }
    return &f->g[(int)'?'];
}

static int utf8_next(const char** p);
// The next glyph of a string: one character, or a whole run of Devanagari.
static Glyph* next_glyph(Font* f, const char** s) {
    const int cp = utf8_next(s);
    if (!is_indic(cp) || cp == 0x200C || cp == 0x200D) return glyph_for(f, cp);
    std::wstring run(1, (wchar_t)cp);
    for (const char* q = *s; *q;) {
        const char* r = q;
        const int c = utf8_next(&r);
        if (!is_indic(c)) break;
        run += (wchar_t)c;
        q = *s = r;
    }
    const int fi = (int)(f - g_fonts);
    auto it = g_runs[fi].find(run);
    if (it != g_runs[fi].end()) return &it->second;
    Glyph g = {};
    if (g_dc && raster_run(fi, run, &g)) {
        g_atlas_dirty = true;
        return &(g_runs[fi][run] = g);
    }
    return &f->g[(int)'?'];
}

static int build_atlas(float scale) {
    gdi_release();
    g_atlas_pix.assign((size_t)AW * AH, 0);
    g_dc = CreateCompatibleDC(nullptr);
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = BW; bi.bmiHeader.biHeight = -BH; bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
    g_bmp = CreateDIBSection(g_dc, &bi, DIB_RGB_COLORS, &g_bits, nullptr, 0);
    g_oldbmp = SelectObject(g_dc, g_bmp);
    SetTextColor(g_dc, RGB(255, 255, 255));
    SetBkColor(g_dc, RGB(0, 0, 0));
    SetBkMode(g_dc, OPAQUE);
    g_pen_x = 1; g_pen_y = 1; g_row_h = 0;
    const int nextra = (int)(sizeof k_extra / sizeof k_extra[0]);
    for (int fi = 0; fi < UI_FONT_COUNT; fi++) {
        Font* f = &g_fonts[fi];
        memset(f, 0, sizeof *f);
        int px = (int)lroundf(k_font_spec[fi].size * scale);
        if (px < 8) px = 8;
        g_hfont[fi] = make_font(px, k_font_spec[fi].weight, k_font_spec[fi].face, true);
        if (!g_hfont[fi]) g_hfont[fi] = make_font(px, k_font_spec[fi].weight, k_font_spec[fi].fallback, false);
        for (const char* face : k_cjk_faces)
            if ((g_hcjk[fi] = make_font(px, k_font_spec[fi].weight, face, true))) break;
        for (const char* face : k_indic_faces)
            if ((g_hindic[fi] = make_font(px, k_font_spec[fi].weight, face, true))) break;
        SelectObject(g_dc, g_hfont[fi]);
        TEXTMETRICA tm;
        GetTextMetricsA(g_dc, &tm);
        f->line_h = (float)tm.tmHeight;
        f->ascent = (float)tm.tmAscent;
        f->nextra = nextra;
        for (int i = 0; i < nextra; i++) f->extra_cp[i] = k_extra[i];
        for (int gi = 0; gi < 95 + nextra; gi++) {
            const int cp = gi < 95 ? 32 + gi : k_extra[gi - 95];
            if (!raster(fi, cp, gi < 95 ? &f->g[cp] : &f->g[128 + (gi - 95)])) break;
        }
    }

    rel(atlas_srv);
    rel(atlas_tex);
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = AW; td.Height = AH; td.MipLevels = 1; td.ArraySize = 1; td.Format = DXGI_FORMAT_R8_UNORM;
    td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;   // (characters are added later)
    D3D11_SUBRESOURCE_DATA sd = {g_atlas_pix.data(), AW, 0};
    HRESULT hr = d3d_dev()->CreateTexture2D(&td, &sd, &atlas_tex);
    if (FAILED(hr)) return 0;
    d3d_dev()->CreateShaderResourceView(atlas_tex, nullptr, &atlas_srv);
    g_atlas_dirty = false;
    g_font_scale = scale;
    return atlas_srv != nullptr;
}

// ---------------------------------------------------------------- draw list
static UVtx* uv_list;
static int uv_n, uv_cap;
static float g_scale, g_ox, g_oy;        // virtual -> pixels

static UVtx* push(int n) {
    if (uv_n + n > uv_cap) { uv_cap = (uv_n + n) * 2; uv_list = (UVtx*)realloc(uv_list, sizeof(UVtx) * (size_t)uv_cap); }
    UVtx* v = &uv_list[uv_n];
    uv_n += n;
    return v;
}

static uint32_t rgba_to_abgr(uint32_t c) {     // 0xRRGGBBAA -> bytes R,G,B,A in memory (R8G8B8A8)
    return ((c >> 24) & 0xFF) | (((c >> 16) & 0xFF) << 8) | (((c >> 8) & 0xFF) << 16) | ((c & 0xFF) << 24);
}

static const int k_quad[6][2] = {{0, 0}, {1, 0}, {0, 1}, {1, 0}, {1, 1}, {0, 1}};

void uip_rect(float x, float y, float w, float h, float radius, uint32_t top, uint32_t bottom,
              float border, uint32_t border_col, float feather) {
    if (w <= 0 || h <= 0) return;
    float s = g_scale;
    float X = g_ox + x * s, Y = g_oy + y * s, Wp = w * s, Hp = h * s;
    float R = radius * s, B = border * s, F = feather * s;
    if (R > Wp / 2) R = Wp / 2;
    if (R > Hp / 2) R = Hp / 2;
    float grow = F + 1.5f;
    float cx = X + Wp / 2, cy = Y + Hp / 2;
    float xs[2] = {X - grow, X + Wp + grow}, ys[2] = {Y - grow, Y + Hp + grow};
    uint32_t ct = rgba_to_abgr(top), cb = rgba_to_abgr(bottom), bc = rgba_to_abgr(border_col);
    UVtx* v = push(6);
    for (int k = 0; k < 6; k++) {
        UVtx* q = &v[k];
        q->x = xs[k_quad[k][0]]; q->y = ys[k_quad[k][1]];
        q->u = q->v = 0;
        q->col = k_quad[k][1] ? cb : ct;
        q->lx = q->x - cx; q->ly = q->y - cy;
        q->hx = Wp / 2; q->hy = Hp / 2;
        q->radius = R; q->border = B; q->feather = F; q->mode = 0;
        q->bcol = bc;
    }
}

static void rect_common(float x, float y, float w, float h, float radius, uint32_t c00, uint32_t c10,
                        uint32_t c01, uint32_t c11, float mode, float u0, float v0, float u1, float v1) {
    float s = g_scale;
    float X = g_ox + x * s, Y = g_oy + y * s, Wp = w * s, Hp = h * s, R = radius * s;
    if (R > Wp / 2) R = Wp / 2;
    if (R > Hp / 2) R = Hp / 2;
    float cx = X + Wp / 2, cy = Y + Hp / 2;
    float xs[2] = {X - 1.5f, X + Wp + 1.5f}, ys[2] = {Y - 1.5f, Y + Hp + 1.5f};
    float us[2] = {u0, u1}, vs[2] = {v0, v1};
    uint32_t cols[2][2] = {{rgba_to_abgr(c00), rgba_to_abgr(c01)}, {rgba_to_abgr(c10), rgba_to_abgr(c11)}};
    UVtx* v = push(6);
    for (int k = 0; k < 6; k++) {
        UVtx* q = &v[k];
        memset(q, 0, sizeof *q);
        q->x = xs[k_quad[k][0]]; q->y = ys[k_quad[k][1]];
        q->u = us[k_quad[k][0]]; q->v = vs[k_quad[k][1]];
        q->col = cols[k_quad[k][0]][k_quad[k][1]];
        q->lx = q->x - cx; q->ly = q->y - cy;
        q->hx = Wp / 2; q->hy = Hp / 2;
        q->radius = R; q->mode = mode;
    }
}

void uip_rect_hgrad(float x, float y, float w, float h, float radius, uint32_t left, uint32_t right) {
    if (w > 0 && h > 0) rect_common(x, y, w, h, radius, left, right, left, right, 0, 0, 0, 0, 0);
}

// ---- the game's lettering (game_font.cpp) ----
static bool gfont_ready(void) {
    if (gfont_srv) return true;
    static bool tried = false;
    if (tried || !d3d_dev()) return false;
    tried = true;
    int w = 0, h = 0;
    const uint32_t* px = game_font_atlas(&w, &h);
    if (!px) return false;
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = (UINT)w; td.Height = (UINT)h; td.MipLevels = 1; td.ArraySize = 1; td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_IMMUTABLE; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    // premultiplied alpha (the UI's blend): the atlas is opaque or clear, so as it is
    D3D11_SUBRESOURCE_DATA sd = {px, (UINT)w * 4, 0};
    if (FAILED(d3d_dev()->CreateTexture2D(&td, &sd, &gfont_tex))) return false;
    d3d_dev()->CreateShaderResourceView(gfont_tex, nullptr, &gfont_srv);
    return gfont_srv != nullptr;
}
int uip_game_text_ok(void) { int w, h; return game_font_atlas(&w, &h) != nullptr; }
// Width of a string in the game's lettering, each pixel `px` virtual units.
// (the size a source pixel really gets: whole screen pixels, as uip_game_text draws it)
static float gfont_px(float px) { float step = floorf(px * g_scale + 0.5f); if (step < 1) step = 1; return g_scale > 0 ? step / g_scale : px; }
float uip_game_text_w(const char* s, float px) {
    float w = 0;
    for (; *s; s++) if (const GameGlyph* g = game_font_glyph(0, (unsigned char)*s)) w += g->adv;
    return w * gfont_px(px);
}
float uip_game_text_h(float px) { return game_font_height() * gfont_px(px); }
// Draw a string (capitals and spaces) in the game's lettering at (x, y) = its top left, each source pixel `px`
// virtual units (snapped to whole screen pixels so it stays crisp), style 0 plain / 1 highlighted.
void uip_game_text(float x, float y, float px, int style, float alpha, const char* s) {
    if (!gfont_ready()) return;
    int aw = 0, ah = 0;
    game_font_atlas(&aw, &ah);
    float step = floorf(px * g_scale + 0.5f);
    if (step < 1) step = 1;
    float X = floorf(g_ox + x * g_scale + 0.5f), Y = floorf(g_oy + y * g_scale + 0.5f);
    const uint32_t c = rgba_to_abgr(0xFFFFFF00u | (uint32_t)(alpha * 255.0f + 0.5f));
    for (; *s; s++) {
        const GameGlyph* g = game_font_glyph(style, (unsigned char)*s);
        if (!g) continue;
        if (g->w > 0) {
            const float x0 = X, y0 = Y, x1 = X + g->w * step, y1 = Y + g->h * step;
            const float xs[2] = {x0, x1}, ys[2] = {y0, y1};
            const float us[2] = {(float)g->x / aw, (float)(g->x + g->w) / aw}, vs[2] = {(float)g->y / ah, (float)(g->y + g->h) / ah};
            UVtx* v = push(6);
            for (int k = 0; k < 6; k++) {
                memset(&v[k], 0, sizeof v[k]);
                v[k].x = xs[k_quad[k][0]]; v[k].y = ys[k_quad[k][1]];
                v[k].u = us[k_quad[k][0]]; v[k].v = vs[k_quad[k][1]];
                v[k].col = c; v[k].mode = 3;
            }
        }
        X += g->adv * step;
    }
}

// ---- menu art ----
// The fighting-style portraits built at start-up from the player's own sprite ROMs (menu_art.cpp); a
// different one each time the menu opens. menu_art.png (or .jpg) next to the exe replaces them.
struct ArtTex { ID3D11Texture2D* tex; ID3D11ShaderResourceView* srv; int w, h; };
static std::vector<ArtTex> arts;
static ID3D11ShaderResourceView* art_srv;    // the one being shown
static int art_w, art_h, art_tried, art_fit, art_cur = -1;
static std::vector<int> art_bag;              // shuffled order still to show
static const GUID k_CLSID_WICImagingFactory = {0xcacaf262, 0x9370, 0x4615, {0xa1, 0x3b, 0x9f, 0x55, 0x39, 0xda, 0x4c, 0x0a}};
static const GUID k_IID_IWICImagingFactory = {0xec5ec8a9, 0xc395, 0x4314, {0x9c, 0x77, 0x54, 0xd7, 0xa9, 0x35, 0xff, 0x70}};
static const GUID k_GUID_WICPixelFormat32bppPBGRA = {0x6fddc324, 0x4e03, 0x4bfe, {0xb1, 0x85, 0x3d, 0x77, 0x76, 0x8d, 0xc9, 0x10}};

static void add_art(const void* px, int w, int h) {   // premultiplied BGRA
    ArtTex a = {nullptr, nullptr, w, h};
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = (UINT)w; td.Height = (UINT)h; td.MipLevels = 1; td.ArraySize = 1; td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_IMMUTABLE; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA sd = {px, (UINT)w * 4, 0};
    if (SUCCEEDED(d3d_dev()->CreateTexture2D(&td, &sd, &a.tex)) &&
        SUCCEEDED(d3d_dev()->CreateShaderResourceView(a.tex, nullptr, &a.srv)))
        arts.push_back(a);
    else rel(a.tex);
}

static void load_art_file() {
    static const char* names[] = {"menu_art.png", "menu_art.jpg", "menu_art.jpeg"};
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    IWICImagingFactory* wic = nullptr;
    if (FAILED(CoCreateInstance(k_CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, k_IID_IWICImagingFactory, (void**)&wic)))
        return;
    for (const char* name : names) {
        if (!arts.empty()) break;
        std::string p = fe_path(name);
        if (GetFileAttributesA(p.c_str()) == INVALID_FILE_ATTRIBUTES) continue;
        wchar_t wpath[MAX_PATH * 2];
        MultiByteToWideChar(CP_ACP, 0, p.c_str(), -1, wpath, MAX_PATH * 2);
        IWICBitmapDecoder* dec = nullptr;
        IWICBitmapFrameDecode* frame = nullptr;
        IWICFormatConverter* conv = nullptr;
        if (FAILED(wic->CreateDecoderFromFilename(wpath, nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &dec)))
            continue;
        UINT w = 0, h = 0;
        if (SUCCEEDED(dec->GetFrame(0, &frame)) && SUCCEEDED(wic->CreateFormatConverter(&conv)) &&
            SUCCEEDED(conv->Initialize(frame, k_GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0,
                                       WICBitmapPaletteTypeCustom)) &&
            SUCCEEDED(conv->GetSize(&w, &h)) && w > 0 && h > 0 && w <= 8192 && h <= 8192) {
            uint8_t* px = (uint8_t*)malloc((size_t)w * h * 4);
            if (px && SUCCEEDED(conv->CopyPixels(nullptr, w * 4, w * h * 4, px))) {
                add_art(px, (int)w, (int)h);
                if (!arts.empty()) fe_log("ui: menu art %s (%ux%u)", p.c_str(), w, h);
            }
            free(px);
        }
        rel(conv); rel(frame); rel(dec);
    }
    wic->Release();
}

static void show_art(int i) {
    art_cur = i;
    art_srv = arts[i].srv; art_w = arts[i].w; art_h = arts[i].h;
}

static void load_art() {
    art_tried = 1;
    load_art_file();
    art_fit = arts.empty();     // a picture of the player's own covers the panel; the portraits sit on the right
    if (arts.empty()) {
        for (const MenuArt& m : menu_art_all()) {
            // the portraits' black backdrop becomes see-through, so they sit on the panel itself
            std::vector<uint32_t> px(m.pixels);
            for (uint32_t& c : px) if ((c & 0xFFFFFF) == 0) c = 0;
            add_art(px.data(), m.w, m.h);
        }
        if (!arts.empty()) fe_log("ui: menu art: %zu fighting-style portraits", arts.size());
    }
    if (arts.empty()) return;
    if (art_cur >= 0 && art_cur < (int)arts.size()) show_art(art_cur);   // after a device reset: keep it
    else uip_art_next();
}

void uip_art_next(void) {
    if (!art_tried) { if (d3d_dev()) load_art(); return; }
    if (arts.empty()) return;
    static std::mt19937 rng(GetTickCount());
    if (art_bag.empty()) {       // a new shuffled round, never starting with the one just shown
        for (int i = 0; i < (int)arts.size(); i++) art_bag.push_back(i);
        std::shuffle(art_bag.begin(), art_bag.end(), rng);
        if (art_bag.size() > 1 && art_bag.back() == art_cur) std::swap(art_bag.front(), art_bag.back());
    }
    int i = art_bag.back();
    art_bag.pop_back();
    show_art(i);
}

int uip_art_available(void) {
    if (!art_tried && d3d_dev()) load_art();
    return !art_srv ? 0 : art_fit ? 2 : 1;
}

void uip_art(float x, float y, float w, float h, float radius, float alpha) {
    if (!art_srv || w <= 0 || h <= 0) return;
    uint32_t c = 0xFFFFFF00u | (uint32_t)(alpha * 255.0f + 0.5f);
    float ra = w / h, ia = (float)art_w / (float)art_h;
    if (art_fit) {
        // a portrait: whole, full height, against the right-hand edge (cropped on the left if wider)
        float pw = h * ia;
        if (pw <= w) rect_common(x + w - pw, y, pw, h, radius, c, c, c, c, 2, 0, 0, 1, 1);
        else rect_common(x, y, w, h, radius, c, c, c, c, 2, 1 - w / pw, 0, 1, 1);
        return;
    }
    // cover: crop the image to the rectangle's shape, keeping the right-hand side (where the subject is)
    float u0 = 0, u1 = 1, v0 = 0, v1 = 1;
    if (ia > ra) { float keep = ra / ia; u0 = 1 - keep; }
    else { float keep = ia / ra; v0 = (1 - keep) / 2; v1 = v0 + keep; }
    rect_common(x, y, w, h, radius, c, c, c, c, 2, u0, v0, u1, v1);
}

// ---- icons (the move list's "&name;") ----
// icons\<name>.png (or .bmp, .jpg) next to the exe, looked for the first time a name is drawn, scaled to ICON_PX
// pixels tall and packed into one texture (rows of icons), uploaded before the next draw. A missing file is
// remembered too, so the folder isn't searched every frame; a new graphics device starts over.
enum { ICON_AW = 1024, ICON_AH = 1024, ICON_PX = 96 };
struct IconSlot { float u0, v0, u1, v1, aspect; bool ok; };
static std::unordered_map<std::string, IconSlot> g_icons;
static std::vector<uint32_t> g_icon_pix;
static int g_icon_x, g_icon_y;              // where the next one goes
static bool g_icon_dirty;
static ID3D11Texture2D* icon_tex;
static ID3D11ShaderResourceView* icon_srv;

static bool icon_load(const std::string& name, IconSlot* slot) {
    for (char c : name) if (!isalnum((unsigned char)c) && c != '_' && c != '-') return false;
    static const char* const exts[] = {".png", ".bmp", ".jpg", ".jpeg"};
    std::string path;
    for (const char* e : exts) {
        std::string p = fe_path(("icons\\" + name + e).c_str());
        if (GetFileAttributesA(p.c_str()) != INVALID_FILE_ATTRIBUTES) { path = p; break; }
    }
    if (path.empty()) return false;
    if (g_icon_pix.empty()) g_icon_pix.assign((size_t)ICON_AW * ICON_AH, 0);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    IWICImagingFactory* wic = nullptr;
    if (FAILED(CoCreateInstance(k_CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, k_IID_IWICImagingFactory, (void**)&wic)))
        return false;
    bool ok = false;
    wchar_t wpath[MAX_PATH * 2];
    MultiByteToWideChar(CP_ACP, 0, path.c_str(), -1, wpath, MAX_PATH * 2);
    IWICBitmapDecoder* dec = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICFormatConverter* conv = nullptr;
    IWICBitmapScaler* sc = nullptr;
    UINT w = 0, h = 0;
    if (SUCCEEDED(wic->CreateDecoderFromFilename(wpath, nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &dec)) &&
        SUCCEEDED(dec->GetFrame(0, &frame)) && SUCCEEDED(wic->CreateFormatConverter(&conv)) &&
        SUCCEEDED(conv->Initialize(frame, k_GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0,
                                   WICBitmapPaletteTypeCustom)) &&
        SUCCEEDED(conv->GetSize(&w, &h)) && w > 0 && h > 0) {
        UINT sw = (UINT)((float)w * ICON_PX / (float)h + 0.5f), sh = ICON_PX;
        if (sw < 1) sw = 1;
        if (sw > ICON_AW) sw = ICON_AW;
        if (g_icon_x + (int)sw + 2 > ICON_AW) { g_icon_x = 0; g_icon_y += ICON_PX + 2; }   // next row
        if (g_icon_y + ICON_PX > ICON_AH) fe_log("ui: no room for icon %s", name.c_str());
        else if (SUCCEEDED(wic->CreateBitmapScaler(&sc)) && SUCCEEDED(sc->Initialize(conv, sw, sh, WICBitmapInterpolationModeFant))) {
            std::vector<uint32_t> px((size_t)sw * sh);
            if (SUCCEEDED(sc->CopyPixels(nullptr, sw * 4, sw * sh * 4, (BYTE*)px.data()))) {
                for (UINT y = 0; y < sh; y++)
                    memcpy(&g_icon_pix[(size_t)(g_icon_y + (int)y) * ICON_AW + g_icon_x], &px[(size_t)y * sw], sw * 4);
                slot->u0 = (float)g_icon_x / ICON_AW; slot->u1 = (float)(g_icon_x + (int)sw) / ICON_AW;
                slot->v0 = (float)g_icon_y / ICON_AH; slot->v1 = (float)(g_icon_y + (int)sh) / ICON_AH;
                slot->aspect = (float)w / (float)h;
                g_icon_x += (int)sw + 2;
                g_icon_dirty = ok = true;
                fe_log("ui: icon %s (%ux%u)", path.c_str(), w, h);
            }
        }
    }
    rel(sc); rel(conv); rel(frame); rel(dec);
    wic->Release();
    return ok;
}

float uip_icon(const char* name, float x, float cy, float h, float alpha, int draw) {
    if (!d3d_dev() || h <= 0) return 0;
    auto it = g_icons.find(name);
    if (it == g_icons.end()) {
        IconSlot s = {};
        s.ok = icon_load(name, &s);
        it = g_icons.emplace(name, s).first;
    }
    const IconSlot& s = it->second;
    if (!s.ok) return 0;
    const float w = h * s.aspect;
    if (draw) {
        const uint32_t c = 0xFFFFFF00u | (uint32_t)(alpha * 255.0f + 0.5f);
        rect_common(x, cy - h / 2, w, h, 0, c, c, c, c, 4, s.u0, s.v0, s.u1, s.v1);
    }
    return w;
}

static void icon_upload(ID3D11DeviceContext* ctx) {
    if (!g_icon_dirty) return;
    g_icon_dirty = false;
    if (!icon_tex) {
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = ICON_AW; td.Height = ICON_AH; td.MipLevels = 1; td.ArraySize = 1; td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(d3d_dev()->CreateTexture2D(&td, nullptr, &icon_tex)) ||
            FAILED(d3d_dev()->CreateShaderResourceView(icon_tex, nullptr, &icon_srv))) { rel(icon_tex); return; }
    }
    ctx->UpdateSubresource(icon_tex, 0, nullptr, g_icon_pix.data(), ICON_AW * 4, 0);
}

static int utf8_next(const char** p) {
    // never steps past the terminating zero, even in a sequence cut short
    const unsigned char* s = (const unsigned char*)*p;
    int c = *s++, more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
    if (more) c &= more == 3 ? 7 : more == 2 ? 15 : 31;
    for (; more > 0; more--) {
        if ((*s & 0xC0) != 0x80) { c = '?'; break; }
        c = (c << 6) | (*s++ & 63);
    }
    *p = (const char*)s;
    return c;
}

float uip_text_w(int font, const char* s) {
    Font* f = &g_fonts[font];
    float w = 0;
    while (*s) w += next_glyph(f, &s)->adv;
    return w / g_font_scale;
}

float uip_line_h(int font) { return g_fonts[font].line_h / g_font_scale; }

void uip_text(float x, float y, int font, uint32_t col, const char* s) {
    Font* f = &g_fonts[font];
    float px = floorf(g_ox + x * g_scale + 0.5f), py = floorf(g_oy + y * g_scale + 0.5f);
    uint32_t c = rgba_to_abgr(col);
    while (*s) {
        Glyph* g = next_glyph(f, &s);
        if (g->w > 0) {
            float x0 = px + g->xoff, y0 = py + g->yoff, x1 = x0 + g->w, y1 = y0 + g->h;
            float xs[2] = {x0, x1}, ys[2] = {y0, y1}, us[2] = {g->u0, g->u1}, vs[2] = {g->v0, g->v1};
            UVtx* v = push(6);
            for (int k = 0; k < 6; k++) {
                memset(&v[k], 0, sizeof v[k]);
                v[k].x = xs[k_quad[k][0]]; v[k].y = ys[k_quad[k][1]];
                v[k].u = us[k_quad[k][0]]; v[k].v = vs[k_quad[k][1]];
                v[k].col = c; v[k].mode = 1;
            }
        }
        px += g->adv;
    }
}

// ---------------------------------------------------------------- GPU objects
static ID3D11VertexShader* uvs;
static ID3D11PixelShader* ups;
static ID3D11InputLayout* ulayout;
static ID3D11Buffer *ubuf, *ucb;
static int ubuf_cap;
static ID3D11BlendState* ublend;
static ID3D11SamplerState* usamp;
static int g_ui_failed;
int ui_d3d_failed(void) { return g_ui_failed; }

static const char k_ui_shader[] =
    "cbuffer C : register(b0) { float2 screen; float2 pad; };\n"
    "Texture2D<float> atlas : register(t0); SamplerState s0 : register(s0); Texture2D art : register(t1);\n"
    "Texture2D gfont : register(t2); SamplerState s1 : register(s1); Texture2D icons : register(t3);\n"
    "struct VI { float2 pos : POSITION; float2 uv : TEXCOORD0; float4 col : COLOR0; float2 lp : TEXCOORD1;\n"
    "            float2 hs : TEXCOORD2; float4 prm : TEXCOORD3; float4 bcol : COLOR1; };\n"
    "struct VO { float4 pos : SV_Position; float2 uv : TEXCOORD0; float4 col : COLOR0; float2 lp : TEXCOORD1;\n"
    "            nointerpolation float2 hs : TEXCOORD2; nointerpolation float4 prm : TEXCOORD3; nointerpolation float4 bcol : COLOR1; };\n"
    "VO vs(VI i) { VO o; o.pos = float4(i.pos.x / screen.x * 2 - 1, 1 - i.pos.y / screen.y * 2, 0, 1);\n"
    "  o.uv = i.uv; o.col = i.col; o.lp = i.lp; o.hs = i.hs; o.prm = i.prm; o.bcol = i.bcol; return o; }\n"
    "float sdbox(float2 p, float2 b, float r) { float2 q = abs(p) - b + r; return length(max(q, 0)) + min(max(q.x, q.y), 0) - r; }\n"
    "float4 ps(VO i) : SV_Target {\n"
    "  if (i.prm.w > 3.5) { float4 t = icons.Sample(s0, i.uv); return t * i.col.a; }\n"
    "  if (i.prm.w > 2.5) { float4 t = gfont.Sample(s1, i.uv); return t * i.col.a; }\n"
    "  if (i.prm.w > 0.5 && i.prm.w < 1.5) { float a = atlas.Sample(s0, i.uv) * i.col.a; return float4(i.col.rgb * a, a); }\n"
    "  if (i.prm.w > 1.5) { float d2 = sdbox(i.lp, i.hs, i.prm.x); float cov = 1 - smoothstep(-0.7, 0.7, d2);\n"
    "    float4 t = art.Sample(s0, i.uv); float a = cov * i.col.a; return t * a; }\n"
    "  float d = sdbox(i.lp, i.hs, i.prm.x);\n"
    "  float aa = max(i.prm.z, 0.7);\n"
    "  float cover = 1 - smoothstep(-aa, aa, d);\n"
    "  float4 c = i.col;\n"
    "  if (i.prm.y > 0) {\n"
    "    float bd = abs(d + i.prm.y * 0.5) - i.prm.y * 0.5;\n"
    "    float bm = (1 - smoothstep(-0.7, 0.7, bd)) * i.bcol.a;\n"
    "    c.rgb = lerp(c.rgb * c.a, i.bcol.rgb, bm); c.a = bm + c.a * (1 - bm);\n"
    "    if (c.a > 0) c.rgb /= c.a;\n"
    "  }\n"
    "  float a = c.a * cover; return float4(c.rgb * a, a); }\n";

static int ui_init_gpu() {
    ID3D11Device* dev = d3d_dev();
    D3DCompileFn compile = d3d_compiler();
    if (!dev || !compile) return 0;
    ID3DBlob *vb = nullptr, *pb = nullptr, *err = nullptr;
    if (FAILED(compile(k_ui_shader, sizeof k_ui_shader - 1, "ui", nullptr, nullptr, "vs", "vs_4_0", 0, 0, &vb, &err)) ||
        FAILED(compile(k_ui_shader, sizeof k_ui_shader - 1, "ui", nullptr, nullptr, "ps", "ps_4_0", 0, 0, &pb, &err))) {
        if (err) { fe_log("ui: shader: %s", (const char*)err->GetBufferPointer()); err->Release(); }
        rel(vb);
        return 0;
    }
    dev->CreateVertexShader(vb->GetBufferPointer(), vb->GetBufferSize(), nullptr, &uvs);
    dev->CreatePixelShader(pb->GetBufferPointer(), pb->GetBufferSize(), nullptr, &ups);
    D3D11_INPUT_ELEMENT_DESC el[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 8, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 16, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 1, DXGI_FORMAT_R32G32_FLOAT, 0, 20, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 2, DXGI_FORMAT_R32G32_FLOAT, 0, 28, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 3, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 36, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 1, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 52, D3D11_INPUT_PER_VERTEX_DATA, 0},
    };
    dev->CreateInputLayout(el, 7, vb->GetBufferPointer(), vb->GetBufferSize(), &ulayout);
    rel(vb); rel(pb);
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = 16; bd.Usage = D3D11_USAGE_DYNAMIC; bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER; bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    dev->CreateBuffer(&bd, nullptr, &ucb);
    D3D11_BLEND_DESC b = {};
    b.RenderTarget[0].BlendEnable = TRUE;
    b.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE; b.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    b.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    b.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE; b.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    b.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    b.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    dev->CreateBlendState(&b, &ublend);
    D3D11_SAMPLER_DESC sm = {};
    sm.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sm.AddressU = sm.AddressV = sm.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sm.MaxLOD = D3D11_FLOAT32_MAX;
    dev->CreateSamplerState(&sm, &usamp);
    sm.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    dev->CreateSamplerState(&sm, &usamp_point);
    return uvs && ups && ulayout && ucb && ublend && usamp && usamp_point;
}

void ui_d3d_release(void) {
    rel(uvs); rel(ups); rel(ulayout); rel(ubuf); rel(ucb); rel(ublend); rel(usamp); rel(usamp_point);
    rel(gfont_srv); rel(gfont_tex);
    rel(atlas_srv); rel(atlas_tex);
    gdi_release();
    for (ArtTex& t : arts) { rel(t.srv); rel(t.tex); }
    arts.clear();
    rel(icon_srv); rel(icon_tex);
    g_icons.clear(); g_icon_pix.clear(); g_icon_x = g_icon_y = 0; g_icon_dirty = false;
    art_bag.clear();
    art_srv = nullptr;
    art_tried = 0;
    ubuf_cap = 0;
    g_font_scale = 0;
}

// Draw the overlay UI on top of the current render target (the window's back buffer).
void ui_d3d_render(int w, int h) {
    if (g_ui_failed || w <= 0 || h <= 0) return;
    if (!uvs && !ui_init_gpu()) { g_ui_failed = 1; fe_log("ui: overlay unavailable"); return; }
    float scale = (float)h / 1080.0f;
    if (fabsf(scale - g_font_scale) > 0.001f && !build_atlas(scale)) { g_ui_failed = 1; return; }
    g_scale = scale; g_ox = 0; g_oy = 0;
    uv_n = 0;
    ui_draw((float)w / scale, 1080.0f, g_ui_fps);
    ID3D11DeviceContext* ctx = d3d_ctx();
    if (g_atlas_dirty && atlas_tex) {          // characters drawn into the atlas this frame
        ctx->UpdateSubresource(atlas_tex, 0, nullptr, g_atlas_pix.data(), AW, 0);
        g_atlas_dirty = false;
    }
    if (!uv_n) return;
    icon_upload(ctx);
    if (uv_n > ubuf_cap) {
        rel(ubuf);
        ubuf_cap = uv_n * 2;
        D3D11_BUFFER_DESC bd = {};
        bd.ByteWidth = (UINT)(sizeof(UVtx) * (size_t)ubuf_cap); bd.Usage = D3D11_USAGE_DYNAMIC;
        bd.BindFlags = D3D11_BIND_VERTEX_BUFFER; bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(d3d_dev()->CreateBuffer(&bd, nullptr, &ubuf))) { ubuf = nullptr; ubuf_cap = 0; return; }
    }
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(ctx->Map(ubuf, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return;
    memcpy(m.pData, uv_list, sizeof(UVtx) * (size_t)uv_n);
    ctx->Unmap(ubuf, 0);
    if (SUCCEEDED(ctx->Map(ucb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
        float* f = (float*)m.pData;
        f[0] = (float)w; f[1] = (float)h; f[2] = f[3] = 0;
        ctx->Unmap(ucb, 0);
    }
    D3D11_VIEWPORT vp = {0, 0, (FLOAT)w, (FLOAT)h, 0, 1};
    ctx->RSSetViewports(1, &vp);
    ctx->RSSetState(nullptr);
    UINT stride = sizeof(UVtx), offset = 0;
    ctx->IASetVertexBuffers(0, 1, &ubuf, &stride, &offset);
    ctx->IASetInputLayout(ulayout);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(uvs, nullptr, 0);
    ctx->PSSetShader(ups, nullptr, 0);
    ctx->VSSetConstantBuffers(0, 1, &ucb);
    ID3D11ShaderResourceView* srvs[4] = {atlas_srv, art_srv, gfont_srv, icon_srv};
    ctx->PSSetShaderResources(0, 4, srvs);
    ID3D11SamplerState* samps[2] = {usamp, usamp_point};
    ctx->PSSetSamplers(0, 2, samps);
    ctx->OMSetBlendState(ublend, nullptr, 0xFFFFFFFF);
    ctx->Draw((UINT)uv_n, 0);
    ctx->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
}
