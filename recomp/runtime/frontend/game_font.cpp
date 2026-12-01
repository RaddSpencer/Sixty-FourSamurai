// The game's own lettering for the front end's title-screen menu (Warriors Rage: the orange capitals of the
// character names). Nothing from the ROMs is kept in the source: at start-up the letters are cut out of the sprite
// ROMs the game has loaded (video_build_sprite_picture), from strips whose text is known (GameInfo::font_strips).
// Only each letter's shape is kept; the outline and colours are drawn here, so letters from strips in other styles
// fit in (Warriors Rage's C comes from the bigger, shaded INSERT COIN and is scaled to the names' height). A letter
// no strip has (Warriors Rage: V) is made from another (make_v: the U, its strokes drawn together at the foot).
#include "ui.h"
#include "../game.h"
#include "../video.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

// A letter's shape: fill pixels (1) of w x h, top row = the top of the capitals.
struct Shape { int w = 0, h = 0; std::vector<uint8_t> px; bool ok() const { return w > 0; } };
Shape g_shape[128];
int g_cap_h = 0;              // the capitals' height (the name strips' fill)
bool g_built = false, g_ok = false;

// The atlas: every letter in both styles, with its outline.
std::vector<uint32_t> g_atlas;
int g_aw = 0, g_ah = 0;
GameGlyph g_glyph[2][128];

// The most common colour index among pixels next to a transparent one: the outline / shadow.
uint8_t outline_index(const std::vector<uint8_t>& idx, int w, int h) {
    int count[256] = {};
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const uint8_t c = idx[(size_t)y * w + x];
            if (!c) continue;
            const bool edge = x == 0 || y == 0 || x == w - 1 || y == h - 1 || !idx[(size_t)y * w + x - 1] ||
                              !idx[(size_t)y * w + x + 1] || !idx[(size_t)(y - 1) * w + x] || !idx[(size_t)(y + 1) * w + x];
            if (edge) count[c]++;
        }
    int best = 1;
    for (int c = 1; c < 256; c++) if (count[c] > count[best]) best = c;
    return (uint8_t)best;
}

// Nearest-neighbour scale of a shape.
Shape scale(const Shape& s, int nw, int nh) {
    Shape o; o.w = nw; o.h = nh; o.px.assign((size_t)nw * nh, 0);
    for (int y = 0; y < nh; y++)
        for (int x = 0; x < nw; x++)
            o.px[(size_t)y * nw + x] = s.px[(size_t)(y * s.h / nh) * s.w + x * s.w / nw];
    return o;
}

// Cut a strip into letters: the fill's connected parts (8-neighbour), left to right, one per letter of the text.
void split_strip(const std::vector<uint32_t>& pic, int w, int h, const char* text, bool names_style) {
    std::vector<uint8_t> idx((size_t)w * h);
    for (size_t i = 0; i < idx.size(); i++) idx[i] = (uint8_t)(pic[i] & 0xFF);
    const uint8_t outline = outline_index(idx, w, h);
    std::vector<uint8_t> fill((size_t)w * h);
    int top = h, bottom = -1;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            if (idx[(size_t)y * w + x] && idx[(size_t)y * w + x] != outline) {
                fill[(size_t)y * w + x] = 1;
                top = std::min(top, y); bottom = std::max(bottom, y);
            }
    if (bottom < 0) return;
    const int fh = bottom - top + 1;
    // connected parts
    std::vector<int> label((size_t)w * h, -1);
    struct Part { int x0, x1, y0, y1; };
    std::vector<Part> parts;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            if (!fill[(size_t)y * w + x] || label[(size_t)y * w + x] >= 0) continue;
            const int id = (int)parts.size();
            Part p = {x, x, y, y};
            std::vector<int> stack = {y * w + x};
            label[(size_t)y * w + x] = id;
            while (!stack.empty()) {
                const int i = stack.back(); stack.pop_back();
                const int cx = i % w, cy = i / w;
                p.x0 = std::min(p.x0, cx); p.x1 = std::max(p.x1, cx); p.y0 = std::min(p.y0, cy); p.y1 = std::max(p.y1, cy);
                for (int dy = -1; dy <= 1; dy++)
                    for (int dx = -1; dx <= 1; dx++) {
                        const int nx = cx + dx, ny = cy + dy;
                        if (nx < 0 || ny < 0 || nx >= w || ny >= h) continue;
                        const size_t j = (size_t)ny * w + nx;
                        if (fill[j] && label[j] < 0) { label[j] = id; stack.push_back(ny * w + nx); }
                    }
            }
            parts.push_back(p);
        }
    std::vector<int> order(parts.size());
    for (size_t i = 0; i < order.size(); i++) order[i] = (int)i;
    std::sort(order.begin(), order.end(), [&](int a, int b) { return parts[a].x0 < parts[b].x0; });
    std::string letters;
    for (const char* t = text; *t; t++) if (*t != ' ') letters += *t;
    // letters that touch (BUTTON's TT): split the widest piece at its thinnest column near the middle, until there
    // is one piece per letter
    while (parts.size() < letters.size()) {
        int wi = 0;
        for (int i = 1; i < (int)parts.size(); i++) if (parts[i].x1 - parts[i].x0 > parts[wi].x1 - parts[wi].x0) wi = i;
        const int w0 = parts[wi].x1 - parts[wi].x0 + 1;
        if (w0 < 6) break;
        int best = -1, best_n = 1 << 30;
        for (int x = parts[wi].x0 + w0 * 3 / 10; x <= parts[wi].x0 + w0 * 7 / 10; x++) {
            int n = 0;
            for (int y = 0; y < h; y++) n += label[(size_t)y * w + x] == wi;
            if (n < best_n) { best_n = n; best = x; }
        }
        const int id = (int)parts.size();
        Part np = {best + 1, parts[wi].x1, parts[wi].y0, parts[wi].y1};
        for (int y = 0; y < h; y++) {
            for (int x = best + 1; x <= parts[wi].x1; x++) if (label[(size_t)y * w + x] == wi) label[(size_t)y * w + x] = id;
            if (label[(size_t)y * w + best] == wi) label[(size_t)y * w + best] = -1;   // the cut column
        }
        parts[wi].x1 = best - 1;
        parts.push_back(np);
        order.push_back(id);
        std::sort(order.begin(), order.end(), [&](int a, int b) { return parts[a].x0 < parts[b].x0; });
    }
    if (letters.size() != parts.size()) {
        fprintf(stderr, "[game font] %s: %zu shapes for %zu letters, skipped\n", text, parts.size(), letters.size());
        return;
    }
    if (names_style && (!g_cap_h || fh > g_cap_h)) g_cap_h = fh;
    for (size_t k = 0; k < order.size(); k++) {
        const unsigned char ch = (unsigned char)letters[k];
        if (ch >= 128 || g_shape[ch].ok() && names_style) continue;     // the names' own shapes win
        if (g_shape[ch].ok() && !names_style) continue;
        const Part& p = parts[order[k]];
        Shape s; s.w = p.x1 - p.x0 + 1; s.h = fh; s.px.assign((size_t)s.w * s.h, 0);
        for (int y = top; y <= bottom; y++)
            for (int x = p.x0; x <= p.x1; x++)
                if (label[(size_t)y * w + x] == order[k]) s.px[(size_t)(y - top) * s.w + (x - p.x0)] = 1;
        if (!names_style) s.w = -s.w;            // marked: to be scaled to the names' height
        g_shape[ch] = s;
    }
}

// The D: the O with its left side straight (every row filled from the leftmost column to the end of its left part).
Shape make_d(const Shape& o) {
    Shape d = o;
    int left = o.w;
    for (int y = 0; y < o.h; y++) for (int x = 0; x < o.w; x++) if (o.px[(size_t)y * o.w + x]) { left = std::min(left, x); break; }
    for (int y = 0; y < o.h; y++) {
        int x0 = -1;
        for (int x = 0; x < o.w; x++) if (o.px[(size_t)y * o.w + x]) { x0 = x; break; }
        if (x0 < 0) continue;
        int x1 = x0;
        while (x1 + 1 < o.w && o.px[(size_t)y * o.w + x1 + 1]) x1++;
        for (int x = left; x <= x1; x++) d.px[(size_t)y * o.w + x] = 1;
    }
    return d;
}
// The G: the C with a bar into the middle from the right and the right side closed below it.
Shape make_g(const Shape& c) {
    Shape g = c;
    const int mid = c.h / 2;
    int sw = 0;                                      // the stroke's width: the left part of the middle row
    for (int x = 0; x < c.w; x++) { if (c.px[(size_t)mid * c.w + x]) sw++; else if (sw) break; }
    sw = std::max(2, sw);
    for (int y = mid; y < mid + std::max(2, sw - 1) && y < c.h; y++)
        for (int x = c.w / 2; x < c.w; x++) g.px[(size_t)y * c.w + x] = 1;
    for (int y = mid; y < c.h; y++) {
        bool any = false;
        for (int x = c.w - sw; x < c.w; x++) any = any || c.px[(size_t)y * c.w + x];
        for (int x = c.w - sw; x < c.w; x++) g.px[(size_t)y * c.w + x] = 1;
        if (any && y > mid + sw) break;              // reached the C's lower arc
    }
    return g;
}

// The V: the U's strokes, drawn closer together row by row from a third of the way down until they meet.
Shape make_v(const Shape& u) {
    Shape v = u;
    const int r0 = u.h / 3;
    auto runs = [&](int y, int& l0, int& l1, int& r0x, int& r1x) {
        l0 = -1; r1x = -1;
        for (int x = 0; x < u.w; x++) if (u.px[(size_t)y * u.w + x]) { if (l0 < 0) l0 = x; r1x = x; }
        l1 = l0; while (l1 + 1 < u.w && u.px[(size_t)y * u.w + l1 + 1]) l1++;
        r0x = r1x; while (r0x - 1 >= 0 && u.px[(size_t)y * u.w + r0x - 1]) r0x--;
    };
    int L0, L1, R0, R1;
    runs(r0, L0, L1, R0, R1);
    if (L0 < 0) return u;
    const int sw = std::max(2, L1 - L0 + 1), span = R1 - L0 + 1;
    const int last = u.h - 1, travel = std::max(0, (span - sw) / 2);
    for (int y = r0; y < u.h; y++) {
        for (int x = 0; x < u.w; x++) v.px[(size_t)y * u.w + x] = 0;
        const int d = last > r0 ? (travel * (y - r0) + (last - r0) / 2) / (last - r0) : 0;
        for (int x = L0 + d; x < L0 + d + sw && x < u.w; x++) v.px[(size_t)y * u.w + x] = 1;
        for (int x = R1 - d - sw + 1; x <= R1 - d; x++) if (x >= 0) v.px[(size_t)y * u.w + x] = 1;
    }
    return v;
}

// A style's colour for a fill pixel on row y of h: 0 the names' orange, 1 INSERT COIN's yellow-to-red.
uint32_t fill_colour(int style, int y, int h) {
    if (style == 0) return 0xFF005EFFu;                      // ABGR of (255, 94, 0)
    static const uint8_t k[12][3] = {{255, 254, 133}, {255, 232, 0}, {255, 210, 0}, {255, 188, 0}, {255, 166, 0},
                                     {255, 144, 0}, {254, 130, 0}, {253, 116, 0}, {252, 102, 0}, {249, 74, 0},
                                     {248, 60, 0}, {248, 60, 0}};
    const int i = h > 1 ? y * 11 / (h - 1) : 0;
    return 0xFF000000u | ((uint32_t)k[i][2] << 16) | ((uint32_t)k[i][1] << 8) | k[i][0];
}

void build_atlas(void) {
    // each glyph: the shape with a 1-pixel outline (8-neighbour) all round, both styles, in one row each
    int x = 0, maxh = 0;
    for (int c = 32; c < 128; c++) if (g_shape[c].ok()) { x += g_shape[c].w + 3; maxh = std::max(maxh, g_shape[c].h + 2); }
    g_aw = std::max(1, x); g_ah = 2 * (maxh + 1);
    g_atlas.assign((size_t)g_aw * g_ah, 0);
    for (int style = 0; style < 2; style++) {
        int ax = 0;
        const int ay = style * (maxh + 1);
        for (int c = 32; c < 128; c++) {
            const Shape& s = g_shape[c];
            if (!s.ok()) continue;
            const int gw = s.w + 2, gh = s.h + 2;
            for (int y = 0; y < gh; y++)
                for (int xx = 0; xx < gw; xx++) {
                    const int sx = xx - 1, sy = y - 1;
                    auto at = [&](int px, int py) { return px >= 0 && py >= 0 && px < s.w && py < s.h && s.px[(size_t)py * s.w + px]; };
                    uint32_t col = 0;
                    if (at(sx, sy)) col = fill_colour(style, sy, s.h);
                    else {
                        bool near = false;
                        for (int dy = -1; dy <= 1 && !near; dy++) for (int dx = -1; dx <= 1; dx++) if (at(sx + dx, sy + dy)) { near = true; break; }
                        if (near) col = 0xFF000000u;          // the outline: black
                    }
                    g_atlas[(size_t)(ay + y) * g_aw + ax + xx] = col;
                }
            g_glyph[style][c] = {ax, ay, gw, gh, (float)(s.w + 2)};
            ax += gw + 1;
        }
        g_glyph[style][' '] = {0, 0, 0, 0, (float)std::max(4, g_cap_h / 2)};
    }
}

} // namespace

bool game_font_build(void) {
    if (g_built) return g_ok;
    g_built = true;
    if (!g_game.font_strips || g_game.nfont_strips <= 0) return false;
    uint32_t ident[256];
    for (int i = 0; i < 256; i++) ident[i] = (uint32_t)i;
    for (int pass = 0; pass < 2; pass++)          // the names' style first (it sets the height), then the others
        for (int s = 0; s < g_game.nfont_strips; s++) {
            const FontStrip& fs = g_game.font_strips[s];
            if ((fs.other_style != 0) != (pass == 1)) continue;
            SpritePiece piece = {fs.code << 1, 0, 0, fs.cols, 1};
            std::vector<uint32_t> pic;
            int w = 0, h = 0;
            if (!video_build_sprite_picture(&piece, 1, ident, pic, w, h)) continue;
            split_strip(pic, w, h, fs.text, pass == 0);
        }
    if (!g_cap_h) { fprintf(stderr, "[game font] no letters\n"); return false; }
    // letters from other styles: scaled to the names' height (the width in proportion)
    for (int c = 0; c < 128; c++)
        if (g_shape[c].w < 0) {
            Shape s = g_shape[c]; s.w = -s.w;
            g_shape[c] = scale(s, std::max(1, (s.w * g_cap_h + s.h / 2) / s.h), g_cap_h);
        }
    if (!g_shape['V'].ok() && g_shape['U'].ok()) g_shape['V'] = make_v(g_shape['U']);
    if (!g_shape['D'].ok() && g_shape['O'].ok()) g_shape['D'] = make_d(g_shape['O']);
    if (!g_shape['G'].ok() && g_shape['C'].ok()) g_shape['G'] = make_g(g_shape['C']);
    int n = 0;
    for (int c = 0; c < 128; c++) n += g_shape[c].ok();
    build_atlas();
    g_ok = true;
    fprintf(stderr, "[game font] %d letters, %d pixels high, from the sprite ROMs\n", n, g_cap_h);
    if (const char* path = getenv("SAMS_GFONT_DUMP")) {        // diagnostics: the atlas as a .bmp
        if (FILE* f = fopen(path, "wb")) {
            const uint32_t img = (uint32_t)(g_aw * g_ah * 4);
            uint8_t hd[54] = {'B', 'M'};
            auto put32 = [&](int at, uint32_t v) { for (int i = 0; i < 4; i++) hd[at + i] = (uint8_t)(v >> (8 * i)); };
            put32(2, 54 + img); put32(10, 54); put32(14, 40); put32(18, (uint32_t)g_aw); put32(22, (uint32_t)-g_ah);
            hd[26] = 1; hd[28] = 32; put32(34, img);
            fwrite(hd, 1, 54, f);
            for (uint32_t p : g_atlas) {                       // ABGR -> BGRA, on grey where transparent
                const uint8_t a = (uint8_t)(p >> 24);
                uint8_t px[4] = {(uint8_t)(a ? (p >> 16) : 60), (uint8_t)(a ? (p >> 8) : 60), (uint8_t)(a ? p : 60), 255};
                fwrite(px, 1, 4, f);
            }
            fclose(f);
        }
    }
    return g_ok;
}

const uint32_t* game_font_atlas(int* w, int* h) {
    if (!g_ok) return nullptr;
    *w = g_aw; *h = g_ah;
    return g_atlas.data();
}
const GameGlyph* game_font_glyph(int style, int c) {
    if (!g_ok || c < 0 || c >= 128) return nullptr;
    const GameGlyph* g = &g_glyph[style & 1][c];
    return g->adv > 0 ? g : nullptr;
}
int game_font_height(void) { return g_ok ? g_cap_h + 2 : 0; }
