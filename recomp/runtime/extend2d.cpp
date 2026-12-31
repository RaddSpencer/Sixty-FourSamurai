// Full-screen pictures carried on past the 4:3 screen: see extend2d.h.
#include "extend2d.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <future>
#include <list>
#include <memory>

namespace {

struct Rgb { float c[3]; };
using Img = std::vector<Rgb>;

// Box blur three times over (close to a Gaussian), edges repeated.
void blur(Img& a, int w, int h, int r) {
    std::vector<Rgb> line;
    auto pass = [&](int n, int count, int step, int next) {
        line.resize(n);
        for (int i = 0; i < count; i++) {
            Rgb* p = &a[(size_t)i * next];
            for (int j = 0; j < n; j++) line[j] = p[(size_t)j * step];
            for (int c = 0; c < 3; c++) {
                double s = 0;
                for (int j = -r; j <= r; j++) s += line[std::clamp(j, 0, n - 1)].c[c];
                for (int j = 0; j < n; j++) {
                    p[(size_t)j * step].c[c] = (float)(s / (2 * r + 1));
                    s += line[std::min(j + r + 1, n - 1)].c[c] - line[std::max(j - r, 0)].c[c];
                }
            }
        }
    };
    for (int i = 0; i < 3; i++) { if (w > 1) pass(w, h, 1, w); if (h > 1) pass(h, w, w, 1); }
}

float lum(const Rgb& p) { return (p.c[0] + p.c[1] + p.c[2]) / 3; }

constexpr int STRIP = 110, B = 40, O = 12, S = B + O;   // source columns; patch step, overlap and size

// One side. The picture is looked at with x = 0 at that side's edge, growing inwards.
void make_side(const uint32_t* rgb, int h, bool right, std::vector<uint32_t>& out_src, std::vector<uint16_t>& out_gain) {
    const int w = PIC_W / 2;
    Img f((size_t)w * h);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const uint32_t v = rgb[(size_t)y * PIC_W + (right ? PIC_W - 1 - x : x)];
            f[(size_t)y * w + x] = {{(v >> 16 & 255) + 4.f, (v >> 8 & 255) + 4.f, (v & 255) + 4.f}};
        }
    Img low = f; blur(low, w, h, 12);        // the light; the texture is what's left
    Img near_ = f; blur(near_, w, h, 5);
    std::vector<float> tex((size_t)h * STRIP);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < STRIP; x++) {
            const Rgb &a = f[(size_t)y * w + x], &b = low[(size_t)y * w + x];
            tex[(size_t)y * STRIP + x] = (a.c[0] / b.c[0] + a.c[1] / b.c[1] + a.c[2] / b.c[2]) / 3;
        }

    // ---- the light in the margin
    Img edge(h);                             // beside the picture, row by row
    for (int y = 0; y < h; y++) {
        Rgb s{};
        for (int x = 0; x < 6; x++) for (int c = 0; c < 3; c++) s.c[c] += near_[(size_t)y * w + x].c[c] / 6;
        edge[y] = s;
    }
    blur(edge, 1, h, 8);
    // by distance from the picture's middle: the median around the circle, never brighter further out
    const float cx = (PIC_W - 1) / 2.f, cy = (h - 1) / 2.f;
    const int rmax = (int)std::hypot(cx, cy) - 3, nprof = 700;
    Img prof(nprof);
    {
        std::vector<std::vector<float>> bin[3];
        for (auto& b : bin) b.resize(rmax + 1);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < STRIP; x++) {
                const int r = (int)std::hypot(cx - x, y - cy);
                for (int q = std::max(r - 2, 0); q <= std::min(r + 2, rmax); q++)
                    for (int c = 0; c < 3; c++) bin[c][q].push_back(near_[(size_t)y * w + x].c[c]);
            }
        for (int c = 0; c < 3; c++) {
            float last = -1;
            for (int q = 0; q < nprof; q++) {
                if (q <= rmax && !bin[c][q].empty()) {
                    auto& v = bin[c][q];
                    std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end());
                    const float m = v[v.size() / 2];
                    last = last < 0 ? m : std::min(last, m);
                }
                prof[q].c[c] = last;
            }
            for (int q = 0; q < nprof; q++) if (prof[q].c[c] < 0) for (int k = q; k < nprof; k++) if (prof[k].c[c] >= 0) { prof[q].c[c] = prof[k].c[c]; break; }
        }
        blur(prof, 1, nprof, 5);
        for (int q = rmax + 1; q < nprof; q++) for (int c = 0; c < 3; c++) prof[q].c[c] *= std::pow(.985f, (float)(q - rmax));
    }
    // A plain colour at the side (a white screen with a logo) is simply carried on.
    size_t same = 0;
    for (int y = 0; y < h; y++) for (int x = 0; x < STRIP; x++) {
        const Rgb &a = f[(size_t)y * w + x], &b = f[(size_t)(h / 2) * w];
        same += std::fabs(a.c[0] - b.c[0]) + std::fabs(a.c[1] - b.c[1]) + std::fabs(a.c[2] - b.c[2]) < 9;
    }
    const bool flat = same >= (size_t)h * STRIP * 9 / 10;
    const bool spotlight = !flat && lum(prof[rmax]) < 0.5f * lum(prof[(int)cx]);
    Img light((size_t)h * PIC_M);
    for (int y = 0; y < h; y++)
        for (int k = 0; k < PIC_M; k++) {
            Rgb& t = light[(size_t)y * PIC_M + k];
            const Rgb &e = edge[y], &p0 = prof[(int)std::hypot(cx, y - cy)], &p = prof[std::min((int)std::hypot(cx + 1 + k, y - cy), nprof - 1)];
            const float near_edge = std::exp(-k / 40.f), fall = flat ? 1.f : 1.f / (1.f + (k / 65.f) * (k / 65.f));
            for (int c = 0; c < 3; c++)
                t.c[c] = spotlight ? p.c[c] * (1 + (e.c[c] / p0.c[c] - 1) * near_edge)   // the spotlight goes on
                                   : e.c[c] * fall;                                      // or the picture sinks into the dark
        }

    // ---- the patches that may be used: those with the most even light (not across the spotlight's rim)
    struct Cand { int16_t y, x; bool flip; float bad; float uneven = 0; float lg[4][3] = {}; };   // lg: its light at four places (log)
    static constexpr int AT[4][2] = {{13, 13}, {13, 38}, {38, 13}, {38, 38}};   // (row, column in the patch as laid)
    std::vector<Cand> cand;
    {
        std::vector<float> grad((size_t)h * STRIP);
        auto L = [&](int y, int x) { return lum(low[(size_t)std::clamp(y, 0, h - 1) * w + std::clamp(x, 0, w - 1)]); };
        for (int y = 0; y < h; y++)
            for (int x = 0; x < STRIP; x++)
                grad[(size_t)y * STRIP + x] = (std::fabs(L(y + 1, x) - L(y - 1, x)) + std::fabs(L(y, x + 1) - L(y, x - 1))) / (2 * L(y, x));
        for (int y = 0; y + S <= h; y += 3)
            for (int x = 0; x + S <= STRIP; x += 3) {
                float bad = 0;
                for (int j = 0; j < S; j += 3) for (int i = 0; i < S; i += 3) bad = std::max(bad, grad[(size_t)(y + j) * STRIP + x + i]);
                cand.push_back({(int16_t)y, (int16_t)x, false, bad});
                cand.push_back({(int16_t)y, (int16_t)x, true, bad});
            }
        std::sort(cand.begin(), cand.end(), [](const Cand& a, const Cand& b) {
            return a.bad != b.bad ? a.bad < b.bad : a.y != b.y ? a.y < b.y : a.x != b.x ? a.x < b.x : a.flip < b.flip; });
        const size_t all = cand.size();
        cand.resize(std::max<size_t>(all * 75 / 100, 1));
        for (size_t n = 0; n < cand.size(); n++) {
            Cand& c = cand[n];
            c.uneven = std::max((float)n / all - .45f, 0.f) * 5;
            for (int q = 0; q < 4; q++) {
                const Rgb& l = low[(size_t)(c.y + (c.flip ? S - 1 - AT[q][0] : AT[q][0])) * w + c.x + S - 1 - AT[q][1]];
                for (int k = 0; k < 3; k++) c.lg[q][k] = std::log(l.c[k]);
            }
        }
    }

    // ---- lay the patches, from the picture's edge outwards. The canvas is seen like the margin: column 0..O-1 are
    // the picture's own edge columns (mirrored in: column O-1 is its outermost), then k = 0, 1, ...
    const int cw = O + PIC_M + B, ch = h + B;
    std::vector<float> cv((size_t)cw * ch, 1.f);
    std::vector<uint32_t> from((size_t)cw * ch, 0xFFFFFFFFu);   // source x | y << 16 (x from the edge)
    for (int y = 0; y < h; y++)
        for (int x = 0; x < O; x++) {
            cv[(size_t)y * cw + x] = tex[(size_t)y * STRIP + O - 1 - x];
            from[(size_t)y * cw + x] = (uint32_t)(O - 1 - x) | (uint32_t)y << 16;
        }
    // A patch's columns run outwards on the canvas, i.e. against the picture's own direction (its x from the edge).
    auto src_of = [&](const Cand& c, int j, int i) { return std::pair<int, int>{c.y + (c.flip ? S - 1 - j : j), c.x + S - 1 - i}; };
    std::vector<std::pair<int, int>> used;
    uint32_t rnd = 12345;
    std::vector<std::pair<float, int>> score(cand.size());
    std::vector<float> cost((size_t)S * O);
    for (int bx = 0; bx < PIC_M; bx += B)
        for (int by = 0; by < h; by += B) {
            struct M { int j, i; float t; };
            std::vector<M> m;                                  // what is already there, under the patch (every other one)
            for (int j = 0; j < S && by + j < ch; j++)
                for (int i = 0; i < S; i++)
                    if (((i ^ j) & 1) == 0 && from[(size_t)(by + j) * cw + bx + i] != 0xFFFFFFFFu) m.push_back({j, i, cv[(size_t)(by + j) * cw + bx + i]});
            double total = 0;
            // (all patches on one in eight of those pixels, then the most promising ones on all)
            auto differs = [&](const Cand& c, size_t first, size_t step) {
                const float* t = &tex[(size_t)(c.y + (c.flip ? S - 1 : 0)) * STRIP + c.x + S - 1];
                const int row = c.flip ? -STRIP : STRIP;
                float e = 0;
                for (size_t n = first; n < m.size(); n += step) { const float d = t[m[n].j * row - m[n].i] - m[n].t; e += d * d; }
                return e;
            };
            for (size_t n = 0; n < cand.size(); n++) {
                const float e = differs(cand[n], n % 8, 8) * 8;
                score[n] = {e, (int)n}; total += e;
            }
            const float mean = (float)(total / cand.size());
            float want[4][3];                                  // the light the patch will get, at the same four places
            for (int q = 0; q < 4; q++) {
                const Rgb& t = light[(size_t)std::min(by + AT[q][0], h - 1) * PIC_M + std::clamp(bx - O + AT[q][1], 0, PIC_M - 1)];
                for (int k = 0; k < 3; k++) want[q][k] = std::log(std::max(t.c[k], 4.f));
            }
            for (size_t n = 0; n < cand.size(); n++) {         // not the same places over and over
                float pen = cand[n].uneven;
                // Nor much darker ones, or ones of another colour: relighting them would bring out their dither and rounding.
                for (int q = 0; q < 4; q++) {
                    float g[3], m = 0, tint = 0;
                    for (int k = 0; k < 3; k++) { g[k] = want[q][k] - cand[n].lg[q][k]; m += g[k] / 3; }
                    for (int k = 0; k < 3; k++) tint += (g[k] - m) * (g[k] - m);
                    const float up = std::max(m - .25f, 0.f);
                    pen += up * up * 3 + tint * 3;
                }
                for (size_t u = used.size() > 40 ? used.size() - 40 : 0; u < used.size(); u++) {
                    const int d = std::abs(cand[n].y - used[u].first) + std::abs(cand[n].x - used[u].second);
                    if (d < 40) pen += 1 - d / 40.f;
                }
                score[n].first += pen * mean * .5f;
            }
            const size_t some = std::min<size_t>(120, score.size());
            std::nth_element(score.begin(), score.begin() + (some - 1), score.end());
            for (size_t n = 0; n < some; n++) {
                const Cand& c = cand[score[n].second];
                score[n].first += differs(c, 0, 1) - differs(c, score[n].second % 8, 8) * 8;
            }
            score.resize(some);
            const size_t top = std::min<size_t>(4, some);
            std::partial_sort(score.begin(), score.begin() + top, score.end());
            rnd = rnd * 1103515245u + 12345u;
            const Cand c = cand[score[(rnd >> 16) % top].second];
            score.resize(cand.size());
            used.push_back({c.y, c.x});
            // where they overlap, cut along the line on which they differ least
            bool take[S][S];
            for (auto& r : take) for (bool& t : r) t = true;
            auto cut = [&](bool vertical) {
                auto there = [&](int a, int b) {               // a along the cut, b across it
                    const int j = vertical ? a : b, i = vertical ? b : a;
                    return by + j < ch && from[(size_t)(by + j) * cw + bx + i] != 0xFFFFFFFFu;
                };
                for (int a = 0; a < S; a++)
                    for (int b = 0; b < O; b++) {
                        float e = 0;
                        if (there(a, b)) {
                            const int j = vertical ? a : b, i = vertical ? b : a;
                            const auto s = src_of(c, j, i);
                            const float d = tex[(size_t)s.first * STRIP + s.second] - cv[(size_t)(by + j) * cw + bx + i];
                            e = d * d;
                        }
                        if (a) { float p = cost[(size_t)(a - 1) * O + b];
                            if (b) p = std::min(p, cost[(size_t)(a - 1) * O + b - 1]);
                            if (b + 1 < O) p = std::min(p, cost[(size_t)(a - 1) * O + b + 1]);
                            e += p; }
                        cost[(size_t)a * O + b] = e;
                    }
                int b = (int)(std::min_element(&cost[(size_t)(S - 1) * O], &cost[(size_t)(S - 1) * O] + O) - &cost[(size_t)(S - 1) * O]);
                for (int a = S - 1; a >= 0; a--) {
                    for (int q = 0; q <= b; q++) if (there(a, q)) (vertical ? take[a][q] : take[q][a]) = false;
                    if (a) { int best = b;
                        for (int q = std::max(0, b - 1); q <= std::min(O - 1, b + 1); q++) if (cost[(size_t)(a - 1) * O + q] < cost[(size_t)(a - 1) * O + best]) best = q;
                        b = best; }
                }
            };
            cut(true);
            if (by) cut(false);
            for (int j = 0; j < S && by + j < ch; j++)
                for (int i = 0; i < S; i++) {
                    if (!take[j][i] || (bx == 0 && i < O)) continue;       // (the picture itself stays)
                    const auto s = src_of(c, j, i);
                    cv[(size_t)(by + j) * cw + bx + i] = tex[(size_t)s.first * STRIP + s.second];
                    from[(size_t)(by + j) * cw + bx + i] = (uint32_t)s.second | (uint32_t)s.first << 16;
                }
        }

    out_src.resize((size_t)h * PIC_M);
    out_gain.resize((size_t)h * PIC_M * 3);
    for (int y = 0; y < h; y++)
        for (int k = 0; k < PIC_M; k++) {
            const uint32_t s = from[(size_t)y * cw + O + k];
            const int sx = (int)(s & 0xFFFF), sy = (int)(s >> 16);
            out_src[(size_t)y * PIC_M + k] = (uint32_t)(right ? PIC_W - 1 - sx : sx) | (uint32_t)sy << 16;
            const Rgb &lt = light[(size_t)y * PIC_M + k], &ls = low[(size_t)sy * w + sx];
            const float all = std::min(std::max(lum(lt) - 4.f, 0.f) / std::max(lum(ls) - 4.f, 1.f), 2.5f);
            for (int c = 0; c < 3; c++) {
                const float t = std::max(lt.c[c] - 4.f, 0.f), l = std::max(ls.c[c] - 4.f, 1.f);
                out_gain[((size_t)y * PIC_M + k) * 3 + c] = (uint16_t)std::clamp(std::clamp(t / l, all * .6f, all * 1.6f) * 1024.f + .5f, 0.f, 8191.f);
            }
        }
}

struct Entry { uint64_t key; std::future<std::shared_ptr<PicExtension>> job; std::shared_ptr<PicExtension> ext; };
std::list<Entry> g_entries;                   // most recently used first

// true: its extension is there (waiting for it up to `ms`).
bool collect(Entry& e, int ms, uint32_t frame) {
    if (e.ext) return true;
    if (e.job.wait_for(std::chrono::milliseconds(ms)) != std::future_status::ready) return false;
    e.ext = e.job.get();
    e.ext->ready_frame = frame;
    return true;
}

}  // namespace

std::shared_ptr<const PicExtension> pic_extension(uint64_t key, const uint32_t* rgb, int h, int sides, uint32_t frame) {
    auto it = std::find_if(g_entries.begin(), g_entries.end(), [&](const Entry& e) { return e.key == key; });
    if (it != g_entries.end()) {
        g_entries.splice(g_entries.begin(), g_entries, it);
        return collect(*it, 0, frame) ? it->ext : nullptr;
    }
    int running = 0;
    for (auto& e : g_entries) running += !collect(e, 0, frame);
    if (running >= 3) return nullptr;
    while (g_entries.size() >= 40 && g_entries.back().ext) g_entries.pop_back();   // (never one being made: that would wait)
    auto px = std::make_shared<std::vector<uint32_t>>(rgb, rgb + (size_t)PIC_W * h);
    g_entries.push_front({key, std::async(std::launch::async, [px, h, sides] {
        const auto t0 = std::chrono::steady_clock::now();
        auto e = std::make_shared<PicExtension>();
        e->h = h; e->sides = sides;
        std::future<void> other;
        if (sides & 2) other = std::async(std::launch::async, [&] { make_side(px->data(), h, true, e->src[1], e->gain[1]); });
        if (sides & 1) make_side(px->data(), h, false, e->src[0], e->gain[0]);
        if (other.valid()) other.get();
        if (getenv("SAMS_PICLOG"))
            fprintf(stderr, "[pic] made in %.0f ms\n", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
        return e;
    }), nullptr});
    // It takes about 25 ms, so it is waited for: the margins are there from the picture's first frame. Not on a slow
    // computer, and not in the intro's animations (a new picture every few frames).
    static uint32_t last[7] = {};             // (when the last ones were asked for)
    const bool wait = frame - last[0] > 60;
    std::rotate(last, last + 1, last + 7);
    last[6] = frame;
    return collect(g_entries.front(), wait ? 60 : 0, frame) ? g_entries.front().ext : nullptr;
}
