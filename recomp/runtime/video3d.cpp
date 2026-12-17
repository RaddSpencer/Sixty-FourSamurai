// HNG64 3D: display-list commands, geometry from the vertex ROMs, transform/light/clip, and a
// perspective-correct textured rasteriser into a 512x512 colour + depth buffer.
//
// Port of MAME src/mame/snk/hng64_3d.ipp (LGPL-2.1+, David Haywood, Angelo Salese, ElSemi,
// Andrew Gardner, Andrew Zaferakis) and the triangle/clipper parts of src/devices/video/poly.h
// (BSD-3-Clause, Ville Linde, Aaron Giles). Names follow MAME for side-by-side comparison.
// MAME renders each display list as soon as it's uploaded (dl_upload_w); so do we.
#include "hw.h"
#include "hw_mem.h"
#include "game.h"
#include "video.h"
#include "hd3d.h"
#include "normal_stroke.h"
#include "gekko_frame.h"
#include "koyoku_profile.h"
#include "trail_opacity.h"
#include "frontend/settings.h"
#include "savestate.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <map>
#include <vector>

extern uint16_t g_color_buffer_3d[512 * 512];
extern uint16_t g_blend_buffer_3d[512 * 512];   // translucent colour over each 3D pixel (0: none), video.cpp

namespace {
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef int16_t s16; typedef int32_t s32;

std::vector<u8> m_texturerom;   // 16 MB: 16 pages of 1024x1024 8-bit texels
std::vector<u16> m_vertsrom;    // vt01/vt02/vt03 interleaved 16-bit words
float g_depth_buffer_3d[512 * 512];

// SS64 Haohmaru 623+B. Only these 18 display-list blocks form the two gold arcs.
// The 6-frame normal slashes, hit effects and other palette users keep their original materials.
static uint8_t arc_phase(u32 id) {
    if (id < 0x03D202 || id > 0x03D279 || (id - 0x03D202) % 7) return 0;
    static const bool enabled = !std::strcmp(g_game.rom_folder, "sams64") && !std::getenv("SS64_ORIGINAL_ARC");
    return enabled ? 1 + (id - 0x03D202) / 7 : 0;
}

// A separate, depth-tested overlay keeps scenery and the defender visible through
// the ribbon even when the arcade submits those opaque polygons after the effect.
#include "effect_alpha.h"
struct ArcPixel { float z; u16 color; u8 alpha; u8 fixed:1, cardOwner:2; };
static ArcPixel arc_pixels[512*512];
static bool arc_active=false;

struct polyVert {
    float worldCoords[4]{};
    float texCoords[2]{};
    float normal[4]{};
    float clipCoords[4]{};
    float light = 0;
};

#include "normal_trails.h"
#include "tsujikaze.h"
#include "kogetsu.h"
#include "sweep145.h"
#include "blade_material.h"
#include "koyoku.h"

struct polygon {
    int n = 0;
    polyVert vert[10]{};
    float faceNormal[4]{};
    bool visible = false, flatShade = false, blend = false;
    u8 texIndex = 0, tex4bpp = 0;
    u16 texPageSmall = 0;
    u32 palOffset = 0;
    u16 colorIndex = 0;
    u16 texscrollx = 0, texscrolly = 0;
    u16 tex_mask_x = 1024, tex_mask_y = 1024;
    // The same polygon for the high-resolution renderer: clipped to a view HD_WIDE_CLIP times
    // wider than the screen (the GPU clips to what it shows), so widescreen has the sides.
    u8 arc = 0, effect_alpha = 0, gekko_side = 0, cardOwner = 0;
    int hdn = 0;
    HdVert hd[10]{};
};
const float HD_WIDE_CLIP = 4.0f;

const int HNG64_MAX_POLYGONS = 10000;
std::vector<polygon> m_polys(HNG64_MAX_POLYGONS);

// 3D state
u16 m_texturescrollx = 0, m_texturescrolly = 0, m_paletteState3d = 0;
u16 m_modelscalex = 0, m_modelscaley = 0, m_modelscalez = 0;
float m_projectionMatrix[16]{}, m_modelViewMatrix[16]{}, m_cameraMatrix[16]{};
float m_lightStrength = 0, m_lightVector[3]{};
u32 m_dl_upload = 0;

// 3D viewport ("scissor") in 512x512 buffer coordinates, inclusive. Full screen by default;
// set from the projection packet (see setCameraProjectionMatrix).
int g_view_left = 0, g_view_right = 512, g_view_top = 0, g_view_bottom = 512;
// Image offset in buffer pixels, from projection packet words 1-2 (0 except on "how to play").
float g_view_offx = 0.0f, g_view_offy = 0.0f;

// Triangles recorded for the high-resolution renderer (hd3d.h), cleared with the 3D buffer.
std::vector<HdTri> g_hd_tris;

u8 texture_wrapsize(int i) {   // MAME m_texture_wrapsize_table, bytes at 0x30000010
    u32 w = hw_phys_words(0x30000010 + (i & ~3))[0];
    return (u8)(w >> (24 - 8 * (i & 3)));
}

// ---- math (MAME 3D utility code) --------------------------------------------------------------
void matmul4(float* product, const float* a, const float* b) {
    float tmp[16];
    for (int i = 0; i < 4; i++) {
        const float ai0 = a[0 + i], ai1 = a[4 + i], ai2 = a[8 + i], ai3 = a[12 + i];
        tmp[0 + i] = ai0 * b[0] + ai1 * b[1] + ai2 * b[2] + ai3 * b[3];
        tmp[4 + i] = ai0 * b[4] + ai1 * b[5] + ai2 * b[6] + ai3 * b[7];
        tmp[8 + i] = ai0 * b[8] + ai1 * b[9] + ai2 * b[10] + ai3 * b[11];
        tmp[12 + i] = ai0 * b[12] + ai1 * b[13] + ai2 * b[14] + ai3 * b[15];
    }
    memcpy(product, tmp, sizeof(tmp));   // (MAME writes in place; a == product there is safe per column)
}
void vecmatmul4(float* product, const float* a, const float* b) {
    const float bi0 = b[0], bi1 = b[1], bi2 = b[2], bi3 = b[3];
    product[0] = bi0 * a[0] + bi1 * a[4] + bi2 * a[8] + bi3 * a[12];
    product[1] = bi0 * a[1] + bi1 * a[5] + bi2 * a[9] + bi3 * a[13];
    product[2] = bi0 * a[2] + bi1 * a[6] + bi2 * a[10] + bi3 * a[14];
    product[3] = bi0 * a[3] + bi1 * a[7] + bi2 * a[11] + bi3 * a[15];
}
float vecDotProduct(const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
void setIdentity(float* m) { for (int i = 0; i < 16; i++) m[i] = 0.0f; m[0] = m[5] = m[10] = m[15] = 1.0f; }
float uToF(u16 input) { return float(s16(input)) / 32768.0f; }
void normalize(float* x) {
    const double l = sqrt((double)x[0] * x[0] + (double)x[1] * x[1] + (double)x[2] * x[2]);
    x[0] = float(x[0] / l); x[1] = float(x[1] / l); x[2] = float(x[2] / l);
}

// ---- clipping (MAME poly.h frustum_clip_*) ------------------------------------------------------
struct ClipVert { float x, y, z, w; float p[5]; };

int frustum_clip_w(const ClipVert* v, int n, ClipVert* out) {
    if (n <= 0) return 0;
    const float W_PLANE = 0.000001f;
    ClipVert clipv[10]; int cv = 0; int previ = n - 1;
    for (int i = 0; i < n; i++) {
        int s1 = (v[i].w < W_PLANE) ? -1 : 1, s2 = (v[previ].w < W_PLANE) ? -1 : 1;
        if (s1 * s2 < 0) {
            float wdiv = v[previ].w - v[i].w;
            if (wdiv == 0.0f) return 0;
            float t = fabsf((W_PLANE - v[previ].w) / wdiv);
            ClipVert& c = clipv[cv++];
            c.x = v[previ].x + (v[i].x - v[previ].x) * t; c.y = v[previ].y + (v[i].y - v[previ].y) * t;
            c.z = v[previ].z + (v[i].z - v[previ].z) * t; c.w = v[previ].w + (v[i].w - v[previ].w) * t;
            for (int p = 0; p < 5; p++) c.p[p] = v[previ].p[p] + (v[i].p[p] - v[previ].p[p]) * t;
            if (cv >= 10) break;
        }
        if (s1 > 0 && cv < 10) clipv[cv++] = v[i];
        previ = i;
    }
    memcpy(out, clipv, sizeof(ClipVert) * cv);
    return cv;
}

int frustum_clip(const ClipVert* v, int n, ClipVert* out, int axis, int sign) {
    if (n <= 0) return 0;
    ClipVert clipv[10]; int cv = 0; int previ = n - 1;
    for (int i = 0; i < n; i++) {
        const float* v1a = &v[i].x; const float* v2a = &v[previ].x;
        float a1 = sign ? v1a[axis] : -v1a[axis], a2 = sign ? v2a[axis] : -v2a[axis];
        int s1 = (a1 <= v[i].w) ? 1 : -1, s2 = (a2 <= v[previ].w) ? 1 : -1;
        if (s1 * s2 < 0) {
            float wdiv = (v[previ].w - a2) - (v[i].w - a1);
            if (wdiv == 0.0f) return 0;
            float t = fabsf((v[previ].w - a2) / wdiv);
            ClipVert& c = clipv[cv++];
            c.x = v[previ].x + (v[i].x - v[previ].x) * t; c.y = v[previ].y + (v[i].y - v[previ].y) * t;
            c.z = v[previ].z + (v[i].z - v[previ].z) * t; c.w = v[previ].w + (v[i].w - v[previ].w) * t;
            for (int p = 0; p < 5; p++) c.p[p] = v[previ].p[p] + (v[i].p[p] - v[previ].p[p]) * t;
            if (cv >= 10) break;
        }
        if (s1 > 0 && cv < 10) clipv[cv++] = v[i];
        previ = i;
    }
    memcpy(out, clipv, sizeof(ClipVert) * cv);
    return cv;
}

int frustum_clip_all(ClipVert* v, int n) {
    n = frustum_clip_w(v, n, v);
    for (int axis = 0; axis < 3; axis++)
        for (int sign = 0; sign < 2; sign++) n = frustum_clip(v, n, v, axis, sign);
    return n;
}

// ---- rasteriser (MAME poly.h render_triangle, single-threaded) ------------------------------------
struct RVert { float x, y; float p[7]; };
struct RenderData {
    u8 tex4bpp, texIndex; u16 texPageSmall; u32 palOffset; u16 colorIndex; bool blend;
    u16 texscrollx, texscrolly, tex_mask_x, tex_mask_y;
    u8 arc, effect_alpha, cardOwner;
};

inline s32 round_coordinate(float value) {
    if (value >= 2147483647.0f) return 2147483647;
    const float ipart = floorf(value);
    if (ipart < -2147483648.0f) return (s32)0x80000000;
    return s32(ipart) + ((value - ipart > 0.5f) ? 1 : 0);
}

// Diagnostics (env SAMS_3DSTATS): polygons and texels drawn, printed every 250 frames.
// blocks_*: polygon blocks (about one model each) by where their wide-view polygons lie across: inside
// the 4:3 area (x 0-512), across its edge, or wholly outside it (in the widescreen margins).
struct Stats3d { uint64_t flat, textured, texel_set, texel_clear, by_page[16], tex4, blocks_in, blocks_edge, blocks_out; };
Stats3d g_stats3d{};
const bool g_stats3d_on = getenv("SAMS_3DSTATS") != nullptr;
void stats3d_frame() {
    static uint32_t last = 0;
    const uint32_t f = hw_frame_number();
    if (!g_stats3d_on || f == last) return;
    const bool due = f / 250 != last / 250;   // the first 3D frame of each 250 (WR draws 3D on odd frames only)
    last = f;
    if (!due) return;
    Stats3d& s = g_stats3d;
    fprintf(stderr, "[3dstats] to frame %u: polys flat %llu textured %llu (4bpp %llu); texels set %llu clear %llu; pages",
            f, (unsigned long long)s.flat, (unsigned long long)s.textured, (unsigned long long)s.tex4,
            (unsigned long long)s.texel_set, (unsigned long long)s.texel_clear);
    for (int i = 0; i < 16; i++) if (s.by_page[i]) fprintf(stderr, " %d:%llu", i, (unsigned long long)s.by_page[i]);
    fprintf(stderr, "; blocks inside 4:3 %llu, across its edge %llu, wholly outside %llu\n",
            (unsigned long long)s.blocks_in, (unsigned long long)s.blocks_edge, (unsigned long long)s.blocks_out);
    s = {};
}

const bool g_mame_blend_depth = getenv("BURIKI_MAME_BLEND_DEPTH") != nullptr;
// Test switch: translucent pixels don't write depth (the rule from 2026-11-17 to 2026-12-04), see below.
const bool g_blend_nodepth = getenv("SAMS_BLEND_NODEPTH") != nullptr;

// Diagnostic (env SAMS_TEXLOG=dir, off by default), for exporting the textures in the game's colours:
// which texels the rasteriser reads, per texture page, palette offset and bit depth, and the 3D palette's
// colours the first time each combination is used. Written at exit as dir/texlog_<page>_<pal>_<bpp>.bin:
// a 1024x1024 coverage bitmap (128 KB, bit si*1024+ti, row si) then 256 palette words (00RRGGBB, big-endian).
struct TexLogEntry { std::vector<u8> bits; u32 pal[256]; };
std::vector<std::pair<u32, TexLogEntry>>* g_texlog = nullptr;
std::string g_texlog_dir;
bool g_texlog_on = [] {
    if (const char* e = getenv("SAMS_TEXLOG")) { g_texlog_dir = e; g_texlog = new std::vector<std::pair<u32, TexLogEntry>>; }
    return g_texlog != nullptr;
}();
void texlog_write() {
    for (auto& kv : *g_texlog) {
        char name[64];
        snprintf(name, sizeof name, "/texlog_%X_%03X_%d.bin", kv.first >> 16, (kv.first >> 1) & 0x7ff, (kv.first & 1) ? 4 : 8);
        if (FILE* f = fopen((g_texlog_dir + name).c_str(), "wb")) {
            fwrite(kv.second.bits.data(), 1, kv.second.bits.size(), f);
            for (u32 w : kv.second.pal) { const u8 be[4] = {(u8)(w >> 24), (u8)(w >> 16), (u8)(w >> 8), (u8)w}; fwrite(be, 1, 4, f); }
            fclose(f);
        }
    }
}
TexLogEntry& texlog_entry(const RenderData& rd) {
    static size_t last = 0;
    const u32 key = ((u32)rd.texIndex << 16) | ((rd.palOffset & 0x7ff) << 1) | (rd.tex4bpp ? 1 : 0);
    if (last < g_texlog->size() && (*g_texlog)[last].first == key) return (*g_texlog)[last].second;
    for (size_t i = 0; i < g_texlog->size(); i++)
        if ((*g_texlog)[i].first == key) { last = i; return (*g_texlog)[i].second; }
    if (g_texlog->empty()) atexit(texlog_write);
    g_texlog->push_back({key, TexLogEntry{}});
    TexLogEntry& e = g_texlog->back().second;
    e.bits.assign(1024 * 1024 / 8, 0);
    const u32* pram = hw_phys_words(0x20200000);
    const u32 palbase = ((hw_phys_words(0x20208000)[0x4c / 4] >> 16) & 1) ? 0x800 : 0;
    for (int i = 0; i < 256; i++) e.pal[i] = pram[((rd.palOffset + i) & 0x7ff) | palbase];
    last = g_texlog->size() - 1;
    return e;
}

// Diagnostics (env SAMS_PROBE=x,y,frame): print every polygon that reaches pixel (x, y) of the 512x448 3D
// picture on that frame, with its model (ROM offset), texture, texel and whether it passed the depth test.
u32 g_probe_rom;
// Diagnostics (env SAMS_BLENDSTATS): every 600 frames, translucent pixels by palette and model: how many landed
// on 3D (shown) and on empty 3D (dropped).
const bool g_blendstats_on = getenv("SAMS_BLENDSTATS") != nullptr;
void blendstats_add(u32 pal, u32 rom, bool on3d) {
    static std::map<std::pair<u32, u32>, std::pair<uint64_t, uint64_t>> m;
    static u32 last = 0;
    const u32 f = hw_frame_number();
    if (f / 600 != last / 600 && !m.empty()) {
        for (auto& [k, v] : m) fprintf(stderr, "[blend] frames %u-: pal %03X rom %06X shown %llu dropped %llu\n", last / 600 * 600, k.first, k.second,
                                        (unsigned long long)v.first, (unsigned long long)v.second);
        m.clear();
    }
    last = f;
    auto& v = m[{pal, rom}];
    (on3d ? v.first : v.second)++;
}
struct Probe { int x = -1, y = -1; u32 frame = 0; };
const Probe& probe_cfg() {
    static const Probe p = [] { Probe q; if (const char* e = getenv("SAMS_PROBE")) sscanf(e, "%d,%d,%u", &q.x, &q.y, &q.frame); return q; }();
    return p;
}
inline bool probe_hit(s32 scanline, int x) {
    const Probe& p = probe_cfg();
    if (p.x != x) return false;
    const u32 f = hw_frame_number();
    if (f < p.frame || f > p.frame + 2) return false;
    static int lo = 9999, hi = -1; static u32 lf = 0;
    if (f != lf) { if (hi >= 0) fprintf(stderr, "[probe] frame %u: rows %d-%d reached at x %d\n", lf, lo, hi, x); lo = 9999; hi = -1; lf = f; }
    lo = std::min(lo, (int)scanline); hi = std::max(hi, (int)scanline);
    return p.y == scanline;
}

void render_texture_scanline(s32 scanline, s32 startx, s32 stopx, const float* start, const float* dpdx, const RenderData& rd) {
    if (scanline > 511 || scanline < 0) return;
    TexLogEntry* tl = g_texlog_on ? &texlog_entry(rd) : nullptr;
    float z = start[0], w = start[1], light = start[2], s = start[5], t = start[6];
    const float dz = dpdx[0], dw = dpdx[1], dlight = dpdx[2], ds = dpdx[5], dt = dpdx[6];
    u16* colorBuffer = &g_color_buffer_3d[scanline * 512];
    u16* blendBuffer = &g_blend_buffer_3d[scanline * 512];
    float* depthBuffer = &g_depth_buffer_3d[scanline * 512];
    const u8* textureOffset = &m_texturerom[(size_t)rd.texIndex * 1024 * 1024];
    const int textPageSub = (rd.texPageSmall & 0xc000) >> 14;
    const int texPageHorizOffset = (rd.texPageSmall & 0x3f80) >> 7;
    const int texPageVertOffset = rd.texPageSmall & 0x007f;

    for (int x = startx; x < stopx; x++) {
        if (probe_hit(scanline, x)) {
            const float sc = s / w * 1024.0f, tc = t / w * 1024.0f;
            int pe = -1;
            {
                float S = sc + ((rd.texscrolly & 0x3fff) >> 5), T = tc + ((rd.texscrollx & 0x3fff) >> 5);
                if (textPageSub & 2) { T = fmodf(T, (float)rd.tex_mask_x) + 8.0f * texPageHorizOffset; S = fmodf(S, (float)rd.tex_mask_y) + 8.0f * texPageVertOffset; }
                const int ti = (int)T & 1023, si = (int)S & 1023;
                pe = rd.tex4bpp ? ((textureOffset[si * 512 + (ti >> 1)] >> ((ti & 1) * 4)) & 15) : textureOffset[si * 1024 + ti];
                fprintf(stderr, "[probe] tex rom %06X page %X %dbpp sub %04X mask %ux%u pal %03X blend %d texel row %d col %d (raw %.1f %.1f) entry %d z %g depth %s\n",
                        g_probe_rom, rd.texIndex, rd.tex4bpp ? 4 : 8, rd.texPageSmall, rd.tex_mask_x, rd.tex_mask_y, rd.palOffset & 0x7ff, rd.blend,
                        si, ti, sc, tc, pe, z, z < depthBuffer[x & 511] ? "pass" : "FAIL");
            }
        }
        if (z < depthBuffer[x & 511]) {
            const float sCorrect = s / w, tCorrect = t / w, rCorrect = light / w;
            float textureS = sCorrect * 1024.0f, textureT = tCorrect * 1024.0f;
            textureS += (rd.texscrolly & 0x3fff) >> 5;
            textureT += (rd.texscrollx & 0x3fff) >> 5;
            if (textPageSub & 2) {
                textureT = fmodf(textureT, (float)rd.tex_mask_x); textureT += 8.0f * texPageHorizOffset;
                textureS = fmodf(textureS, (float)rd.tex_mask_y); textureS += 8.0f * texPageVertOffset;
            }
            int ti = (int)textureT & 1023, si = (int)textureS & 1023;
            if (tl) tl->bits[(si * 1024 + ti) >> 3] |= (u8)(1 << (ti & 7));
            u16 paletteEntry; // Character-bank dye slots can exceed 0xff.
            if (rd.tex4bpp) {
                paletteEntry = textureOffset[si * 512 + (ti >> 1)];
                paletteEntry = (ti & 1) ? ((paletteEntry >> 4) & 0x0f) : (paletteEntry & 0x0f);
            } else paletteEntry = textureOffset[si * 1024 + ti];
            if (g_stats3d_on) (paletteEntry ? g_stats3d.texel_set : g_stats3d.texel_clear)++;
            const bool wing=koyoku::active(rd.arc);
            const bool dyed=blade::active(rd.arc);
            if(dyed)paletteEntry=blade::bright(rd.arc);
            else if(wing)paletteEntry=0x90+int(rCorrect+.5f);
            else if(custom_palette(rd.arc)) paletteEntry=arc_color(rd.arc);
            if (paletteEntry != 0) {
                const u8 lightval = (u8)(rCorrect / 16.0f);
                u16 color = ((rd.palOffset + paletteEntry) & 0x7ff) | (lightval << 12);
                // DEVIATION FROM MAME (env BURIKI_MAME_BLEND_DEPTH=1 restores MAME's rule): a 50%-blended
                // (translucent) pixel is kept apart in the blend buffer and mixed over whatever ends up below it
                // in the composite (3D drawn there, else the 2D picture), and a black one adds no colour at all
                // (video.cpp). Warriors Rage draws translucent black shadow meshes that reach past the ground's
                // far edge: blended with the 2D backdrop (MAME) they made a dark band where the floor meets the
                // backdrop, which hardware footage doesn't show (NOTES.md). Translucent bodies (Yuga's second
                // form) still show over the backdrop. It writes depth, as in MAME: WR's curved pieces of that
                // mesh, drawn before the ground, hide the ground behind them, which gives the floor the rounded
                // far edge seen on hardware.
                if (rd.effect_alpha) {
                    // Keep the original palette and the zero-texel cutout. The nearest
                    // smoke panel is composited once, after opaque geometry.
                    ArcPixel& px=arc_pixels[scanline*512+(x&511)];
                    if(!px.alpha || z<px.z)px={z,color,rd.effect_alpha,true,0};
                } else if (rd.arc) {
                    const float firstRow=tenha::active(rd.arc) ? 19631.f : 17583.f;
                    float u=std::clamp((sCorrect*32768.f-firstRow)/1921.f,0.f,1.f);
                    if (arc_reversed(rd.arc)) u=1.f-u;
                    const float edge=std::min(1.f, u*14.f);
                    const float tip=std::clamp((arc_end(rd.arc)-tCorrect*1024.f)/10.f,0.f,1.f);
                    const float rim=std::max(0.f, 1.f-std::abs(u-0.14f)*9.f);
                    float a=arc_opacity(rd.arc)*edge*(1.f-u)*(0.84f+0.55f*u+0.34f*rim)*tip;
                    if(dyed){
                        const float x=std::clamp(sCorrect,0.f,1.f), t=std::clamp(tCorrect,0.f,1.f);
                        const float d=blade::thin(rd.arc) ? std::abs(2.f*x-1.f) : x;
                        const float rim=std::max(0.f,1.f-(blade::thin(rd.arc) ? d*2.f : std::abs(d-.18f)*7.f));
                        a=arc_opacity(rd.arc)*(.25f+.75f*std::min(1.f,9.f*std::min(t,1.f-t)))*
                          ((blade::thin(rd.arc) ? .38f : .22f)+.54f*(1.f-d)+.32f*rim);
                        color=(rd.palOffset+(d>.45f ? blade::dark(rd.arc) : blade::bright(rd.arc)))&0x7ff;
                    } else if(wing) {
                        const auto& pose=koyoku::poses[rd.arc-koyoku::first_phase];
                        const float r=std::sqrt(sCorrect*sCorrect+tCorrect*tCorrect);
                        const float x=std::clamp(.045f+.92f*(pose.radius/pose.width-r),0.f,1.f);
                        const float end=.5f*(pose.end-pose.start);
                        const float taper=std::clamp(5.f*(1.f-std::abs(std::atan2(tCorrect,sCorrect))/end),0.f,1.f);
                        const float line=std::max(0.f,1.f-std::abs(x-.21f)*10.f);
                        a=arc_opacity(rd.arc)*taper*std::min(1.f,x*12.f)*(1.f-x)*(.91f+.42f*x+.29f*line);
                        if(line>.50f)color=(rd.palOffset+0x90)&0x7ff;
                    } else if(custom_palette(rd.arc)) {
                        const float x=std::clamp(sCorrect,0.f,1.f), y=std::clamp(tCorrect,0.f,1.f);
                        const float line=std::max(0.f,1.f-std::abs(x-.14f)*12.f);
                        a=arc_opacity(rd.arc)*std::min(1.f,x*18.f)*(1.f-x)*(.82f+.60f*x+.30f*line)
                          *std::min(1.f,12.f*std::min(y,1.f-y));
                        const float fade=std::clamp((x-.24f)/.76f,0.f,1.f);
                        a*=1.f-fade*(.35f+1.25f*std::abs(y-.5f));
                        if(rd.cardOwner && line>.50f)color=(rd.palOffset+0x21)&0x7ff; // sword glint
                        else if(line>.56f && arc_color(rd.arc)>1)color=(rd.palOffset+arc_color(rd.arc)-1)&0x7ff;
                        if(seiko::active(rd.arc)){
                            const float thread=std::max(0.f,1.f-std::abs(x-.28f-.19f*y)*38.f);
                            a=std::min(1.f,a+arc_opacity(rd.arc)*(.24f*thread+.15f*line));
                            if(thread>.48f || line>.70f)color=(rd.palOffset+1)&0x7ff;
                        }
                    }
                    ArcPixel& px=arc_pixels[scanline*512+(x&511)];
                    if (!px.alpha || z<px.z)
                        px={z,color,(u8)std::lround(a*255.f),false,rd.cardOwner};
                    arc_active=true;
                } else if (rd.blend && !g_mame_blend_depth) {
                    if (g_blendstats_on) blendstats_add(rd.palOffset & 0x7ff, g_probe_rom, (colorBuffer[x & 511] & 0x07ff) != 0);
                    blendBuffer[x & 511] = color;
                    if (!g_blend_nodepth) depthBuffer[x & 511] = z;
                } else {
                    if (rd.blend) color |= 0x800;
                    colorBuffer[x & 511] = color;
                    blendBuffer[x & 511] = 0;
                    depthBuffer[x & 511] = z;
                }
            }
        }
        z += dz; w += dw; light += dlight; s += ds; t += dt;
    }
}

void render_flat_scanline(s32 scanline, s32 startx, s32 stopx, const float* start, const float* dpdx, const RenderData& rd) {
    if (scanline > 511 || scanline < 0) return;
    float z = start[0];
    const float dz = dpdx[0];
    u16* colorBuffer = &g_color_buffer_3d[scanline * 512];
    float* depthBuffer = &g_depth_buffer_3d[scanline * 512];
    for (int x = startx; x < stopx; x++) {
        if (probe_hit(scanline, x))
            fprintf(stderr, "[probe] flat rom %06X colour %03X z %g depth %s\n", g_probe_rom, (rd.palOffset + rd.colorIndex) & 0x7ff, z,
                    z < depthBuffer[x & 511] ? "pass" : "FAIL");
        if (z < depthBuffer[x & 511]) {
            colorBuffer[x & 511] = (u16)(rd.palOffset + rd.colorIndex);
            g_blend_buffer_3d[scanline * 512 + (x & 511)] = 0;
            depthBuffer[x & 511] = z;
        }
        z += dz;
    }
}

template <int ParamCount, bool Textured>
void render_triangle(const RVert& _v1, const RVert& _v2, const RVert& _v3, const RenderData& rd) {
    // MAME uses visibleArea.set(0, 512, 0, 512) (inclusive); we use the projection window,
    // which is that same rectangle except on the "how to play" screen (see setCameraProjectionMatrix).
    const int clip_left = g_view_left, clip_right = g_view_right, clip_top = g_view_top, clip_bottom = g_view_bottom;
    const RVert *v1 = &_v1, *v2 = &_v2, *v3 = &_v3;
    if (v2->y < v1->y) std::swap(v1, v2);
    if (v3->y < v2->y) { std::swap(v2, v3); if (v2->y < v1->y) std::swap(v1, v2); }

    s32 v1yclip = std::max(round_coordinate(v1->y), clip_top);
    s32 v3yclip = std::min(round_coordinate(v3->y), clip_bottom + 1);
    if (v3yclip - v1yclip <= 0) return;

    const float dxdy_v1v2 = (v2->y == v1->y) ? 0.0f : (v2->x - v1->x) / (v2->y - v1->y);
    const float dxdy_v1v3 = (v3->y == v1->y) ? 0.0f : (v3->x - v1->x) / (v3->y - v1->y);
    const float dxdy_v2v3 = (v3->y == v2->y) ? 0.0f : (v3->x - v2->x) / (v3->y - v2->y);

    float param_start[7] = {}, param_dpdx[7] = {}, param_dpdy[7] = {};
    {
        float a00 = v2->y - v3->y, a01 = v3->x - v2->x, a02 = v2->x * v3->y - v3->x * v2->y;
        float a10 = v3->y - v1->y, a11 = v1->x - v3->x, a12 = v3->x * v1->y - v1->x * v3->y;
        float a20 = v1->y - v2->y, a21 = v2->x - v1->x, a22 = v1->x * v2->y - v2->x * v1->y;
        float det = a02 + a12 + a22;
        if (fabsf(det) < 0.00001f) {
            for (int p = 0; p < ParamCount; p++) param_start[p] = v1->p[p];
        } else {
            float idet = 1.0f / det;
            for (int p = 0; p < ParamCount; p++) {
                param_dpdx[p] = idet * (v1->p[p] * a00 + v2->p[p] * a10 + v3->p[p] * a20);
                param_dpdy[p] = idet * (v1->p[p] * a01 + v2->p[p] * a11 + v3->p[p] * a21);
                param_start[p] = idet * (v1->p[p] * a02 + v2->p[p] * a12 + v3->p[p] * a22);
            }
        }
    }

    for (s32 curscan = v1yclip; curscan < v3yclip; curscan++) {
        const float fully = float(curscan) + 0.5f;
        const float startx = v1->x + (fully - v1->y) * dxdy_v1v3;
        const float stopx = (fully < v2->y) ? v1->x + (fully - v1->y) * dxdy_v1v2 : v2->x + (fully - v2->y) * dxdy_v2v3;
        s32 istartx = round_coordinate(startx), istopx = round_coordinate(stopx);
        if (istartx > istopx) std::swap(istartx, istopx);
        istartx = std::max(istartx, clip_left);
        istopx = std::min(istopx, clip_right + 1);
        if (istartx >= istopx) continue;
        const float fullstartx = float(istartx) + 0.5f;
        float start[7], dpdx[7];
        for (int p = 0; p < ParamCount; p++) {
            start[p] = param_start[p] + fullstartx * param_dpdx[p] + fully * param_dpdy[p];
            dpdx[p] = param_dpdx[p];
        }
        if (Textured) render_texture_scanline(curscan, istartx, istopx, start, dpdx, rd);
        else render_flat_scanline(curscan, istartx, istopx, start, dpdx, rd);
    }
}

static void hd_material(HdTri& t, const polygon* p) {
    t.gekko_side=p->gekko_side;
    t.flat = p->flatShade; t.arc_phase = p->arc; t.effect_alpha=p->effect_alpha;
    t.tex4bpp = p->tex4bpp; t.texIndex = p->texIndex; t.blend = p->blend || p->arc;
    t.texPageSmall = p->texPageSmall; t.colorIndex = p->colorIndex; t.palOffset = p->palOffset;
    t.texscrollx = p->texscrollx; t.texscrolly = p->texscrolly;
    t.tex_mask_x = p->tex_mask_x; t.tex_mask_y = p->tex_mask_y;
}

// The same clipping, perspective divide and viewport apply to live and frozen meshes.
static int project_hd(HdVert* out, const ClipVert* in, int n, float offx, float offy) {
    ClipVert hv[10];
    for (int m = 0; m < n; m++) { hv[m] = in[m]; hv[m].x *= 1.0f / HD_WIDE_CLIP; }
    const int hn = frustum_clip_all(hv, n);
    for (int m = 0; m < hn; m++) {
        const float w = hv[m].w;
        out[m] = {(hv[m].x * HD_WIDE_CLIP / w + 1.0f) * (512.0f / 2.0f) + offx,
                  512.0f - (hv[m].y / w + 1.0f) * (512.0f / 2.0f) + offy,
                  (hv[m].z / w + 1.0f) * 0.5f, w, hv[m].p[0], hv[m].p[1], hv[m].p[2]};
    }
    return hn;
}

#include "ukyo_echo.h"

// Record a polygon (as a fan) for the high-resolution renderer: its wide-clipped copy, with the
// same order and clip rectangle as the software rasteriser uses.
void record_hd(const polygon* p) {
    if (p->hdn < 3 || g_hd_tris.size() > 200000) return;
    for (int j = 1; j < p->hdn - 1; j++) {
        HdTri t{};
        t.v[0] = p->hd[0]; t.v[1] = p->hd[j]; t.v[2] = p->hd[j + 1];
        hd_material(t,p);
        t.clip_l = (int16_t)g_view_left; t.clip_t = (int16_t)g_view_top;
        t.clip_r = (int16_t)g_view_right; t.clip_b = (int16_t)g_view_bottom;
        g_hd_tris.push_back(t);
    }
}

void drawShaded(polygon* p) {
    if (g_stats3d_on) {
        stats3d_frame();
        if (p->flatShade) g_stats3d.flat++;
        else { g_stats3d.textured++; g_stats3d.by_page[p->texIndex & 15]++; g_stats3d.tex4 += p->tex4bpp; }
    }
    if(p->effect_alpha)arc_active=true;
    record_hd(p);
    RenderData rd{p->tex4bpp, p->texIndex, p->texPageSmall, p->palOffset, p->colorIndex, p->blend,
                  p->texscrollx, p->texscrolly, p->tex_mask_x, p->tex_mask_y, p->arc, p->effect_alpha, p->cardOwner};
    if (p->flatShade) {
        for (int j = 1; j < p->n - 1; j++) {
            RVert v[3] = {};
            const polyVert* src[3] = {&p->vert[0], &p->vert[j], &p->vert[j + 1]};
            for (int k = 0; k < 3; k++) { v[k].x = src[k]->clipCoords[0]; v[k].y = src[k]->clipCoords[1]; v[k].p[0] = src[k]->clipCoords[2]; }
            render_triangle<4, false>(v[0], v[1], v[2], rd);
        }
    } else {
        for (int j = 0; j < p->n; j++) {
            p->vert[j].clipCoords[3] = 1.0f / p->vert[j].clipCoords[3];
            p->vert[j].light *= p->vert[j].clipCoords[3];
            p->vert[j].texCoords[0] *= p->vert[j].clipCoords[3];
            p->vert[j].texCoords[1] *= p->vert[j].clipCoords[3];
        }
        for (int j = 1; j < p->n - 1; j++) {
            RVert v[3] = {};
            const polyVert* src[3] = {&p->vert[0], &p->vert[j], &p->vert[j + 1]};
            for (int k = 0; k < 3; k++) {
                v[k].x = src[k]->clipCoords[0]; v[k].y = src[k]->clipCoords[1];
                v[k].p[0] = src[k]->clipCoords[2]; v[k].p[1] = src[k]->clipCoords[3]; v[k].p[2] = src[k]->light;
                v[k].p[5] = src[k]->texCoords[0]; v[k].p[6] = src[k]->texCoords[1];
            }
            render_triangle<7, true>(v[0], v[1], v[2], rd);
        }
    }
}

// ---- display list commands -------------------------------------------------------------------------
void setCameraTransformation(const u16* packet) {
    m_cameraMatrix[0] = uToF(packet[1]); m_cameraMatrix[4] = uToF(packet[2]); m_cameraMatrix[8] = uToF(packet[3]); m_cameraMatrix[3] = 0.0f;
    m_cameraMatrix[1] = uToF(packet[4]); m_cameraMatrix[5] = uToF(packet[5]); m_cameraMatrix[9] = uToF(packet[6]); m_cameraMatrix[7] = 0.0f;
    m_cameraMatrix[2] = uToF(packet[7]); m_cameraMatrix[6] = uToF(packet[8]); m_cameraMatrix[10] = uToF(packet[9]); m_cameraMatrix[11] = 0.0f;
    m_cameraMatrix[12] = uToF(packet[10]); m_cameraMatrix[13] = uToF(packet[11]); m_cameraMatrix[14] = uToF(packet[12]); m_cameraMatrix[15] = 1.0f;
}

void setLighting(const u16* packet) {
    m_lightVector[0] = uToF(packet[3]); m_lightVector[1] = uToF(packet[4]); m_lightVector[2] = uToF(packet[5]);
    m_lightStrength = uToF(packet[9]);
}

void set3dFlags(const u16* packet) {
    m_texturescrollx = packet[1]; m_texturescrolly = packet[2]; m_paletteState3d = packet[8];
    m_modelscalex = packet[5]; m_modelscaley = packet[6]; m_modelscalez = packet[7];
}

// Debug: with BURIKI_LOG3D set, print each distinct projection packet the game sends.
void log_projection(const u16* packet) {
    static bool enabled = getenv("BURIKI_LOG3D") != nullptr;
    static u16 last[16] = {};
    if (!enabled || !memcmp(last, packet, sizeof(last))) return;
    memcpy(last, packet, sizeof(last));
    fprintf(stderr, "[3d] frame %u projection:", hw_frame_number());
    for (int i = 0; i < 16; i++) fprintf(stderr, " %04X", packet[i]);
    fprintf(stderr, "\n");
}

void setCameraProjectionMatrix(const u16* packet) {
    log_projection(packet);
    // DEVIATION FROM MAME. Packet words 10-13 give the projection window in screen pixels
    // relative to the screen centre. Every scene uses the full screen (+-256 x +-224), except
    // Buriki's "how to play" screen: right 0x60, left -0xE0, top 0x90, bottom -0x60, i.e.
    // screen x 32-352, y 80-320, which is exactly the framed monitor on that screen. (Words 1-2,
    // -0x40 and +0x18, are that window's centre.) MAME stretches the window over the whole
    // screen, so the fighters come out ~1.7x too big and outside the frame. Instead we project
    // at the normal full-screen scale (1 unit = 1 pixel) and only draw inside the window, the
    // way a viewport works. Words 1-2 then move the image (x, and y upwards) so the scene is
    // centred in the window; without that the fighters sit 64 px right and 24 px low of the
    // frame compared with hardware footage. For full-screen windows (words 1-2 = 0) this is
    // identical to MAME.
    //
    // Only windows SMALLER than the screen get that treatment. Samurai Shodown 64's fights use a
    // full-size window (512 x 448) shifted up or down by a few dozen lines as the camera moves
    // (e.g. top 0x100, bottom -0xC0). MAME builds the projection from those edges, which moves
    // the whole 3D picture and clips nothing; drawing only inside the window instead left the
    // bottom of the floor undrawn (NOTES.md, "Floor gap"). So a full-size window follows MAME.
    int win_r = s16(packet[10]), win_l = s16(packet[11]);
    const int win_t = s16(packet[12]), win_b = s16(packet[13]);
    // Widescreen: the game may have been told its view is wider (game_view_widen, game.h) so that it also
    // sends what lies in the margins. Its packets then carry those wider left / right edges: divide them
    // back, so the 4:3 picture is projected exactly as the arcade's.
    const float kv = game_view_widen();
    const bool widened = kv > 1.001f && win_r - win_l > 516;
    if (widened) { win_r = (int)lrintf(win_r / kv); win_l = (int)lrintf(win_l / kv); }
    const bool sane = win_r > win_l && win_t > win_b;
    const bool full_size = win_r - win_l >= 512 && win_t - win_b >= 448;
    const bool viewport = sane && !full_size;   // a window inside the screen (Buriki's "how to play")
    if (viewport) {
        const float ky = 512.0f / 448.0f;   // the 512-line buffer is shown on 448 screen lines
        g_view_left = std::max(0, 256 + win_l);
        g_view_right = std::min(512, 256 + win_r);
        g_view_top = std::max(0, (int)lrintf(256.0f - win_t * ky));
        g_view_bottom = std::min(512, (int)lrintf(256.0f - win_b * ky));
        g_view_offx = (float)s16(packet[1]);
        g_view_offy = -(float)s16(packet[2]) * ky;
    } else {
        g_view_left = 0; g_view_right = 512; g_view_top = 0; g_view_bottom = 512;
        g_view_offx = g_view_offy = 0.0f;
    }
    // A viewport projects at the full-screen scale (see above); anything else uses the packet's own
    // window, exactly as MAME does.
    const float kdiv = widened ? kv : 1.0f;
    const float left = viewport ? uToF(0xFF00) : uToF(packet[11]) / kdiv, right = viewport ? uToF(0x0100) : uToF(packet[10]) / kdiv;
    const float top = viewport ? uToF(0x00E0) : uToF(packet[12]), bottom = viewport ? uToF(0xFF20) : uToF(packet[13]);
    const float screenZ = uToF(packet[6]) * uToF(packet[4]) + uToF(packet[6]);
    const float near_ = uToF(packet[5]) * uToF(packet[4]) + uToF(packet[5]);
    const float far_ = -(screenZ * near_) / (screenZ - 2.0f * near_);
    float* m = m_projectionMatrix;
    m[0] = (2.0f * screenZ) / (right - left); m[1] = 0.0f; m[2] = 0.0f; m[3] = 0.0f;
    m[4] = 0.0f; m[5] = (2.0f * screenZ) / (top - bottom); m[6] = 0.0f; m[7] = 0.0f;
    m[8] = (right + left) / (right - left); m[9] = (top + bottom) / (top - bottom);
    m[10] = -((far_ + near_) / (far_ - near_)); m[11] = -1.0f;
    m[12] = 0.0f; m[13] = 0.0f; m[14] = -((2.0f * far_ * near_) / (far_ - near_)); m[15] = 0.0f;}

void recoverStandardVerts(polygon& currentPoly, int m, const u16* chunkOffset_verts, int& counter, const u16* packet) {
    currentPoly.vert[m].worldCoords[0] = uToF(chunkOffset_verts[counter++]);
    currentPoly.vert[m].worldCoords[1] = uToF(chunkOffset_verts[counter++]);
    currentPoly.vert[m].worldCoords[2] = uToF(chunkOffset_verts[counter++]);
    currentPoly.vert[m].worldCoords[3] = 1.0f;
    currentPoly.n = 3;
    counter++;  // "maybe_blend", unused
    currentPoly.vert[m].texCoords[0] = uToF(chunkOffset_verts[counter]);
    if (currentPoly.flatShade) currentPoly.colorIndex = chunkOffset_verts[counter] >> 5;
    counter++;
    currentPoly.vert[m].texCoords[1] = uToF(chunkOffset_verts[counter++]);
    if (packet[1] & 0x0040) {
        currentPoly.vert[m].worldCoords[0] = (currentPoly.vert[m].worldCoords[0] * m_modelscalez) / 0x100;
        currentPoly.vert[m].worldCoords[1] = (currentPoly.vert[m].worldCoords[1] * m_modelscaley) / 0x100;
        currentPoly.vert[m].worldCoords[2] = (currentPoly.vert[m].worldCoords[2] * m_modelscalex) / 0x100;
    }
}

uint64_t g_bad_geometry = 0;

// Diagnostics (env SAMS_OBJDUMP=dir:f1,f2,...): on those frames write every polygon the game sends
// (culled or not) to dir/scene_NNNNN.obj, transformed by its block's object matrix (and the camera, when
// the display list asks for it, as drawn), one OBJ group per polygon block named by its offset in the
// polygon ROM. Materials name the texture page, palette offset and depth (tex_P_palO_8) or flat colour.
// dir/scene_NNNNN.parts lists each block: ROM offset, packet flags, the object matrix (3x4) and camera.
// Palette RAM goes to dir/scene_NNNNN.pal (as SAMS_PALDUMP). A step towards exporting models / stages.
struct ObjDump { FILE* obj = nullptr; FILE* parts = nullptr; uint32_t frame = 0xFFFFFFFFu; int nv = 0; int block = 0; };
ObjDump g_objdump;
bool objdump_active() {
    static std::string dir;
    static std::vector<uint32_t> frames = [] {
        std::vector<uint32_t> v;
        if (const char* e = getenv("SAMS_OBJDUMP")) {
            std::string s = e;
            const size_t colon = s.rfind(':');
            dir = s.substr(0, colon);
            for (size_t p = colon + 1; p < s.size();) {
                size_t c = s.find(',', p); if (c == std::string::npos) c = s.size();
                v.push_back((uint32_t)atoi(s.substr(p, c - p).c_str())); p = c + 1;
            }
        }
        return v;
    }();
    if (frames.empty()) return false;
    const uint32_t f = hw_frame_number();
    if (f == g_objdump.frame) return g_objdump.obj != nullptr;
    if (g_objdump.obj) { fclose(g_objdump.obj); fclose(g_objdump.parts); g_objdump.obj = g_objdump.parts = nullptr; }
    g_objdump.frame = f;
    if (std::find(frames.begin(), frames.end(), f) == frames.end()) return false;
    char name[64];
    snprintf(name, sizeof name, "/scene_%05u", f);
    g_objdump.obj = fopen((dir + name + ".obj").c_str(), "w");
    g_objdump.parts = fopen((dir + name + ".parts").c_str(), "w");
    if (!g_objdump.obj || !g_objdump.parts) { if (g_objdump.obj) fclose(g_objdump.obj); if (g_objdump.parts) fclose(g_objdump.parts); g_objdump.obj = g_objdump.parts = nullptr; return false; }
    if (FILE* pf = fopen((dir + name + ".pal").c_str(), "wb")) {
        const uint32_t* pal = hw_phys_words(0x20200000);
        for (int i = 0; i < 0x1000; i++) { const uint8_t be[4] = {(uint8_t)(pal[i] >> 24), (uint8_t)(pal[i] >> 16), (uint8_t)(pal[i] >> 8), (uint8_t)pal[i]}; fwrite(be, 1, 4, pf); }
        fclose(pf);
    }
    g_objdump.nv = 0; g_objdump.block = 0;
    fprintf(g_objdump.obj, "# frame %u: polygon blocks as the game sent them\n", f);
    return true;
}

#include "gekko_capture.h"
#include "replica_arc.h"
#include "sanren_rin.h"
#include "sanren_sweep.h"
enum class Mount { Native, Replica, Sweep, Rin };
void recoverPolygonBlock(const u16* packet, int& numPolys, Mount mount=Mount::Native) {
    float objectMatrix[16];
    setIdentity(objectMatrix);
    objectMatrix[8] = uToF(packet[7]); objectMatrix[4] = uToF(packet[8]); objectMatrix[0] = uToF(packet[9]); objectMatrix[3] = 0.0f;
    objectMatrix[9] = uToF(packet[10]); objectMatrix[5] = uToF(packet[11]); objectMatrix[1] = uToF(packet[12]); objectMatrix[7] = 0.0f;
    objectMatrix[10] = uToF(packet[13]); objectMatrix[6] = uToF(packet[14]); objectMatrix[2] = uToF(packet[15]); objectMatrix[11] = 0.0f;
    objectMatrix[12] = uToF(packet[4]); objectMatrix[13] = uToF(packet[5]); objectMatrix[14] = uToF(packet[6]); objectMatrix[15] = 1.0f;

    const u32 threeDOffset = (u32(packet[2]) << 16) | u32(packet[3]);
    g_probe_rom = threeDOffset;
    const bool effects=g_settings.enhanced_visual_effects!=0;
    const u8 phase=effects?arc_phase(threeDOffset):0;
    if ((uint64_t)threeDOffset * 3 + 21 > m_vertsrom.size()) { g_bad_geometry++; return; }
    const u16* threeDPointer = &m_vertsrom[(size_t)threeDOffset * 3];

    u32 address[4], size[4];
    address[0] = threeDPointer[0]; address[1] = threeDPointer[1];
    const u32 megaOffset = threeDPointer[2];
    address[2] = threeDPointer[3]; address[3] = threeDPointer[4];
    size[0] = threeDPointer[6]; size[1] = threeDPointer[7];
    size[2] = threeDPointer[9]; size[3] = threeDPointer[10];
    for (auto& a : address) a |= (megaOffset << 16);

    if (g_game.skip_3d_block && g_game.skip_3d_block(threeDOffset, packet[1])) return;   // (picture only: e.g. the viewer's shadow)
    static const bool trace_fx=std::getenv("SS64_TRACE_FX")!=nullptr;
    if(trace_fx && !(packet[1]&8) && size[0] && size_t(address[0])*3+3<=m_vertsrom.size()) {
        const auto* face=&m_vertsrom[size_t(address[0])*3];
        fprintf(stderr,"[fx] %u %06X %04X %04X %04X %06X\n",hw_frame_number(),
                threeDOffset,packet[1],face[1],face[2],address[0]);
    }
    u8 effectAlpha=0, gekkoSide=0;
    // Some water meshes have no faces in the first section.
    unsigned section=0;
    while(section<4 && !size[section])++section;
    if(section<4 && size_t(address[section])*3+3<=m_vertsrom.size()){
        const auto* face=&m_vertsrom[size_t(address[section])*3];
        if(sogetsu_replacement_on())gekkoSide=gekko_capture::observe(threeDOffset,packet[1],face[1],face[2],objectMatrix);
        const bool pillar=face[1]==0x8205 && effect_alpha::sequence(threeDOffset,0x005680,25);
        if(effects && (!pillar || sogetsu_replacement_on()))
            effectAlpha=effect_alpha::select(threeDOffset,packet[1],face[1],face[2]);
        static const bool traceAlpha=std::getenv("SS64_TRACE_EFFECT_ALPHA")!=nullptr;
        if(traceAlpha && effectAlpha)fprintf(stderr,"[effect-alpha] %u %06X %u\n",
            hw_frame_number(),threeDOffset,unsigned(effectAlpha));
    }
    const auto* trail=effects?normal_fx::select(threeDOffset,address,size,packet[1]):nullptr;
    auto& owner=normal_fx::anchors[(packet[1]>>8)&1];
    if((packet[1]&8) && !trail)owner.add(objectMatrix);
    float anchor[3]{};
    sanren_sweep::Pose blade;
    if(mount==Mount::Replica || mount==Mount::Sweep){
        const int first=mount==Mount::Replica?6:12;
        if(!trail || !trail->ribbon() || trail->profile<first || trail->profile>=first+6)return;
    }
    if(mount==Mount::Rin){
        const u8 brush=koyoku_mesh::select(threeDOffset,address,size,packet[1]);
        if(!brush)return;
        sanren_rin::attach(objectMatrix,(packet[1]>>8)&1,brush-koyoku::first_phase);
    }
    if(trail) {
        if(mount==Mount::Replica)replica_arc::attach(objectMatrix,trail->profile);
        else if(mount==Mount::Sweep){
            blade.capture(objectMatrix,(packet[1]>>8)&1,trail->profile-12);
            setIdentity(objectMatrix); // only this extra ribbon is already in world space
        }
        else owner.local(objectMatrix,anchor);
        static const bool trace_anchor=std::getenv("SS64_TRACE_TRAILS")!=nullptr;
        if(trace_anchor)fprintf(stderr,"[inward] %u %.1f %.1f %.1f\n",hw_frame_number(),anchor[0],anchor[1],anchor[2]);
    }
    const bool dump = objdump_active();
    if (dump) {
        fprintf(g_objdump.parts, "block %d rom %06X flags %04X dl %08X obj", g_objdump.block, threeDOffset, packet[1], m_dl_upload);
        for (int i = 0; i < 16; i++) fprintf(g_objdump.parts, " %g", objectMatrix[i]);
        fprintf(g_objdump.parts, " pal3d %04X scale %04X %04X %04X cam", m_paletteState3d, m_modelscalex, m_modelscaley, m_modelscalez);
        for (int i = 0; i < 16; i++) fprintf(g_objdump.parts, " %g", m_cameraMatrix[i]);
        fprintf(g_objdump.parts, "\n");
        fprintf(g_objdump.obj, "g block%04d_rom%06X\n", g_objdump.block++, threeDOffset);
    }
    std::string dump_mtl;

    auto* echo=effects?ukyo::observe(threeDOffset,packet[1],objectMatrix):nullptr;
    const int wind=effects?tsujikaze::select(threeDOffset,address,size):-1;
    const bool curved=wind>=0 && (wind<9 || wind>12);
    // 8096 = Seikozan. A plain Tsujikaze ends in 80DE with the same IDs.
    const u32 fighterBase=0x8003DBD0u+((packet[1]>>8)&1)*0x2D8;
    static const bool enhanceFinish=!std::getenv("SS64_ORIGINAL_SEIKO");
    const bool finish=wind>=13 && enhanceFinish && hw_read8(fighterBase+3)==0 &&
                      u16(mem_r32(fighterBase+0x70))==0x8096;
    const bool rising=phase && size[0] && size_t(address[0])*3+3<=m_vertsrom.size()
        && m_vertsrom[size_t(address[0])*3+1]==0x9225 && !m_vertsrom[size_t(address[0])*3+2];
    const auto* sweep=effects?sweep145::select(threeDOffset,address,size):nullptr;
    const u8 wing=effects?koyoku_mesh::select(threeDOffset,address,size,packet[1]):0;
    const auto* dye=effects?blade_mesh::select(threeDOffset,address,size):nullptr;
    const bool ribbon=sweep || rising || curved || (trail && trail->ribbon());
    polygon lastPoly;
    for (int k = 0; k < 4; k++) {
        if ((uint64_t)address[k] * 3 >= m_vertsrom.size()) { g_bad_geometry++; continue; }
        const u16* chunkOffset = &m_vertsrom[(size_t)address[k] * 3];
        // For a ribbon every new triangle shares the same material. Reuse
        // the first validated block header and supply its generated vertices.
        const u32 ribbon_faces=sweep ? sweep->faces() :
            mount==Mount::Sweep ? sanren_sweep::faces :
            normal_fx::Strip::segments*2u*normal_fx::Strip::bands;
        const u32 faces=ribbon ? (k==0 ? ribbon_faces : 0u) : size[k];
        for (u32 l = 0; l < faces; l++) {
            if (chunkOffset + 40 > m_vertsrom.data() + m_vertsrom.size()) { g_bad_geometry++; break; }
            if (numPolys >= HNG64_MAX_POLYGONS) return;
            const u8 chunkType = chunkOffset[0] & 0x00ff;
            if (chunkOffset[0] & 0xff00) continue;   // MAME: "Weird!" (note: does not advance either)

            polygon& currentPoly = m_polys[numPolys];
            currentPoly.tex4bpp = (chunkOffset[1] & 0x1000) ? 1 : 0;
            currentPoly.texPageSmall = chunkOffset[2];
            currentPoly.texIndex = chunkOffset[1] & 0x000f;
            currentPoly.tex_mask_x = 1 << texture_wrapsize(currentPoly.texIndex * 2 + 0);
            currentPoly.tex_mask_y = 1 << texture_wrapsize(currentPoly.texIndex * 2 + 1);
            currentPoly.flatShade = !(chunkOffset[1] & 0x8000);
            currentPoly.blend = false;
            currentPoly.palOffset = 0;
            u16 explicitPaletteValue = (chunkOffset[1] & 0x0ff0) >> 4;
            explicitPaletteValue = explicitPaletteValue << 3;
            if (packet[1] & 0x0100) explicitPaletteValue |= ((m_paletteState3d >> 8) & 0x3f) * 0x80;
            currentPoly.palOffset += explicitPaletteValue;
            if (chunkOffset[1] & 0x4000) currentPoly.blend = true;
            if (packet[1] & 0x0080) { currentPoly.texscrollx = m_texturescrollx; currentPoly.texscrolly = m_texturescrolly; }
            else { currentPoly.texscrollx = 0; currentPoly.texscrolly = 0; }

            int chunkLength = 0, counter = 3;
            switch (chunkType) {
            case 0x05: case 0x0f:   // 3 vertices, per-vertex UVs & normals, face normal
                for (int m = 0; m < 3; m++) {
                    recoverStandardVerts(currentPoly, m, chunkOffset, counter, packet);
                    for (int c = 0; c < 3; c++) currentPoly.vert[m].normal[c] = uToF(chunkOffset[counter++]);
                    currentPoly.vert[m].normal[3] = 0.0f;
                }
                for (int c = 0; c < 3; c++) currentPoly.faceNormal[c] = uToF(chunkOffset[counter++]);
                currentPoly.faceNormal[3] = 0.0f;
                chunkLength = counter;
                break;
            case 0x04: case 0x0e: case 0x24: case 0x2e:   // 3 vertices, per-vertex UVs
                for (int m = 0; m < 3; m++) recoverStandardVerts(currentPoly, m, chunkOffset, counter, packet);
                for (int c = 0; c < 3; c++) {
                    const float n = uToF(chunkOffset[counter++]);
                    currentPoly.vert[0].normal[c] = currentPoly.vert[1].normal[c] = currentPoly.vert[2].normal[c] = n;
                }
                currentPoly.vert[0].normal[3] = currentPoly.vert[1].normal[3] = currentPoly.vert[2].normal[3] = 0.0f;
                for (int c = 0; c < 3; c++) currentPoly.faceNormal[c] = currentPoly.vert[2].normal[c];
                currentPoly.faceNormal[3] = 0.0f;
                chunkLength = counter;
                break;
            case 0x87: case 0x97: case 0xd7: case 0xc7:   // 1 vertex (strip), UVs & normals, face normal
                currentPoly.vert[1] = lastPoly.vert[0];
                currentPoly.vert[2] = lastPoly.vert[2];
                recoverStandardVerts(currentPoly, 0, chunkOffset, counter, packet);
                for (int c = 0; c < 3; c++) currentPoly.vert[0].normal[c] = uToF(chunkOffset[counter++]);
                currentPoly.vert[0].normal[3] = 0.0f;
                for (int c = 0; c < 3; c++) currentPoly.faceNormal[c] = uToF(chunkOffset[counter++]);
                currentPoly.faceNormal[3] = 0.0f;
                chunkLength = counter;
                break;
            case 0x86: case 0x96: case 0xb6: case 0xc6: case 0xd6:   // 1 vertex (strip), UVs
                currentPoly.vert[1] = lastPoly.vert[0];
                currentPoly.vert[2] = lastPoly.vert[2];
                recoverStandardVerts(currentPoly, 0, chunkOffset, counter, packet);
                for (int c = 0; c < 4; c++) { currentPoly.vert[0].normal[c] = lastPoly.faceNormal[c]; currentPoly.faceNormal[c] = lastPoly.faceNormal[c]; }
                counter += 3;
                chunkLength = counter;
                break;
            default:
                chunkLength = counter;
                break;
            }

            currentPoly.visible = true;
            currentPoly.hdn = 0;
            lastPoly = currentPoly;
            currentPoly.effect_alpha=effectAlpha;
            currentPoly.cardOwner=mount==Mount::Sweep ? 1+((packet[1]>>8)&1) : 0;
            currentPoly.gekko_side=gekkoSide;
            currentPoly.arc = rising ? phase : 0;
            if (sweep) {
                currentPoly.arc=sweep->phase;
                sweep->triangle(currentPoly.vert,l,packet[1],m_modelscalez,m_modelscaley,m_modelscalex);
            } else if (wind>=0) {
                currentPoly.arc=finish ? seiko::first+(wind-13) : 40+wind;
                if(curved)tsujikaze::triangle(currentPoly.vert,l,wind,finish);
                else tsujikaze::impact(currentPoly.vert,wind);
            } else if (trail) {
                currentPoly.arc=32+((threeDOffset-normal_fx::first)/normal_fx::stride)%6;
                if(ribbon){
                    trail->triangle(currentPoly.vert,l,anchor,(threeDOffset-normal_fx::first)/42);
                    if(mount==Mount::Sweep){
                        // Match Koyokujin's live sash ramp. The strip shader
                        // adds slots 1..6 to this base for the six poses.
                        currentPoly.palOffset=((packet[1]&0x100) ? ((m_paletteState3d>>8)&0x3f)*0x80 : 0)+0x8f;
                        blade.fit(currentPoly.vert);
                    }
                }
                else for(int i=0;i<3;++i)trail->apply(currentPoly.vert[i],anchor);
            } else if (rising) {
                kogetsu::triangle(currentPoly.vert,l,phase);
            }

            if (dump) {
                float mv[16];
                setIdentity(mv);
                if ((m_dl_upload >> 10) & 1) matmul4(mv, mv, m_cameraMatrix);
                matmul4(mv, mv, objectMatrix);
                char mtl[64];
                if (currentPoly.flatShade) snprintf(mtl, sizeof mtl, "flat_%03X", (currentPoly.palOffset + currentPoly.colorIndex) & 0x7ff);
                else snprintf(mtl, sizeof mtl, "tex_%X_pal%03X_%d_sub%04X", currentPoly.texIndex, currentPoly.palOffset & 0x7ff,
                              currentPoly.tex4bpp ? 4 : 8, currentPoly.texPageSmall);
                if (dump_mtl != mtl) { fprintf(g_objdump.obj, "usemtl %s\n", mtl); dump_mtl = mtl; }
                for (int m = 0; m < 3; m++) {
                    float e[4];
                    vecmatmul4(e, mv, currentPoly.vert[m].worldCoords);
                    fprintf(g_objdump.obj, "v %g %g %g\nvt %g %g\n", e[0], e[1], e[2],
                            currentPoly.vert[m].texCoords[1], 1.0f - currentPoly.vert[m].texCoords[0]);
                }
                const int b = g_objdump.nv;
                fprintf(g_objdump.obj, "f %d/%d %d/%d %d/%d\n", b + 1, b + 1, b + 2, b + 2, b + 3, b + 3);
                g_objdump.nv += 3;
            }

            setIdentity(m_modelViewMatrix);
            if ((m_dl_upload >> 10) & 1) matmul4(m_modelViewMatrix, m_modelViewMatrix, m_cameraMatrix);
            matmul4(m_modelViewMatrix, m_modelViewMatrix, objectMatrix);

            if ((packet[1] & 0x0008) && m_lightStrength > 0.0f) {
                for (int v = 0; v < 3; v++) {
                    float transformedNormal[4];
                    vecmatmul4(transformedNormal, objectMatrix, currentPoly.vert[v].normal);
                    normalize(transformedNormal);
                    normalize(m_lightVector);
                    float intensity = vecDotProduct(transformedNormal, m_lightVector) * -1.0f;
                    intensity = (intensity <= 0.0f) ? 0.0f : intensity;
                    intensity *= m_lightStrength * 128.0f;
                    intensity *= 128.0f;
                    if (intensity >= 255.0f) intensity = 255.0f;
                    currentPoly.vert[v].light = intensity;
                }
            } else {
                for (int v = 0; v < 3; v++) currentPoly.vert[v].light = 0;
            }

            if(dye){
                currentPoly.arc=dye->phase;
                currentPoly.palOffset=(packet[1]&0x100) ? ((m_paletteState3d>>8)&0x3f)*0x80 : 0;
                for(int v=0;v<3;++v)dye->shade(currentPoly.vert[v]);
            }else if(wing){
                currentPoly.arc=wing;
                // Page 6 normally uses the fixed red FX ramp at 0x150. Use the
                // fighter's clothing ramp at 0x90 in the live player bank instead.
                currentPoly.palOffset=(packet[1]&0x100) ? ((m_paletteState3d>>8)&0x3f)*0x80 : 0;
                for(int v=0;v<3;++v)koyoku_mesh::expand(currentPoly.vert[v],wing);
            }
            if (echo && !currentPoly.arc) ukyo::capture(*echo, currentPoly, packet[1], m_modelViewMatrix);
            float cullRay[4], cullNorm[4];
            vecmatmul4(cullRay, m_modelViewMatrix, currentPoly.vert[0].worldCoords);
            normalize(cullRay);
            vecmatmul4(cullNorm, m_modelViewMatrix, currentPoly.faceNormal);
            if (packet[1] & 0x0010) currentPoly.visible = vecDotProduct(cullRay, cullNorm) < 0.0f;
            vecmatmul4(cullRay, m_modelViewMatrix, currentPoly.vert[0].worldCoords);
            if (cullRay[2] > 0.0f) currentPoly.visible = false;

            if (currentPoly.visible) {
                ClipVert clipVerts[10];
                for (int m = 0; m < currentPoly.n; m++) {
                    float eyeCoords[4];
                    vecmatmul4(eyeCoords, m_modelViewMatrix, currentPoly.vert[m].worldCoords);
                    vecmatmul4(currentPoly.vert[m].clipCoords, m_projectionMatrix, eyeCoords);
                    clipVerts[m] = {currentPoly.vert[m].clipCoords[0], currentPoly.vert[m].clipCoords[1],
                                    currentPoly.vert[m].clipCoords[2], currentPoly.vert[m].clipCoords[3],
                                    {currentPoly.vert[m].texCoords[0], currentPoly.vert[m].texCoords[1], currentPoly.vert[m].light, 0, 0}};
                }
                currentPoly.hdn = project_hd(currentPoly.hd, clipVerts, currentPoly.n, g_view_offx, g_view_offy);
                const int num_vertices = frustum_clip_all(clipVerts, currentPoly.n);
                currentPoly.n = num_vertices;
                for (int m = 0; m < num_vertices; m++) {
                    polyVert& pv = currentPoly.vert[m];
                    pv.clipCoords[0] = clipVerts[m].x; pv.clipCoords[1] = clipVerts[m].y;
                    pv.clipCoords[2] = clipVerts[m].z; pv.clipCoords[3] = clipVerts[m].w;
                    pv.texCoords[0] = clipVerts[m].p[0]; pv.texCoords[1] = clipVerts[m].p[1]; pv.light = clipVerts[m].p[2];
                }
                for (int m = 0; m < currentPoly.n; m++) {
                    polyVert& pv = currentPoly.vert[m];
                    const float ndx = pv.clipCoords[0] / pv.clipCoords[3];
                    const float ndy = pv.clipCoords[1] / pv.clipCoords[3];
                    const float ndz = pv.clipCoords[2] / pv.clipCoords[3];
                    const float ndw = pv.clipCoords[3];
                    pv.clipCoords[0] = (ndx + 1.0f) * (512.0f / 2.0f) + g_view_offx;
                    pv.clipCoords[1] = 512.0f - (ndy + 1.0f) * (512.0f / 2.0f) + g_view_offy;
                    pv.clipCoords[2] = (ndz + 1.0f) * 0.5f;
                    pv.clipCoords[3] = ndw;
                }
            }

            if(!ribbon)chunkOffset += chunkLength;
            numPolys++;
        }
    }
    if(effects && (threeDOffset==replica_arc::sword || threeDOffset==sanren_rin::sword)){
        Mount mount=Mount::Replica;
        u32 model=replica_arc::first;
        int phase;
        if(threeDOffset==sanren_rin::sword){
            phase=sanren_rin::select(packet[1]);
            if(phase>=0){
                mount=Mount::Rin;
                model=koyoku_mesh::first+phase*koyoku_mesh::stride;
            }else{
                mount=Mount::Sweep;
                phase=sanren_sweep::select(packet[1],objectMatrix);
                model=sanren_sweep::first;
            }
        }else phase=replica_arc::select(packet[1],objectMatrix);
        if(phase>=0){
            u16 arc[16];
            std::copy_n(packet,16,arc);
            if(mount!=Mount::Rin)model+=phase*normal_fx::stride;
            arc[1]&=0x0100; // keep the owner's palette, drop fighter lighting and culling
            arc[2]=u16(model>>16);arc[3]=u16(model);
            recoverPolygonBlock(arc,numPolys,mount);
            g_probe_rom=threeDOffset;
        }
    }
}

bool command3d(const u16* packet) {
    int numPolys = 0;
    // A replay (a rollback re-running frames nobody will see) doesn't draw: the polygon packets are
    // skipped. The packets that set state (camera, lights, flags, projection) are still followed, so the
    // next frame that is drawn starts from the right state. Nothing here is ever read by the game.
    if (packet[0] >= 0x0100 && packet[0] <= 0x0102 && savestate_skip_video()) return true;
    switch (packet[0]) {
    case 0x0000: return false;
    case 0x0001: setCameraTransformation(packet); break;
    case 0x0010: setLighting(packet); break;
    case 0x0011: set3dFlags(packet); break;
    case 0x0012: setCameraProjectionMatrix(packet); break;
    case 0x0100: case 0x0101:
        recoverPolygonBlock(packet, numPolys);
        if (g_stats3d_on) {
            float lo = 1e9f, hi = -1e9f;
            for (int i = 0; i < numPolys; i++)
                if (m_polys[i].visible)
                    for (int m = 0; m < m_polys[i].hdn; m++) { lo = std::min(lo, m_polys[i].hd[m].x); hi = std::max(hi, m_polys[i].hd[m].x); }
            if (lo <= hi) (lo >= 0.0f && hi <= 512.0f ? g_stats3d.blocks_in : hi < 0.0f || lo > 512.0f ? g_stats3d.blocks_out : g_stats3d.blocks_edge)++;
        }
        break;
    case 0x0102: {
        u16 mini[16] = {};
        std::copy_n(&packet[0], 7, mini); mini[7] = mini[11] = mini[15] = 0x7fff;
        recoverPolygonBlock(mini, numPolys);
        if (packet[7] == 1 && packet[8] == 0x0102) {
            u16 mini2[16] = {};
            std::copy_n(&packet[8], 7, mini2); mini2[7] = mini2[11] = mini2[15] = 0x7fff;
            recoverPolygonBlock(mini2, numPolys);
        }
        break;
    }
    default: break;   // 0x1000 / 0x1001: unknown global flags
    }
    for (int i = 0; i < numPolys; i++)
        if (m_polys[i].visible) drawShaded(&m_polys[i]);
    return true;
}

} // namespace

extern "C" void video3d_init(const char* rom_dir) {
    std::string d = std::string(rom_dir) + "/" + g_game.rom_folder + "/";
    auto read = [](const std::string& path) {
        FILE* f = fopen(path.c_str(), "rb");
        if (!f) hw_fatal("can't open %s", path.c_str());
        std::vector<u8> v(0x400000);
        if (fread(v.data(), 1, v.size(), f) != v.size()) hw_fatal("can't read %s", path.c_str());
        fclose(f);
        return v;
    };
    // The game's ROMs (game.h).
    m_texturerom.assign(0x1000000, 0);
    for (const GameRom& r : g_game.textures)
        if (r.file) { auto v = read(d + r.file); memcpy(&m_texturerom[r.offset], v.data(), v.size()); }

    // ROM_REGION16_LE + ROM_GROUPWORD | ROM_SKIP(4): one 16-bit word from each chip of a group of
    // three in turn. A chip's load offset is its group's start plus 0, 2 or 4.
    m_vertsrom.assign(g_game.verts_size / 2, 0);
    for (const GameRom& r : g_game.verts) {
        if (!r.file) continue;
        auto v = read(d + r.file);
        const size_t c = (r.offset % 6) / 2, base = (r.offset - r.offset % 6) / 2;
        for (size_t w = 0; w < v.size() / 2; w++) m_vertsrom[base + w * 3 + c] = (u16)(v[w * 2] | v[w * 2 + 1] << 8);
    }

    // MAME machine_start: texture wrap table defaults to 8 (256 texels).
    uint32_t* wrap = hw_phys_words(0x30000010);
    for (int i = 0; i < 8; i++) wrap[i] = 0x08080808;

    for (auto& z : g_depth_buffer_3d) z = 100.0f;
    setIdentity(m_projectionMatrix); setIdentity(m_modelViewMatrix); setIdentity(m_cameraMatrix);
}

// Display list upload trigger (write to 0x20300200): run the 16 packets at 0x20300000.
extern "C" void video3d_dl_upload(uint32_t data) {
    m_dl_upload = data;
    const uint32_t* w = hw_phys_words(0x20300000);
    u16 dl[0x100];
    for (int i = 0; i < 0x100; i++) dl[i] = (u16)(w[i / 2] >> ((i & 1) ? 0 : 16));
    for (int packetStart = 0; packetStart < 0x100; packetStart += 16)
        if (!command3d(&dl[packetStart])) break;
}

// MAME clear3d (called at vblank when tcram 0x50 bit 16 is set).
extern "C" void video3d_clear(void) {
    // Discard cached poses and water loops on the first disabled frame.
    static bool hadEffects=false, hadWater=false;
    if(g_settings.enhanced_visual_effects)ukyo::begin_frame();
    else if(hadEffects){
        for(auto& s:ukyo::side)s={};
        for(auto& s:kogetsu_echo::side)s={};
        for(auto& s:lightning_echo::side)s={};
        for(auto& s:lst_echo::side)s={};
        for(auto& cue:sanren_sweep::cues)cue={};
    }
    if(!sogetsu_replacement_on() && hadWater){
        for(auto& t:gekko_capture::track)t={};
        for(auto& w:gekko_capture::waves)w={};
    }
    hadEffects=g_settings.enhanced_visual_effects!=0;
    hadWater=sogetsu_replacement_on();
    normal_fx::clear_anchors();
    for (int i = 0; i < 512 * 512; i++) { g_depth_buffer_3d[i] = 100.0f; g_color_buffer_3d[i] = 0; g_blend_buffer_3d[i] = 0; }
    m_paletteState3d = 0;
    setIdentity(m_projectionMatrix); setIdentity(m_modelViewMatrix); setIdentity(m_cameraMatrix);
    g_view_left = 0; g_view_right = 512; g_view_top = 0; g_view_bottom = 512;
    g_view_offx = g_view_offy = 0.0f;
    if (arc_active) { std::memset(arc_pixels,0,sizeof(arc_pixels)); arc_active=false; }
    g_hd_tris.clear();
    gekko::pending={};
}

void video3d_live_tri_count(size_t* n) { *n = g_hd_tris.size(); }
static std::vector<HdTri> g_hd_frame;
void video3d_hd_snapshot(void) {
    g_hd_frame = g_hd_tris;
    gekko::picture=gekko::pending;
    if (arc_active) std::stable_partition(g_hd_frame.begin(),g_hd_frame.end(),
        [](const HdTri& t) { return !t.arc_phase && !t.effect_alpha; });
    if(g_settings.enhanced_visual_effects)ukyo::append(g_hd_frame);
}
uint8_t video3d_card_arc(int index,unsigned side,uint16_t* color) {
    if(arc_pixels[index].cardOwner!=side+1)return 0;
    return video3d_arc_sample(index,color);
}
bool video3d_has_arc() { return arc_active; }
uint8_t video3d_arc_sample(int index, uint16_t* color) {
    const auto& px=arc_pixels[index];
    if (!px.alpha || px.z>=g_depth_buffer_3d[index]) return 0;
    *color=px.color;
    if(px.fixed)return px.alpha;
    // Scale after coverage and depth selection, just as in the HD pass.
    const unsigned scaled=(px.alpha*trail_opacity::percent()+50u)/100u;
    return static_cast<uint8_t>(scaled>255u ? 255u : scaled);
}
const HdTri* video3d_hd_tris(size_t* count) { *count = g_hd_frame.size(); return g_hd_frame.data(); }
const uint8_t* video3d_texture_rom(size_t* size) { *size = m_texturerom.size(); return m_texturerom.data(); }

extern "C" uint64_t video3d_bad_geometry(void) { return g_bad_geometry; }
