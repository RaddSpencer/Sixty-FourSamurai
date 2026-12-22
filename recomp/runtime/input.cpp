// Player controls: the host's keyboard and controllers (read and mapped by the front end, see
// frontend/fe_input.cpp and controls.ini) or an input script, combined into the active-low port bytes the
// I/O board firmware reads.
#include "input.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>
#include "hw.h"
#include "savestate.h"
#include "video.h"
#include "netplay.h"
#include "frontend/frontend.h"
#include "game.h"
#include "hw_mem.h"
#include "frontend/settings.h"

namespace {

InputFrame g_frame = {{0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}};

enum Btn { UP, DOWN, LEFT, RIGHT, B1, B2, B3, B4, START, COIN, NUM_BTN };


// Coins are pulses on real cabinets (MAME PORT_IMPULSE): report a press for a few frames
// on the key-down edge only, so holding the key doesn't insert many coins.
struct CoinPulse { bool was_down = false; int frames_left = 0; };
CoinPulse g_coin[2];
bool coin_pulse(CoinPulse& c, bool down) {
    if (down && !c.was_down) c.frames_left = 3;
    c.was_down = down;
    if (c.frames_left > 0) { c.frames_left--; return true; }
    return false;
}

// ---- scripted input (for automated tests) ----
// "--input-script 600=coin1;610=;700=p1start;710=;900=p1right,p1b1"
// From each frame number on, exactly the listed controls are held (empty = nothing).
struct ScriptStep { uint32_t frame; std::vector<std::string> held; };
std::vector<ScriptStep> g_script;
bool g_use_script = false;

bool script_held(const char* name) {
    const uint32_t f = hw_frame_number();
    const ScriptStep* cur = nullptr;
    for (auto& s : g_script) if (s.frame <= f) cur = &s;
    if (!cur) return false;
    for (auto& h : cur->held) if (h == name) return true;
    return false;
}

} // namespace

void input_set_script(const char* script) {
    g_use_script = true;
    g_script.clear();
    std::string s = script;
    if (!s.empty() && s[0] == '@') {   // "@file": read the script from a file (long scripts)
        FILE* f = fopen(s.c_str() + 1, "rb");
        if (!f) { fprintf(stderr, "[input] can't read script file %s\n", s.c_str() + 1); s.clear(); }
        else {
            s.clear();
            char buf[4096];
            size_t n;
            while ((n = fread(buf, 1, sizeof(buf), f)) > 0) s.append(buf, n);
            fclose(f);
            while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
        }
    }
    size_t pos = 0;
    while (pos <= s.size()) {
        size_t end = s.find(';', pos);
        if (end == std::string::npos) end = s.size();
        std::string step = s.substr(pos, end - pos);
        size_t eq = step.find('=');
        if (eq != std::string::npos) {
            ScriptStep st{(uint32_t)atoi(step.substr(0, eq).c_str()), {}};
            std::string names = step.substr(eq + 1);
            size_t p = 0;
            while (p < names.size()) {
                size_t c = names.find(',', p);
                if (c == std::string::npos) c = names.size();
                if (c > p) st.held.push_back(names.substr(p, c - p));
                p = c + 1;
            }
            g_script.push_back(st);
        }
        pos = end + 1;
    }
    fprintf(stderr, "[input] using an input script with %zu steps (host input ignored)\n", g_script.size());
}

// Online play: this player's own controls, whichever side of the game they end up on. They use the
// Player 1 keys and the first controller (or the script's p1 names).
uint16_t input_read_local(void) {
    bool hp[2][NUM_BTN] = {}, hs = false, ht = false;
    fe_read_host(hp, &hs, &ht);
    uint16_t bits = 0;
    if (g_use_script) {
        const char* names[NUM_BTN] = {"p1up", "p1down", "p1left", "p1right", "p1b1", "p1b2", "p1b3", "p1b4", "p1start", "p1coin"};
        for (int i = 0; i < NUM_BTN; i++) if (script_held(names[i])) bits |= (uint16_t)(1u << i);
        if (script_held("coin1")) bits |= 1u << COIN;
    } else {
        for (int i = 0; i < NUM_BTN; i++) if (hp[0][i]) bits |= (uint16_t)(1u << i);
    }
    return bits;
}

struct Held { int player, button, frames; };
static std::vector<Held> g_held;
struct Step { uint32_t frame; int player, button, frames; void (*fn)(void); };
static std::vector<Step> g_steps;
void input_press(int player, int button, int frames) { g_held.push_back({player & 1, button, frames}); }
void input_schedule_press(uint32_t frame, int player, int button, int frames) { g_steps.push_back({frame, player & 1, button, frames, nullptr}); }
void input_schedule_call(uint32_t frame, void (*fn)(void)) { g_steps.push_back({frame, 0, 0, 0, fn}); }
static void scheduled_input(bool p[2][NUM_BTN]) {
    const uint32_t f = hw_frame_number();
    for (size_t i = 0; i < g_steps.size();) {
        if (g_steps[i].frame <= f) {
            const Step st = g_steps[i];
            g_steps.erase(g_steps.begin() + (long)i);
            if (st.fn) st.fn(); else g_held.push_back({st.player, st.button, st.frames});
        } else i++;
    }
    for (size_t i = 0; i < g_held.size();) {
        Held& h = g_held[i];
        if (h.button >= 0 && h.button < NUM_BTN) p[h.player][h.button] = true;
        if (--h.frames <= 0) g_held.erase(g_held.begin() + (long)i); else i++;
    }
}
// Training mode: 0 = the dummy should join (join_step), else -1; the dummy's side.
static int g_dummy_join = -1, g_dummy_side = 1;
void input_dummy_join(int side) { g_dummy_join = 0; g_dummy_side = side & 1; }
bool input_scripted(void) { return g_use_script; }
// The title-screen mode menu. While no game is being played (GameInfo::game_on_ram, below), a Start press opens it
// instead of reaching the game, credit or not; the side that pressed steers it (Up / Down, A or Start to choose, B to
// go back) while the game gets nothing from either side. Arcade: that side starts; Versus: then the other side joins
// (a second player); Training: the same with the other side as the dummy (training mode). Choosing sets 99 credits
// (GameInfo::credits_ram); the players' own coin buttons do nothing (outside --input-script tests), so the game is
// only started from the menu.
// "A game is being played": the game's own byte is 1 from the Start that begins a game; it reads 0 again on the
// continue screen, so a game counts as over only after 30 s of 0 (Start on the continue screen continues as usual).
static int g_tm_side = -1, g_tm_row = 0;
int input_title_menu(int* row) { if (row) *row = g_tm_row; return g_tm_side; }
// Putting sides in the game (the mode menu's choices, training mode's dummy): no coins (the players' coin buttons do
// nothing while the game has the mode menu): the credits are set to 99, both sides' (shared, or kept per side:
// GameInfo::credits_split_ram, Warriors Rage's VS mode), then each side's Start in turn; if a Start doesn't take a
// credit, it is pressed again, up to three times.
struct JoinJob { int sides[2] = {0, 0}; int n = 0, i = 0, wait = 0, tries = 0, phase = 0, before = 0; };
static JoinJob g_join;
static bool join_busy(void) { return g_join.i < g_join.n; }
static void join_start(int first, int second, int n) {
    g_join = JoinJob();
    g_join.sides[0] = first; g_join.sides[1] = second; g_join.n = n; g_join.wait = 2;
}
static int credits(int side) {
    if (!g_game.credits_ram) return 1;
    const bool split = g_game.credits_split_ram && hw_read8(g_game.credits_split_ram);
    return hw_read8(g_game.credits_ram + (split ? 4u * (uint32_t)(side & 1) : 0u));
}
static void credits_fill(void) {                     // 99 credits, both sides' counts (one is unused when shared)
    if (!g_game.credits_ram) return;
    hw_write8(g_game.credits_ram, 99);
    hw_write8(g_game.credits_ram + 4, 99);
}
static void join_step(void) {
    JoinJob& j = g_join;
    if (j.i >= j.n) return;
    if (j.wait > 0) { j.wait--; return; }
    const int side = j.sides[j.i];
    if (j.phase == 0) {
        if (credits(side) < 10) credits_fill();
        j.before = credits(side);
        input_press(side, START, 6);
        j.phase = 1;
        j.wait = 45;
        return;
    }
    // phase 1: did that Start take a credit?
    if (credits(side) < j.before || !g_game.credits_ram || ++j.tries > 3) {
        j.i++; j.phase = 0; j.tries = 0; j.wait = 20;
        return;
    }
    j.phase = 0;                                     // not taken: Start again
    j.wait = 10;
}
// After Versus / Training is chosen: run unseen (video_set_turbo) until both players are on the select screen
// (GameInfo::versus_select_ready), at most 20 s; frames since the choice, or -1.
static int g_skip_to_select = -1;
static void skip_to_select_step(void) {
    if (g_skip_to_select < 0) return;
    const uint32_t now = hw_frame_number();
    if (g_skip_to_select == 0) video_set_turbo(now + 1200);
    // (not in the first second: a select screen left over from an earlier game isn't the new one)
    if (++g_skip_to_select > 1200 || (g_skip_to_select > 60 && g_game.versus_select_ready())) {
        video_set_turbo(now);                        // shown again from the next frame
        g_skip_to_select = -1;
    }
}
static bool title_game_active(void) {
    static bool active = false;
    static int idle = 0;
    // exactly 1: the board's RAM test at start-up fills memory with 0x55 / 0xAA for a moment
    // (Warriors Rage: game_on_ram is player 1's byte; player 2's, game_on2_ram, keeps the game on when player 1 has
    // lost a versus match and player 2 plays on)
    if (hw_read8(g_game.game_on_ram) == 1 || (g_game.game_on2_ram && hw_read8(g_game.game_on2_ram) == 1)) { active = true; idle = 0; }
    else if (active && ++idle > 30 * 60) active = false;
    return active;
}
// "Versus: both pick again" (settings versus_reselect, GameInfo::game_on2_ram): in a Versus chosen from the mode menu,
// once a match is over the loser's "in the game" byte drops while the winner plays on against the computer. When the
// winner's next stage has begun (the stage flag off after the match, then on: the win screen and its quote have been
// shown), the loser's side joins again (join_step: credits, Start), as a challenger, and the screens up to the select
// wheel run unseen (skip_to_select_step), where both players pick again (the game file puts the winner back to
// choosing). If the Start isn't taken, it is tried again 5 s later.
static bool g_vs_session = false;                // a Versus from the mode menu is being played
static void versus_rejoin_step(void) {
    static bool both = false, flag_off = false;
    static int loser = -1, retry = 0;
    if (!g_vs_session || !g_game.game_on2_ram || !g_settings.versus_reselect || g_training_mode) {
        both = false; loser = -1; return;
    }
    const bool in1 = hw_read8(g_game.game_on_ram) == 1, in2 = hw_read8(g_game.game_on2_ram) == 1;
    if (in1 && in2) { both = true; loser = -1; return; }
    if (!both || in1 == in2) return;                 // not after a two-player match, or nobody playing
    const int l = in1 ? 1 : 0;
    if (l != loser) { loser = l; flag_off = false; retry = 0; }
    const bool stage = g_game.stage_flag_ram && hw_read8(g_game.stage_flag_ram);
    if (!stage) { flag_off = true; return; }
    if (!flag_off || join_busy() || g_skip_to_select >= 0) return;
    if (retry > 0) { retry--; return; }
    fprintf(stderr, "[input] versus: player %d lost the match; joining again at frame %u\n", l + 1, hw_frame_number());
    join_start(l, l, 1);
    if (g_game.versus_select_ready) g_skip_to_select = 0;
    retry = 300;
}
static void title_menu(bool p[2][NUM_BTN]) {
    static bool prev[2][NUM_BTN];
    bool raw[2][NUM_BTN];
    memcpy(raw, p, sizeof raw);
    auto pressed = [&](int s, int b) { return raw[s][b] && !prev[s][b]; };
    static const bool test = getenv("SAMS_TITLEMENU") != nullptr;   // tests: also with --input-script
    if (!g_game.game_on_ram || (g_use_script && !test)) { memcpy(prev, raw, sizeof prev); return; }
    const bool active = title_game_active();
    static bool was_active = false;                  // a game that was being played has ended: so has its Versus
    if (was_active && !active) g_vs_session = false;
    was_active = active;
    if (g_tm_side < 0) {
        if (!active && !join_busy())
            for (int s = 0; s < 2; s++)
                if (pressed(s, START)) {
                    g_tm_side = s; g_tm_row = 0; p[s][START] = false;
                    fprintf(stderr, "[input] mode menu: opened by player %d at frame %u\n", s + 1, hw_frame_number());
                    break;
                }
    } else {
        const int s = g_tm_side, o = 1 - s;
        if (pressed(s, UP)) g_tm_row = (g_tm_row + 2) % 3;
        if (pressed(s, DOWN)) g_tm_row = (g_tm_row + 1) % 3;
        const bool ok = pressed(s, B1) || pressed(s, START), back = pressed(s, B2);
        for (int i = 0; i < NUM_BTN; i++) if (i != COIN) p[0][i] = p[1][i] = false;
        if (ok) {
            credits_fill();
            join_start(s, o, g_tm_row == 0 ? 1 : 2);
            if (g_tm_row != 0 && g_game.versus_select_ready && (!g_use_script || test)) g_skip_to_select = 0;
            if (g_tm_row == 2) g_training_mode = s == 0 ? 1 : 2;   // the other side joins as the dummy
            g_vs_session = g_tm_row == 1;
            fprintf(stderr, "[input] mode menu: %s for player %d\n", g_tm_row == 0 ? "arcade" : g_tm_row == 1 ? "versus" : "training", s + 1);
            g_tm_side = -1;
        } else if (back) g_tm_side = -1;
    }
    memcpy(prev, raw, sizeof prev);
}

// Training mode: the dummy (player 2 in mode 1, player 1 in mode 2) joins on request (a coin, then Start, as a
// second player would; the game shows its challenger screen). On the select screen it gets no controls of its own:
// once the player has picked (GameInfo::training_route), the player's controls steer the dummy's cursor instead,
// after the player has let go of everything (so the press that picked doesn't pick for the dummy too). In fights
// (the game's stage flag set) it presses nothing, so it doesn't fight back.
static void training_dummy(bool p[2][NUM_BTN]) {
    static bool routed = false, wait_release = false;
    static int env_mode = -1, env_frame = 0;          // tests: SAMS_TRAINING="1@1500" = the menu's mode 1 at frame 1500
    if (env_mode < 0) {
        const char* e = getenv("SAMS_TRAINING");
        env_mode = e ? atoi(e) : 0;
        env_frame = e && strchr(e, '@') ? atoi(strchr(e, '@') + 1) : 1;
    }
    if (env_mode && hw_frame_number() == (uint32_t)env_frame) { g_training_mode = env_mode; input_dummy_join(env_mode == 1 ? 1 : 0); }
    if (g_training_mode != 1 && g_training_mode != 2) { g_dummy_join = -1; routed = false; return; }
    const int d = g_training_mode == 1 ? 1 : 0, h = 1 - d;
    bool dummy[NUM_BTN] = {};
    const bool fight = g_game.stage_flag_ram && hw_read8(g_game.stage_flag_ram);
    const bool route = !fight && g_game.training_route && g_game.training_route(h);
    if (route != routed) { routed = route; wait_release = true; }
    if (wait_release) {
        bool any = false;
        for (int i = 0; i < NUM_BTN; i++) any = any || p[h][i];
        if (any) for (int i = 0; i < NUM_BTN; i++) p[h][i] = false;
        else wait_release = false;
    }
    if (route) {
        for (int i = 0; i < NUM_BTN; i++) { dummy[i] = p[h][i] && i != COIN; p[h][i] = false; }
    }
    for (int i = 0; i < NUM_BTN; i++) p[d][i] = dummy[i];
    if (g_dummy_join == 0) { join_start(d, d, 1); g_dummy_join = -1; }   // the dummy joins (join_step)
}

void input_sample_frame(void) {
    bool p[2][NUM_BTN] = {};
    bool service = false, test = false;
    if (netplay_active()) {
        // The two players' controls for this frame, as agreed with the other copy of the game (netplay.cpp
        // read this player's own a few frames ago). No Service or Test button online.
        uint16_t bits[2];
        netplay_frame_inputs(bits);
        for (int pl = 0; pl < 2; pl++)
            for (int i = 0; i < NUM_BTN; i++) p[pl][i] = (bits[pl] >> i) & 1;
    } else if (g_use_script) {
        const char* names[NUM_BTN] = {"up", "down", "left", "right", "b1", "b2", "b3", "b4", "start", "coin"};
        for (int pl = 0; pl < 2; pl++)
            for (int i = 0; i < NUM_BTN; i++) {
                char n[16];
                snprintf(n, sizeof(n), "p%d%s", pl + 1, names[i]);
                p[pl][i] = script_held(n);
            }
        if (script_held("coin1")) p[0][COIN] = true;
        if (script_held("coin2")) p[1][COIN] = true;
        service = script_held("service");
        test = script_held("test");
    }
    if (netplay_active()) {
    } else if (!g_use_script) {
        fe_read_host(p, &service, &test);
    } else {
        bool hp[2][NUM_BTN] = {}, hs = false, ht = false;
        fe_read_host(hp, &hs, &ht);          // host controls are ignored, but the menu's Test-button pulse isn't
        test |= ht;
    }
    // with the mode menu, coins come from it alone (99 credits on a choice): the players' coin buttons do nothing
    if (!netplay_active() && !g_use_script && g_game.game_on_ram && g_game.credits_ram) p[0][COIN] = p[1][COIN] = false;
    if (!netplay_active()) title_menu(p);
    if (!netplay_active()) training_dummy(p);
    if (!netplay_active()) join_step();
    if (!netplay_active()) versus_rejoin_step();
    if (!netplay_active()) skip_to_select_step();
    if (!netplay_active()) scheduled_input(p);
    if (!netplay_active() && g_game.p1_drives_p2 && g_game.p1_drives_p2())   // game.h p1_drives_p2
        for (int i = UP; i <= B4; i++) p[1][i] = p[1][i] || p[0][i];
    // Opposite directions can't both be pressed on a real stick.
    for (auto& pl : p) {
        if (pl[UP] && pl[DOWN]) pl[UP] = pl[DOWN] = false;
        if (pl[LEFT] && pl[RIGHT]) pl[LEFT] = pl[RIGHT] = false;
    }
    const bool coin1 = coin_pulse(g_coin[0], p[0][COIN]);
    const bool coin2 = coin_pulse(g_coin[1], p[1][COIN]);

    auto bits = [](std::initializer_list<std::pair<bool, uint8_t>> l) {
        uint8_t v = 0xFF;
        for (auto& [on, m] : l) if (on) v &= (uint8_t)~m;
        return v;
    };
    InputFrame f;
    f.port[0] = f.port[1] = f.port[2] = f.port[3] = 0xFF;
    f.port[4] = bits({{p[0][UP], 0x01}, {p[0][DOWN], 0x02}, {p[0][LEFT], 0x04}, {p[0][RIGHT], 0x08},
                      {p[0][B1], 0x10}, {p[0][B2], 0x20}, {p[0][B3], 0x40}, {p[0][B4], 0x80}});
    f.port[5] = bits({{p[1][UP], 0x02}, {p[1][DOWN], 0x04}, {p[1][LEFT], 0x08}, {p[1][RIGHT], 0x10},
                      {p[1][B1], 0x20}, {p[1][B2], 0x40}, {p[1][B3], 0x80}});
    f.port[6] = bits({{p[1][B4], 0x01}});
    f.port[7] = bits({{service, 0x01}, {test, 0x02}, {coin1, 0x04}, {coin2, 0x08},
                      {p[0][START], 0x40}, {p[1][START], 0x80}});
    g_frame = f;
}

const InputFrame& input_current(void) { return g_frame; }

void input_print_help(void) {
    fprintf(stderr,
        "[input] Player 1: arrows + Z X C V, start 1, coin 5 | Player 2: R F D G + A S Q W, start 2, coin 6\n"
        "[input] Service 9, Test F2, Tab / Esc menu | Gamepads: stick/d-pad, LT LB A = L, RT RB B = R, Start, Back = coin,\n"
        "[input] Back + Start menu (defaults; remap in the menu's Controls page or controls.ini)\n");
}

// Save state (savestate.h): the control latches the I/O board reads, and coins still being counted.
void input_state(StateIO& io) {
    io.pod(g_frame);
    io.pod(g_coin);
}
