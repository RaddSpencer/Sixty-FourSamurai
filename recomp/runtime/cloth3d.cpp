// Moving clothes: a net of points per piece (ClothPoint, made by tools/models/cloth.py), each with a place the body takes it to
// (its bones, as the drawn vertices). The points swing freely round that place: weight and the pull back to how the clothes hang
// on an upright figure, threads that don't stretch, body parts they can't get into. Position based, in small steps, in the
// game's world, so that running, turning and falling move them and the camera doesn't. The renderer adds how far each point has
// drifted from its place to the vertices near it: at rest the model looks exactly as it does without.
#include "cloth3d.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <array>
#include <list>
#include <map>

namespace {
const float UNIT = 32768.0f;
const float WEIGHT = 1700.0f;             // game units / s2: a fighter is 300 tall
const uint32_t STRICT = 1 << 17, NO_LIFT = 1 << 18, YIELD = 1 << 19;
const float LIFT = 2.5f;                  // each layer of cloth counts as this much nearer than what is under it: the nets are coarse
const float STEP = 1.0f / 240.0f, RATE = 59.43f;

struct V3 { float x = 0, y = 0, z = 0; };
V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V3 operator*(V3 a, float k) { return {a.x * k, a.y * k, a.z * k}; }
float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
float len(V3 a) { return std::sqrt(dot(a, a)); }
V3 unit(V3 a) { const float l = len(a); return l > 1e-9f ? a * (1 / l) : V3{}; }
bool sane(V3 a) { return std::fabs(a.x) < 1e6f && std::fabs(a.y) < 1e6f && std::fabs(a.z) < 1e6f; }

struct Body { V3 a, b; float ra, rb; uint32_t kind; };
struct Frame { V3 x, y, z, at; };         // a bone's ways, and where the origin of the upright pose is by it
struct Cloth {                            // one figure's
    const Model* m; int who;
    const Model* net = nullptr;           // the same model's cloth as his hips are now (worn)
    std::vector<char> fresh;              // points put on in this picture
    uint32_t frame = 0;                   // when it was last moved
    bool used = false;
    V3 hips;
    std::vector<V3> at, was;              // where the points are, and were a small step ago
    std::vector<V3> place, out, pull;     // where the body takes them; the way out there; their weight, less what holds them up there
    std::vector<Body> body;
    std::vector<Frame> shape;
    float bone[MB_COUNT][4][3];
    std::vector<V3> skin, skin_out;       // the skin under them (Model::cloth_skin)
    std::vector<float> drift;
    std::vector<V3> shown, stood;         // how far from its place each was drawn last, and that place by the hips
};
std::list<Cloth> g_cloth;

// The games change the hips for others in some poses (a coat that lies over raised thighs), and each has its own cloth. What
// isn't worn now stays where the body takes it, tied to nothing.
const Model* worn(const Model* m, int shape) {
    static std::map<std::pair<const Model*, int>, Model> made;
    bool any = false;
    for (const ClothPoint& c : m->cloth) any |= (c.hits >> 20 & 15) != 0;
    if (!any) return m;
    auto [it, now] = made.try_emplace({m, shape});
    Model& o = it->second;
    if (!now) return &o;
    auto on = [&](size_t i) { const int s = (int)(m->cloth[i].hits >> 20 & 15); return !s || s - 1 == shape; };
    o.cloth = m->cloth; o.cloth_bodies = m->cloth_bodies; o.cloth_shapes = m->cloth_shapes; o.cloth_room = m->cloth_room; o.cloth_wide = m->cloth_wide; o.cloth_skin = m->cloth_skin; o.cloth_lie = m->cloth_lie;
    for (size_t i = 0; i < o.cloth.size(); i++) if (!on(i)) o.cloth[i].limit = 0;
    for (const ClothEdge& e : m->cloth_edges) if (on(e.a) && on(e.b)) o.cloth_edges.push_back(e);
    for (size_t t = 0; t + 2 < m->cloth_tris.size(); t += 3) if (on(m->cloth_tris[t]) && on(m->cloth_tris[t + 1]) && on(m->cloth_tris[t + 2])) o.cloth_tris.insert(o.cloth_tris.end(), &m->cloth_tris[t], &m->cloth_tris[t] + 3);
    for (const Model::Under& u : m->cloth_under) if (on(u.point) && on(u.at)) o.cloth_under.push_back(u);
    return &o;
}

struct Placed { std::vector<V3> place, out, pull; std::vector<Body> body; std::vector<Frame> shape; std::vector<V3> skin, skin_out; V3 hips; };
void place(const ModelPose& p, Placed& o) {
    const Model& m = *p.model;
    V3 row[MB_COUNT][4];
    auto world = [&](const float* v) { return V3{v[0] * p.view[0][0] + v[1] * p.view[0][1] + v[2] * p.view[0][2], v[0] * p.view[1][0] + v[1] * p.view[1][1] + v[2] * p.view[1][2],
                                                 v[0] * p.view[2][0] + v[1] * p.view[2][1] + v[2] * p.view[2][2]}; };
    for (int b = 0; b < MB_COUNT; b++) {
        for (int r = 0; r < 3; r++) row[b][r] = world(p.bone[b][r]);
        row[b][3] = world(p.bone[b][3]) * UNIT + V3{p.eye[0], p.eye[1], p.eye[2]};
        for (int r = 0; r < 3; r++) row[b][3] = row[b][3] - row[b][r] * (m.joint[b][r] * UNIT);
    }
    auto turn = [&](int b, const float* v) { return row[b][0] * v[0] + row[b][1] * v[1] + row[b][2] * v[2]; };
    const size_t n = m.cloth.size();
    o.place.resize(n); o.out.resize(n); o.pull.resize(n);
    for (size_t i = 0; i < n; i++) {
        const ClothPoint& c = m.cloth[i];
        V3 a, u, up;
        for (int k = 0; k < 4; k++) if (c.weight[k]) {
            const float w = c.weight[k] / 255.0f;
            a = a + (turn(c.bone[k], c.p) + row[c.bone[k]][3]) * w; u = u + turn(c.bone[k], c.n) * w; up = up + (c.hits & 0x10000 ? turn(c.bone[k], c.n) : row[c.bone[k]][1]) * w;
        }
        o.place[i] = a; o.out[i] = unit(u);
        o.pull[i] = c.hits & STRICT ? V3{} : (unit(up) - V3{0, 1, 0}) * WEIGHT;      // upright: none
    }
    o.body.clear();
    for (const ClothBody& b : m.cloth_bodies) o.body.push_back({turn(b.bone, b.a) + row[b.bone][3], turn(b.bone, b.b) + row[b.bone][3], b.ra, b.rb, b.kind});
    o.shape.clear();
    for (const ClothShape& s : m.cloth_shapes) o.shape.push_back({row[s.bone][0], row[s.bone][1], row[s.bone][2], row[s.bone][3]});
    o.skin.resize(m.cloth_skin.size()); o.skin_out.resize(m.cloth_skin.size());
    for (size_t i = 0; i < m.cloth_skin.size(); i++) {
        const ClothSkin& s = m.cloth_skin[i]; V3 a, u;
        for (int k = 0; k < 4; k++) if (s.weight[k]) { const float w = s.weight[k] / 255.0f; a = a + (turn(s.bone[k], s.p) + row[s.bone[k]][3]) * w; u = u + turn(s.bone[k], s.n) * w; }
        o.skin[i] = a; o.skin_out[i] = unit(u);
    }
    o.hips = row[MB_HIPS][3] + turn(MB_HIPS, m.joint[MB_HIPS]) * UNIT;
}

// How far p is outside a body part (negative: inside), and the way out.
float outside(const Body& b, V3 p, V3* way) {
    const V3 d = b.b - b.a, q = p - b.a;
    const float t = std::clamp(dot(q, d) / std::max(dot(d, d), 1e-6f), 0.0f, 1.0f);
    const V3 r = q - d * t;
    const float l = len(r);
    *way = l > 1e-4f ? r * (1 / l) : V3{0, 0, 1};
    return l - (b.ra + (b.rb - b.ra) * t);
}

// How far a leg still moves what hangs before the hips: not when it is raised. There the cloth would have to lie on the thigh, all
// of it, and cover nothing; the games let it hang between the legs, which is what one expects to see.
float moves(const Model& m, const std::vector<Frame>& shape, int bone) {
    const bool left = bone == MB_THIGH_L || bone == MB_SHIN_L;
    const Frame *hips = nullptr, *leg = nullptr;
    for (size_t s = 0; s < shape.size(); s++) {
        if (m.cloth_shapes[s].bone == MB_HIPS) hips = &shape[s];
        if (m.cloth_shapes[s].bone == (uint32_t)(left ? MB_THIGH_L : MB_THIGH_R)) leg = &shape[s];
    }
    if (!hips || !leg) return 1;
    const float t = std::clamp((dot(hips->y, leg->y) - 0.4f) / 0.4f, 0.0f, 1.0f);
    return t * t * (3 - 2 * t);
}

// A strict point out of every body part it may not be in: outwards from the part, or, where the cloth has gone right through it, back out the way it came.
bool clear(const Model& m, size_t i, V3& p, V3 out, const std::vector<Frame>& shape) {
    const uint32_t hits = m.cloth[i].hits;
    bool moved = false;
    for (int pass = 0; pass < 3; pass++) {
        bool any = false;
        // (the arms first: they are outside of the cloth, which goes in under them; the body has the last word)
        for (size_t s2 = 0; s2 < shape.size() * 2; s2++) {
            const size_t s = s2 % shape.size();
            const ClothShape& b = m.cloth_shapes[s];
            const bool arm = b.kind == 4;
            if (!(b.kind & hits) || arm != (s2 < shape.size())) continue;
            const Frame& f = shape[s];
            const float room = m.cloth_room[i * shape.size() + s];
            {                                                         // (most are nowhere near)
                const V3 d = p - f.at; const float y = dot(d, f.y);
                if (y < b.low - 2 || y > b.high + 2) continue;
                const float x = dot(d, f.x) - b.x, z = dot(d, f.z) - b.z, reach = m.cloth_wide[s] + room;
                if (x * x + z * z > reach * reach) continue;
            }
            auto far = [&](V3 at, V3* way) {
                const V3 d = at - f.at; const float l[3] = {dot(d, f.x), dot(d, f.y), dot(d, f.z)}; float w[3];
                const float r = cloth3d_outside(b, l, w); *way = f.x * w[0] + f.y * w[1] + f.z * w[2]; return r;
            };
            V3 way, w2;
            const float now = far(p, &way);
            if (now >= room - 0.02f) continue;
            const float much = hits & YIELD && b.kind == 1 && m.cloth[i].n[0] > 0.2f ? moves(m, shape, (int)b.bone) : 1.0f;
            if (much <= 0) continue;
            any = moved = true;
            if (arm) {                                                // only as far as there is room: not into the body, nor far
                const V3 from = p;
                auto fits = [&](V3 at) {
                    if (len(at - from) > 14) return false;
                    for (size_t o = 0; o < shape.size(); o++) {
                        const ClothShape& c = m.cloth_shapes[o];
                        if (c.kind == 4 || !(c.kind & hits)) continue;
                        const V3 d = at - shape[o].at; const float l[3] = {dot(d, shape[o].x), dot(d, shape[o].y), dot(d, shape[o].z)};
                        if (cloth3d_outside(c, l, nullptr) < m.cloth_room[i * shape.size() + o] - 0.5f) return false;
                    }
                    return true;
                };
                // in under it, or off it if that is nearer; as far as fits
                V3 q = dot(way, out) < 0.15f ? p + way * (room - now) : p;
                if (dot(way, out) >= 0.15f) for (int k = 0; k < 10; k++) { const float r = far(q, &w2); if (r >= room - 0.02f) break; q = q - out * std::max(room - r, 0.1f); }
                float least = 0, most = 1;
                if (!fits(q)) { for (int k = 0; k < 6; k++) { const float half = (least + most) / 2; (fits(p + (q - p) * half) ? least : most) = half; } most = least; }
                p = p + (q - p) * most;
                continue;
            }
            // the way the cloth faces, more than straight out of the part: it stays draped over it
            // (of a leg, the way that side of it faces now: what hangs before a thigh lies on it when it is raised)
            V3 side = out;
            if (b.kind == 1 && !(hits & 0x10000)) {
                const float* o = m.cloth[i].n; const float l = std::sqrt(o[0] * o[0] + o[2] * o[2]);
                if (l > 0.3f) side = (f.x * o[0] + f.z * o[2]) * (1 / l);
            }
            const V3 go = unit(way * std::max(dot(way, side) + 0.15f, 0.0f) + side);
            V3 q = p;
            for (int k = 0; k < 24 && len(q - p) < 45; k++) { const float r = far(q, &w2); if (r >= room - 0.02f) break; q = q + go * std::max(room - r, 0.1f); }
            p = p + (q - p) * much;
        }
        if (!any) break;
    }
    return moved;
}

// The same against the skin as it is drawn, for the last word: a seat or a thigh that bends isn't where its stiff shape says.
void off_skin(Cloth& c, std::vector<V3>& off) {
    const Model& m = *c.net;
    if (c.skin.empty() || m.cloth_lie.size() != m.cloth.size()) return;
    const float NEAR = 13;
    static std::vector<std::vector<uint32_t>> rows; static std::vector<V3> push; static std::vector<char> hot;      // the skin by height, x and z
    V3 low{1e9f, 1e9f, 1e9f}, high{-1e9f, -1e9f, -1e9f};
    for (const V3& s : c.skin) { low = {std::min(low.x, s.x), std::min(low.y, s.y), std::min(low.z, s.z)}; high = {std::max(high.x, s.x), std::max(high.y, s.y), std::max(high.z, s.z)}; }
    const int nx = std::clamp((int)((high.x - low.x) / NEAR) + 1, 1, 40), ny = std::clamp((int)((high.y - low.y) / NEAR) + 1, 1, 40), nz = std::clamp((int)((high.z - low.z) / NEAR) + 1, 1, 40), many = nx * ny * nz;
    auto cell = [&](V3 p, int k) { return (int)std::floor(k == 0 ? (p.x - low.x) / NEAR : k == 1 ? (p.y - low.y) / NEAR : (p.z - low.z) / NEAR); };
    rows.resize(std::max(rows.size(), (size_t)many));
    for (auto& r : rows) r.clear();
    for (size_t s = 0; s < c.skin.size(); s++) { const V3& p = c.skin[s]; rows[(std::clamp(cell(p, 1), 0, ny - 1) * nz + std::clamp(cell(p, 2), 0, nz - 1)) * nx + std::clamp(cell(p, 0), 0, nx - 1)].push_back((uint32_t)s); }
    for (int pass = 0; pass < 3; pass++) {
        push.assign(m.cloth.size(), {});
        const float legs[2] = {moves(m, c.shape, MB_THIGH_L), moves(m, c.shape, MB_THIGH_R)};
        bool any = false;
        for (size_t i = 0; i < m.cloth.size(); i++) {
            const ClothPoint& q = m.cloth[i];
            if (q.limit <= 0 || !(q.hits & STRICT) || (pass && !hot[i])) continue;
            const V3 p = c.place[i] + off[i];
            const int ax = cell(p, 0), ay = cell(p, 1), az = cell(p, 2);
            struct { float d; uint32_t s; } near[4] = {{NEAR * NEAR, 0}, {NEAR * NEAR, 0}, {NEAR * NEAR, 0}, {NEAR * NEAR, 0}};
            for (int y = std::max(ay - 1, 0); y <= std::min(ay + 1, ny - 1); y++) for (int z = std::max(az - 1, 0); z <= std::min(az + 1, nz - 1); z++) for (int x = std::max(ax - 1, 0); x <= std::min(ax + 1, nx - 1); x++) for (uint32_t s : rows[(y * nz + z) * nx + x]) {
                if (!(m.cloth_skin[s].kind & q.hits) || m.cloth_skin[s].n[0] * q.n[0] + m.cloth_skin[s].n[1] * q.n[1] + m.cloth_skin[s].n[2] * q.n[2] < 0) continue;      // (not what faces the other way: the far side of a limb)
                const V3 e = p - c.skin[s]; const float d = dot(e, e);
                if (d >= near[3].d) continue;
                int j = 3;
                for (; j > 0 && d < near[j - 1].d; j--) near[j] = near[j - 1];
                near[j] = {d, s};
            }
            float depth = 0, sum = 0, much = 1; V3 up;
            if (q.hits & YIELD && q.n[0] > 0.2f && near[0].d < NEAR * NEAR) {
                const ClothSkin& s = m.cloth_skin[near[0].s]; float side[2] = {};
                for (int k = 0; k < 4; k++) { if (s.bone[k] == MB_THIGH_L || s.bone[k] == MB_SHIN_L) side[0] += s.weight[k] / 255.0f; if (s.bone[k] == MB_THIGH_R || s.bone[k] == MB_SHIN_R) side[1] += s.weight[k] / 255.0f; }
                if (side[0] + side[1] > 0.02f) much = legs[side[1] > side[0]];
            }
            for (auto& n : near) if (n.d < NEAR * NEAR) { const float w = 1 / (n.d + 1); depth += dot(p - c.skin[n.s], c.skin_out[n.s]) * w; up = up + c.skin_out[n.s] * w; sum += w; }
            if (sum <= 0) continue;
            depth = depth / sum - m.cloth_lie[i];
            if (depth < -0.02f) { push[i] = unit(up) * (-depth * much); any = true; }
        }
        if (!any) break;
        if (pass == 0) {                             // the cloth round about goes with it, less the further off: no kink where it ends
            static std::vector<V3> sum; static std::vector<float> many2;
            for (int k = 0; k < 6; k++) {
                sum.assign(push.size(), {}); many2.assign(push.size(), 0);
                for (const ClothEdge& e : m.cloth_edges) if (e.soft == 0) { sum[e.a] = sum[e.a] + push[e.b]; sum[e.b] = sum[e.b] + push[e.a]; many2[e.a]++; many2[e.b]++; }
                for (size_t i = 0; i < push.size(); i++) if (many2[i] > 0 && m.cloth[i].limit > 0) { const V3 o = sum[i] * (0.94f / many2[i]); if (dot(o, o) > dot(push[i], push[i])) push[i] = o; }
            }
        }
        hot.assign(push.size(), 0);
        for (size_t i = 0; i < push.size(); i++) { hot[i] = dot(push[i], push[i]) > 1e-6f; off[i] = off[i] + push[i]; c.at[i] = c.at[i] + push[i]; c.was[i] = c.was[i] + push[i]; }
    }
}

void move(Cloth& c, const Placed& to, float time) {
    const Model& m = *c.net;
    const size_t n = m.cloth.size();
    const int steps = std::clamp((int)std::lround(time / STEP), 1, 24);
    const float h = time / steps;
    std::vector<V3> goal(n);
    std::vector<Body> body(to.body.size());
    std::vector<Frame> shape(to.shape.size());
    // The games go from one pose to a quite different one in a single picture, and jolt whoever is hit to and fro. Hair would be
    // thrown to its limits each time and bounce there: what is more than a quick move takes it along instead.
    const float quick = 11 * std::max(time * RATE / 2, 1.0f);
    for (size_t i = 0; i < n; i++) if (m.cloth[i].limit > 0 && !(m.cloth[i].hits & STRICT)) {
        const V3 d = to.place[i] - c.place[i]; const float l = len(d);
        if (l <= quick) continue;
        const V3 x = d * (1 - quick / l);
        c.at[i] = c.at[i] + x; c.was[i] = c.was[i] + x; c.place[i] = c.place[i] + x;
    }
    for (int s = 1; s <= steps; s++) {
        const float k = (float)s / steps;
        auto mix = [k](V3 a, V3 b) { return a + (b - a) * k; };
        for (size_t i = 0; i < body.size(); i++) { body[i] = to.body[i]; body[i].a = mix(c.body[i].a, to.body[i].a); body[i].b = mix(c.body[i].b, to.body[i].b); }
        for (size_t i = 0; i < shape.size(); i++) { const Frame &a = c.shape[i], &b = to.shape[i]; shape[i] = {unit(mix(a.x, b.x)), unit(mix(a.y, b.y)), unit(mix(a.z, b.z)), mix(a.at, b.at)}; }
        for (size_t i = 0; i < n; i++) {
            const ClothPoint& q = m.cloth[i];
            goal[i] = mix(c.place[i], to.place[i]);
            if (q.limit <= 0) { c.at[i] = goal[i]; continue; }
            // slowed by the air, and by its own stiffness: against how the body carries it, so that it follows and settles and doesn't quiver
            const V3 carried = (to.place[i] - c.place[i]) * (1.0f / steps);
            const float calm = 1 - std::exp(-2 * (q.hits & STRICT ? 1.0f : 0.55f) * std::sqrt(q.stiff + 4) * h);
            V3 v = (c.at[i] - c.was[i]) * std::exp(-std::min(q.drag, 4.0f) * h);
            v = v + (carried - v) * calm;
            c.was[i] = c.at[i];
            c.at[i] = c.at[i] + v + (mix(c.pull[i], to.pull[i]) + (goal[i] - c.at[i]) * q.stiff) * (h * h);
        }
        for (const ClothEdge& e : m.cloth_edges) {
            const float wa = m.cloth[e.a].limit > 0, wb = m.cloth[e.b].limit > 0;
            const V3 d = c.at[e.b] - c.at[e.a];
            const float l = len(d);
            if (l < 1e-5f || wa + wb == 0) continue;
            // (a pose stretches the clothes at a seat and folds them at a waist, further than cloth would: there the pose's own measure,
            // or the whole piece rides up or bulges out to make up for it)
            const float off = l - (m.cloth[e.a].hits & STRICT ? std::clamp(len(goal[e.b] - goal[e.a]), e.len * 0.4f, e.len * 1.5f) : e.len);
            const V3 x = d * (off / l / (wa + wb + e.soft / (h * h)) * (off < 0 ? 0.3f : 0.9f));
            c.at[e.a] = c.at[e.a] + x * wa; c.at[e.b] = c.at[e.b] - x * wb;
        }
        size_t under = 0;
        for (size_t i = 0; i < n; i++) {
            const ClothPoint& q = m.cloth[i];
            if (q.limit <= 0) continue;
            V3& p = c.at[i];
            const V3 before = p;
            V3 way, d;
            for (const Body& b : body) if (b.kind & q.hits) {
                const float now = outside(b, p, &way);
                if (now >= 0) continue;
                V3 w2; const float usual = std::min(outside(b, goal[i], &w2), 0.0f);     // (some hang closer than that anyway)
                if (now < usual) p = p + way * (usual - now);
            }
            // over the clothes under it: outside of their surface at the three nearest points
            struct { float d; const Model::Under* u; } near[3] = {{1e9f, nullptr}, {1e9f, nullptr}, {1e9f, nullptr}};
            for (; under < m.cloth_under.size() && m.cloth_under[under].point == i; under++) {
                const V3 e = p - c.at[m.cloth_under[under].at];
                const float l2 = dot(e, e);
                if (l2 >= near[2].d) continue;
                int j = 2;
                for (; j > 0 && l2 < near[j - 1].d; j--) near[j] = near[j - 1];
                near[j] = {l2, &m.cloth_under[under]};
            }
            if (near[0].d < 24 * 24) {
                float depth = 0, sum = 0; V3 up;
                for (auto& q2 : near) if (q2.u && q2.d < 30 * 30) {
                    const int j = q2.u->at;
                    const V3 o = mix(c.out[j], to.out[j]);
                    const float w = 1 / (q2.d + 4);
                    depth += (dot(p - c.at[j], o) - q2.u->gap) * w; up = up + o * w; sum += w;
                }
                // (its folds don't lie in those below any more once it has slipped: a little more room)
                depth = depth / sum - std::min(0.35f * len(p - goal[i]), 3.0f); up = unit(up);
                if (depth < 0 && depth > -18) p = p - up * depth;
            }
            const V3 out = mix(c.out[i], to.out[i]);
            const float in = dot(p - goal[i], out) + q.inner;
            if (in < 0) p = p - out * in;
            d = p - goal[i];
            const float l = len(d);
            if (l > q.limit) p = goal[i] + d * (q.limit / l);
            if (q.hits & STRICT) clear(m, i, p, out, shape);
            // What pushed it out has not thrown it: no faster that way than the body carries it.
            const V3 push = p - before; const float far = len(push);
            if (far > 1e-3f) {
                const V3 u = push * (1 / far);
                const float now = dot(p - c.was[i], u), most = std::max(dot((to.place[i] - c.place[i]) * (1.0f / steps), u), 0.0f);
                if (now > most) c.was[i] = c.was[i] + u * (now - most);
            }
        }
    }
}

void result(Cloth& c, const ModelPose& p) {
    const Model& m = *c.net;
    const size_t n = m.cloth.size();
    std::vector<V3> now(n), usual(n), off(n), sum(n);
    std::vector<float> many(n);
    for (size_t i = 0; i < n; i++) off[i] = c.at[i] - c.place[i];
    for (int pass = 0; pass < 3; pass++) {                            // the net is coarse: without its own small unevenness
        for (size_t i = 0; i < n; i++) { sum[i] = off[i] * 2; many[i] = 2; }
        for (const ClothEdge& e : m.cloth_edges) if (e.soft == 0) { sum[e.a] = sum[e.a] + off[e.b]; sum[e.b] = sum[e.b] + off[e.a]; many[e.a]++; many[e.b]++; }
        for (size_t i = 0; i < n; i++) if (m.cloth[i].limit > 0) off[i] = sum[i] * (1 / many[i]);
    }
    if (c.shown.size() == n)                                          // a limb that comes through it moves it aside over a few pictures, not in one
        for (size_t i = 0; i < n; i++) if (!c.fresh[i]) off[i] = c.shown[i] + (off[i] - c.shown[i]) * 0.4f;
    for (size_t i = 0; i < n; i++) if (m.cloth[i].limit > 0 && m.cloth[i].hits & STRICT) { V3 q = c.place[i] + off[i]; if (clear(m, i, q, c.out[i], c.shape)) off[i] = q - c.place[i]; }      // (evened out, some may be back in)
    off_skin(c, off);
    // What lies between her and the ground can't be moved out of her: a braid pushed right round a body is thrown about. Then it stays in.
    for (size_t i = 0; i < n; i++) if (m.cloth[i].limit > 0 && m.cloth[i].hits & STRICT) { const float l = len(off[i]), most = 1.4f * m.cloth[i].limit + 4; if (l > most) off[i] = off[i] * (most / l); }
    // Where two places are as good as each other a point may be sent from one to the other and back: none goes quicker than
    // the body under it moves, but for a little; unless that would leave it inside a limb.
    std::vector<V3> stood(n);
    for (size_t i = 0; i < n; i++) stood[i] = c.place[i] - c.hips;
    static const bool ease = getenv("SAMS_NOEASE") == nullptr;        // (diagnostics)
    if (ease && c.shown.size() == n && c.stood.size() == n) {
        float moved = 0;
        for (size_t i = 0; i < n; i++) if (m.cloth[i].hits & STRICT) moved = std::max(moved, len(stood[i] - c.stood[i]));
        const float free = 0.6f + 1.2f * moved;
        for (size_t i = 0; i < n; i++) if (m.cloth[i].limit > 0 && m.cloth[i].hits & STRICT) {
            const V3 d = off[i] - c.shown[i]; const float l = len(d);
            if (l <= free || c.fresh[i]) continue;
            auto deep = [&](V3 at) {                                  // how far in a limb that would leave it
                float in = 0;
                for (size_t o = 0; o < c.shape.size(); o++) if (m.cloth_shapes[o].kind & m.cloth[i].hits) {
                    const Frame& f = c.shape[o]; const V3 e = at - f.at; const float q[3] = {dot(e, f.x), dot(e, f.y), dot(e, f.z)};
                    in = std::max(in, std::min(m.cloth_room[i * c.shape.size() + o], 0.0f) - cloth3d_outside(m.cloth_shapes[o], q, nullptr));
                }
                return in;
            };
            const float bear = std::max(deep(c.place[i] + off[i]), 0.0f) + 1.0f;
            float k = free / l;
            for (int t = 0; t < 8 && k < 1 && deep(c.place[i] + c.shown[i] + d * k) > bear; t++) k = std::min(k + 0.125f, 1.0f);
            off[i] = c.shown[i] + d * (k > 0.99f ? 1.0f : k);
        }
    }
    c.stood = stood;
    for (size_t t = 0; t + 2 < m.cloth_tris.size(); t += 3) {
        const int a = m.cloth_tris[t], b = m.cloth_tris[t + 1], d = m.cloth_tris[t + 2];
        const V3 x = cross(c.place[b] + off[b] - c.place[a] - off[a], c.place[d] + off[d] - c.place[a] - off[a]), y = cross(c.place[b] - c.place[a], c.place[d] - c.place[a]);
        for (int i : {a, b, d}) { now[i] = now[i] + x; usual[i] = usual[i] + y; }
    }
    c.shown = off;
    const V3 r[3] = {{p.view[0][0], p.view[0][1], p.view[0][2]}, {p.view[1][0], p.view[1][1], p.view[1][2]}, {p.view[2][0], p.view[2][1], p.view[2][2]}};
    const float hand = dot(cross(r[0], r[1]), r[2]) < 0 ? -1.0f : 1.0f;          // (a mirrored view)
    c.drift.assign(n * 8, 0);
    for (size_t i = 0; i < n; i++) {
        if (m.cloth[i].limit <= 0) continue;
        c.drift[i * 4 + 3] = m.cloth[i].hits & NO_LIFT ? 0 : ((m.cloth[i].hits >> 8 & 15) + (m.cloth[i].hits >> 12 & 15)) * LIFT / UNIT;
        V3 d = off[i] * (1 / UNIT), x = cross(unit(usual[i]), unit(now[i])) * hand;
        d = r[0] * d.x + r[1] * d.y + r[2] * d.z; x = r[0] * x.x + r[1] * x.y + r[2] * x.z;
        float* o = &c.drift[i * 4]; o[0] = d.x; o[1] = d.y; o[2] = d.z;
        o += n * 4; o[0] = x.x; o[1] = x.y; o[2] = x.z;
    }
}

// Where a point is as it is drawn.
V3 is_at(const Cloth& c, const ModelPose& p, size_t i) {
    const float* o = &c.drift[i * 4];
    V3 r = c.place[i];
    r.x += (p.view[0][0] * o[0] + p.view[0][1] * o[1] + p.view[0][2] * o[2]) * UNIT; r.y += (p.view[1][0] * o[0] + p.view[1][1] * o[1] + p.view[1][2] * o[2]) * UNIT; r.z += (p.view[2][0] * o[0] + p.view[2][1] * o[1] + p.view[2][2] * o[2]) * UNIT;
    return r;
}
}

float cloth3d_outside(const ClothShape& s, const float* p, float* way) {
    const float x = p[0] - s.x, z = p[2] - s.z, l = std::sqrt(x * x + z * z);
    if (way) { way[0] = l > 1e-3f ? x / l : 0; way[1] = 0; way[2] = l > 1e-3f ? z / l : 1; }
    const float past = std::max(s.low - p[1], p[1] - s.high);
    if (past >= 2) return past + l;                                   // (above it or below)
    float a = std::atan2(z, x) / 6.2831853f * SHAPE_WAYS; if (a < 0) a += SHAPE_WAYS;
    const float y = std::clamp((p[1] - s.low) / (s.high - s.low) * SHAPE_ROWS - 0.5f, 0.0f, SHAPE_ROWS - 1.001f);
    const int j = (int)y, i = (int)a % SHAPE_WAYS, i2 = (i + 1) % SHAPE_WAYS; const float u = a - std::floor(a), v = y - j;
    return l - ((s.r[j][i] * (1 - u) + s.r[j][i2] * u) * (1 - v) + (s.r[j + 1][i] * (1 - u) + s.r[j + 1][i2] * u) * v);
}

void cloth3d_update(std::vector<ModelPose>& poses, uint32_t frame, bool on) {
    for (Cloth& c : g_cloth) c.used = false;
    if (!on) { g_cloth.clear(); return; }
    static Placed to;
    for (ModelPose& p : poses) {
        p.drift = nullptr;
        if (p.model->cloth.empty()) continue;
        const auto begun = std::chrono::steady_clock::now();
        place(p, to);
        bool good = sane(to.hips);
        for (const V3& v : to.place) good = good && sane(v);
        if (!good) continue;
        // which figure of the last picture this is: his that was nearest (after-images make several)
        Cloth* c = nullptr; const Cloth* like = nullptr; float best = 1e9f, any = 1e9f;
        for (Cloth& q : g_cloth) {
            if (q.m != p.model || q.who != p.who) continue;
            const float d = len(q.hips - to.hips);
            if (d < any) { any = d; like = &q; }
            if (!q.used && d < best) { best = d; c = &q; }
        }
        const uint32_t gone = c ? frame - c->frame : 0;               // (a loaded state may go back: huge)
        if (c && !memcmp(c->bone, p.bone, sizeof c->bone) && gone <= 2) { c->used = true; p.drift = c->drift.data(); continue; }      // the same picture again
        if (c && (gone > 12 || best > 160)) {                         // somewhere else: as if he had been there all along
            if (best > 160 && gone <= 12) like = c; else like = nullptr;
            c->frame = 0;
        } else if (!c) {
            g_cloth.push_back({}); c = &g_cloth.back(); c->m = p.model; c->who = p.who;
            if (any > 400) like = nullptr;
        } else like = c;
        if (like != c || !c->frame) {
            c->shown.clear();
            const size_t n = to.place.size();
            std::vector<V3> at = to.place;
            if (like && like->at.size() == n) for (size_t i = 0; i < n; i++) at[i] = to.place[i] + (like->at[i] - like->place[i]);
            c->at = at; c->was = at; c->place = to.place; c->out = to.out; c->pull = to.pull; c->body = to.body; c->shape = to.shape;
        }
        const Model* net = worn(p.model, p.hips);
        c->fresh.assign(to.place.size(), 0);
        if (c->net && c->net != net) for (size_t i = 0; i < c->fresh.size(); i++) if (net->cloth[i].limit > 0 && c->net->cloth[i].limit <= 0) { c->fresh[i] = 1; c->at[i] = c->was[i] = c->place[i]; }
        c->net = net;
        const auto placed = std::chrono::steady_clock::now();
        move(*c, to, c->frame ? std::clamp(gone, 1u, 6u) / RATE : 1 / RATE);
        for (const V3& v : c->at) if (!sane(v)) { good = false; break; }
        c->place = to.place; c->out = to.out; c->pull = to.pull; c->body = to.body; c->shape = to.shape; c->hips = to.hips; c->skin = to.skin; c->skin_out = to.skin_out;
        if (!good) { c->at = to.place; c->was = to.place; }
        memcpy(c->bone, p.bone, sizeof c->bone); c->frame = frame ? frame : 1; c->used = true;
        const auto moved_at = std::chrono::steady_clock::now();
        result(*c, p);
        const auto done_at = std::chrono::steady_clock::now();
        // Diagnostics (env SAMS_CLOTHLOG=1): how far each layer (0: hair) is from its place, on average and at most, and the time taken.
        static const bool log = getenv("SAMS_CLOTHLOG") != nullptr;
        if (log) {
            float sum[4] = {}, most[4] = {}; int many[4] = {};
            for (size_t i = 0; i < c->at.size(); i++) {
                const ClothPoint& q = c->net->cloth[i];
                const int l = q.hits >> 8 & 3; const float d = std::sqrt(c->drift[i * 4] * c->drift[i * 4] + c->drift[i * 4 + 1] * c->drift[i * 4 + 1] + c->drift[i * 4 + 2] * c->drift[i * 4 + 2]) * UNIT;
                if (q.limit > 0) { sum[l] += d; many[l]++; most[l] = std::max(most[l], d); }
            }
            fprintf(stderr, "[cloth] %u who %d gone %u hips %.1f %.1f %.1f far", frame, p.who, gone, to.hips.x, to.hips.y, to.hips.z);
            for (int l = 0; l < 4; l++) fprintf(stderr, " %.2f %.2f", sum[l] / std::max(many[l], 1), most[l]);
            // strict points inside a body part: where the game puts them, and now; and the deepest of each
            int in[2] = {}; float deep[2] = {};
            for (size_t i = 0; i < c->at.size(); i++) {
                const ClothPoint& q = c->net->cloth[i];
                if (q.limit <= 0 || !(q.hits & STRICT)) continue;
                const V3 is[2] = {c->place[i], is_at(*c, p, i)};
                for (int k = 0; k < 2; k++) {
                    float low = 0;
                    for (size_t s = 0; s < c->shape.size(); s++) if (c->m->cloth_shapes[s].kind & q.hits) {
                        const Frame& f = c->shape[s]; const V3 d = is[k] - f.at; const float l[3] = {dot(d, f.x), dot(d, f.y), dot(d, f.z)};
                        low = std::min(low, cloth3d_outside(c->m->cloth_shapes[s], l, nullptr) - std::min(c->m->cloth_room[i * c->shape.size() + s], 0.0f));
                    }
                    if (low < -0.1f) in[k]++;
                    deep[k] = std::min(deep[k], low);
                }
            }
            fprintf(stderr, " inside %d %.1f -> %d %.1f", in[0], deep[0], in[1], deep[1]);
            // how much it shakes: how far each loose point is from the middle between the pictures before and after
            // (and how much the game's own pose of it does), round the hips
            static std::map<const Cloth*, std::array<std::vector<V3>, 4>> past;
            auto& h = past[&*c]; float shake[2] = {}; int many2 = 0; const size_t n = c->at.size();
            std::vector<V3> now[2]; for (auto& v : now) v.resize(n);
            for (size_t i = 0; i < n; i++) {
                now[0][i] = c->place[i] - c->hips; now[1][i] = is_at(*c, p, i) - c->hips;
                if (h[2].size() != n || c->net->cloth[i].limit <= 0) continue;
                for (int k = 0; k < 2; k++) shake[k] += len(now[k][i] - h[k][i] * 2 + h[k + 2][i]) / 2;
                many2++;
            }
            for (int k = 0; k < 2; k++) { h[k + 2] = h[k]; h[k] = now[k]; }
            fprintf(stderr, " shake %.3f %.3f", shake[0] / std::max(many2, 1), shake[1] / std::max(many2, 1));
            auto us = [](auto a, auto b) { return (long long)std::chrono::duration_cast<std::chrono::microseconds>(b - a).count(); };
            fprintf(stderr, " us %lld = placing %lld moving %lld evening out %lld, %zu points\n", us(begun, done_at), us(begun, placed), us(placed, moved_at), us(moved_at, done_at), c->at.size());
        }
        p.drift = c->drift.data();
        // Diagnostics (env SAMS_CLOTHDUMP=file): each picture's bones and drift, to look at the drawn vertices elsewhere.
        static FILE* const dump = getenv("SAMS_CLOTHDUMP") ? fopen(getenv("SAMS_CLOTHDUMP"), "wb") : nullptr;
        if (dump) { const uint32_t h[4] = {frame, (uint32_t)p.who, MB_COUNT, (uint32_t)c->at.size()}; fwrite(h, 4, 4, dump); fwrite(p.bone, 4, MB_COUNT * 12, dump); fwrite(c->drift.data(), 4, c->drift.size(), dump); fflush(dump); }
    }
    g_cloth.remove_if([&](const Cloth& c) { return !c.used && frame - c.frame > 60; });
}
