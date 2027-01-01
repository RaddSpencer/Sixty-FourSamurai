// Replacement models: files, and the parts of the games' own meshes (models3d.h).
#include "models3d.h"
#include "cloth3d.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <list>
#include <map>
#include <numeric>
#include <set>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

const int k_model_parent[MB_COUNT] = {-1, MB_HIPS, MB_CHEST, MB_UARM_L, MB_FARM_L, MB_CHEST, MB_CHEST, MB_UARM_R, MB_FARM_R,
                                      MB_HIPS, MB_THIGH_L, MB_SHIN_L, MB_HIPS, MB_THIGH_R, MB_SHIN_R, MB_HIPS, MB_HIPS, MB_HIPS, MB_CHEST, MB_CHEST, MB_HIPS, MB_HIPS, MB_HIPS, MB_HIPS, MB_HIPS,
                                      MB_HIPS, MB_HIPS, MB_HIPS, MB_HIPS, MB_HIPS};
static std::vector<Model*> g_models;

namespace {
struct Reader {
    std::vector<uint8_t> d; size_t at = 0; bool ok = true;
    bool take(void* to, size_t n) {
        if (!ok || n > d.size() - at) { ok = false; return false; }
        if (n) memcpy(to, d.data() + at, n);
        at += n; return true;
    }
    uint32_t u32() { uint32_t v = 0; take(&v, 4); return v; }
    template <class T> void list(std::vector<T>& v, size_t n) {
        if (!ok || n > (d.size() - at) / sizeof(T)) { ok = false; return; }
        v.resize(n); take(v.data(), n * sizeof(T));
    }
};
bool read_model(const std::filesystem::path& file, const char* game, Model& m) {
    FILE* f = _wfopen(file.c_str(), L"rb");
    if (!f) return false;
    Reader r;
    fseek(f, 0, SEEK_END); const long n = ftell(f); fseek(f, 0, SEEK_SET);
    r.d.resize(n > 0 ? n : 0);
    const bool got = fread(r.d.data(), 1, r.d.size(), f) == r.d.size();
    fclose(f);
    const uint32_t magic = r.u32(), ver = (magic >> 24) - '0';
    if (!got || (magic & 0xFFFFFF) != 0x4D4E48 || ver < 1 || ver > 7) return false;
    // "HNM1"; "HNM2": with things carried; "HNM3": and how the hands hold them; "HNM4": and the game's colours; "HNM5": and cloth; "HNM6": 16 areas of colour, not 12; "HNM7": 10 pieces of hair, not 5, and pictures for each look
    const uint32_t np = r.u32();
    for (uint32_t i = 0; i < np && r.ok; i++) {
        struct { char game[12]; uint32_t rom; uint8_t bone, kind, face, set; } p{};
        r.take(&p, sizeof p); p.game[11] = 0;
        if (r.ok && p.bone < MB_BODY && !strcmp(p.game, game)) m.parts[p.rom] = {p.bone, p.kind, p.face, ver >= 4 ? p.set : (uint8_t)0, {}};
    }
    if (ver >= 2)
        for (uint32_t i = 0, n = r.u32(); i < n && r.ok; i++) {
            struct { char game[12]; uint32_t rom; uint8_t bone, pad[3]; float at[4][3]; } p{};
            r.take(&p, sizeof p); p.game[11] = 0;
            if (!r.ok || p.bone < MB_BODY || p.bone >= MB_COUNT || strcmp(p.game, game)) continue;
            ModelProp q; q.bone = p.bone; memcpy(q.at, p.at, sizeof q.at);
            auto it = m.parts.find(p.rom);
            if (it != m.parts.end()) it->second.props.push_back(q);
        }
    memset(m.grip, 0, sizeof m.grip);
    memset(m.arm, 0, sizeof m.arm); memset(m.seat, 0, sizeof m.seat);
    if (ver >= 3) { r.take(m.grip, sizeof m.grip); r.take(m.arm, sizeof m.arm); r.take(m.seat, sizeof m.seat); }
    if (ver >= 4) { static_assert(sizeof(ModelColours) == 14 * MODEL_AREAS); const uint32_t n = r.u32(); if (ver >= 6) r.list(m.colours, n);
        else for (uint32_t i = 0; i < n && r.ok; i++) {
            struct { uint8_t lo[12], hi[12]; float home[12][3]; } old; ModelColours c{};
            r.take(&old, sizeof old);
            for (int a = 0; a < MODEL_AREAS; a++) { c.lo[a] = a < 12 ? old.lo[a] : 1; c.hi[a] = a < 12 ? old.hi[a] : 0; for (int k = 0; k < 3; k++) c.home[a][k] = a < 12 ? old.home[a][k] : 1; }
            m.colours.push_back(c);
        }
    }
    memset(m.joint, 0, sizeof m.joint);
    r.take(m.joint, sizeof m.joint[0] * (ver >= 7 ? MB_COUNT : ver == 6 ? MB_HAIR_1 + 5 : MB_BODY));
    const uint32_t nv = r.u32(), ni = r.u32(), ns = r.u32(), nt = r.u32();
    if (ver >= 7) m.looks = r.u32();
    if (!m.looks || nt % m.looks) return false;
    r.list(m.verts, nv); r.list(m.idx, ni); r.list(m.sections, ns);
    for (uint32_t i = 0; i < nt && r.ok; i++) {
        ModelTex t; t.w = r.u32(); t.h = r.u32();
        if (!t.w || !t.h || t.w > 8192 || t.h > 8192) return false;
        r.list(t.rgba, (size_t)t.w * t.h * 4);
        m.tex.push_back(std::move(t));
    }
    if (ver >= 4)
        for (uint32_t i = 0, n = r.u32(); i < n && r.ok; i++) {
            const uint32_t of = r.u32(), w = r.u32(), h = r.u32();
            if (!r.ok || of >= m.tex.size() || !w || !h || w > 8192 || h > 8192) return false;
            ModelTex& t = m.tex[of]; t.aw = w; t.ah = h;
            for (int a = 0; a < (ver >= 6 ? 4 : 3); a++) r.list(t.area[a], (size_t)w * h * 4);
        }
    if (ver >= 5) {
        static_assert(sizeof(ClothPoint) == 52 && sizeof(ClothEdge) == 12 && sizeof(ClothBody) == 40 && sizeof(ClothBind) == 12);
        const uint32_t np = r.u32(), ne = r.u32(), nt = r.u32(), nb = r.u32();
        r.list(m.cloth, np); r.list(m.cloth_edges, ne); r.list(m.cloth_tris, (size_t)nt * 3); r.list(m.cloth_bodies, nb);
        if (ver >= 6) { const uint32_t ns = r.u32(); r.list(m.cloth_shapes, ns); }
        r.list(m.cloth_bind, m.verts.size());
        if (!r.ok || np > 0xFFFF) return false;
        for (uint32_t i = 0; i < np && r.ok; i++)
            for (uint32_t j = 0; j < np; j++) {
                const ClothPoint &a = m.cloth[i], &b = m.cloth[j];
                if (!(a.limit > 0) || !(b.hits >> 8 & 15) || (b.hits >> 8 & 15) >= (a.hits >> 8 & 15)) continue;
                float d = 0, g = 0;
                for (int c = 0; c < 3; c++) { d += (a.p[c] - b.p[c]) * (a.p[c] - b.p[c]); g += (a.p[c] - b.p[c]) * b.n[c]; }
                if (d < 45 * 45) m.cloth_under.push_back({i, (uint16_t)j, std::clamp(g, 0.0f, 1.5f)});
            }
        for (auto& c : m.cloth) for (uint8_t b : c.bone) if (b >= MB_COUNT) return false;
        for (auto& e : m.cloth_edges) if (e.a >= np || e.b >= np) return false;
        for (uint16_t t : m.cloth_tris) if (t >= np) return false;
        for (auto& b : m.cloth_bodies) if (b.bone >= MB_COUNT) return false;
        for (auto& b : m.cloth_shapes) if (b.bone >= MB_COUNT || !(b.high > b.low)) return false;
        for (const ClothPoint& c : m.cloth) for (const ClothShape& s : m.cloth_shapes) m.cloth_room.push_back(std::min(cloth3d_outside(s, c.p, nullptr), 1.6f));
        for (const ClothShape& s : m.cloth_shapes) { float w = 0; for (auto& row : s.r) for (float r2 : row) w = std::max(w, r2); m.cloth_wide.push_back(w); }
        for (auto& b : m.cloth_bind) for (int k = 0; k < 4; k++) if (b.w[k] && b.at[k] >= np) return false;
    }
    for (auto& p : m.parts) if (p.second.set > m.colours.size()) return false;
    if (r.ok) {                                      // (older files end here)
        char tag[4]{}; r.take(tag, 4);
        if (r.ok && !memcmp(tag, "RAMP", 4)) r.list(m.ramps, m.colours.size() * 768);
        if (!r.ok) m.ramps.clear();
        while (r.ok) {
            memset(tag, 0, 4); r.take(tag, 4); if (!r.ok) break;
            if (!memcmp(tag, "BETW", 4)) { static_assert(sizeof(Model::Between) == 8); const uint32_t n = r.u32(); if (n <= 10) r.list(m.between, n); if (!r.ok) m.between.clear(); }
            else if (!memcmp(tag, "METL", 4)) { m.metal = r.u32(); if (!r.ok) m.metal = 0; }
            else if (!memcmp(tag, "LEAT", 4)) { m.leather = r.u32(); if (!r.ok) m.leather = 0; }
            else if (!memcmp(tag, "SILK", 4)) { m.silk = r.u32(); if (!r.ok) m.silk = 0; }
            else break;
        }
        for (auto& b : m.between) if (b.bone < MB_HAIR_1 || b.bone >= MB_COUNT || b.a >= MB_BODY || b.b >= MB_BODY) return false;
        r.ok = true;
    }
    if (!r.ok || m.verts.empty() || m.idx.empty()) return false;
    for (uint32_t i : m.idx) if (i >= m.verts.size()) return false;
    for (auto& v : m.verts) for (uint8_t b : v.bone) if (b >= MB_COUNT) return false;
    bool strict = false;
    for (const ClothPoint& c : m.cloth) strict |= (c.hits >> 17 & 1) != 0;
    if (strict) {                                    // the body's skin under the clothes that may never be inside it
        std::set<std::array<int, 3>> had;
        const float unit = 32768.0f, apart = 3.2f;
        for (size_t i = 0; i < m.verts.size(); i++) {
            const ModelVert& v = m.verts[i]; const ClothBind& on = m.cloth_bind[i];
            if (on.w[0] | on.w[1] | on.w[2] | on.w[3]) continue;
            bool leg = false, other = false; float sum = 0;
            for (int k = 0; k < 4; k++) {
                const float w = v.weight[k] / 255.0f; const int b = v.bone[k];
                if (w <= 0) continue;
                const bool l = b == MB_THIGH_L || b == MB_THIGH_R || b == MB_SHIN_L || b == MB_SHIN_R;
                if (!l && b != MB_HIPS && b != MB_CHEST) other = true;
                if (l) sum += w;
            }
            leg = sum > 0.02f;
            const float l = std::sqrt(v.n[0] * v.n[0] + v.n[1] * v.n[1] + v.n[2] * v.n[2]);
            if (other || l < 1e-6f || (!leg && v.bone[0] == MB_CHEST)) continue;
            if (!had.insert({(int)std::floor(v.p[0] * unit / apart), (int)std::floor(v.p[1] * unit / apart), (int)std::floor(v.p[2] * unit / apart)}).second) continue;
            ClothSkin s{{v.p[0] * unit, v.p[1] * unit, v.p[2] * unit}, {v.n[0] / l, v.n[1] / l, v.n[2] / l}, {}, {}, leg ? 1u : 2u};
            memcpy(s.bone, v.bone, 4); memcpy(s.weight, v.weight, 4);
            m.cloth_skin.push_back(s);
        }
        for (const ClothPoint& c : m.cloth) {
            float best = 1e9f, room = 1.5f;
            for (const ClothSkin& s : m.cloth_skin) {
                if (!(s.kind & c.hits)) continue;
                const float d[3] = {c.p[0] - s.p[0], c.p[1] - s.p[1], c.p[2] - s.p[2]}, d2 = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
                if (d2 < best) { best = d2; room = d2 < 196 ? std::clamp(d[0] * s.n[0] + d[1] * s.n[1] + d[2] * s.n[2], -2.0f, 1.5f) : 1.5f; }
            }
            m.cloth_lie.push_back(room);
        }
    }
    for (auto& s : m.sections) if (s.first > m.idx.size() || s.count > m.idx.size() - s.first || s.tex >= (int)m.tex.size()) return false;
    m.name = file.stem().string();
    for (auto& s : m.sections) m.beast |= (s.flags & 128) != 0;
    for (int b = 0; b < MB_COUNT; b++) m.parent[b] = (int8_t)(b < MB_BODY && !m.beast ? k_model_parent[b] : -2);
    if (m.beast) {                                                    // (its file has them where a fighter's has his grips)
        uint8_t up[sizeof m.grip]; memcpy(up, m.grip, sizeof up);
        if (up[31] == 1) for (int b = 0; b < MB_COUNT; b++) m.parent[b] = (int8_t)(up[b] < MB_COUNT ? up[b] - 1 : -2);
        memset(m.grip, 0, sizeof m.grip);
    }
    if (!m.beast) { memcpy(m.joint[MB_SHOULDER_L], m.joint[MB_UARM_L], sizeof m.joint[0]); memcpy(m.joint[MB_SHOULDER_R], m.joint[MB_UARM_R], sizeof m.joint[0]); }
    for (auto& s : m.sections) m.drawn |= (s.flags & 34) != 0;
    m.skin.resize(m.looks);
    for (uint32_t look = 0; look < m.looks; look++) {
    double sum[4] = {}, all = 0, light = 0;
    for (int pass = 0; pass < 2; pass++) for (size_t page = 0; page < m.tex.size() / m.looks; page++) {
        const ModelTex &t = m.tex[page], &paint = m.tex[page + look * (m.tex.size() / m.looks)];
        if (paint.w != t.w || paint.h != t.h) return false;
        if (!t.aw || t.area[0].size() < (size_t)t.aw * t.ah * 4) continue;
        for (uint32_t y = 0; y < t.ah; y += 2) for (uint32_t x = 0; x < t.aw; x += 2) {
            if (t.area[0][((size_t)y * t.aw + x) * 4] < 250) continue;
            const uint8_t* c = &paint.rgba[((size_t)(y * t.h / t.ah) * t.w + x * t.w / t.aw) * 4];
            const int bright = c[0] + c[1] + c[2];
            if (!pass) { all += bright; sum[3]++; continue; }
            if (bright * sum[3] < all) continue;
            for (int k = 0; k < 3; k++) sum[k] += c[k];
            light++;
        }
    }
    for (int k = 0; k < 3; k++) m.skin[look][k] = light ? (float)(sum[k] / light / 255) : 0;
    }
    return true;
}
}

void models3d_load(const char* game) {
    wchar_t exe[MAX_PATH * 4] = {};
    GetModuleFileNameW(nullptr, exe, MAX_PATH * 4 - 1);
    std::error_code ec;
    const auto dir = std::filesystem::path(exe).parent_path() / "models";
    for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->path().extension() != ".hnm") continue;
        Model* m = new Model();
        if (!read_model(it->path(), game, *m)) { fprintf(stderr, "[models] %s: not a model file this version can read\n", it->path().filename().string().c_str()); delete m; continue; }
        if (m->parts.empty()) { delete m; continue; }                 // (for the other game)
        fprintf(stderr, "[models] %s: %zu vertices, %zu triangles, %zu textures\n", m->name.c_str(), m->verts.size(), m->idx.size() / 3, m->tex.size());
        g_models.push_back(m);
    }
}
static bool g_given_up = false;
bool models3d_any() { return !g_models.empty() && !g_given_up; }
void models3d_give_up() {
    if (!g_given_up) fprintf(stderr, "[models] can't be drawn on this graphics card: the game's own fighters are used\n");
    g_given_up = true;
}
const Model* models3d_find(uint32_t rom, const ModelPart** part, bool drawn, int who) {
    static const Model* last[2];                                      // whom each player was last seen as: some parts are shared (the ball on Kazuki's sash is Sogetsu's too)
    const Model* found = nullptr; int best = -1;
    for (const Model* m : g_models) {
        auto it = m->parts.find(rom);
        if (it == m->parts.end()) continue;
        const int good = (m->drawn == drawn) * 2 + (m == last[who]);
        if (good > best) { best = good; found = m; *part = &it->second; }
    }
    if (found && (*part)->kind != 2 && (*part)->kind != 5) last[who] = found;
    return found;
}

// The games hold the sword a little differently from pose to pose, which their blocky hands hide. A hand about the
// hilt is turned and moved the last bit so that its fingers close around it, wherever it is.
static void seat_hand(ModelPose& p, int hand, const float grip[2][3]) {
    typedef std::array<float, 3> V;
    auto dot = [](const V& a, const V& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; };
    auto cross = [](const V& a, const V& b) { return V{a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]}; };
    auto& h = p.bone[hand]; const auto& w = p.bone[MB_SWORD];          // (the sword: X to the tip, from the guard)
    V at, way, u, from;
    for (int c = 0; c < 3; c++) {
        at[c] = way[c] = 0;
        for (int k = 0; k < 3; k++) { at[c] += grip[0][k] * h[k][c]; way[c] += grip[1][k] * h[k][c]; }
        u[c] = w[0][c]; from[c] = h[3][c] + at[c] - w[3][c];
    }
    const float lu = sqrtf(dot(u, u)), lw = sqrtf(dot(way, way));
    if (lu < 1e-6f || lw < 1e-6f) return;
    for (int c = 0; c < 3; c++) { u[c] /= lu; way[c] /= lw; }
    float cs = dot(u, way);
    if (cs < 0) { cs = -cs; for (float& x : u) x = -x; }              // (held the other way round)
    const float unit = lw / sqrtf(grip[1][0] * grip[1][0] + grip[1][1] * grip[1][1] + grip[1][2] * grip[1][2]) / 32768.0f;
    const float along = dot(from, V{w[0][0] / lu, w[0][1] / lu, w[0][2] / lu}) / unit;
    if (along < -88 || along > 8) return;                             // (beside the hilt, not beyond it)
    const float t = dot(from, u); V off;
    for (int c = 0; c < 3; c++) off[c] = t * u[c] - from[c];
    const float dist = sqrtf(dot(off, off)) / unit, deg = acosf(std::min(cs, 1.0f)) * 57.29578f;
    const float hold = std::clamp((14 - dist) / 5, 0.0f, 1.0f) * std::clamp((50 - deg) / 15, 0.0f, 1.0f);     // (none when it only passes by)
    if (hold <= 0) return;
    V x = cross(way, u); const float sn = sqrtf(dot(x, x));
    const float a = atan2f(sn, cs) * hold, s = sinf(a), c1 = 1 - cosf(a);
    if (sn > 1e-6f) for (float& q : x) q /= sn; else x = {0, 0, 0};
    auto turn = [&](const V& v) {
        const V q = cross(x, v), r = cross(x, q);
        return V{v[0] + s * q[0] + c1 * r[0], v[1] + s * q[1] + c1 * r[1], v[2] + s * q[2] + c1 * r[2]};
    };
    for (int k = 0; k < 3; k++) { const V r = turn({h[k][0], h[k][1], h[k][2]}); for (int c = 0; c < 3; c++) h[k][c] = r[c]; }
    const V r = turn(at);
    for (int c = 0; c < 3; c++) h[3][c] += at[c] - r[c] + off[c] * hold;
}

// The model's shoulder joint is not where the game's is: hung there its arm would look out of joint. The arm starts from
// the model's own, and is turned and stretched the little it takes to end at the game's elbow.
static void seat_arm(ModelPose& p, int arm, const float seat[3], const float e[3], bool elbow) {
    auto& a = p.bone[arm]; const auto& c = p.bone[MB_CHEST];
    for (int i = 0; i < 3; i++) for (int k = 0; k < 3; k++) a[3][i] += seat[k] * c[k][i];
    if (!elbow) return;
    float from[3], to[3], lf = 0, lt = 0, le = 0;
    for (int i = 0; i < 3; i++) {
        from[i] = e[0] * a[0][i] + e[1] * a[1][i] + e[2] * a[2][i]; to[i] = p.bone[arm + 1][3][i] - a[3][i];
        lf += from[i] * from[i]; lt += to[i] * to[i]; le += e[i] * e[i];
    }
    if (lf < 1e-12f || lt < 1e-12f) return;
    lf = sqrtf(lf); lt = sqrtf(lt);
    for (int i = 0; i < 3; i++) { from[i] /= lf; to[i] /= lt; }
    const float x[3] = {from[1] * to[2] - from[2] * to[1], from[2] * to[0] - from[0] * to[2], from[0] * to[1] - from[1] * to[0]};
    const float cs = from[0] * to[0] + from[1] * to[1] + from[2] * to[2], q = 1 / (1 + cs), k = std::clamp(lt / lf, .75f, 1.33f) - 1;
    if (cs < 0) return;                                               // (no such pose)
    for (int r = 0; r < 3; r++) {
        const float v[3] = {a[r][0], a[r][1], a[r][2]}, d = (x[0] * v[0] + x[1] * v[1] + x[2] * v[2]) * q;
        a[r][0] = v[0] * cs + x[1] * v[2] - x[2] * v[1] + x[0] * d;
        a[r][1] = v[1] * cs + x[2] * v[0] - x[0] * v[2] + x[1] * d;
        a[r][2] = v[2] * cs + x[0] * v[1] - x[1] * v[0] + x[2] * d;
    }
    for (int r = 0; r < 3; r++) for (int i = 0; i < 3; i++) a[r][i] += k * e[r] / le * to[i] * lf;
}

// The flesh of the shoulder goes most of the way with the arm, counted from the pose the model was made in (arms out to
// the sides, so that no pose is more than a half turn away): left with the chest its muscle would stand over the arm.
static void place_shoulder(ModelPose& p, int bone, int arm, const float down[3], const float way[3]) {
    typedef std::array<std::array<float, 3>, 3> M;                   // (rows: v * M)
    auto mul = [](const M& a, const M& b) { M r; for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) r[i][j] = a[i][0] * b[0][j] + a[i][1] * b[1][j] + a[i][2] * b[2][j]; return r; };
    auto flip = [](const M& a) { M r; for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) r[i][j] = a[j][i]; return r; };
    auto spin = [](float x, float y, float z, float a) {              // a turn by a about x, y, z
        const float s = sinf(a), c = cosf(a), d = 1 - c;
        return M{{{c + d * x * x, d * x * y + s * z, d * x * z - s * y}, {d * x * y - s * z, c + d * y * y, d * y * z + s * x}, {d * x * z + s * y, d * y * z - s * x, c + d * z * z}}};
    };
    memcpy(p.bone[bone], p.bone[arm], sizeof p.bone[bone]);
    const float lw = sqrtf(way[0] * way[0] + way[1] * way[1] + way[2] * way[2]);
    M ch, ar; float size = 0;
    for (int i = 0; i < 3; i++) {
        const float* a = p.bone[MB_CHEST][i]; const float* b = p.bone[arm][i];
        const float la = sqrtf(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]), lb = sqrtf(b[0] * b[0] + b[1] * b[1] + b[2] * b[2]);
        if (la < 1e-9f || lb < 1e-9f || lw < 1e-6f) return;
        for (int c = 0; c < 3; c++) { ch[i][c] = a[c] / la; ar[i][c] = b[c] / lb; }
        size += lb / 3;
    }
    M made = {{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}};                     // as it hangs -> way
    const float hx = down[1] * way[2] - down[2] * way[1], hy = down[2] * way[0] - down[0] * way[2], hz = down[0] * way[1] - down[1] * way[0];
    const float hs = sqrtf(hx * hx + hy * hy + hz * hz);
    if (hs > 1e-5f) made = spin(hx / hs, hy / hs, hz / hs, atan2f(hs, down[0] * way[0] + down[1] * way[1] + down[2] * way[2]));
    const M d = mul(flip(made), mul(ar, flip(ch)));                   // from there to the arm's own turn now
    float x = d[1][2] - d[2][1], y = d[2][0] - d[0][2], z = d[0][1] - d[1][0];
    const float s = sqrtf(x * x + y * y + z * z), a = atan2f(s, d[0][0] + d[1][1] + d[2][2] - 1);
    M half = made;
    if (s > 1e-5f) half = mul(made, spin(x / s, y / s, z / s, a * .7f));
    half = mul(half, ch);
    for (int i = 0; i < 3; i++) for (int c = 0; c < 3; c++) p.bone[bone][i][c] = half[i][c] * size;
}

// The games round the place of every joint to a whole unit (3 dots of a 1080 line picture), each by itself, and aim the
// arms anew from such places in every picture: large and smooth, a figure visibly shakes, standing still the most. But the
// bones underneath never change their length. So the places are worked out again: a figure of fixed bones (their
// measures are learned as it is seen) laid through all the rounded joints at once, which leaves a small part of the
// error, and that evened out over time, but never by more than the rounding can have been: nothing lags behind.
namespace {
struct Vec { float x = 0, y = 0, z = 0; };
Vec operator+(Vec a, Vec b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec operator-(Vec a, Vec b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec operator*(Vec a, float k) { return {a.x * k, a.y * k, a.z * k}; }
float dot(Vec a, Vec b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec cross(Vec a, Vec b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
float len(Vec a) { return sqrtf(dot(a, a)); }
float most(Vec a) { return std::max({fabsf(a.x), fabsf(a.y), fabsf(a.z)}); }
struct Turn { Vec r[3]; };                                            // rows X, Y, Z
Vec out(const Turn& t, Vec v) { return t.r[0] * v.x + t.r[1] * v.y + t.r[2] * v.z; }
Vec in(const Turn& t, Vec v) { return {dot(t.r[0], v), dot(t.r[1], v), dot(t.r[2], v)}; }
// t, turned the shortest way so that what points along a points along b.
void aim(Turn& t, Vec a, Vec b) {
    const float la = len(a), lb = len(b);
    if (la < 1e-3f || lb < 1e-3f) return;
    a = a * (1 / la); b = b * (1 / lb);
    const Vec x = cross(a, b); const float c = dot(a, b);
    if (c < 0.5f) return;
    for (Vec& v : t.r) v = v * c + cross(x, v) + x * (dot(x, v) / (1 + c));
}
struct Even {                                                         // follows a rounded place at its own speed
    Vec at, way; bool known = false;
    Vec operator()(Vec z, float band) {
        if (!known || most(z - at) > 60) { at = z; way = {}; known = true; return at; }
        const Vec from = at + way, r = z - from, x = from + r * 0.12f;
        const Vec y = {std::clamp(x.x, z.x - band, z.x + band), std::clamp(x.y, z.y - band, z.y + band), std::clamp(x.z, z.z - band, z.z + band)};
        way = way + r * 0.012f + (y - x) * 0.5f;
        return at = y;
    }
};
struct Measure { Vec off; int seen = 0; float worst = 0; };           // where a joint is by another bone; how wrong that has been lately
struct Steady {
    const Model* m; int who, set, nth; uint32_t frame = 0; int bad = 0;
    Measure bone[MB_COUNT]; std::map<int, Measure> maybe[MB_COUNT];
    Even root, arm[2][2], loose[MB_COUNT];
    float was[MB_COUNT][4][3], is[MB_COUNT][4][3]; bool done = false;
};
std::list<Steady> g_steady;
const float UNITS = 32768.0f;
}

static void steady(Steady& s, ModelPose& p) {
    const Model& m = *p.model;
    auto has = [&](int b) { return b >= 0 && (p.have >> b & 1) != 0; };
    Turn turn[MB_COUNT], was[MB_COUNT]; Vec at[MB_COUNT], now[MB_COUNT], fig[MB_COUNT];
    std::vector<float> sizes;
    for (int b = 0; b < MB_COUNT; b++) {
        if (!has(b)) continue;
        for (int r = 0; r < 3; r++) { was[b].r[r] = {p.bone[b][r][0], p.bone[b][r][1], p.bone[b][r][2]}; if (m.parent[b] != -2) sizes.push_back(len(was[b].r[r])); }
        at[b] = Vec{p.bone[b][3][0], p.bone[b][3][1], p.bone[b][3][2]} * UNITS;
    }
    if (sizes.size() < 9) return;
    std::nth_element(sizes.begin(), sizes.begin() + sizes.size() / 2, sizes.end());
    const float size = sizes[sizes.size() / 2];
    if (!(size > 1e-3f)) return;
    for (int b = 0; b < MB_COUNT; b++) {                              // (the aimed arms are up to 4% too long or short)
        turn[b] = was[b]; now[b] = at[b];
        if (has(b)) for (Vec& v : turn[b].r) if (const float l = len(v); fabsf(l / size - 1) < 0.05f) v = v * (size / l);
    }
    auto local = [&](int a, Vec v) { return in(turn[a], v) * (1 / (size * size)); };
    // The figure: each part from the one it hangs from; those that hang from the first count.
    int order[MB_COUNT], n = 0; bool part[MB_COUNT] = {};
    for (int b = 0; b < MB_COUNT; b++) if (has(b) && m.parent[b] == -1) { part[b] = true; order[n++] = b; break; }
    for (int k = 0; k < n; k++) for (int b = 0; b < MB_COUNT; b++) if (!part[b] && has(b) && m.parent[b] == order[k]) { part[b] = true; order[n++] = b; }
    if (n < 4) return;
    bool good = true;
    for (int k = 1; k < n; k++) {
        const int b = order[k]; Measure& q = s.bone[b];
        const Vec l = local(m.parent[b], at[b] - at[m.parent[b]]);
        if (q.seen && most(l - q.off) > 3) { good = false; continue; }
        q.seen = std::min(q.seen + 1, 3000); q.off = q.off + (l - q.off) * (1.0f / q.seen);
    }
    if (!good) {                                                      // not that figure (now): as the game has it
        s.root.known = false; for (auto& a : s.arm) for (Even& e : a) e.known = false;
        if (++s.bad > 20) { for (Measure& q : s.bone) q = {}; s.bad = 0; }
        return;
    }
    s.bad = 0;
    Vec root;
    for (int k = 0; k < n; k++) {
        const int b = order[k];
        if (k) fig[b] = fig[m.parent[b]] + out(turn[m.parent[b]], s.bone[b].off);
        root = root + (at[b] - fig[b]) * (1.0f / n);
    }
    root = s.root(root, 0.35f);
    for (int k = 0; k < n; k++) now[order[k]] = root + fig[order[k]];
    if (!m.beast && part[MB_CHEST])
        for (int a = 0; a < 2; a++) {
            const int u = a ? MB_UARM_R : MB_UARM_L, e = u + 1, h = u + 2;
            if (!part[h]) { s.arm[a][0].known = s.arm[a][1].known = false; continue; }
            const Vec S = now[u], e0 = now[e] - S, h0 = now[h] - S;
            Vec e1 = out(turn[MB_CHEST], s.arm[a][0](local(MB_CHEST, e0), 1.4f)); const Vec h1 = out(turn[MB_CHEST], s.arm[a][1](local(MB_CHEST, h0), 0.9f));
            if (len(e1) < 1) continue;
            e1 = e1 * (len(e0) / len(e1));
            aim(turn[u], e0, e1); aim(turn[e], h0 - e0, h1 - e1);
            now[e] = S + e1; now[h] = S + h1;
        }
    // What comes with one of those parts goes with it; a part of its own (hair, tails) hangs from whichever bone it keeps its place by.
    for (int b = 0; b < MB_COUNT; b++) {
        if (!has(b) || part[b]) continue;
        const Vec src = Vec{p.src[b][0], p.src[b][1], p.src[b][2]} * UNITS;
        int with = -1;
        for (int k = 0; k < n && with < 0; k++) if (most(src - at[order[k]]) < 0.01f && most(Vec{p.src[order[k]][0], p.src[order[k]][1], p.src[order[k]][2]} * UNITS - src) < 0.01f) with = order[k];
        if (with >= 0) {
            now[b] = now[with] + out(turn[with], in(was[with], at[b] - at[with]) * (1 / (size * size)));
            Turn t; for (int r = 0; r < 3; r++) t.r[r] = out(turn[with], in(was[with], was[b].r[r]) * (1 / (size * size)));
            turn[b] = t; s.loose[b].known = false;
            continue;
        }
        int from = -1; float least = 2.6f;
        for (int a = 0; a < b; a++) {
            if (!has(a) || a == MB_SWORD || a == MB_SCABBARD || a == MB_CHARM) continue;
            Measure& q = s.maybe[b][a]; const Vec l = local(a, at[b] - at[a]);
            const float d = q.seen ? most(l - q.off) : 0;
            q.worst = std::max(q.worst * 0.999f, d);
            if (d > 3) { q.seen = 0; q.worst = std::max(q.worst, 6.0f); }
            q.seen = std::min(q.seen + 1, 3000); q.off = q.off + (l - q.off) * (1.0f / q.seen);
            if (q.worst < least) { least = q.worst; from = a; }
        }
        if (from >= 0) { now[b] = now[from] + out(turn[from], s.maybe[b][from].off); s.loose[b].known = false; }
        else now[b] = s.loose[b](at[b], 0.5f);
    }
    for (int b = 0; b < MB_COUNT; b++) if (has(b)) {
        for (int r = 0; r < 3; r++) { p.bone[b][r][0] = turn[b].r[r].x; p.bone[b][r][1] = turn[b].r[r].y; p.bone[b][r][2] = turn[b].r[r].z; }
        p.bone[b][3][0] = now[b].x / UNITS; p.bone[b][3][1] = now[b].y / UNITS; p.bone[b][3][2] = now[b].z / UNITS;
    }
}

void models3d_steady(std::vector<ModelPose>& poses, uint32_t frame) {
    static const bool off = getenv("SAMS_NOSTEADY") != nullptr;       // (diagnostics)
    if (off) return;
    for (size_t i = 0; i < poses.size(); i++) {
        ModelPose& p = poses[i];
        int nth = 0;                                                  // (after-images: several of him)
        for (size_t j = 0; j < i; j++) nth += poses[j].model == p.model && poses[j].who == p.who;
        Steady* s = nullptr;
        for (Steady& q : g_steady) if (q.m == p.model && q.who == p.who && q.set == p.set && q.nth == nth) s = &q;
        if (!s) { g_steady.push_back({}); s = &g_steady.back(); s->m = p.model; s->who = p.who; s->set = p.set; s->nth = nth; }
        const uint32_t gone = frame - s->frame;
        if (s->done && gone <= 2 && !memcmp(s->was, p.bone, sizeof s->was)) { memcpy(p.bone, s->is, sizeof s->is); s->frame = frame; continue; }      // the same picture again
        if (gone > 12) { s->root.known = false; for (auto& a : s->arm) for (Even& e : a) e.known = false; for (Even& e : s->loose) e.known = false; }
        memcpy(s->was, p.bone, sizeof s->was);
        steady(*s, p);
        memcpy(s->is, p.bone, sizeof s->is); s->done = true; s->frame = frame;
    }
}

// A bone at a joint, turned part of the way from the one above it to the one below.
static void place_between(ModelPose& p, const Model::Between& w) {
    float a[3][3], b[3][3], size = 0;
    for (int i = 0; i < 3; i++) {
        const float *x = p.bone[w.a][i], *y = p.bone[w.b][i];
        const float la = sqrtf(x[0] * x[0] + x[1] * x[1] + x[2] * x[2]), lb = sqrtf(y[0] * y[0] + y[1] * y[1] + y[2] * y[2]);
        if (la < 1e-9f || lb < 1e-9f) return;
        for (int c = 0; c < 3; c++) { a[i][c] = x[c] / la; b[i][c] = y[c] / lb; }
        size += (la + lb) / 6;
    }
    float d[3][3];                                                    // b = d * a, by rows: the turn as a sees it
    for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) d[i][j] = b[i][0] * a[j][0] + b[i][1] * a[j][1] + b[i][2] * a[j][2];
    float x = d[1][2] - d[2][1], y = d[2][0] - d[0][2], z = d[0][1] - d[1][0];
    const float s = sqrtf(x * x + y * y + z * z), t = atan2f(s, d[0][0] + d[1][1] + d[2][2] - 1) * w.f;
    if (s > 1e-5f) { x /= s; y /= s; z /= s; }
    const float sn = s > 1e-5f ? sinf(t) : 0, cs = s > 1e-5f ? cosf(t) : 1, q = 1 - cs;
    const float h[3][3] = {{cs + q * x * x, q * x * y + sn * z, q * x * z - sn * y}, {q * x * y - sn * z, cs + q * y * y, q * y * z + sn * x}, {q * x * z + sn * y, q * y * z - sn * x, cs + q * z * z}};
    for (int i = 0; i < 3; i++) for (int c = 0; c < 3; c++) p.bone[w.bone][i][c] = (h[i][0] * a[0][c] + h[i][1] * a[1][c] + h[i][2] * a[2][c]) * size;
    memcpy(p.bone[w.bone][3], p.bone[w.b][3], sizeof p.bone[w.bone][3]);
    p.have |= 1u << w.bone;
}

bool models3d_complete(ModelPose& p) {
    const Model& m = *p.model;
    auto has = [&](int b) { return (p.have >> b & 1) != 0; };
    if (m.beast) {                                                    // every part of it is sent; one that isn't is not shown
        if (!has(MB_HIPS)) return false;
        for (int b = 1; b < MB_COUNT; b++) if (!has(b)) { memset(p.bone[b], 0, sizeof p.bone[b]); memcpy(p.bone[b][3], p.bone[MB_HIPS][3], sizeof p.bone[b][3]); }
        return true;
    }
    if (!has(MB_HIPS) && !has(MB_CHEST)) return false;
    auto put = [&](int b, int from) {      // b stands to `from` as in the upright pose
        memcpy(p.bone[b], p.bone[from], sizeof p.bone[b]);
        for (int c = 0; c < 3; c++)
            for (int k = 0; k < 3; k++) p.bone[b][3][c] += (m.joint[b][k] - m.joint[from][k]) * p.bone[from][k][c];
        p.have |= 1u << b;
    };
    if (!has(MB_HIPS)) put(MB_HIPS, MB_CHEST);
    float hang[2][3];                                                 // shoulder to elbow, upright
    for (int s = 0; s < 2; s++) for (int k = 0; k < 3; k++) hang[s][k] = m.joint[s ? MB_FARM_R : MB_FARM_L][k] - m.joint[s ? MB_UARM_R : MB_UARM_L][k];
    for (int b = 1; b < MB_BODY; b++) {                               // (parents come first)
        if (!has(b)) put(b, k_model_parent[b]);
        else if (b == MB_UARM_L || b == MB_UARM_R) seat_arm(p, b, m.seat[b == MB_UARM_R], hang[b == MB_UARM_R], has(b + 1));
    }
    if (has(MB_SWORD))
        for (int s = 0; s < 2; s++) if (has(s ? MB_HAND_R : MB_HAND_L)) seat_hand(p, s ? MB_HAND_R : MB_HAND_L, m.grip[s]);
    place_shoulder(p, MB_SHOULDER_L, MB_UARM_L, hang[0], m.arm[0]);
    place_shoulder(p, MB_SHOULDER_R, MB_UARM_R, hang[1], m.arm[1]);
    for (auto& w : m.between) place_between(p, w);
    for (int b = MB_BODY; b < MB_COUNT; b++)
        if (!has(b) && b != MB_SHOULDER_L && b != MB_SHOULDER_R) { memset(p.bone[b], 0, sizeof p.bone[b]); memcpy(p.bone[b][3], p.bone[k_model_parent[b]][3], sizeof p.bone[b][3]); }      // not shown now: shrunk to nothing
    return true;
}

std::vector<uint8_t> models3d_keep(const std::vector<float>& t, int kind) {
    const size_t n = t.size() / 9;
    std::vector<uint8_t> keep(n, 0);
    if ((kind != 1 && kind != 3) || !n) return keep;
    std::vector<int> up(n);
    std::iota(up.begin(), up.end(), 0);
    auto root = [&](int a) { while (up[a] != a) a = up[a] = up[up[a]]; return a; };
    std::map<std::array<float, 3>, int> at;                           // triangles that share a corner belong together
    for (size_t i = 0; i < n; i++)
        for (int k = 0; k < 3; k++) {
            auto r = at.emplace(std::array<float, 3>{t[i * 9 + k * 3], t[i * 9 + k * 3 + 1], t[i * 9 + k * 3 + 2]}, (int)i);
            if (!r.second) up[root((int)i)] = root(r.first->second);
        }
    int body = -1;
    if (kind == 1) {                                                  // the hand is what reaches the wrist (the origin)
        float best = 1e9f;
        for (size_t i = 0; i < n; i++)
            for (int k = 0; k < 3; k++) {
                const float* v = &t[i * 9 + k * 3];
                const float d = v[0] * v[0] + v[1] * v[1] + v[2] * v[2];
                if (d < best) { best = d; body = root((int)i); }
            }
    } else {
        std::vector<int> count(n, 0);
        for (size_t i = 0; i < n; i++) count[root((int)i)]++;
        body = (int)(std::max_element(count.begin(), count.end()) - count.begin());
    }
    for (size_t i = 0; i < n; i++) keep[i] = root((int)i) != body;
    return keep;
}
