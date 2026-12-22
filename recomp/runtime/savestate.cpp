// Save-state feasibility test for rollback netplay (see savestate.h).
//
//   BURIKI_SAVETEST=N,K[,R][,novideo][,nohash][,loop][,nosound]
//
// At the end of frame N the machine is saved. The game plays on for K frames (pass 1) while a fingerprint of
// main RAM is noted every frame. Then the state is put back and the same K frames are played again (the
// replay) with the same controls (an --input-script is a function of the frame number), comparing
// fingerprints frame by frame and the whole machine at the end.
//   R        how many times (default 1). Without "loop" the same K frames are replayed R times.
//   loop     after each replay, save again where it ended and carry on: R save / replay cycles in a row,
//            each K frames long, the way a rollback would use it all through a fight. A cycle whose frames
//            don't end at the wait point in the game's main loop (scene changes) is skipped and counted.
//   novideo  the replays skip drawing, as a rollback would: the time per replayed frame is then the cost
//            that matters.
//   nohash   no per-frame fingerprints (they cost a few milliseconds each): only the whole machine at the
//            end of each replay is compared. For clean timings.
//   nosound  the sound board is not part of the state and does not run in the replays: an experiment for
//            a netplay design where it stays outside the rollback (NOTES.md, "Sound board and rollback").
//            "Identical" then means the game, the I/O board and the controls.
// It prints what it found and stops the program.
//
//   SAMS_MOVETEST=N,K,file       tries many inputs from one moment (NOTES.md, "Deku and Dekuina": how their moves
// were mapped). The machine is saved at frame N or soon after; then each line of the file is played for K frames
// from that same state and the state is put back. The file's first line: the RAM halfwords to watch, "ADDR,ADDR,..."
// (hex). The others: "name|steps" or "name|steps|picture folder", the steps as for --input-script with the frames
// counted from the save. Prints "[mt] name" and then "+frame v v v" whenever a watched value changed.
#include "savestate.h"
#include "input.h"
#include "video.h"
#include "hw.h"
#include "funcs.h"
#include "netplay.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace {

using Clock = std::chrono::steady_clock;
double ms_since(Clock::time_point t) { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); }

uint64_t fnv(const uint8_t* p, size_t n, uint64_t h = 1469598103934665603ull) {
    size_t i = 0;
    for (; i + 8 <= n; i += 8) { uint64_t w; memcpy(&w, p + i, 8); h ^= w; h *= 1099511628211ull; }
    for (; i < n; i++) { h ^= p[i]; h *= 1099511628211ull; }
    return h;
}
uint64_t ram_hash() { return fnv(g_ram, HW_RAM_SIZE); }

bool g_nosound = false;
void machine(StateIO& io, void* ctx) {
    hw_state(io, ctx);
    if (!g_nosound) sound_state(io);
    io_board_state(io);
    input_state(io);
}

struct Test {
    bool on = false, parsed = false, novideo = false, nohash = false, loop = false;
    uint32_t n = 0, k = 0, repeats = 1;
    int phase = 0;                 // 0 looking for a frame to save at, 1 first pass, 2 replaying
    std::vector<uint8_t> state;    // the saved machine
    std::vector<uint8_t> scratch;  // for whole-machine fingerprints
    std::vector<uint64_t> ram;     // pass 1: main RAM fingerprint after each frame
    uint64_t full = 0;             // pass 1: whole-machine fingerprint at the end
    const void* site = nullptr;    // the wait point: where the first saved frame ended
    uint32_t sp = 0;
    Clock::time_point t0;
    // totals
    uint32_t done = 0, identical = 0, different = 0, skipped = 0, first_bad = 0;
    uint64_t frames_replayed = 0;
    double save_ms = 0, load_ms = 0, pass1_ms = 0, replay_ms = 0, save_worst = 0, load_worst = 0, replay_worst = 0;
    uint32_t saves = 0, loads = 0;
    int mismatches = 0;
} g;

void parse() {
    g.parsed = true;
    const char* e = getenv("BURIKI_SAVETEST");
    if (!e) return;
    unsigned n = 0, k = 0, r = 1;
    const int got = sscanf(e, "%u,%u,%u", &n, &k, &r);
    if (got < 2 || k == 0) { fprintf(stderr, "[savetest] BURIKI_SAVETEST=N,K[,R][,novideo][,nohash][,loop]\n"); return; }
    const std::string s = e;
    g.on = true; g.n = n; g.k = k; g.repeats = got >= 3 && r ? r : 1;
    g.novideo = s.find("novideo") != std::string::npos;
    g.nohash = s.find("nohash") != std::string::npos;
    g.loop = s.find("loop") != std::string::npos;
    g_nosound = s.find("nosound") != std::string::npos;
    g.ram.resize(k + 1);
    g.state.reserve(32u << 20);
    g.scratch.reserve(32u << 20);
}

uint64_t full_hash(void* ctx) {
    StateIO io{g.scratch, true};
    machine(io, ctx);
    return fnv(g.scratch.data(), io.pos);
}

void save(void* ctx, uint32_t frame) {
    auto t = Clock::now();
    StateIO io{g.state, true};
    machine(io, ctx);
    g.state.resize(io.pos);
    const double ms = ms_since(t);
    g.save_ms += ms; g.saves++;
    if (ms > g.save_worst) g.save_worst = ms;
    g.n = frame;
    if (!g.nohash) g.ram[0] = ram_hash();
    g.phase = 1;
    g.t0 = Clock::now();
}

void load(void* ctx) {
    auto t = Clock::now();
    StateIO io{g.state, false};
    machine(io, ctx);
    const double ms = ms_since(t);
    g.load_ms += ms; g.loads++;
    if (ms > g.load_worst) g.load_worst = ms;
    g.phase = 2;
    g.mismatches = 0;
    g.t0 = Clock::now();
}

void finish() {
    fprintf(stderr, "[savetest] RESULT: %u save / replay cycles of %u frames: %u identical, %u different%s, %u skipped (not at the wait point)\n",
            g.done, g.k, g.identical, g.different,
            g.different ? (" (first at frame " + std::to_string(g.first_bad) + ")").c_str() : "", g.skipped);
    if (g.saves && g.loads && g.frames_replayed)
        fprintf(stderr, "[savetest] TIMES: save %.2f ms (worst %.2f), load %.2f ms (worst %.2f), replay %.2f ms per frame%s%s (worst cycle %.2f), "
                        "first pass %.2f ms per frame, state %.1f MB\n",
                g.save_ms / g.saves, g.save_worst, g.load_ms / g.loads, g.load_worst, g.replay_ms / g.frames_replayed,
                g.novideo ? ", not drawing" : "", g_nosound ? ", sound board left out" : "", g.replay_worst, g.pass1_ms / g.frames_replayed, g.state.size() / 1048576.0);
    fflush(stderr);
    exit(g.different ? 4 : 0);
}

struct MoveTest {
    bool parsed = false, on = false;
    uint32_t n = 0, k = 0;
    std::vector<uint32_t> watch;
    std::vector<std::string> name, steps, dir;
    std::vector<uint16_t> last;
    std::vector<uint8_t> state;
    int cur = -1;
    const void* site = nullptr; uint32_t sp = 0;
} mt;
void mt_parse() {
    mt.parsed = true;
    const char* e = getenv("SAMS_MOVETEST");
    char file[260];
    if (!e || sscanf(e, "%u,%u,%259s", &mt.n, &mt.k, file) != 3) return;
    FILE* f = fopen(file, "rb");
    if (!f) { fprintf(stderr, "[mt] can't read %s\n", file); return; }
    char line[1024];
    for (bool first = true; fgets(line, sizeof line, f); first = false) {
        std::string l = line;
        while (!l.empty() && (l.back() == '\n' || l.back() == '\r')) l.pop_back();
        if (first) { for (const char* c = l.c_str(); *c; ) { char* end; mt.watch.push_back((uint32_t)strtoul(c, &end, 16)); c = *end ? end + 1 : end; } continue; }
        const size_t a = l.find('|'), b = a == std::string::npos ? a : l.find('|', a + 1);
        if (a == std::string::npos) continue;
        mt.name.push_back(l.substr(0, a));
        mt.steps.push_back(l.substr(a + 1, b == std::string::npos ? b : b - a - 1));
        mt.dir.push_back(b == std::string::npos ? "" : l.substr(b + 1));
    }
    fclose(f);
    mt.on = !mt.name.empty();
}
void mt_next() {
    if (++mt.cur >= (int)mt.name.size()) { fprintf(stderr, "[mt] done, %zu tests\n", mt.name.size()); fflush(stderr); exit(0); }
    // the steps' frames, from the save
    std::string out; const std::string& in = mt.steps[mt.cur];
    for (size_t p = 0; p < in.size(); ) {
        size_t end = in.find(';', p); if (end == std::string::npos) end = in.size();
        const size_t eq = in.find('=', p);
        if (eq < end) out += std::to_string(atoi(in.c_str() + p) + mt.n) + in.substr(eq, end - eq) + ";";
        p = end + 1;
    }
    input_set_script(out.c_str());
    g_video_cfg.dump_dir = mt.dir[mt.cur].empty() ? nullptr : mt.dir[mt.cur].c_str();
    mt.last.assign(mt.watch.size(), 0xDEAD);
    fprintf(stderr, "[mt] %s\n", mt.name[mt.cur].c_str());
}
void mt_frame(void* ctx, const void* site, bool in_irq) {
    const uint32_t frame = hw_frame_number(), sp = (uint32_t)((recomp_context*)ctx)->r29;
    if (mt.cur < 0) {
        if (frame < mt.n || in_irq) return;
        mt.site = site; mt.sp = sp; mt.n = frame;
        StateIO io{mt.state, true}; machine(io, ctx); mt.state.resize(io.pos);
        fprintf(stderr, "[mt] saved at frame %u\n", frame);
        mt_next();
        return;
    }
    bool ch = false;
    for (size_t i = 0; i < mt.watch.size(); i++) {
        const uint16_t v = (uint16_t)(hw_read8(mt.watch[i]) << 8 | hw_read8(mt.watch[i] + 1));
        ch |= v != mt.last[i]; mt.last[i] = v;
    }
    if (ch) {
        fprintf(stderr, "+%u", frame - mt.n);
        for (uint16_t v : mt.last) fprintf(stderr, " %04X", v);
        fprintf(stderr, "\n");
    }
    if (frame < mt.n + mt.k || in_irq || site != mt.site || sp != mt.sp) return;
    StateIO io{mt.state, false}; machine(io, ctx);
    mt_next();
}

} // namespace

bool savestate_skip_video(void) { return (mt.on && mt.cur >= 0 && !g_video_cfg.dump_dir) || (g.on && g.novideo && g.phase == 2) || netplay_replaying(); }
bool savestate_skip_sound(void) { return (g.on && g_nosound && g.phase == 2) || netplay_replaying(); }
bool savestate_without_sound(void) { return g_nosound; }
void savestate_machine(StateIO& io, void* recomp_ctx) { machine(io, recomp_ctx); }
void savestate_set_without_sound(bool on) { g_nosound = on; }
static bool g_pages_separate = false;
void savestate_set_pages_separate(bool on) { g_pages_separate = on; }
bool savestate_pages_separate(void) { return g_pages_separate; }

void savestate_frame(void* ctx, const void* site, bool in_irq) {
    if (!g.parsed) parse();
    if (!mt.parsed) mt_parse();
    if (mt.on) { mt_frame(ctx, site, in_irq); return; }
    if (!g.on) return;
    const uint32_t frame = hw_frame_number();
    const uint32_t sp = (uint32_t)((recomp_context*)ctx)->r29;
    const bool at_wait = !in_irq && (!g.site || (site == g.site && sp == g.sp));

    if (g.phase == 0) {
        if (frame < g.n) return;
        if (!at_wait) return;                       // look for the next frame that ends at the wait point
        if (!g.site) {
            g.site = site; g.sp = sp;
            fprintf(stderr, "[savetest] first save at frame %u (code site %p, stack %08X)\n", frame, site, sp);
        }
        save(ctx, frame);
        return;
    }

    const uint32_t i = frame - g.n;                 // frames since the save
    if (g.phase == 1) {
        if (!g.nohash && i <= g.k) g.ram[i] = ram_hash();
        if (i < g.k) return;
        g.pass1_ms += ms_since(g.t0);
        if (!at_wait) {                             // can't put the state back here: give this cycle up
            g.skipped++;
            g.done++;
            g.phase = 0;
            if (!g.loop) { fprintf(stderr, "[savetest] frame %u ended somewhere else (site %p, stack %08X): can't load here\n", frame, site, sp); g.different++; g.first_bad = frame; finish(); }
            if (g.done >= g.repeats) finish();
            return;
        }
        g.full = full_hash(ctx);
        load(ctx);                                  // back to frame n; the same frames now play again
        return;
    }

    // replaying
    if (!g.nohash && i <= g.k && ram_hash() != g.ram[i]) { if (!g.mismatches++ && !g.first_bad) g.first_bad = frame; }
    if (i < g.k) return;
    const double ms = ms_since(g.t0);
    g.replay_ms += ms; g.frames_replayed += g.k;
    if (ms / g.k > g.replay_worst) g.replay_worst = ms / g.k;
    const bool same = g.mismatches == 0 && full_hash(ctx) == g.full;
    if (same) g.identical++;
    else { g.different++; if (!g.first_bad) g.first_bad = frame; }
    g.done++;
    if (!g.loop)
        fprintf(stderr, "[savetest] replay %u: %s (main RAM differed on %d of %u frames)\n", g.done, same ? "IDENTICAL" : "DIFFERENT", g.mismatches, g.k);
    if (g.done >= g.repeats) finish();
    if (g.loop) save(ctx, frame);                         // carry on from here: the next cycle starts at this frame
    else load(ctx);                                       // the same frames again
}
