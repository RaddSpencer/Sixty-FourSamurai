// High-resolution renderer (Direct3D 11). Redraws the 3D triangles the hardware drew this frame
// (recorded by video3d.cpp) at the output resolution, then composites them with the 2D layers.
//
// It follows the software renderer's rules exactly: the same texture page/wrap/scroll maths, the
// same 16-bit colour value (palette offset + texel, 16 brightness palettes, blend bit), the same
// depth test, the same "colour 0 is see-through" rule and the same 50% blend of translucent pixels into
// the 3D drawn before them (nothing over empty 3D; video3d.cpp). Only the resolution changes, plus optional
// texture smoothing and anti-aliasing.
//
// Cel shading (setting cel_shading) draws the fighters (HdTri::cel) another way: their textures
// flattened into areas of colour, lit in two tones and a highlight, with ink outlines found from the depths and
// normals written next to the colours (kShaderCel, kShaderInk). The stage is drawn as ever. Off, none of it runs.
#include "hd3d.h"
#include "hw.h"
#include "models3d.h"
#include "video_layers.h"
#include "frontend/hd_hook.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

template <class T> void release(T*& p) { if (p) { p->Release(); p = nullptr; } }

ID3D11Device* g_dev = nullptr;
ID3D11DeviceContext* g_ctx = nullptr;
bool g_failed = false;

ID3D11Texture2D* g_tex_rom = nullptr;        ID3D11ShaderResourceView* g_srv_rom = nullptr;
ID3D11Texture2D* g_tex_pal = nullptr;        ID3D11ShaderResourceView* g_srv_pal = nullptr;
ID3D11Texture2D* g_tex_below = nullptr;      ID3D11ShaderResourceView* g_srv_below = nullptr;
ID3D11Texture2D* g_tex_fine[2] = {};         ID3D11ShaderResourceView* g_srv_fine[2] = {};   // the finer layers (HdLayers::fine)
int g_fine_tw = 0, g_fine_th = 0;
ID3D11Texture2D* g_tex_over = nullptr;       ID3D11ShaderResourceView* g_srv_over = nullptr;
ID3D11Texture2D* g_rt_ms = nullptr;          ID3D11RenderTargetView* g_rtv_ms = nullptr;
ID3D11Texture2D* g_ds_ms = nullptr;          ID3D11DepthStencilView* g_dsv_ms = nullptr;
ID3D11Texture2D* g_rt_res = nullptr;         ID3D11ShaderResourceView* g_srv_res = nullptr;
int g_rt_w = 0, g_rt_h = 0, g_rt_samples = 0;
// Cel shading: what the outlines are found from (view-space normal x and y, 1 / distance, what it is), and the 3D
// picture with the outlines drawn in.
ID3D11Texture2D* g_gb = nullptr;             ID3D11RenderTargetView* g_rtv_gb = nullptr;  ID3D11ShaderResourceView* g_srv_gb = nullptr;
ID3D11Texture2D* g_ink = nullptr;            ID3D11RenderTargetView* g_rtv_ink = nullptr; ID3D11ShaderResourceView* g_srv_ink = nullptr;
ID3D11VertexShader* g_vscel = nullptr;  ID3D11PixelShader* g_pscel = nullptr;  ID3D11PixelShader* g_psrest = nullptr;  ID3D11PixelShader* g_psink[2] = {};   // [1]: anti-aliased
ID3D11BlendState* g_bs_cel_blend = nullptr;  // as g_bs_3dblend, writing no outline data
ID3D11Buffer* g_cb_cel = nullptr;

ID3D11VertexShader* g_vs3d = nullptr;  ID3D11PixelShader* g_ps3d = nullptr;  ID3D11InputLayout* g_il3d = nullptr;  ID3D11InputLayout* g_ilcel = nullptr;
ID3D11VertexShader* g_vsfs = nullptr;  ID3D11PixelShader* g_pscomp = nullptr;
ID3D11PixelShader* g_ps2x = nullptr;     // Scale2x pass (smoothed edges)
// Smoothed edges: each 2D layer at 2x, then 4x (render targets, made when first needed). [layer][0 = 2x, 1 = 4x]
ID3D11Texture2D* g_up_tex[2][2] = {};  ID3D11RenderTargetView* g_up_rtv[2][2] = {};  ID3D11ShaderResourceView* g_up_srv[2][2] = {};
ID3D11Buffer* g_vb = nullptr; size_t g_vb_cap = 0;
ID3D11Buffer* g_cb = nullptr;
ID3D11RasterizerState* g_rs = nullptr;
ID3D11RasterizerState* g_rs_side[2] = {};     // the same, but only one side of a triangle: that whose corners run clockwise / anticlockwise
ID3D11DepthStencilState* g_dss_3d = nullptr;  ID3D11DepthStencilState* g_dss_off = nullptr;
ID3D11DepthStencilState* g_dss_3d_blend = nullptr;   // translucent triangles (now the same as g_dss_3d unless SAMS_BLEND_NODEPTH)
float g_hd_wide = 1.0f;   // the last frame's widescreen factor (hd3d_wide_factor)
ID3D11BlendState* g_bs_off = nullptr;
ID3D11BlendState* g_bs_none = nullptr, *g_bs_half = nullptr;     // a figure that is half see-through: first only how far he is, then half of him over the 3D there
ID3D11DepthStencilState* g_dss_same = nullptr;                   // (only what lies just there: his near side, nothing inside him)
ID3D11BlendState* g_bs_3dblend = nullptr;   // translucent triangles: "over" (half of the 3D there; alpha 0.5 over empty)
bool mame_blend() { static const bool on = getenv("BURIKI_MAME_BLEND_DEPTH") != nullptr; return on; }
ID3D11SamplerState* g_samp_point = nullptr;  ID3D11SamplerState* g_samp_linear = nullptr;
ID3D11SamplerState* g_samp_linear_clamp = nullptr;
ID3D11Texture2D* g_tex_glow = nullptr;  ID3D11ShaderResourceView* g_srv_glow = nullptr;  ID3D11SamplerState* g_samp_glow = nullptr;   // the light of effects

// Replacement models: shaders, and what each model has on the graphics card (made when it is first drawn).
struct GpuModel { ID3D11Buffer* vb = nullptr; ID3D11Buffer* ib = nullptr; ID3D11Buffer* bind = nullptr; ID3D11Buffer* drift = nullptr; ID3D11ShaderResourceView* driftv = nullptr; std::vector<ID3D11ShaderResourceView*> tex, area; bool ok = false; };
std::unordered_map<const Model*, GpuModel> g_gpu_models;
ID3D11VertexShader* g_vsmodel = nullptr;  ID3D11PixelShader* g_psmodel = nullptr;  ID3D11PixelShader* g_psmodelcel = nullptr;
ID3D11InputLayout* g_ilmodel = nullptr;   ID3D11Buffer* g_cb_model = nullptr;      ID3D11SamplerState* g_samp_model = nullptr;
int g_model_state = 0;                    // 0 not tried, 1 ready, -1 not available
static_assert(MB_COUNT == 30, "the shader's bones[]");
struct ModelConsts { float bones[MB_COUNT][16], proj[16], off[2], wide, who, centre[4], to[4], pal[4], palref[4], add3d[4], keep[MODEL_AREAS][4], hue[MODEL_AREAS][4], lift[MODEL_AREAS][4]; };
static_assert(MODEL_AREAS == 16, "the shader's keep[], hue[] and area0-3");

struct GpuVert {
    float x, y, z, w;          // buffer px, depth, clip w
    float s, t, light, iw;     // iw: 1 / distance (cel shading)
    uint32_t p0, p1, p2, p3;   // packed per-triangle parameters (see shader)
    float nx, ny, nz, lit;     // cel shading: normal; 0 not a fighter, else 1 + the brightest the light makes it
    float lx, ly, lz, who;     // towards the fighter's light; which fighter
    float bx, by, bz, pad;     // the softened normal the light falls on
};

// GpuVert. (A layout only passes on what the vertex shader it is made with takes in: one for each of the two.)
const D3D11_INPUT_ELEMENT_DESC k_vert_layout[] = {
    {"POS", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
    {"ATTR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 16, D3D11_INPUT_PER_VERTEX_DATA, 0},
    {"PARAMS", 0, DXGI_FORMAT_R32G32B32A32_UINT, 0, 32, D3D11_INPUT_PER_VERTEX_DATA, 0},
    {"NORM", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 48, D3D11_INPUT_PER_VERTEX_DATA, 0},
    {"LIGHT", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 64, D3D11_INPUT_PER_VERTEX_DATA, 0},
    {"BEND", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 80, D3D11_INPUT_PER_VERTEX_DATA, 0},
};

struct Consts {
    float out_w, out_h, xscroll, enable3d;
    uint32_t palbase, smooth_tex, smooth_2d;
    float wide;                // 1 = the arcade's 4:3 view; 4/3 = 16:9 (more of the scene at the sides)
    float lay_m, lay_w;        // 2D layer textures: column of screen x = 0, texture width
    float mame_blend;          // 1: MAME's translucency (env BURIKI_MAME_BLEND_DEPTH), blended with the 2D picture
    uint32_t mode2d;           // 0 the screen filter (smooth_2d), 1 sharp, 2 bilinear, 3 smooth scaling, 4 smoothed edges
    float fine;                // > 0: below and over are this many times as fine as the arcade's picture
    float glow, glow_px[2];    // how strong the light of effects is (0 = none); 1 / the 3D picture's size
};

const char* kShader3D = R"(
Texture2DArray<uint> rom : register(t0);
Texture2D<float4> pal : register(t1);
cbuffer C : register(b0) { float out_w, out_h, xscroll, enable3d; uint palbase, smooth_tex, smooth_2d; float wide; float lay_m, lay_w, mame_blend; uint mode2d; float fine, glow; float2 glow_px; };
Texture2D<float4> glowt : register(t8);
SamplerState glows : register(s3);
// The light slashes, fire and lightning throw (video.cpp glow_build) on a fighter: from where most of it is.
float3 tinge(float3 c, float3 N, float2 px, float hard) {
    if (glow <= 0) return c;
    const float2 at = float2((((px.x * glow_px.x - 0.5) * wide + 0.5) * 512.0 - xscroll + 200.0) / 912.0, px.y * glow_px.y);
    #define LIT(o) glowt.SampleLevel(glows, float2(at.x + (o).x, clamp(at.y + (o).y, 0.005, 0.995) * 0.5 + (o).z), 0).rgb
    const float3 l = LIT(float3(0, 0, 0.5));
    const float top = max(l.r, max(l.g, l.b));
    if (top < 0.004) return c;
    const float3 W = 1;
    const float2 g = float2(dot(LIT(float3(0.022, 0, 0.5)) - LIT(float3(-0.022, 0, 0.5)), W), dot(LIT(float3(0, -0.045, 0.5)) - LIT(float3(0, 0.045, 0.5)), W)) / (dot(l, W) + 0.02);
    const float d = dot(N, normalize(float3(g * 1.6, 0.55)));
    const float lit = lerp(saturate(d * 0.6 + 0.4), 0.25 + 0.75 * smoothstep(0.30, 0.42, d), hard), k = (1 - exp(-8.0 * top)) * lit * glow;
    const float3 hue = pow(l / top, 1.5);
    c *= lerp(1.0, 0.35 + 0.65 * hue, k * 0.8);               // (white clothes can't get brighter: they take on its colour)
    return saturate(c + hue * k * (c * 0.8 + 0.22));
}
struct VI { float4 p : POS; float4 a : ATTR; uint4 q : PARAMS; };
struct VO { float4 pos : SV_Position; float3 a : ATTR; nointerpolation uint4 q : PARAMS; };
VO vs(VI i) {
    VO o;
    float w = i.p.w;
    float nx = (i.p.x / 256.0 - 1.0) / wide, ny = 1.0 - i.p.y / 256.0;
    o.pos = float4(nx * w, ny * w, i.p.z * w, w);
    o.a = i.a.xyz;
    o.q = i.q;
    return o;
}
// q.x: palOffset(16) | colorIndex<<16     q.y: texPageSmall(16) | texIndex<<16 | flags<<24 (1 flat, 2 4bpp, 4 blend)
// q.z: texscrollx | texscrolly<<16         q.w: tex_mask_x | tex_mask_y<<16
uint texel(uint page, bool bpp4, int ti, int si) {
    ti &= 1023; si &= 1023;
    if (bpp4) {
        uint idx = (uint)si * 512u + ((uint)ti >> 1);
        uint b = rom.Load(int4(idx & 1023u, idx >> 10, page, 0));
        return (ti & 1) ? ((b >> 4) & 15u) : (b & 15u);
    }
    return rom.Load(int4(ti, si, page, 0));
}
float4 resolve(uint c16) {
    // MAME composite: colour 0 (low 11 bits) is see-through; bit 11 = 50% blend.
    if ((c16 & 0x7ffu) == 0u) return float4(0, 0, 0, 0);
    float4 c = pal.Load(int3(((c16 & 0xf7ffu) | palbase) & 255u, (((c16 & 0xf7ffu) | palbase) >> 8) & 255u, 0));
    return float4(c.rgb, (c16 & 0x800u) ? 0.5 : 1.0);
}
// The 3D target holds premultiplied colour (rgb already times alpha): anti-aliasing resolves an edge pixel to the
// polygon's colour times its coverage (the target is cleared to 0, 0, 0, 0), and the composite adds it as such.
float4 premul(float4 c) { return float4(c.rgb * c.a, c.a); }
float4 plain(VO i) {
    uint palOffset = i.q.x & 0xffffu, colorIndex = i.q.x >> 16;
    uint flags = i.q.y >> 24;
    if (flags & 1u) return premul(resolve((palOffset + colorIndex) & 0xffffu));
    // perspective-correct s, t, light (the GPU did the divide)
    float sC = i.a.x, tC = i.a.y, rC = i.a.z;
    uint page = (i.q.y >> 16) & 15u, pageSmall = i.q.y & 0xffffu;
    bool bpp4 = (flags & 2u) != 0u, blend = (flags & 4u) != 0u;
    float S = sC * 1024.0 + (float)(((i.q.z >> 16) & 0x3fffu) >> 5);
    float T = tC * 1024.0 + (float)((i.q.z & 0x3fffu) >> 5);
    uint sub = (pageSmall & 0xc000u) >> 14;
    float hoff = (float)((pageSmall & 0x3f80u) >> 7), voff = (float)(pageSmall & 0x7fu);
    float maskx = (float)(i.q.w & 0xffffu), masky = (float)(i.q.w >> 16);
    uint lightval = (uint)(rC / 16.0);
    uint lightbits = (lightval & 15u) << 12;
    if (!smooth_tex) {
        if (sub & 2u) { T = fmod(T, maskx) + 8.0 * hoff; S = fmod(S, masky) + 8.0 * voff; }
        uint e = texel(page, bpp4, (int)T, (int)S);
        if (e == 0u) discard;                       // texel 0: nothing drawn, no depth write
        return premul(resolve(((palOffset + e) & 0x7ffu) | lightbits | (blend ? 0x800u : 0u)));
    }
    // Smooth textures: bilinear over the 4 nearest texels, each resolved through the palette,
    // with transparent texels weighted out. Keeps the same page/wrap rules per texel.
    float fT = T - 0.5, fS = S - 0.5;
    float bT = floor(fT), bS = floor(fS);
    float wT = fT - bT, wS = fS - bS;
    float4 acc = 0; float cov = 0;
    [unroll] for (int k = 0; k < 4; k++) {
        float tt = bT + (k & 1), ss = bS + (k >> 1);
        if (sub & 2u) { tt = fmod(fmod(tt, maskx) + maskx, maskx) + 8.0 * hoff; ss = fmod(fmod(ss, masky) + masky, masky) + 8.0 * voff; }
        float wk = ((k & 1) ? wT : 1.0 - wT) * ((k >> 1) ? wS : 1.0 - wS);
        uint e = texel(page, bpp4, (int)tt, (int)ss);
        if (e != 0u) {
            float4 c = resolve(((palOffset + e) & 0x7ffu) | lightbits | (blend ? 0x800u : 0u));
            if (c.a > 0) { acc += float4(c.rgb, 1) * wk; cov += wk; }
            else { acc.w += 0; }
        }
    }
    if (cov < 0.5) discard;
    // Translucent: 50% of this colour (premultiplied), laid over the 3D target by g_bs_3dblend: half of the 3D
    // there, or, where the target is empty, alpha 0.5, so the composite mixes it with the 2D picture. A black one
    // adds nothing (WR's shadow meshes past the floor's edge), but still writes depth. As the software renderer.
    // MAME's rule (env BURIKI_MAME_BLEND_DEPTH): written as it is (alpha 0.5, no blend state), black included.
    float3 rgb = acc.rgb / cov;
    if (blend && mame_blend < 0.5 && max(rgb.r, max(rgb.g, rgb.b)) <= 0.0) return float4(0, 0, 0, 0);
    return premul(float4(rgb, blend ? 0.5 : 1.0));
}
float4 ps(VO i) : SV_Target {
    float4 c = plain(i);
    if ((i.q.y >> 24) & 8u) c.rgb = tinge(c.rgb / max(c.a, 1e-3), float3(0, 0, 1), i.pos.xy, 0) * c.a;      // a fighter
    return c;
}
)";

// Cel shading. Follows kShader3D (compiled in front of it) for what is drawn where; only the colours differ.
const char* kShaderCel = R"(
struct CI { float4 p : POS; float4 a : ATTR; uint4 q : PARAMS; float4 n : NORM; float4 l : LIGHT; float4 b : BEND; };
struct CO {
    float4 pos : SV_Position; float3 a : ATTR; nointerpolation uint4 q : PARAMS;
    float4 n : NORM; noperspective float iw : DIST; float4 l : LIGHT; float3 b : BEND;
};
CO vscel(CI i) {
    CO o;
    float w = i.p.w;
    o.pos = float4((i.p.x / 256.0 - 1.0) / wide * w, (1.0 - i.p.y / 256.0) * w, i.p.z * w, w);
    o.a = i.a.xyz; o.q = i.q; o.n = i.n; o.iw = i.a.w; o.l = i.l; o.b = i.b.xyz;
    return o;
}
struct PO { float4 c : SV_Target0; float4 g : SV_Target1; };
static const float3 LUMA = float3(0.299, 0.587, 0.114);
// Steps of brightness with a short ramp between them, the hue kept.
float3 bands(float3 c, float steps) {
    float y = dot(c, LUMA);
    if (y < 0.004) return c;
    float v = sqrt(y) * steps;                       // (even steps to the eye)
    float f = frac(v), b = floor(v) + smoothstep(0.38, 0.62, f);
    float ny = b / steps; ny *= ny;
    return c * lerp(1.0, clamp(ny / y, 0.0, 1.6), smoothstep(1.0, 2.0, v));   // (the darkest colours stay as they are)
}
// Everything that isn't a fighter: drawn as without cel shading; only its distance is noted.
PO psrest(CO i) {
    PO o;
    VO v; v.pos = i.pos; v.a = i.a; v.q = i.q;
    o.c = ps(v);
    o.g = float4(0, 0, i.iw, (i.q.x & 0xffffu) >= 0x400u ? 1.25 : 1.0);       // (1.25: the stage, by its colours; else an effect)
    return o;
}
PO pscel(CO i) {
    PO o;
    uint palOffset = i.q.x & 0xffffu, colorIndex = i.q.x >> 16, flags = i.q.y >> 24;
    float3 N = normalize(i.n.xyz + float3(0, 0, 1e-6));
    o.g = float4(N.xy, i.iw, 2.0 + round(i.l.w));
    if (flags & 1u) { o.c = premul(resolve((palOffset + colorIndex) & 0xffffu)); return o; }
    uint page = (i.q.y >> 16) & 15u, pageSmall = i.q.y & 0xffffu;
    bool bpp4 = (flags & 2u) != 0u, blend = (flags & 4u) != 0u;
    float S = i.a.x * 1024.0 + (float)(((i.q.z >> 16) & 0x3fffu) >> 5);
    float T = i.a.y * 1024.0 + (float)((i.q.z & 0x3fffu) >> 5);
    uint sub = (pageSmall & 0xc000u) >> 14;
    float hoff = (float)((pageSmall & 0x3f80u) >> 7), voff = (float)(pageSmall & 0x7fu);
    float maskx = (float)(i.q.w & 0xffffu), masky = (float)(i.q.w >> 16);
    float fT = T - 0.5, fS = S - 0.5, bT = floor(fT), bS = floor(fS), wT = fT - bT, wS = fS - bS;
    // The 7 x 7 texels around the one the point is in.
    float cT = floor(T), cS = floor(S), dT = T - cT - 0.5, dS = S - cS - 0.5;
    float4 g[49];
    [unroll] for (int k = 0; k < 49; k++) {
        float tt = cT + (k % 7) - 3, ss = cS + (k / 7) - 3;
        if (sub & 2u) { tt = fmod(fmod(tt, maskx) + maskx, maskx) + 8.0 * hoff; ss = fmod(fmod(ss, masky) + masky, masky) + 8.0 * voff; }
        uint e = texel(page, bpp4, (int)tt, (int)ss);
        float4 c = 0;
        if (e != 0u) { c = resolve(((palOffset + e) & 0x7ffu)); c = c.a > 0 ? float4(c.rgb, 1) : 0; }
        g[k] = c;
    }
    int a0 = (int)(bS - cS + 3) * 7 + (int)(bT - cT + 3);
    float cov = (1 - wT) * (1 - wS) * g[a0].a + wT * (1 - wS) * g[a0 + 1].a + (1 - wT) * wS * g[a0 + 7].a + wT * wS * g[a0 + 8].a;
    if (cov < 0.5) discard;
    // Flattened texture (Kuwahara): each texel takes the average of the calmest 3 x 3 square it is a corner of, which
    // smooths a painted area and keeps its edges sharp. 5 x 5 squares serve the nine texels around the point.
    float4 mean[25]; float var[25];
    [unroll] for (int q = 0; q < 25; q++) {
        float4 m = 0; float m2 = 0;
        [unroll] for (int j = 0; j < 9; j++) { float4 c = g[(q / 5 + j / 3) * 7 + (q % 5) + j % 3]; m += c; m2 += dot(c.rgb, c.rgb); }
        float n = max(m.a, 1.0);
        mean[q] = float4(m.rgb / n, m.a);
        var[q] = m.a < 3.0 ? 1e3 : m2 / n - dot(mean[q].rgb, mean[q].rgb);
    }
    // Then a smooth curve through the nine (a quadratic B-spline), so that no texel shows as a block; and of the nine
    // those most like what it gives count most, so that the edge between two colours is a clear line, not a blur.
    float3 wt = float3(0.5 * (0.5 - dT) * (0.5 - dT), 0.75 - dT * dT, 0.5 * (0.5 + dT) * (0.5 + dT));
    float3 ws = float3(0.5 * (0.5 - dS) * (0.5 - dS), 0.75 - dS * dS, 0.5 * (0.5 + dS) * (0.5 + dS));
    float4 flat9[9]; float3 acc = 0; float aw = 0;
    [unroll] for (int t = 0; t < 9; t++) {
        int tx = t % 3, ty = t / 3;
        float4 own = g[(2 + ty) * 7 + 2 + tx];
        float3 best = own.rgb; float bv = 1e2;
        [unroll] for (int h = 0; h < 4; h++) {
            int q = (ty + (h >> 1) * 2) * 5 + tx + (h & 1) * 2;
            if (var[q] < bv) { bv = var[q]; best = mean[q].rgb; }
        }
        // Fine strong detail (a blade's edge, an eye, a chain) isn't in any calm square: it keeps its own colour.
        float3 df = abs(own.rgb - best);
        best = lerp(best, own.rgb, smoothstep(0.12, 0.30, max(df.r, max(df.g, df.b))));
        flat9[t] = float4(best, own.a > 0.5 ? wt[tx] * ws[ty] + 1e-4 : 0);
        acc += best * flat9[t].w; aw += flat9[t].w;
    }
    float3 c = acc / max(aw, 1e-4), want = c;
    acc = 0; aw = 0;
    [unroll] for (int u = 0; u < 9; u++) {
        float3 df = flat9[u].rgb - want; float wk = flat9[u].w * exp(-60.0 * dot(df, df)) + flat9[u].w * 1e-3;
        acc += flat9[u].rgb * wk; aw += wk;
    }
    c = acc / max(aw, 1e-6);
    c = lerp(c, bands(c, 7.0), 0.8);
    c = saturate(lerp(dot(c, LUMA).xxx, c, 1.2));
    float3 L = normalize(i.l.xyz + float3(0, 0, 1e-6));
    float d = dot(normalize(i.b + float3(0, 0, 1e-6)), L), aa = clamp(fwidth(d), 0.01, 0.15);
    float on = smoothstep(0.12 - aa, 0.12 + aa, d);        // light or shadow
    float hi = smoothstep(0.80 - aa, 0.80 + aa, d);        // highlight
    float top = 0.2353 * (i.n.w - 1.0);                    // the most the arcade's light adds (60 of 255)
    float3 shade = c * float3(0.64, 0.63, 0.72) + top * 0.05;
    c = saturate(lerp(shade, c + top * 0.45, on) + top * 0.45 * hi);
#ifdef CELVIEW
    c = CELVIEW == 1 ? (0.25 + 0.5 * on + 0.25 * hi).xxx : CELVIEW == 2 ? normalize(i.b + float3(0, 0, 1e-6)) * 0.5 + 0.5 : L * 0.5 + 0.5;   // light / normals / light direction
#endif
    if (blend && mame_blend < 0.5 && max(c.r, max(c.g, c.b)) <= 0.0) { o.c = 0; return o; }
    o.c = premul(float4(tinge(c, normalize(i.b + float3(0, 0, 1e-6)), i.pos.xy, 1), blend ? 0.5 : 1.0));
    return o;
}
)";

// Replacement models (models3d.h), compiled after the two above. The bones move the vertices here; the rest (window
// place, depth, outline data) is as for the games' own triangles.
const char* kShaderModel = R"(
cbuffer M : register(b1) {
    row_major float4x4 bones[30]; row_major float4x4 proj;
    float2 off; float mwide; float mwho;
    float4 centre, to;                    // the fighter's own light; centre.w: the brightest the arcade's light makes a polygon
    float4 palnow, palref;                   // his palette's mean colour now, and usually (models3d.h); palnow.w: 1 = they differ
    float4 add3d;                         // the fade; w: 1 = holes where alpha < 0.5; 2 = drawn, a chart of flat colours
                                          // (alpha: how much lighter or darker it is drawn), 3 = a picture so made, 4 = ink strokes (alpha: where there is any)
    float4 keep[16], hue[16], lift[16];              // areas that follow the game's palette; keep[0].w: 1 = there are any; hue[0-2].w: the skin's mean colour; keep[1].w: 1 = a head; keep[2].w: which are metal (bits)
};
Texture2D<float4> skin : register(t2);
Texture2D<float4> area0 : register(t3);
Texture2D<float4> area1 : register(t4);
Texture2D<float4> area2 : register(t5);
Texture2D<float4> area3 : register(t7);
Buffer<float4> drift : register(t6);           // moving clothes: how far each point is from its place, then its turn (cloth3d.cpp); none = 0
SamplerState samp : register(s0);
struct MI { float3 p : POS; float3 n : NORM; float2 uv : UV; uint4 b : BONE; float4 w : WEIGHT; uint4 cb : CLOTH; float4 cw : CLOTHW; };
struct MO { float4 pos : SV_Position; float2 uv : UV; float3 n : NORM; noperspective float iw : DIST; float3 l : LIGHT; };
MO vsmodel(MI i) {
    float3 e = 0, n = 0;
    [unroll] for (int k = 0; k < 4; k++) {
        e += mul(float4(i.p, 1), bones[i.b[k]]).xyz * i.w[k];
        n += mul(float4(i.n, 0), bones[i.b[k]]).xyz * i.w[k];
    }
    uint many; drift.GetDimensions(many); many /= 2;
    float4 far = 0; float3 turn = 0;
    [unroll] for (int j = 0; j < 4; j++) { far += drift[i.cb[j]] * i.cw[j]; turn += drift[i.cb[j] + many].xyz * i.cw[j]; }
    e += far.xyz; n += cross(turn, n);
    float4 c = mul(float4(e, 1), proj);
    float2 near = mul(float4(e * (1 - far.w / max(length(e), 1e-4)), 1), proj).zw;      // (cloth: a hair nearer than it is)
    if (far.w > 0) c.z = near.x / near.y * c.w;
    MO o;
    o.pos = float4((c.x + off.x / 256.0 * c.w) / mwide, c.y - off.y / 256.0 * c.w, (c.z + c.w) * 0.5, c.w);
    o.uv = i.uv; o.n = normalize(n + float3(0, 0, 1e-6)) * length(i.n); o.iw = 1.0 / max(c.w, 1e-6);
    o.l = (to.xyz + 0.35 * (centre.xyz - e)) * 100.0;
    return o;
}
static float leather = 0, silk = 0;              // (and how much is either of these)
static float metal = 0;                        // how much of what base() gave is metal (not where it is painted black, as inside a guard)
// Metal, drawn as ink and paint have it: a hard bright streak where it mirrors the light, a dark one beside it, where it mirrors
// the ground, and a thinner gleam towards its far edge. They move over it as it turns.
float3 sheen(float3 c, float3 N, float3 L) {
    const float3 H = normalize((L + float3(0, 0, 1.2)) * float3(1, 0.45, 1));      // (a long streak down a shin)
    const float s = dot(N, H), aa = clamp(fwidth(s), 0.004, 0.06);
    #define BAND(a, b) (smoothstep((a) - aa, (a) + aa, s) * (1 - smoothstep((b) - aa, (b) + aa, s)))
    float3 q = c * lerp(1.0, 0.50, BAND(0.52, 0.74));
    q = lerp(q, saturate(c * 1.25 + 0.06), BAND(0.18, 0.30) * 0.8);
    q = lerp(q, saturate(c * 1.45 + 0.20), smoothstep(0.945 - aa, 0.945 + aa, s));
    return lerp(c, q, metal);
}
// Black leather, softly polished: a mild cool gleam with a soft edge where it mirrors the light, and a faint one along its rim.
// Silk: no edges at all, a broad glow of its own colour that runs over the folds, and paler where it turns away.
float3 cloths(float3 c, float3 N, float3 L) {
    const float s = dot(N, normalize((L + float3(0, 0, 1.2)) * float3(1, 0.6, 1))), lit = smoothstep(-0.25, 0.35, dot(N, L)), away = 1 - abs(N.z);
    const float3 cool = float3(0.90, 0.95, 1.08), own = c / max(max(c.r, max(c.g, c.b)), 0.02);
    c += leather * lit * cool * (0.085 * smoothstep(0.70, 0.92, s) + 0.15 * smoothstep(0.935, 0.975, s) + 0.07 * smoothstep(0.55, 0.85, away));
    const float glow = pow(saturate(s), 7);
    c += silk * (lit * glow * (0.30 * c + 0.13 * lerp(own, 1, 0.35)) + (0.25 + 0.75 * lit) * 0.13 * pow(away, 2.5) * lerp(own, 1, 0.5));
    return saturate(c);
}
float3 base(MO i, bool banded = false) {
    metal = leather = silk = 0;
    const float k = add3d.w > 1.5 && add3d.w < 2.5 ? 0 : 1;        // (a chart of colours: no blending)
    const float2 gx = ddx(i.uv) * k, gy = ddy(i.uv) * k;
    float4 t = skin.SampleGrad(samp, i.uv, gx, gy);
    if (((add3d.w > 0.5 && add3d.w < 1.5) || add3d.w > 3.5) && t.a < 0.5) discard;
    if (banded) t.rgb = lerp(t.rgb, bands(t.rgb, 7.0), 0.8);      // (before he is recoloured: the same steps of light and shade in every choice of colours)
    float3 own = 0; float rest = 1;
    if (keep[0].w > 0.5) {
        float4 a[4] = {area0.SampleGrad(samp, i.uv, gx, gy), area1.SampleGrad(samp, i.uv, gx, gy), area2.SampleGrad(samp, i.uv, gx, gy), area3.SampleGrad(samp, i.uv, gx, gy)};
        if (dot(i.n, i.n) < 0.7) t.rgb = lerp(t.rgb, float3(hue[0].w, hue[1].w, hue[2].w), a[0].r * smoothstep(0.62, 0.32, length(i.n)));      // (a seam in his skin)
        float top = max(t.r, max(t.g, t.b));
        const uint shiny = (uint)(keep[2].w + 0.5), hide = (uint)(keep[3].w + 0.5), fine = (uint)(keep[4].w + 0.5);
        [unroll] for (int k = 0; k < 16; k++) { float m = a[k / 4][k % 4]; if (shiny >> k & 1u) metal += m * smoothstep(0.09, 0.20, top); if (hide >> k & 1u) leather += m; if (fine >> k & 1u) silk += m; own += m * saturate(t.rgb * keep[k].rgb + top * hue[k].rgb + lift[k].rgb); rest -= m; }
        rest = saturate(rest);
    }
    if (palnow.w > 0.5) {                    // recoloured: as much brighter or darker; another hue replaces the model's own
        float3 a = normalize(palnow.rgb + 0.002), b = normalize(palref.rgb + 0.002);
        float other = smoothstep(0.03, 0.2, length(a - b));
        t.rgb = saturate(lerp(t.rgb * min((palnow.rgb + 0.01) / (palref.rgb + 0.01), 4.0), dot(t.rgb, LUMA) * min(palnow.rgb / (dot(palref.rgb, LUMA) + 0.01), 4.0), other));
    }
    return own + t.rgb * rest;
}
float4 psmodel(MO i) : SV_Target {
    float3 c = base(i);
    float d = dot(normalize(i.n + float3(0, 0, 1e-6)), normalize(i.l + float3(0, 0, 1e-6)));
    float k = saturate(d * 0.5 + 0.5);
    return float4(tinge(saturate(c * lerp(0.55, 1.05, k * k) + centre.w * 0.2353 * 0.35 * saturate(d) + add3d.rgb), normalize(i.n + float3(0, 0, 1e-6)), i.pos.xy, 0), 1);
}
// Drawn models: three flat tones with hard edges, the darker ones richer (white goes grey), and black where hardly any light
// falls. Where the shadows lie is partly drawn into the model.
PO drawn(MO i, float3 c) {
    PO o;
    c = saturate(c + add3d.rgb);                      // (a flash of white is shaded too, as on the games' own fighters)
    const float3 N = normalize(i.n + float3(0, 0, 1e-6)), L = normalize(i.l + float3(0, 0, 1e-6));
    const float a = add3d.w > 2.5 ? skin.Sample(samp, i.uv).a : skin.SampleLevel(samp, i.uv, 0).a;
    const float d = add3d.w > 3.5 ? 1 : dot(N, L) * (add3d.w > 2.5 ? 0.4 : 0.8) + 1.1 * (a * 255 - 128) / 120, aa = clamp(fwidth(d), 0.004, 0.08);
    const float white = pow(min(c.r, min(c.g, c.b)) / max(max(c.r, max(c.g, c.b)), 1e-3), 4);
    const float3 mid = pow(c, 1.75) * lerp(0.98, 0.63, white), dark = pow(c, 2.6) * lerp(0.83, 0.35, white);
    float3 q = lerp(0.03, dark, smoothstep(-1.05 - aa, -1.05 + aa, d));
    q = lerp(q, mid, smoothstep(-0.38 - aa, -0.38 + aa, d));
    q = lerp(q, c, smoothstep(0.12 - aa, 0.12 + aa, d));
    o.c = float4(tinge(saturate(q), N, i.pos.xy, 1), 1);
    o.g = float4(N.xy, i.iw, (dot(i.n, i.n) < 0.69 ? 2.75 : keep[1].w > 0.5 ? 2.6 : 2.5) + mwho + keep[5].w);     // (short normals: skin that goes on into the next part)
    return o;
}
PO psmodelcel(MO i) {
    PO o;
    float3 c = base(i, add3d.w < 1.5);
    if (add3d.w > 1.5) return drawn(i, c);
    c = saturate(c + add3d.rgb);
    c = saturate(lerp(dot(c, LUMA).xxx, c, 1.2));
    float3 N = normalize(i.n + float3(0, 0, 1e-6)), L = normalize(i.l + float3(0, 0, 1e-6));
    float d = dot(N, L), aa = clamp(fwidth(d), 0.01, 0.15);
    float on = smoothstep(0.12 - aa, 0.12 + aa, d), hi = smoothstep(0.80 - aa, 0.80 + aa, d), top = 0.2353 * centre.w;
    c = saturate(lerp(c * float3(0.64, 0.63, 0.72) + top * 0.05, c + top * 0.45, on) + top * 0.45 * hi);
    const float3 shiny = sheen(c, N, L); if (metal > 0.01) c = shiny;
    const float3 soft = cloths(c, N, L); if (leather + silk > 0.01) c = soft;
    o.c = float4(tinge(c, N, i.pos.xy, 1), 1);
    o.g = float4(N.xy, i.iw, (keep[1].w > 0.5 && dot(i.n, i.n) > 0.69 ? 2.125 : 2.0) + mwho + keep[5].w);     // (a head, but for its throat)
    return o;
}
)";

// The outlines, over the 3D picture. 1 / distance is a plane over any flat surface, so a pixel whose neighbours on
// two opposite sides don't average to it lies at an edge, however slanted the floor. Each anti-aliasing sample is
// looked at on its own, which smooths the lines.
const char* kShaderInk = R"(
Texture2D<float4> pic : register(t0);
#if MS
Texture2DMS<float4> gb : register(t1);
#define G(p, s) gb.Load(clamp(p, int2(0, 0), lim), s)
#define NS 4
#else
Texture2D<float4> gb : register(t1);
#define G(p, s) gb.Load(int3(clamp(p, int2(0, 0), lim), 0))
#define NS 1
#endif
#define STAGE(g) (abs((g).w - 1.25) < 0.1)
#define HEAD(g) (abs(frac((g).w) - 0.6) < 0.05 || abs(frac((g).w) - 0.125) < 0.05)
cbuffer Cel : register(b1) { float ink_px; float3 cel_pad; };
float4 psink(float4 pos : SV_Position) : SV_Target {
    uint w, h;
    pic.GetDimensions(w, h);
    const int2 lim = int2((int)w - 1, (int)h - 1), p = int2(pos.xy);
    float ink = 0;
    const float wide = ink_px;
    const float d = wide * 0.7071;
    const int2 off[4] = {int2(round(wide), 0), int2(0, round(wide)), int2(round(d), round(d)), int2(round(d), -round(d))};
    [unroll] for (int s = 0; s < NS; s++) {
        float4 c = G(p, s);
        float e = 0; bool thin = false;
        [unroll] for (int k = 0; k < 4; k++) {
            float4 a = G(p + off[k], s), b = G(p - off[k], s);
            float4 m = a.z > b.z ? a : b;                 // the nearest of the three: only a fighter gets a line
            if (c.z > m.z) m = c;
            // Thinner than the line (a blade, a strand of hair): drawn as it is, the line goes round it.
            if (c.w > 1.5 && c.z > max(a.z, b.z) * 1.012 && (c.z - max(a.z, b.z)) > 0.3 * (c.z - min(a.z, b.z))) { thin = true; continue; }
            float jump = abs(a.z + b.z - 2 * c.z) / max(m.z, 1e-6);
            // A foot on the ground is no nearer than the ground is, or lies a little under it (SS64): a line all the same.
            const float own = max(a.w > 1.5 ? a.z : 0, max(b.w > 1.5 ? b.z : 0, c.w > 1.5 ? c.z : 0));
            const float land = max(STAGE(a) ? a.z : 0, max(STAGE(b) ? b.z : 0, STAGE(c) ? c.z : 0));
            if (own > 0 && land > 0 && land < own * 1.03) e = 1;
            if (m.w > 1.5) {                              // a fighter
                const bool one = frac(a.w) > 0.7 && frac(b.w) > 0.7 && frac(c.w) > 0.7;      // skin going on from one part to the next: no line
                float v = one ? smoothstep(0.04, 0.06, jump) : smoothstep(0.012, 0.024, jump);
                // His head before his own neck, chest or shoulder (or behind it): all skin, and close, so a small step will do.
                if (a.w > 1.5 && b.w > 1.5 && c.w > 1.5 && (HEAD(a) != HEAD(c) || HEAD(b) != HEAD(c))) { const float2 t = max(abs(a.xy - c.xy), abs(b.xy - c.xy)); v = max(v, max(smoothstep(0.0015, 0.0035, jump), smoothstep(0.35, 0.7, max(t.x, t.y)))); }
                if (a.w > 1.5 && b.w > 1.5 && c.w > 1.5) {
                    if (floor(a.w) != floor(c.w) || floor(b.w) != floor(c.w)) v = 1;  // one fighter against the other
                    float2 nd = max(abs(a.xy - c.xy), abs(b.xy - c.xy));
                    if (!one) v = max(v, 0.6 * smoothstep(0.75, 1.0, max(nd.x, nd.y)));   // a sharp fold
                }
                e = max(e, m.w > 7.5 ? v * 0.55 : v);             // (half see-through: so are his lines)
            }
        }
        ink += thin ? 0 : e;
    }
    ink /= NS;
    float4 c = pic.Load(int3(p, 0));
    return float4(lerp(c.rgb, c.rgb * 0.10, ink), max(c.a, ink));
}
)";

const char* kShaderComp = R"(
Texture2D<float4> below : register(t0);
Texture2D<float4> over : register(t1);
Texture2D<float4> hd : register(t2);
Texture2D<float4> below4 : register(t3);   // smoothed edges: the layers at 4 times the size (Scale2x twice)
Texture2D<float4> over4 : register(t4);
SamplerState sp : register(s0);
SamplerState sl : register(s1);
SamplerState slc : register(s2);
cbuffer C : register(b0) { float out_w, out_h, xscroll, enable3d; uint palbase, smooth_tex, smooth_2d; float wide; float lay_m, lay_w, mame_blend; uint mode2d; float fine, glow; float2 glow_px; };
Texture2D<float4> glowt : register(t8);
SamplerState glows : register(s3);
// The in-front layer over what's behind it: its alpha says how (1 opaque, 0.75 a 50% blend, 0.5 additive, 0 nothing).
float3 over_mix(float3 col, float4 o) {
    if (o.a > 0.875) return o.rgb;
    if (o.a > 0.625) return lerp(col, o.rgb, 0.5);
    if (o.a > 0.25) return saturate(col + o.rgb);
    return col;
}
// Modes 2-4: the four texels around the point, weighted; the front layer is mixed per texel, so a sprite's edge fades
// into what is behind it rather than into the colour of its see-through pixels. Smooth scaling sharpens the weights:
// each texel is a flat square, blended only across the last output pixel at its edge.
void taps(float2 uvc, float k, out int2 i0, out float2 f) {
    float2 p = uvc * float2(lay_w * k, 448.0 * k) - 0.5;
    float2 b = floor(p);
    f = p - b;
    i0 = int2(b);
    if (mode2d >= 3) {
        float s = out_h / (448.0 * k);          // output pixels per texel
        if (s > 1.0) f = saturate((f - 0.5) * s + 0.5);
    }
}
float4 tap(Texture2D<float4> t, int2 i, float k) {
    i = clamp(i, int2(0, 0), int2((int)(lay_w * k) - 1, (int)(448.0 * k) - 1));
    return t.Load(int3(i, 0));
}
struct VO { float4 pos : SV_Position; float2 uv : UV; };
VO vs(uint id : SV_VertexID) {
    VO o;
    float2 uv = float2((id << 1) & 2, id & 2);
    o.uv = uv;
    o.pos = float4(uv * float2(2, -2) + float2(-1, 1), 0, 1);
    return o;
}
float4 picture(VO i) {
    // i.uv: 0..1 over the output. uv: 0..1 over the arcade's 512x448 picture, which is the middle
    // of the output in widescreen. The 2D layer textures hold lay_m extra columns on each side.
    float2 uv = float2((i.uv.x - 0.5) * wide + 0.5, i.uv.y);
    float2 uvc = float2((clamp(uv.x * 512.0, 0.5 - lay_m, 511.5 + lay_m) + lay_m) / lay_w, uv.y);
    const bool quad = mode2d >= 2;
    const float k = mode2d == 4 && fine < 0.5 ? 4.0 : 1.0;
    // The finer layers: sharp, or, where the picture is to be soft, the mean over one arcade pixel round the point
    // (which is what bilinear filtering makes of the arcade's own pixels).
    const bool soft = fine > 0.5 && (mode2d == 2 || (mode2d == 0 && smooth_2d));
    const int nf = soft ? (int)(fine + 0.5) : 1;
    const float2 at = uvc * float2(lay_w, 448.0) * fine;
    const int2 fmx = int2((int)(lay_w * fine + 0.5) - 1, (int)(448.0 * fine + 0.5) - 1);
    int2 i0; float2 f;
    taps(uvc, k, i0, f);
    float w[4] = {(1 - f.x) * (1 - f.y), f.x * (1 - f.y), (1 - f.x) * f.y, f.x * f.y};
    float3 b;
    if (fine > 0.5) {
        b = 0;
        [loop] for (int n = 0; n < nf * nf; n++)
            b += below.Load(int3(clamp((int2)floor(at + (soft ? int2(n % nf, n / nf) - 0.5 * (nf - 1) : 0)), int2(0, 0), fmx), 0)).rgb;
        b /= nf * nf;
    }
    else if (!quad) b = (mode2d == 0 && smooth_2d) ? below.Sample(sl, uvc).rgb : below.Sample(sp, uvc).rgb;
    else {
        b = 0;
        [unroll] for (int n = 0; n < 4; n++) b += w[n] * (mode2d == 4 ? tap(below4, i0 + int2(n & 1, n >> 1), k) : tap(below, i0 + int2(n & 1, n >> 1), k)).rgb;
    }
    float3 col = b;
    if (enable3d > 0.5) {
        // MAME: 3D buffer row = picture line * 512/448, column = x + xscroll (wrapping at 512)
        float4 c;
        if (wide > 1.001) c = hd.Sample(slc, float2(i.uv.x + xscroll / (512.0 * wide), i.uv.y));
        else c = hd.Sample(sl, float2(frac((uv.x * 512.0 + xscroll) / 512.0), uv.y));
        // Premultiplied (see premul): an anti-aliased edge pixel is the polygon's colour times its coverage. Mixing it
        // as straight alpha (lerp) scaled the colour by the coverage twice: a dark outline round every 3D shape
        // over a bright 2D picture (SS64's start-up logo, Warriors Rage's floor against the backdrop).
        col = col * (1.0 - c.a) + c.rgb;
    }
    // In-front 2D layer: alpha encodes how it combines with what's behind:
    // 1 = opaque, 0.75 = 50% blend, 0.5 = additive, 0 = nothing.
    if (fine > 0.5) {
        float3 r = 0;
        [loop] for (int n = 0; n < nf * nf; n++)
            r += over_mix(col, over.Load(int3(clamp((int2)floor(at + (soft ? int2(n % nf, n / nf) - 0.5 * (nf - 1) : 0)), int2(0, 0), fmx), 0)));
        return float4(r / (nf * nf), 1);
    }
    if (quad) {
        float3 r = 0;
        [unroll] for (int n = 0; n < 4; n++)
            r += w[n] * over_mix(col, mode2d == 4 ? tap(over4, i0 + int2(n & 1, n >> 1), k) : tap(over, i0 + int2(n & 1, n >> 1), k));
        return float4(r, 1);
    }
    float4 o = over.Sample(sp, uvc);
    float3 oc = (mode2d == 0 && smooth_2d) ? over.Sample(sl, uvc).rgb : o.rgb;
    return float4(over_mix(col, float4(oc, o.a)), 1);
}
float4 ps(VO i) : SV_Target {
    float4 c = picture(i);
    if (glow > 0) {              // the glow round slashes, fire, lightning: brightens what is dark more than what is bright
        const float3 g = glowt.SampleLevel(glows, float2((((i.uv.x - 0.5) * wide + 0.5) * 512.0 + 200.0) / 912.0, clamp(i.uv.y, 0.005, 0.995) * 0.5), 0).rgb;
        c.rgb = 1 - (1 - c.rgb) * (1 - 0.42 * glow * (1 - exp(-1.6 * g)));
    }
    return c;
}
)";

// Scale2x (EPX) of a whole texture into one twice its size: each texel becomes four, and a corner takes the colour of
// the two neighbours it touches when those match (and the other two don't): stair-steps become diagonals. Exact
// matches only (the arcade's palette colours), alpha included (the front layer's blend modes).
const char* kShaderScale2x = R"(
Texture2D<float4> src : register(t0);
float4 ps(float4 pos : SV_Position) : SV_Target {
    uint w, h;
    src.GetDimensions(w, h);
    int2 o = int2(pos.xy), s = o >> 1, q = o & 1;
    int2 mx = int2((int)w - 1, (int)h - 1);
    float4 P = src.Load(int3(s, 0));
    float4 A = src.Load(int3(clamp(s + int2(0, -1), 0, mx), 0));
    float4 B = src.Load(int3(clamp(s + int2(1, 0), 0, mx), 0));
    float4 C = src.Load(int3(clamp(s + int2(-1, 0), 0, mx), 0));
    float4 D = src.Load(int3(clamp(s + int2(0, 1), 0, mx), 0));
    bool ab = all(A == B), ac = all(A == C), bd = all(B == D), cd = all(C == D);
    if (q.x == 0 && q.y == 0) return (ac && !cd && !ab) ? A : P;
    if (q.x == 1 && q.y == 0) return (ab && !ac && !bd) ? B : P;
    if (q.x == 0 && q.y == 1) return (cd && !bd && !ac) ? C : P;
    return (bd && !ab && !cd) ? D : P;
}
)";

typedef HRESULT(WINAPI* D3DCompileFn)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*, LPCSTR, LPCSTR, UINT, UINT, ID3DBlob**, ID3DBlob**);
D3DCompileFn g_compile = nullptr;

ID3DBlob* compile(const char* src, const char* entry, const char* target) {
    if (!g_compile) {
        HMODULE m = LoadLibraryA("d3dcompiler_47.dll");
        if (m) g_compile = (D3DCompileFn)GetProcAddress(m, "D3DCompile");
        if (!g_compile) { fprintf(stderr, "[hd] d3dcompiler_47.dll not available\n"); return nullptr; }
    }
    ID3DBlob *code = nullptr, *err = nullptr;
    HRESULT hr = g_compile(src, strlen(src), "hd3d", nullptr, nullptr, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &err);
    if (FAILED(hr)) {
        fprintf(stderr, "[hd] shader %s failed: %s\n", entry, err ? (const char*)err->GetBufferPointer() : "?");
        release(err);
        return nullptr;
    }
    release(err);
    return code;
}

bool make_tex(int w, int h, DXGI_FORMAT fmt, bool dynamic, ID3D11Texture2D** tex, ID3D11ShaderResourceView** srv, const void* init = nullptr, int pitch = 0) {
    D3D11_TEXTURE2D_DESC d = {};
    d.Width = w; d.Height = h; d.MipLevels = 1; d.ArraySize = 1; d.Format = fmt; d.SampleDesc.Count = 1;
    d.Usage = dynamic ? D3D11_USAGE_DYNAMIC : D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    d.CPUAccessFlags = dynamic ? D3D11_CPU_ACCESS_WRITE : 0;
    D3D11_SUBRESOURCE_DATA sd = {init, (UINT)pitch, 0};
    if (FAILED(g_dev->CreateTexture2D(&d, init ? &sd : nullptr, tex))) return false;
    return SUCCEEDED(g_dev->CreateShaderResourceView(*tex, nullptr, srv));
}

void upload(ID3D11Texture2D* tex, const void* data, int row_bytes, int rows) {
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(g_ctx->Map(tex, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return;
    for (int y = 0; y < rows; y++) memcpy((uint8_t*)m.pData + y * m.RowPitch, (const uint8_t*)data + y * row_bytes, row_bytes);
    g_ctx->Unmap(tex, 0);
}

int g_cel_state = 0;   // cel shading's shaders: 0 not made yet, 1 ready, -1 failed

void release_targets() {
    release(g_rtv_ms); release(g_rt_ms); release(g_dsv_ms); release(g_ds_ms); release(g_srv_res); release(g_rt_res);
    release(g_rtv_gb); release(g_srv_gb); release(g_gb); release(g_rtv_ink); release(g_srv_ink); release(g_ink);
    g_rt_w = g_rt_h = g_rt_samples = 0;       // nothing usable until all are made again
}

void release_all() {
    release(g_srv_rom); release(g_tex_rom); release(g_srv_pal); release(g_tex_pal);
    release(g_srv_below); release(g_tex_below); release(g_srv_over); release(g_tex_over);
    for (auto& t : g_tex_fine) release(t); for (auto& t : g_srv_fine) release(t); g_fine_tw = g_fine_th = 0;
    release(g_tex_glow); release(g_srv_glow); release(g_samp_glow);
    release_targets();
    for (auto& m : g_gpu_models) { release(m.second.vb); release(m.second.ib); for (auto& t : m.second.tex) release(t); for (auto& t : m.second.area) release(t); }
    g_gpu_models.clear(); g_model_state = 0;
    release(g_vsmodel); release(g_psmodel); release(g_psmodelcel); release(g_ilmodel); release(g_cb_model); release(g_samp_model);
    release(g_vscel); release(g_ilcel); release(g_pscel); release(g_psrest); for (auto& p : g_psink) release(p);
    release(g_bs_cel_blend); release(g_cb_cel); g_cel_state = 0;
    release(g_vs3d); release(g_ps3d); release(g_il3d); release(g_vsfs); release(g_pscomp); release(g_ps2x);
    for (auto& l : g_up_tex) for (auto& t : l) release(t);
    for (auto& l : g_up_rtv) for (auto& t : l) release(t);
    for (auto& l : g_up_srv) for (auto& t : l) release(t);
    release(g_vb); g_vb_cap = 0; release(g_cb); release(g_rs); release(g_rs_side[0]); release(g_rs_side[1]); release(g_dss_3d); release(g_dss_off); release(g_dss_3d_blend);
    release(g_bs_none); release(g_bs_half); release(g_dss_same);
    release(g_bs_off); release(g_bs_3dblend); release(g_samp_point); release(g_samp_linear); release(g_samp_linear_clamp);
    g_dev = nullptr; g_ctx = nullptr;
}

bool init_once() {
    // The front end may restart Direct3D (device loss): rebuild on a new device.
    if (g_dev && g_dev != fe_d3d_device()) { release_all(); g_failed = false; }
    if (g_dev) return true;
    if (g_failed) return false;
    g_failed = true;   // until everything below succeeds
    g_dev = fe_d3d_device();
    g_ctx = fe_d3d_context();
    if (!g_dev || !g_ctx) return false;

    // Texture ROM: 16 pages of 1024x1024 bytes, as an R8_UINT array.
    size_t rom_size = 0;
    const uint8_t* rom = video3d_texture_rom(&rom_size);
    if (!rom || rom_size < 16u * 1024 * 1024) return false;
    {
        D3D11_TEXTURE2D_DESC d = {};
        d.Width = 1024; d.Height = 1024; d.MipLevels = 1; d.ArraySize = 16; d.Format = DXGI_FORMAT_R8_UINT;
        d.SampleDesc.Count = 1; d.Usage = D3D11_USAGE_IMMUTABLE; d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA sd[16];
        for (int i = 0; i < 16; i++) sd[i] = {rom + (size_t)i * 1024 * 1024, 1024, 0};
        if (FAILED(g_dev->CreateTexture2D(&d, sd, &g_tex_rom))) return false;
        if (FAILED(g_dev->CreateShaderResourceView(g_tex_rom, nullptr, &g_srv_rom))) return false;
    }
    if (!make_tex(256, 256, DXGI_FORMAT_B8G8R8A8_UNORM, true, &g_tex_pal, &g_srv_pal)) return false;
    if (!make_tex(HD_LAYER_MAX_W, 448, DXGI_FORMAT_B8G8R8A8_UNORM, true, &g_tex_below, &g_srv_below)) return false;
    if (!make_tex(HD_LAYER_MAX_W, 448, DXGI_FORMAT_B8G8R8A8_UNORM, true, &g_tex_over, &g_srv_over)) return false;

    ID3DBlob* b = compile(kShader3D, "vs", "vs_5_0");
    if (!b || FAILED(g_dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &g_vs3d))) return false;
    if (FAILED(g_dev->CreateInputLayout(k_vert_layout, 6, b->GetBufferPointer(), b->GetBufferSize(), &g_il3d))) return false;
    release(b);
    b = compile(kShader3D, "ps", "ps_5_0");
    if (!b || FAILED(g_dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &g_ps3d))) return false;
    release(b);
    b = compile(kShaderComp, "vs", "vs_5_0");
    if (!b || FAILED(g_dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &g_vsfs))) return false;
    release(b);
    b = compile(kShaderComp, "ps", "ps_5_0");
    if (!b || FAILED(g_dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &g_pscomp))) return false;
    release(b);
    b = compile(kShaderScale2x, "ps", "ps_5_0");
    if (!b || FAILED(g_dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &g_ps2x))) return false;
    release(b);

    D3D11_BUFFER_DESC cbd = {sizeof(Consts), D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0};
    if (FAILED(g_dev->CreateBuffer(&cbd, nullptr, &g_cb))) return false;

    D3D11_RASTERIZER_DESC rd = {};
    rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE; rd.DepthClipEnable = TRUE;
    rd.ScissorEnable = TRUE; rd.MultisampleEnable = TRUE;
    if (FAILED(g_dev->CreateRasterizerState(&rd, &g_rs))) return false;
    rd.CullMode = D3D11_CULL_BACK;
    for (int i = 0; i < 2; i++) { rd.FrontCounterClockwise = i; if (FAILED(g_dev->CreateRasterizerState(&rd, &g_rs_side[i]))) return false; }
    D3D11_DEPTH_STENCIL_DESC dd = {};
    dd.DepthEnable = TRUE; dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL; dd.DepthFunc = D3D11_COMPARISON_LESS;
    if (FAILED(g_dev->CreateDepthStencilState(&dd, &g_dss_3d))) return false;
    // As the software renderer: a 50%-blended pixel writes depth (WR's rounded floor edge, video3d.cpp), except
    // with the test switch SAMS_BLEND_NODEPTH (the rule before 2026-12-04)
    if (getenv("SAMS_BLEND_NODEPTH") && !getenv("BURIKI_MAME_BLEND_DEPTH")) dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    if (FAILED(g_dev->CreateDepthStencilState(&dd, &g_dss_3d_blend))) return false;
    dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    dd.DepthEnable = FALSE;
    if (FAILED(g_dev->CreateDepthStencilState(&dd, &g_dss_off))) return false;
    D3D11_BLEND_DESC bd = {};
    bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (FAILED(g_dev->CreateBlendState(&bd, &g_bs_off))) return false;
    // The shader outputs half the colour, alpha 0.5 (premultiplied): "over", colour = src + dst * 0.5 and alpha =
    // 0.5 + dst.a * 0.5. Over 3D: half of each. Over an empty target: half the colour at alpha 0.5, which the
    // composite mixes with the 2D picture. A black pixel comes as 0, 0, 0, 0 and leaves the target as it was.
    bd.RenderTarget[0].BlendEnable = TRUE;
    bd.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE; bd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE; bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    if (FAILED(g_dev->CreateBlendState(&bd, &g_bs_3dblend))) return false;
    {
        D3D11_BLEND_DESC h = bd;
        h.IndependentBlendEnable = TRUE;
        h.RenderTarget[0].SrcBlend = h.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_BLEND_FACTOR;
        h.RenderTarget[0].DestBlend = h.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_BLEND_FACTOR;
        h.RenderTarget[1] = h.RenderTarget[0]; h.RenderTarget[1].BlendEnable = FALSE;
        if (FAILED(g_dev->CreateBlendState(&h, &g_bs_half))) return false;
        h.RenderTarget[0].BlendEnable = FALSE;
        h.RenderTarget[0].RenderTargetWriteMask = h.RenderTarget[1].RenderTargetWriteMask = 0;
        if (FAILED(g_dev->CreateBlendState(&h, &g_bs_none))) return false;
        D3D11_DEPTH_STENCIL_DESC s = {};
        s.DepthEnable = TRUE; s.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO; s.DepthFunc = D3D11_COMPARISON_EQUAL;
        if (FAILED(g_dev->CreateDepthStencilState(&s, &g_dss_same))) return false;
    }
    D3D11_SAMPLER_DESC sd = {};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    if (FAILED(g_dev->CreateSamplerState(&sd, &g_samp_point))) return false;
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    if (FAILED(g_dev->CreateSamplerState(&sd, &g_samp_glow))) return false;
    sd.AddressU = D3D11_TEXTURE_ADDRESS_BORDER; // widescreen: nothing beyond the 3D picture (border = 0,0,0,0)
    if (FAILED(g_dev->CreateSamplerState(&sd, &g_samp_linear_clamp))) return false;
    sd.AddressU = D3D11_TEXTURE_ADDRESS_WRAP;   // 3D buffer wraps horizontally (xscroll)
    if (FAILED(g_dev->CreateSamplerState(&sd, &g_samp_linear))) return false;

    g_failed = false;
    fprintf(stderr, "[hd] high-resolution renderer ready\n");
    return true;
}

bool ensure_model_state() {
    if (g_model_state) return g_model_state > 0;
    g_model_state = -1;
    const std::string src = std::string(kShader3D) + kShaderCel + kShaderModel;
    static const D3D11_INPUT_ELEMENT_DESC layout[] = {
        {"POS", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"NORM", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"UV", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"BONE", 0, DXGI_FORMAT_R8G8B8A8_UINT, 0, 32, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"WEIGHT", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 36, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"CLOTH", 0, DXGI_FORMAT_R16G16B16A16_UINT, 1, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},      // (no such buffer: zeros)
        {"CLOTHW", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 1, 8, D3D11_INPUT_PER_VERTEX_DATA, 0},
    };
    ID3DBlob* b = compile(src.c_str(), "vsmodel", "vs_5_0");
    bool ok = b && SUCCEEDED(g_dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &g_vsmodel)) &&
              SUCCEEDED(g_dev->CreateInputLayout(layout, 7, b->GetBufferPointer(), b->GetBufferSize(), &g_ilmodel));
    release(b);
    if (!ok) return false;
    b = compile(src.c_str(), "psmodel", "ps_5_0");
    ok = b && SUCCEEDED(g_dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &g_psmodel));
    release(b);
    if (!ok) return false;
    b = compile(src.c_str(), "psmodelcel", "ps_5_0");
    ok = b && SUCCEEDED(g_dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &g_psmodelcel));
    release(b);
    D3D11_BUFFER_DESC cbd = {sizeof(ModelConsts), D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0};
    if (!ok || FAILED(g_dev->CreateBuffer(&cbd, nullptr, &g_cb_model))) return false;
    D3D11_SAMPLER_DESC sd = {};
    sd.Filter = D3D11_FILTER_ANISOTROPIC; sd.MaxAnisotropy = 8; sd.MaxLOD = D3D11_FLOAT32_MAX;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
    if (FAILED(g_dev->CreateSamplerState(&sd, &g_samp_model))) return false;
    g_model_state = 1;
    return true;
}

const GpuModel* make_gpu_model(const Model* m);
const GpuModel* gpu_model(const Model* m) {
    auto it = g_gpu_models.find(m);
    if (it != g_gpu_models.end()) return it->second.ok ? &it->second : nullptr;
    const GpuModel* g = make_gpu_model(m);
    if (!g) models3d_give_up();
    return g;
}
const GpuModel* make_gpu_model(const Model* m) {
    GpuModel& g = g_gpu_models[m];
    D3D11_BUFFER_DESC bd = {(UINT)(m->verts.size() * sizeof(ModelVert)), D3D11_USAGE_IMMUTABLE, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0};
    D3D11_SUBRESOURCE_DATA sd = {m->verts.data(), 0, 0};
    if (FAILED(g_dev->CreateBuffer(&bd, &sd, &g.vb))) return nullptr;
    bd.ByteWidth = (UINT)(m->idx.size() * 4); bd.BindFlags = D3D11_BIND_INDEX_BUFFER; sd.pSysMem = m->idx.data();
    if (FAILED(g_dev->CreateBuffer(&bd, &sd, &g.ib))) return nullptr;
    if (!m->cloth.empty()) {
        bd.ByteWidth = (UINT)(m->cloth_bind.size() * sizeof(ClothBind)); bd.BindFlags = D3D11_BIND_VERTEX_BUFFER; sd.pSysMem = m->cloth_bind.data();
        if (FAILED(g_dev->CreateBuffer(&bd, &sd, &g.bind))) return nullptr;
        D3D11_BUFFER_DESC dd = {(UINT)(m->cloth.size() * 32), D3D11_USAGE_DYNAMIC, D3D11_BIND_SHADER_RESOURCE, D3D11_CPU_ACCESS_WRITE, 0, 0};
        D3D11_SHADER_RESOURCE_VIEW_DESC vd = {};
        vd.Format = DXGI_FORMAT_R32G32B32A32_FLOAT; vd.ViewDimension = D3D11_SRV_DIMENSION_BUFFER; vd.Buffer.NumElements = (UINT)(m->cloth.size() * 2);
        if (FAILED(g_dev->CreateBuffer(&dd, nullptr, &g.drift)) || FAILED(g_dev->CreateShaderResourceView(g.drift, &vd, &g.driftv))) return nullptr;
    }
    auto texture = [&](uint32_t w, uint32_t h, const std::vector<uint8_t>& rgba, std::vector<ID3D11ShaderResourceView*>& to) {
        D3D11_TEXTURE2D_DESC d = {};
        d.Width = w; d.Height = h; d.MipLevels = 0; d.ArraySize = 1; d.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d.SampleDesc.Count = 1;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET; d.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
        ID3D11Texture2D* tx = nullptr; ID3D11ShaderResourceView* v = nullptr;
        if (FAILED(g_dev->CreateTexture2D(&d, nullptr, &tx)) || FAILED(g_dev->CreateShaderResourceView(tx, nullptr, &v))) { release(tx); return false; }
        g_ctx->UpdateSubresource(tx, 0, nullptr, rgba.data(), w * 4, 0);
        g_ctx->GenerateMips(v);
        release(tx);
        to.push_back(v);
        return true;
    };
    for (const ModelTex& t : m->tex) {
        if (!texture(t.w, t.h, t.rgba, g.tex)) return nullptr;
        for (const auto& a : t.area) { if (a.empty()) g.area.push_back(nullptr); else if (!texture(t.aw, t.ah, a, g.area)) return nullptr; }
    }
    g.ok = true;
    return &g;
}

// Cel shading's shaders and state, made when it is first switched on (false: not available on this PC).
struct CelConsts { float ink_px, pad[3]; };
bool ensure_cel() {
    if (g_cel_state) return g_cel_state > 0;
    g_cel_state = -1;
    // Diagnostics (env SAMS_CELVIEW): 1 only light and shade, 2 the softened normals, 3 the way to the light.
    const char* view = getenv("SAMS_CELVIEW");
    const std::string src = (view ? std::string("#define CELVIEW ") + (char)view[0] + "\n" : std::string()) + kShader3D + kShaderCel;
    ID3DBlob* b = compile(src.c_str(), "vscel", "vs_5_0");
    bool ok = b && SUCCEEDED(g_dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &g_vscel));
    ok = ok && SUCCEEDED(g_dev->CreateInputLayout(k_vert_layout, 6, b->GetBufferPointer(), b->GetBufferSize(), &g_ilcel));
    release(b);
    if (!ok) return false;
    b = compile(src.c_str(), "pscel", "ps_5_0");
    ok = b && SUCCEEDED(g_dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &g_pscel));
    release(b);
    if (!ok) return false;
    b = compile(src.c_str(), "psrest", "ps_5_0");
    ok = b && SUCCEEDED(g_dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &g_psrest));
    release(b);
    for (int ms = 0; ms < 2 && ok; ms++) {
        b = compile((std::string(ms ? "#define MS 1\n" : "#define MS 0\n") + kShaderInk).c_str(), "psink", "ps_5_0");
        ok = b && SUCCEEDED(g_dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &g_psink[ms]));
        release(b);
    }
    if (!ok) return false;
    D3D11_BUFFER_DESC cbd = {sizeof(CelConsts), D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0};
    if (FAILED(g_dev->CreateBuffer(&cbd, nullptr, &g_cb_cel))) return false;
    D3D11_BLEND_DESC bd;
    g_bs_3dblend->GetDesc(&bd);
    bd.IndependentBlendEnable = TRUE;
    bd.RenderTarget[1] = bd.RenderTarget[0];
    bd.RenderTarget[1].BlendEnable = FALSE;
    bd.RenderTarget[1].RenderTargetWriteMask = 0;
    if (FAILED(g_dev->CreateBlendState(&bd, &g_bs_cel_blend))) return false;
    g_cel_state = 1;
    return true;
}

// Smoothed edges: the targets for both layers at 2x and 4x (false if the card can't provide them).
bool ensure_upscale() {
    if (g_up_srv[1][1]) return true;
    for (int l = 0; l < 2; l++)
        for (int s = 0; s < 2; s++) {
            const int k = s ? 4 : 2;
            D3D11_TEXTURE2D_DESC d = {};
            d.Width = HD_LAYER_MAX_W * k; d.Height = 448 * k; d.MipLevels = 1; d.ArraySize = 1;
            d.Format = DXGI_FORMAT_B8G8R8A8_UNORM; d.SampleDesc.Count = 1; d.Usage = D3D11_USAGE_DEFAULT;
            d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
            if (FAILED(g_dev->CreateTexture2D(&d, nullptr, &g_up_tex[l][s])) ||
                FAILED(g_dev->CreateRenderTargetView(g_up_tex[l][s], nullptr, &g_up_rtv[l][s])) ||
                FAILED(g_dev->CreateShaderResourceView(g_up_tex[l][s], nullptr, &g_up_srv[l][s]))) {
                for (auto& t : g_up_srv) for (auto& v : t) release(v);
                return false;
            }
        }
    return true;
}
// Scale2x twice for both layers: below / over -> [l][0] (2x) -> [l][1] (4x).
void upscale_layers() {
    g_ctx->IASetInputLayout(nullptr);
    g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->VSSetShader(g_vsfs, nullptr, 0);
    g_ctx->PSSetShader(g_ps2x, nullptr, 0);
    g_ctx->OMSetBlendState(g_bs_off, nullptr, 0xffffffff);
    g_ctx->OMSetDepthStencilState(g_dss_off, 0);
    g_ctx->RSSetState(g_rs);
    for (int l = 0; l < 2; l++)
        for (int s = 0; s < 2; s++) {
            const int k = s ? 4 : 2;
            ID3D11ShaderResourceView* src = s ? g_up_srv[l][0] : (l ? g_srv_over : g_srv_below);
            D3D11_VIEWPORT vp = {0, 0, (float)(HD_LAYER_MAX_W * k), (float)(448 * k), 0, 1};
            D3D11_RECT r = {0, 0, HD_LAYER_MAX_W * k, 448 * k};
            g_ctx->RSSetViewports(1, &vp);
            g_ctx->RSSetScissorRects(1, &r);
            ID3D11ShaderResourceView* none = nullptr;
            g_ctx->PSSetShaderResources(0, 1, &none);
            g_ctx->OMSetRenderTargets(1, &g_up_rtv[l][s], nullptr);
            g_ctx->PSSetShaderResources(0, 1, &src);
            g_ctx->Draw(3, 0);
        }
    ID3D11ShaderResourceView* none = nullptr;
    g_ctx->PSSetShaderResources(0, 1, &none);
    g_ctx->OMSetRenderTargets(0, nullptr, nullptr);
}

// Can this frame be shown wider than 4:3? Only the arena scenes (fights, style intros): a
// perspective floor is on screen and every 3D polygon uses the whole screen as its window. Menus,
// the title and the other flat screens were drawn for 4:3 and stay that shape.
// Env BURIKI_WIDE_ALWAYS=1 widens everything (diagnostics).
bool wide_scene(const HdLayers& L, const HdTri* tris, size_t ntri) {
    static const bool force = getenv("BURIKI_WIDE_ALWAYS") != nullptr;
    if (force) return true;
    // An arena scene stays wide for 30 frames after its last fully-wide frame: a few frames of polygons
    // with a smaller window (an effect) otherwise dropped the picture to 4:3 for a moment, with black bars
    // at the sides (user report, SS64). Flat screens never have the arena flag, so they still stay 4:3.
    static int hold = 0;
    static const bool log = getenv("SAMS_WIDE_LOG") != nullptr;   // diagnostics: why a frame stays 4:3
    if (L.wide2d) {                               // a listed flat screen: wide unless 3D draws in a smaller window
        bool small = false;
        for (size_t i = 0; i < ntri && !small; i++) small = tris[i].clip_l > 0 || tris[i].clip_r < 512;
        if (!small) return true;
        if (!L.arena) return false;               // (over a stage, e.g. SS64's Issen pictures: as any stage frame)
    }
    if (!L.arena) { if (log && hold) fprintf(stderr, "[wide] frame %u: no arena flag\n", hw_frame_number()); hold = 0; return false; }
    for (size_t i = 0; i < ntri; i++)
        if (tris[i].clip_l > 0 || tris[i].clip_r < 512) {
            if (log) {
                size_t n = 0;
                for (size_t j = 0; j < ntri; j++) n += tris[j].clip_l > 0 || tris[j].clip_r < 512;
                fprintf(stderr, "[wide] frame %u: %zu of %zu triangles in window x %d..%d y %d..%d (tex %X pal %03X), hold %d\n",
                        hw_frame_number(), n, ntri, tris[i].clip_l, tris[i].clip_r, tris[i].clip_t, tris[i].clip_b,
                        tris[i].texIndex, tris[i].palOffset & 0x7ff, hold);
            }
            if (hold > 0) { hold--; return true; }
            return false;
        }
    hold = 30;
    return true;
}

bool ensure_targets(int w, int h, int samples, bool cel) {
    if (w == g_rt_w && h == g_rt_h && samples == g_rt_samples && g_rtv_ms && g_dsv_ms && g_srv_res && cel == (g_srv_ink != nullptr)) return true;
    release_targets();
    UINT q = 0;
    if (samples > 1 && (FAILED(g_dev->CheckMultisampleQualityLevels(DXGI_FORMAT_B8G8R8A8_UNORM, samples, &q)) || q == 0)) samples = 1;
    D3D11_TEXTURE2D_DESC d = {};
    d.Width = w; d.Height = h; d.MipLevels = 1; d.ArraySize = 1; d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    d.SampleDesc.Count = samples; d.Usage = D3D11_USAGE_DEFAULT; d.BindFlags = D3D11_BIND_RENDER_TARGET;
    if (FAILED(g_dev->CreateTexture2D(&d, nullptr, &g_rt_ms)) || FAILED(g_dev->CreateRenderTargetView(g_rt_ms, nullptr, &g_rtv_ms))) return false;
    d.Format = DXGI_FORMAT_D32_FLOAT; d.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    if (FAILED(g_dev->CreateTexture2D(&d, nullptr, &g_ds_ms)) || FAILED(g_dev->CreateDepthStencilView(g_ds_ms, nullptr, &g_dsv_ms))) return false;
    d.Format = DXGI_FORMAT_B8G8R8A8_UNORM; d.SampleDesc.Count = 1; d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(g_dev->CreateTexture2D(&d, nullptr, &g_rt_res)) || FAILED(g_dev->CreateShaderResourceView(g_rt_res, nullptr, &g_srv_res))) return false;
    if (cel) {
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        if (FAILED(g_dev->CreateTexture2D(&d, nullptr, &g_ink)) || FAILED(g_dev->CreateRenderTargetView(g_ink, nullptr, &g_rtv_ink))) return false;
        d.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; d.SampleDesc.Count = samples;
        if (FAILED(g_dev->CreateTexture2D(&d, nullptr, &g_gb)) || FAILED(g_dev->CreateRenderTargetView(g_gb, nullptr, &g_rtv_gb)) ||
            FAILED(g_dev->CreateShaderResourceView(g_gb, nullptr, &g_srv_gb)) || FAILED(g_dev->CreateShaderResourceView(g_ink, nullptr, &g_srv_ink))) return false;
    }
    g_rt_w = w; g_rt_h = h; g_rt_samples = samples;
    return true;
}

bool hd_draw(ID3D11RenderTargetView* target, int vx, int vy, int vw, int vh) {
    if (!init_once()) return false;
    HdLayers L;
    if (!video_hd_layers(&L)) return false;   // e.g. screen disabled: use the normal picture

    size_t ntri = 0;
    const HdTri* tris = video3d_hd_tris(&ntri);
    size_t nmodel = 0;
    const ModelPose* models = video3d_hd_models(&nmodel);
    if (nmodel && !ensure_model_state()) { nmodel = 0; models3d_give_up(); }

    // Widescreen (Picture shape): the front end hands over an area wider than 4:3. `wide` is how
    // many times wider than the arcade picture the 3D view becomes; the 2D layers stay in the
    // middle. Screens that aren't a full-screen 3D scene keep the arcade shape, centred.
    float wide = 1.0f;
    const int area_w = vw, area_h = std::max(vh, 1);
    if (fe_setting_aspect() == 3 && vh > 0) {
        const float k = ((float)vw / (float)vh) / (4.0f / 3.0f);
        if (k > 1.001f && L.margin > 0 && wide_scene(L, tris, ntri)) wide = std::min(k, 1.0f + L.margin / 256.0f);
        // (while the pause menu is open this frame is drawn again and again: keep what it was made with)
        else {                                   // 4:3 in the middle of the wide area
            const int w43 = vh * 4 / 3;
            if (w43 < vw) { vx += (vw - w43) / 2; vw = w43; }
        }
    }

    // For the next frame the game draws: wide 2D layers when the picture shape is Widescreen, and,
    // with "HUD at the screen edges", how far out to draw the fight display's side parts: the
    // width of the extra picture on each side, in arcade pixels. Only when this frame went wide,
    // so the display isn't pushed out of a 4:3 picture.
    {
        const bool widescreen = fe_setting_aspect() == 3;
        g_hd_wide = wide;
        {   // diagnostics (SAMS_WIDE_LOG): each change of the picture's shape
            static const bool wlog = getenv("SAMS_WIDE_LOG") != nullptr;
            static float last = -1;
            if (wlog && wide != last) fprintf(stderr, "[wide] frame %u: wide %.3f arena %d ntri %zu\n", hw_frame_number(), wide, (int)L.arena, ntri);
            last = wide;
        }
        const int shift = (widescreen && wide > 1.001f && fe_setting_hud_edges()) ? (int)((wide - 1.0f) * 256.0f + 0.5f) : 0;
        video_set_wide_layers(widescreen, shift);
        // As fine as the picture shown, up to 4 times; the margins as wide as the window can show.
        static const int forced = getenv("SAMS_FINE") ? atoi(getenv("SAMS_FINE")) : -1;      // diagnostics: 0 = never
        const int times = forced >= 0 ? std::min(forced, 6) : area_h > 1600 && fe_setting_layers2d() != 4 ? 4 : area_h > 900 ? 3 : area_h > 448 ? 2 : 0;
        video_set_fine_layers(times, widescreen ? (int)(std::max(area_w * 0.75f / area_h - 1.0f, 0.0f) * 256.0f) + 2 : 0, fe_setting_layers2d() == 4);
    }

    // 3D target: the 512x512 buffer covers the picture width and 512/448 of its height.
    // Quality Auto = the output resolution; presets = a fixed multiple of the arcade's 512 lines.
    // If the graphics card can't provide a target that big (Extreme in widescreen is over a gigabyte with
    // anti-aliasing), step down a preset at a time and remember the limit, instead of dropping to the
    // original picture or asking again every frame.
    static int scale_limit = 8;
    const bool cel_wanted = fe_setting_cel() && ensure_cel();
    // (a frame without a fighter, such as the start-up logo, is drawn as without cel shading)
    const bool cel = cel_wanted && (nmodel || std::any_of(tris, tris + ntri, [](const HdTri& t) { return t.cel != 0; }));
    int q = fe_setting_quality_scale();
    if (q > scale_limit) q = scale_limit;
    int rw, rh;
    for (;;) {
        rw = q ? (int)(512 * q * wide + 0.5f) : vw;
        rh = q ? 512 * q : (int)(vh * 512.0f / 448.0f + 0.5f);
        if (rw < 64 || rh < 64) return false;
        if (ensure_targets(rw, rh, 4, cel_wanted)) break;
        if (q <= 2) return false;             // Auto (the window's own size) or the smallest preset failed
        q = q > 4 ? q - 2 : q - 1;            // presets are 8, 6, 4, 3, 2
        scale_limit = q;
        fprintf(stderr, "[hd] not enough video memory for that quality; using %dx\n", q);
    }

    upload(g_tex_pal, L.pal_3d, 256 * 4, 256);
    bool fine = L.fine > 0;
    if (fine && (g_fine_tw != L.fine_w || g_fine_th != 448 * L.fine)) {
        for (auto& t : g_tex_fine) release(t); for (auto& t : g_srv_fine) release(t);
        g_fine_tw = L.fine_w; g_fine_th = 448 * L.fine;
        for (int l = 0; l < 2; l++) if (!make_tex(g_fine_tw, g_fine_th, DXGI_FORMAT_B8G8R8A8_UNORM, true, &g_tex_fine[l], &g_srv_fine[l])) g_fine_tw = -1;
    }
    fine = fine && g_fine_tw > 0;
    if (fine) { upload(g_tex_fine[0], L.below_f, L.fine_w * 4, 448 * L.fine); upload(g_tex_fine[1], L.over_f, L.fine_w * 4, 448 * L.fine); }
    else { upload(g_tex_below, L.below, L.width * 4, 448); upload(g_tex_over, L.over, L.width * 4, 448); }

    static const float glow_by = getenv("SAMS_GLOW") ? (float)atof(getenv("SAMS_GLOW")) : 1.0f;      // (to try others)
    bool glow_on = L.glow != nullptr;
    if (glow_on && !g_tex_glow && !make_tex(HD_GLOW_W, 2 * HD_GLOW_H, DXGI_FORMAT_R16G16B16A16_FLOAT, true, &g_tex_glow, &g_srv_glow)) glow_on = false;
    if (glow_on) {
        static uint16_t half[HD_GLOW_W * HD_GLOW_H * 2 * 4];
        for (size_t i = 0; i < std::size(half); i++) {           // (0 or 6e-5 and up, below 65504)
            uint32_t b; memcpy(&b, &L.glow[i], 4);
            half[i] = L.glow[i] < 6.2e-5f ? 0 : (uint16_t)((b >> 13) - (112u << 10));
        }
        upload(g_tex_glow, half, HD_GLOW_W * 8, 2 * HD_GLOW_H);
    }
    // Enhanced mode smooths 3D textures; the 2D layers follow the screen filter (Smooth = bilinear).
    uint32_t mode2d = (uint32_t)fe_setting_layers2d();
    if (mode2d > 4) mode2d = 0;
    if (mode2d == 4 && !ensure_upscale()) mode2d = 3;   // (no memory for the 4x layers: smooth scaling without them)
    Consts c = {(float)vw, (float)vh, (float)L.xscroll, L.enable3d ? 1.0f : 0.0f, L.palbase, 1u, (uint32_t)(fe_setting_filter() == 1), wide,
                (float)(fine ? L.fine_margin : L.margin), fine ? (float)L.fine_w / L.fine : (float)HD_LAYER_MAX_W, mame_blend() ? 1.0f : 0.0f, mode2d, fine ? (float)L.fine : 0.0f, glow_on ? glow_by : 0.0f, {1.0f / rw, 1.0f / rh}};
    D3D11_MAPPED_SUBRESOURCE m;
    if (SUCCEEDED(g_ctx->Map(g_cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) { memcpy(m.pData, &c, sizeof(c)); g_ctx->Unmap(g_cb, 0); }

    // ---- 3D pass ----
    const float clear0[4] = {0, 0, 0, 0};
    if (cel) {
        CelConsts cc = {std::max(1.0f, 0.25f * rh / 512.0f)};       // half a line's width: thin, and the same all round (thicker ones distract)
        if (SUCCEEDED(g_ctx->Map(g_cb_cel, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) { memcpy(m.pData, &cc, sizeof cc); g_ctx->Unmap(g_cb_cel, 0); }
        g_ctx->ClearRenderTargetView(g_rtv_gb, clear0);
    }
    g_ctx->ClearRenderTargetView(g_rtv_ms, clear0);
    g_ctx->ClearDepthStencilView(g_dsv_ms, D3D11_CLEAR_DEPTH, 1.0f, 0);
    if (L.enable3d && (ntri || nmodel)) {
        std::vector<GpuVert> verts(std::max<size_t>(ntri, 1) * 3);
        for (size_t i = 0; i < ntri; i++) {
            const HdTri& t = tris[i];
            const uint32_t flags = (t.flat ? 1u : 0u) | (t.tex4bpp ? 2u : 0u) | (t.blend ? 4u : 0u) | (t.cel ? 8u : 0u);
            const uint32_t p0 = (t.palOffset & 0xffff) | ((uint32_t)t.colorIndex << 16);
            const uint32_t p1 = t.texPageSmall | ((uint32_t)(t.texIndex & 15) << 16) | (flags << 24);
            const uint32_t p2 = t.texscrollx | ((uint32_t)t.texscrolly << 16);
            const uint32_t p3 = t.tex_mask_x | ((uint32_t)t.tex_mask_y << 16);
            for (int k = 0; k < 3; k++) {
                const HdVert& v = t.v[k];
                // Flat polygons interpolate z linearly in screen space (MAME): use w = 1.
                const float w = t.flat ? 1.0f : (v.w > 1e-6f ? v.w : 1e-6f);
                verts[i * 3 + k] = {v.x, v.y, v.z, w, v.s, v.t, v.light, v.w > 1e-6f ? 1.0f / v.w : 0.0f, p0, p1, p2, p3,
                                    v.nx, v.ny, v.nz, t.cel ? 1.0f + t.light_max : 0.0f,
                                    v.lx, v.ly, v.lz, (float)t.who, v.bx, v.by, v.bz, 0.0f};
            }
        }
        const size_t bytes = verts.size() * sizeof(GpuVert);
        if (bytes > g_vb_cap) {
            release(g_vb);
            g_vb_cap = bytes * 2;
            D3D11_BUFFER_DESC vbd = {(UINT)g_vb_cap, D3D11_USAGE_DYNAMIC, D3D11_BIND_VERTEX_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0};
            if (FAILED(g_dev->CreateBuffer(&vbd, nullptr, &g_vb))) { g_vb_cap = 0; return false; }
        }
        if (SUCCEEDED(g_ctx->Map(g_vb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) { memcpy(m.pData, verts.data(), bytes); g_ctx->Unmap(g_vb, 0); }

        D3D11_VIEWPORT vp = {0, 0, (float)rw, (float)rh, 0, 1};
        g_ctx->RSSetViewports(1, &vp);
        g_ctx->RSSetState(g_rs);
        if (cel) {
            ID3D11RenderTargetView* two[2] = {g_rtv_ms, g_rtv_gb};
            g_ctx->OMSetRenderTargets(2, two, g_dsv_ms);
        } else g_ctx->OMSetRenderTargets(1, &g_rtv_ms, g_dsv_ms);
        g_ctx->OMSetDepthStencilState(g_dss_3d, 0);
        g_ctx->OMSetBlendState(g_bs_off, nullptr, 0xffffffff);
        g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        auto own_state = [&] {
            UINT stride = sizeof(GpuVert), off = 0;
            g_ctx->IASetInputLayout(cel ? g_ilcel : g_il3d);
            g_ctx->IASetVertexBuffers(0, 1, &g_vb, &stride, &off);
            g_ctx->VSSetShader(cel ? g_vscel : g_vs3d, nullptr, 0);
            g_ctx->PSSetShader(g_ps3d, nullptr, 0);
        };
        own_state();
        ID3D11ShaderResourceView* srvs[2] = {g_srv_rom, g_srv_pal};
        g_ctx->PSSetShaderResources(0, 2, srvs);
        if (glow_on) { g_ctx->PSSetShaderResources(8, 1, &g_srv_glow); g_ctx->PSSetSamplers(3, 1, &g_samp_glow); }
        g_ctx->PSSetConstantBuffers(0, 1, &g_cb);
        g_ctx->VSSetConstantBuffers(0, 1, &g_cb);

        // Draw in order, one call per run of triangles sharing a clip rectangle and blend mode.
        // buffer x 256 is the middle of the target; 512 buffer pixels span rw / wide
        const float sx = rw / (512.0f * wide), sy = rh / 512.0f, x0 = rw * 0.5f - 256.0f * sx;
        auto draw_model = [&](const ModelPose& p) {
            const GpuModel* g = gpu_model(p.model);
            if (!g) return;
            ModelConsts mc{};
            for (int b = 0; b < MB_COUNT; b++) {      // from the upright pose to the camera: to the joint, turned, put in place
                float* o = mc.bones[b];
                for (int c = 0; c < 3; c++) {
                    o[12 + c] = p.bone[b][3][c];
                    for (int k = 0; k < 3; k++) { o[k * 4 + c] = p.bone[b][k][c]; o[12 + c] -= p.model->joint[b][k] * p.bone[b][k][c]; }
                }
                o[15] = 1;
            }
            memcpy(mc.proj, p.proj, sizeof mc.proj);
            mc.off[0] = p.offx; mc.off[1] = p.offy; mc.wide = wide; mc.who = (float)p.who;
            for (int c = 0; c < 3; c++) { mc.centre[c] = p.centre[c]; mc.to[c] = p.to[c]; mc.add3d[c] = L.add3d[c]; }
            mc.centre[3] = p.light_max;
            for (int c = 0; c < 3; c++) {
                mc.pal[c] = p.pal[c]; mc.palref[c] = p.pal_ref[c];
                if (std::abs(p.pal[c] - p.pal_ref[c]) > 0.01f) mc.pal[3] = 1;
            }
            for (int a = 0; a < MODEL_AREAS; a++) for (int c = 0; c < 3; c++) { mc.keep[a][c] = p.keep[a][c]; mc.hue[a][c] = p.hue[a][c]; mc.lift[a][c] = p.lift[a][c]; }
            mc.keep[2][3] = (float)(p.model->metal & 0xffff); mc.keep[3][3] = (float)(p.model->leather & 0xffff); mc.keep[4][3] = (float)(p.model->silk & 0xffff);
            const bool ghost = p.seen_through * 2 > p.tris;
            mc.keep[5][3] = ghost ? 8.0f : 0.0f;
            ID3D11ShaderResourceView* const none = nullptr;
            const bool cloth = p.drift && g->drift && SUCCEEDED(g_ctx->Map(g->drift, 0, D3D11_MAP_WRITE_DISCARD, 0, &m));
            if (cloth) { memcpy(m.pData, p.drift, p.model->cloth.size() * 32); g_ctx->Unmap(g->drift, 0); }
            ID3D11Buffer* vb[2] = {g->vb, cloth ? g->bind : nullptr};
            UINT stride[2] = {sizeof(ModelVert), sizeof(ClothBind)}, off[2] = {};
            g_ctx->IASetInputLayout(g_ilmodel);
            g_ctx->IASetVertexBuffers(0, 2, vb, stride, off);
            g_ctx->VSSetShaderResources(6, 1, cloth ? &g->driftv : &none);
            g_ctx->IASetIndexBuffer(g->ib, DXGI_FORMAT_R32_UINT, 0);
            g_ctx->VSSetShader(g_vsmodel, nullptr, 0);
            g_ctx->PSSetShader(cel ? g_psmodelcel : g_psmodel, nullptr, 0);
            g_ctx->VSSetConstantBuffers(1, 1, &g_cb_model); g_ctx->PSSetConstantBuffers(1, 1, &g_cb_model);
            g_ctx->PSSetSamplers(0, 1, &g_samp_model);
            g_ctx->OMSetDepthStencilState(g_dss_3d, 0);
            g_ctx->OMSetBlendState(g_bs_off, nullptr, 0xffffffff);
            D3D11_RECT r = {(LONG)(x0 + p.clip[0] * sx), (LONG)(p.clip[1] * sy), (LONG)(x0 + (p.clip[2] + 1) * sx), (LONG)((p.clip[3] + 1) * sy)};
            if (p.clip[0] <= 0 && p.clip[2] >= 512) { r.left = 0; r.right = rw; }
            g_ctx->RSSetScissorRects(1, &r);
            // A drawn head has three faces: from his left, from the side, from his right. (Some way past the middle before it changes back.)
            const float* hx = p.bone[MB_HEAD][0]; const float* hp = p.bone[MB_HEAD][3];
            const float hd = sqrtf((hx[0] * hx[0] + hx[1] * hx[1] + hx[2] * hx[2]) * (hp[0] * hp[0] + hp[1] * hp[1] + hp[2] * hp[2]));
            const float ahead = hd > 0 ? -(hx[0] * hp[0] + hx[1] * hp[1] + hx[2] * hp[2]) / hd : 1;
            const float* hz = p.bone[MB_HEAD][2];
            const float left = hd > 0 ? -(hz[0] * hp[0] + hz[1] * hp[1] + hz[2] * hp[2]) / hd : 0;      // > 0: his left is towards us
            static bool from_side[2], from_left[2];
            bool& lefty = from_left[p.who & 1];
            if (!p.model->beast) lefty = left > (lefty ? -0.08f : 0.08f);
            bool& aside = from_side[p.who & 1];
            if (!p.model->beast) aside = ahead < (aside ? 0.76f : 0.67f);
            // Clothes and all have one side, as the games' own: through a tear in them there is nothing of their far side to see.
            // (Which way the corners of that side run on the screen: turned round by a mirrored picture.)
            const float (*bm)[3] = p.bone[MB_HIPS];
            const float turn = (bm[0][0] * (bm[1][1] * bm[2][2] - bm[1][2] * bm[2][1]) - bm[0][1] * (bm[1][0] * bm[2][2] - bm[1][2] * bm[2][0]) + bm[0][2] * (bm[1][0] * bm[2][1] - bm[1][1] * bm[2][0])) * p.proj[0] * p.proj[5];
            const size_t look_no = std::min<size_t>(std::max(p.set, 1) - 1, p.model->looks - 1), look = p.model->tex.size() / p.model->looks * look_no;
            for (int pass = ghost ? 0 : 1; pass < 2; pass++) {
            if (ghost) {
                const float half[4] = {0.5f, 0.5f, 0.5f, 0.5f};
                g_ctx->OMSetDepthStencilState(pass ? g_dss_same : g_dss_3d, 0);
                g_ctx->OMSetBlendState(pass ? g_bs_half : g_bs_none, half, 0xffffffff);
            }
            for (const ModelSection& sec : p.model->sections) {
                g_ctx->RSSetState(sec.flags & 64 ? g_rs_side[turn < 0] : g_rs);
                if (const uint32_t seen = sec.flags >> 16 & 7; seen && seen != (aside ? 2u : lefty ? 1u : 3u) && seen != (lefty ? 4u : 5u) && seen != (aside ? lefty ? 6u : 7u : 0u)) continue;
                const int face = (int)(sec.flags >> 8 & 0xff);
                if (face && (face < 49 ? face - 1 != p.face : face < 64 ? face - 49 != (sec.flags >> 24 & 31 ? p.shape[std::min<uint32_t>((sec.flags >> 24 & 31) - 1, MB_COUNT - 1)] : p.hips) : face < 160 ? face - 64 != p.hand[0] : face - 160 != p.hand[1])) continue;
                mc.add3d[3] = (sec.flags & 2) ? ((sec.flags & 1) ? 4.0f : (sec.flags & 4) ? 3.0f : 2.0f) : (sec.flags & 1) ? 1.0f : 0.0f;
                const bool areas = p.set && sec.tex >= 0 && g->area[sec.tex * 4];
                mc.keep[0][3] = areas ? 1.0f : 0.0f;
                mc.keep[1][3] = (face > 0 && face < 49) || (sec.flags & 16) ? 1.0f : 0.0f;      // (a head: its outline shows on his own neck and chest)
                for (int k = 0; k < 3; k++) mc.hue[k][3] = p.model->skin[look_no][k];
                if (SUCCEEDED(g_ctx->Map(g_cb_model, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) { memcpy(m.pData, &mc, sizeof mc); g_ctx->Unmap(g_cb_model, 0); }
                ID3D11ShaderResourceView* t[6] = {sec.tex >= 0 ? g->tex[sec.tex + look] : nullptr};
                for (int a = 0; a < 4 && areas; a++) t[a < 3 ? a + 1 : 5] = g->area[sec.tex * 4 + a];      // (t6 is the clothes' drift)
                g_ctx->PSSetShaderResources(2, 6, t);
                g_ctx->DrawIndexed(sec.count, sec.first, 0);
            }
            }
            ID3D11ShaderResourceView* no[6] = {};
            g_ctx->PSSetShaderResources(2, 6, no);
            g_ctx->RSSetState(g_rs);
            own_state();
        };
        size_t start = 0, mi = 0;                     // (models: in the order their figures began)
        for (;;) {
            size_t next = ntri;
            for (; mi < nmodel && models[mi].at <= start; mi++) draw_model(models[mi]);
            if (start >= ntri) { for (; mi < nmodel; mi++) draw_model(models[mi]); break; }
            if (mi < nmodel) next = std::min(next, models[mi].at);
            size_t end = start + 1;
            const HdTri& a = tris[start];
            while (end < next && tris[end].clip_l == a.clip_l && tris[end].clip_r == a.clip_r &&
                   tris[end].clip_t == a.clip_t && tris[end].clip_b == a.clip_b && tris[end].blend == a.blend && (!cel || tris[end].cel == a.cel)) end++;
            if (cel) g_ctx->PSSetShader(a.cel ? g_pscel : g_psrest, nullptr, 0);
            g_ctx->OMSetDepthStencilState(a.blend ? g_dss_3d_blend : g_dss_3d, 0);
            g_ctx->OMSetBlendState(a.blend && !mame_blend() ? (cel ? g_bs_cel_blend : g_bs_3dblend) : g_bs_off, nullptr, 0xffffffff);
            D3D11_RECT r = {(LONG)(x0 + a.clip_l * sx), (LONG)(a.clip_t * sy), (LONG)(x0 + (a.clip_r + 1) * sx), (LONG)((a.clip_b + 1) * sy)};
            if (a.clip_l <= 0 && a.clip_r >= 512) { r.left = 0; r.right = rw; }   // full-screen view: the whole width
            g_ctx->RSSetScissorRects(1, &r);
            g_ctx->Draw((UINT)((end - start) * 3), (UINT)(start * 3));
            start = end;
        }
        ID3D11ShaderResourceView* none[2] = {nullptr, nullptr};
        g_ctx->PSSetShaderResources(0, 2, none);
    }
    if (g_rt_samples > 1) g_ctx->ResolveSubresource(g_rt_res, 0, g_rt_ms, 0, DXGI_FORMAT_B8G8R8A8_UNORM);
    else g_ctx->CopyResource(g_rt_res, g_rt_ms);
    const bool ink = cel && L.enable3d && (ntri || nmodel);
    if (ink) {      // the outlines, drawn into a copy of the 3D picture
        D3D11_VIEWPORT ivp = {0, 0, (float)rw, (float)rh, 0, 1};
        D3D11_RECT ir = {0, 0, rw, rh};
        g_ctx->OMSetRenderTargets(1, &g_rtv_ink, nullptr);
        g_ctx->OMSetDepthStencilState(g_dss_off, 0);
        g_ctx->OMSetBlendState(g_bs_off, nullptr, 0xffffffff);
        g_ctx->RSSetViewports(1, &ivp);
        g_ctx->RSSetScissorRects(1, &ir);
        g_ctx->IASetInputLayout(nullptr);
        g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        g_ctx->VSSetShader(g_vsfs, nullptr, 0);
        g_ctx->PSSetShader(g_psink[g_rt_samples > 1], nullptr, 0);
        ID3D11ShaderResourceView* in[2] = {g_srv_res, g_srv_gb};
        g_ctx->PSSetShaderResources(0, 2, in);
        g_ctx->PSSetConstantBuffers(1, 1, &g_cb_cel);
        g_ctx->Draw(3, 0);
        ID3D11ShaderResourceView* no[2] = {nullptr, nullptr};
        g_ctx->PSSetShaderResources(0, 2, no);
    }

    if (mode2d == 4 && !fine) upscale_layers();

    // ---- composite into the picture area of the back buffer ----
    D3D11_VIEWPORT vp = {(float)vx, (float)vy, (float)vw, (float)vh, 0, 1};
    g_ctx->RSSetViewports(1, &vp);
    D3D11_RECT full = {vx, vy, vx + vw, vy + vh};
    g_ctx->RSSetScissorRects(1, &full);
    g_ctx->OMSetRenderTargets(1, &target, nullptr);
    g_ctx->OMSetDepthStencilState(g_dss_off, 0);
    g_ctx->IASetInputLayout(nullptr);
    g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->VSSetShader(g_vsfs, nullptr, 0);
    g_ctx->PSSetShader(g_pscomp, nullptr, 0);
    ID3D11ShaderResourceView* srvs[5] = {fine ? g_srv_fine[0] : g_srv_below, fine ? g_srv_fine[1] : g_srv_over, ink ? g_srv_ink : g_srv_res, g_up_srv[0][1], g_up_srv[1][1]};
    g_ctx->PSSetShaderResources(0, 5, srvs);
    if (glow_on) { g_ctx->PSSetShaderResources(8, 1, &g_srv_glow); g_ctx->PSSetSamplers(3, 1, &g_samp_glow); }
    ID3D11SamplerState* samps[3] = {g_samp_point, g_samp_linear, g_samp_linear_clamp};
    g_ctx->PSSetSamplers(0, 3, samps);
    g_ctx->PSSetConstantBuffers(0, 1, &g_cb);
    g_ctx->Draw(3, 0);
    ID3D11ShaderResourceView* none[5] = {nullptr, nullptr, nullptr, nullptr, nullptr};
    g_ctx->PSSetShaderResources(0, 5, none);
    g_ctx->PSSetShaderResources(8, 1, none);
    return true;
}

} // namespace

float hd3d_wide_factor(void) { return g_hd_wide; }

void hd3d_install(void) { fe_set_hd_draw(hd_draw); }
