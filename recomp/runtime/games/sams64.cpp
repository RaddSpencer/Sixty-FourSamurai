// Samurai Shodown 64 (MAME "sams64"): ROM layout, interrupt dispatch, and the functions N64Recomp
// can't translate (listed as "ignored" in recomp/sams64.toml). Each one mirrors the original MIPS
// code, described in the comments. Addresses are from NOTES.md, "The loaders" and "First recompile".
#include "sprite_art.h"
#include "../achievements.h"
#include "../frontend/frontend.h"
#include "sams_common.h"
#include "../frontend/ui.h"
#include "../input.h"
#include "../trace.h"
#include "../video.h"
#include "../frontend/hd_hook.h"
#include "../hd3d.h"
#include <cstring>

extern "C" {

// The operator settings (Test menu > GAME OPTION, and COIN/CREDIT SETTING), found by changing each in the
// Test menu and comparing the save memory (NOTES.md, "Operator settings"). The game reads them from the save
// memory itself. Left out: LANGUAGE (+2063 / +2067, set by the region's BIOS) and the coin rates.
static const GameSetting k_settings[] = {
    {"Free play", "On: Start alone begins a game, no coin needed. Off: insert a coin first, as in the arcade.",
     0x2047, 2, {"Off", "On"}, true},
    {"Difficulty", "How well the computer fights. Applies from the next fight.",
     0x2053, 4, {"Easy", "Normal", "Hard", "Hardest"}, false},
    {"Continue", "Whether you can carry on after losing.", 0x205B, 2, {"Off", "On"}, false},
    {"Rounds to win, 1 player", "The arcade's MATCH COUNT (CPU): how many rounds win a fight against the computer.",
     0x204B, 5, {"1", "2", "3", "4", "5"}, false},
    {"Rounds to win, versus", "The arcade's MATCH COUNT (VS): how many rounds win a two-player fight.",
     0x204F, 5, {"1", "2", "3", "4", "5"}, false},
    {"Violence", "The arcade's VIOLENCE level (blood and finishing effects).",
     0x2057, 3, {"Level 1", "Level 2", "Level 3"}, false},
    {"VS mode", "The arcade's COIN/CREDIT SETTING > VS MODE.", 0x203B, 2, {"Off", "On"}, false},
    {"1 coin VS", "The arcade's 1 COIN VS: what a two-player game costs.", 0x203F, 2, {"Off", "On"}, false},
    {"Credit display", "Whether the credit count is shown on screen.", 0x205F, 2, {"Off", "On"}, false},
    {"Sound in the attract demo", "Whether the demo plays sound while nobody is playing.", 0x206B, 2, {"Off", "On"}, false},
};

// "Player 2 plays as" (game.h extra_chars, g_char_pick): the bosses, through the game's own debug switches in
// the save memory (NOTES.md "SS64 debug menu"): DIP 3's COM CHARA (+2012 bits 0x18: 1 Gandara, 2 Yuga, 3 Deku)
// makes them the one-player game's opponent, and DIP 2's PLAYER2 COM (+2011 bit 0x02) gives that side to player
// 2's controls. Applied every frame while picked; cleared when the pick goes back to "As chosen" and at exit,
// so they don't stay in the save memory.
static void ss_debug_menu_request(void);   // (below, with the trigger function)
// Which Deku: the game picks the one-player opponents from a table at 0x802A4D18 by a route ([gp-0x2638],
// 0x8006A458) and the stage ([gp-0x25D0]); COM CHARA = 3 only sets stage 8, whose entry is 0D Deku (male) on
// routes 0, 2, 3 and 5 and 0E Dekuina (Deku female) on routes 1 and 4. The route is random (func_8010C490 /
// func_800D8840: func_80122BC0's table-driven random byte, mod 6), which is why either can come before Yuga.
// Picking one here holds the route at 0 or 1 while the pick stands.
static const GameExtraCharacter k_extra_chars[] = {
    {"Gandara", 0x0C}, {"Yuga", 0x0B}, {"Deku", 0x0D}, {"Dekuina", 0x0E},
};
static uint8_t* ss_nv_byte(uint32_t off) {
    uint32_t* w = hw_phys_words(0x1F800000u + (off & ~3u));
    return w ? (uint8_t*)w + ((off & 3) ^ 3) : nullptr;
}
static bool s_ss_pick_applied = false;
static void ss_pick_clear(void) {
    if (!s_ss_pick_applied) return;
    if (uint8_t* d3 = ss_nv_byte(0x2012)) *d3 = (uint8_t)(*d3 & ~0x18);
    if (uint8_t* d2 = ss_nv_byte(0x2011)) *d2 = (uint8_t)(*d2 & ~0x02);
    s_ss_pick_applied = false;
}
static void ss_frame(void) {
    const int pick = g_char_pick[1];
    if (pick <= 0 || pick > 4) { ss_pick_clear(); return; }
    static bool atexit_set = false;
    if (!atexit_set) { atexit_set = true; atexit(ss_pick_clear); }   // before the save memory is written
    uint8_t* d3 = ss_nv_byte(0x2012);
    uint8_t* d2 = ss_nv_byte(0x2011);
    if (!d3 || !d2) return;
    const int com = pick >= 3 ? 3 : pick;                 // COM CHARA: 1 Gandara, 2 Yuga, 3 the Deku stage
    *d3 = (uint8_t)((*d3 & ~0x18) | (com << 3));
    *d2 = (uint8_t)(*d2 | 0x02);                          // PLAYER2 COM flipped: player 2's controls
    if (pick >= 3) {                                      // the route that gives this Deku: 0 Deku, 1 Dekuina
        const uint32_t route = pick == 3 ? 0u : 1u;
        if (hw_read32(0x8006A458u) != route) hw_write32(0x8006A458u, route);
    }
    s_ss_pick_applied = true;
}

// --start-viewer (game.h start_viewer): the animation viewer switch on (put back off at exit, before the save
// memory is written), then a coin, Start and the select screens, into the first fight, where the viewer shows.
static void ss_viewer_off(void) { fe_viewer_set(0); }
static void ss_viewer_on(void) { fe_viewer_set(1); atexit(ss_viewer_off); }
static uint32_t ss_start_viewer(void) {
    enum { A = 4, START = 8, COIN = 9 };
    input_schedule_call(1350, ss_viewer_on);
    input_schedule_press(1360, 0, COIN, 6);
    input_schedule_press(1460, 0, START, 6);
    for (uint32_t f = 1760; f <= 2360; f += 200) input_schedule_press(f, 0, A, 6);
    return 2700;
}

// The developers' tools read player 2's buttons (the debug menu: player 2's A enters, C returns; the viewer:
// player 2's Up / Down, A, B, C ...), so with one controller they seemed dead. While the debug menu is up
// (its byte 0x8006A387) or a fight runs with the viewer switch on (save memory +2011 bit 0x80, stage flag
// 0x8000DF28), player 1's controls drive player 2 too (game.h p1_drives_p2), and the picture shows only the
// tool: the debug menu's text layer alone, the viewer's text and the 3D characters (game.h debug_view).
static bool ss_viewer_in_fight(void) {
    const uint32_t* w = hw_phys_words(0x1F802010u);
    const bool on = w && ((uint8_t*)w)[(0x2011 & 3) ^ 3] & 0x80;
    return on && hw_read8(0x8000DF28u) != 0;
}
static bool ss_p1_drives_p2(void) { return hw_read8(0x8006A387u) != 0 || ss_viewer_in_fight(); }
static int ss_debug_view(void) { return hw_read8(0x8006A387u) ? 1 : ss_viewer_in_fight() ? 2 : 0; }

// Practice options (game.h practice_frame, g_practice). Found by RAM dumps over scripted fights (NOTES.md,
// "Practice options"):
//   fight clock: word 0x8006A48C, seconds (60 at a round's start). 0x8006A7F8 is a copy.
//   select screens' timer: word 0x8006A87C, frames (about 600 per screen; also the next screens').
//   character structs: player 1 0x8003DBD0, player 2 0x8003DEA8. +0x204 health (0x10000 full); the POW gauge:
//   +0x224 its value (0x10000 = MAX), +0x228 what the bar shows (0..0xAC, follows it), +0x22C 1 while MAX,
//   +0x234 the MAX state's time (0x167 ticks when it fills; the gauge empties when it runs out).
//   health changes go through func_800E3618 (character, delta): hp <= 0 is a knockout, decided at once, so
//   holding the health up after the frame is too late: game_damage_hook keeps a protected player at 1.
static const uint32_t k_ss_char[2] = {0x8003DBD0u, 0x8003DEA8u};
static void ss_practice_dips(void);
static void ss_practice_frame(void) {
    ss_practice_dips();
    static PracticeHold clock, select;
    static PracticeMeter hp[2], pow[2];
    if (g_practice.timer) { practice_hold(clock, 0x8006A48Cu, 1); practice_hold(select, 0x8006A87Cu, 2); }
    else clock.held = select.held = INT32_MIN;
    // Only in a player's fight: from the stage flag (0x8000DF28) showing one (3, or 2 while a game is on) until a select
    // or continue screen's countdown runs or the game ends. (The flag alone won't do: it stays 0 after the fight moves
    // to another area.)
    static bool fight = false;
    static uint32_t last_select = 0;
    const uint8_t flag = hw_read8(0x8000DF28u);
    const uint32_t sel = hw_read32(0x8006A87Cu);
    // (0x8006A503: a game is on, so the attract demo's fights (flag 2) don't count; in a game the flag can read 2 too:
    // a training fight went 3, then 2 two seconds in)
    const bool game_on = hw_read8(0x8006A503u) == 1;
    if (game_on && (flag == 3 || flag == 2)) fight = true;
    else if (!game_on || (sel != last_select && sel != 0)) fight = false;
    last_select = sel;
    if (!fight) return;
    for (int p = 0; p < 2; p++) {
        const uint32_t c = k_ss_char[p];
        if (g_practice.health[p]) {
            const int32_t v = (int32_t)hw_read32(c + 0x204), n = practice_meter(hp[p], g_practice.health[p], v, 0x10000, 0x800);
            if (n != v && v > 0) hw_write32(c + 0x204, (uint32_t)n);
        }
        if (g_practice.gauge[p]) {
            const int32_t v = (int32_t)hw_read32(c + 0x224), n = practice_meter(pow[p], g_practice.gauge[p], v, 0x10000, 0x800);
            if (n != v) hw_write32(c + 0x224, (uint32_t)n);
            // The game starts MAX only from the hit that fills the gauge, so a gauge filled by the option never got
            // there (user report). Infinite: MAX on at once and its time held, so it stays on. Recover: MAX on once
            // the gauge is back to full; its time then runs out as in the game, the gauge empties and refills.
            const bool full = (int32_t)hw_read32(c + 0x224) >= 0x10000;
            if ((g_practice.gauge[p] == 1 || full) && !hw_read32(c + 0x22C)) {
                hw_write32(c + 0x224, 0x10000); hw_write32(c + 0x22C, 1); hw_write32(c + 0x234, 0x167);
            } else if (g_practice.gauge[p] == 1 && (int32_t)hw_read32(c + 0x234) < 0x100) hw_write32(c + 0x234, 0x167);
        }
    }
}
// Hit spheres and readouts: SS64's debug DIP switches are save-memory bytes +0x2010 + n - 1 (DEBUG DIP n; the debug
// menu's pages: work/ssdips.png). Checked in a fight by poking them: DIP 4 (+0x2013) bits 0x18 HIT AREA draws the
// players' collision spheres (0x10 player 1's, 0x08 player 2's, 0x18 both); DIP 5 (+0x2014) 0x04 ATTACK DATA prints, in
// red at the bottom, ATTACK CODE, LFL, SDS DAMAGE, DAMAGE, MAX HITRANGE, ATTACK RANGE, HIT DISTANCE; DIP 2 (+0x2011)
// 0x40 DISTANCE prints 2D / 3D DISTANCE and Y POSITION. (DIP 2 0x04 DEBUG INFO is the computer's AI panel; DIP 6 0x08
// PRACTICE drew a broken white band: left out.) Being save memory, the bits are cleared when the options go off and at
// exit, before the save memory is written.
static void ss_dip(uint32_t off, uint8_t mask, uint8_t bits) {
    if (uint8_t* b = ss_nv_byte(off)) if ((*b & mask) != bits) *b = (uint8_t)((*b & ~mask) | bits);
}
static void ss_dips_clear(void) { ss_dip(0x2013, 0x18, 0); ss_dip(0x2014, 0x04, 0); ss_dip(0x2011, 0x40, 0); }
static void ss_practice_dips(void) {
    static int last_hit = 0, last_read = 0;
    static const uint8_t k_hit[4] = {0, 0x10, 0x08, 0x18};
    const int h = g_practice.hitbox & 3, r = g_practice.readouts;
    static bool exit_set = false;
    if ((h || r) && !exit_set) { exit_set = true; atexit(ss_dips_clear); }
    if (h || last_hit) ss_dip(0x2013, 0x18, k_hit[h]);
    if (r || last_read) { ss_dip(0x2014, 0x04, r & 1 ? 0x04 : 0); ss_dip(0x2011, 0x40, r & 2 ? 0x40 : 0); }
    last_hit = h; last_read = r;
}
static const PracticeReadout k_readouts[] = {
    {"Attack data", "The developers' numbers for the last attack (debug switch ATTACK DATA), in red at the bottom: attack "
                    "code, damage, hit range, distance. Offline only; not kept."},
    // (Distance, bit 1, debug switch DISTANCE: taken out of the menu 2026-11-28 at the user's request.)
};

// func_800E3618, before its "hp > 0" branch (recomp/sams64.toml): v1 = the new health, a0 = the character.
void game_damage_hook(recomp_context* ctx) {
    const uint32_t c = (uint32_t)ctx->r4;
    const int p = c == k_ss_char[0] ? 0 : c == k_ss_char[1] ? 1 : -1;
    if (p >= 0 && (g_practice.health[p] || g_training_mode) && (int32_t)ctx->r3 <= 0) ctx->r3 = 1;
}

// ---------------------------------------------------------------- hidden characters as picks
// On the character select, with Start held on the highlighted character:
//   Haohmaru: A = Deku, B = Dekuina.   Shiki: A = Yuga, B = Gandara.   Hanzo: A or B = Kuroko.
// The game has a hidden pick of its own: in a two-player game, D held on the character and C on the style sets the
// player's words at 0x8005DC80 and 0x8005DC88, and as the select screens end func_80122D10 (state C7) keeps the real
// pick at +4 / +A / +E of the character struct and puts Kuroko (0C style 1) in its place; the next select screen puts the
// real pick back. These picks use the same route: the first word holds a code of ours instead of 1. All of it is
// decided from the game's own controls and kept in its RAM, so netplay and replays see the same thing.
// Inside the game Deku and Dekuina are 0D and 0E style 1 (as in the one-player opponents' table; their style 0 is Kuroko
// with an animal's model), Yuga is 0B style 0, Gandara 0C style 0 and Kuroko 0C style 1. So "Slash" and "Bust" are only
// what the select screen shows.
// The struct: +0 character, +8 style (0 Slash, 1 Bust), +C colour. Hooks: recomp/sams64.toml (named after Deku, who came
// first); NOTES.md "Deku", "Yuga, Gandara and Kuroko".
static const uint32_t k_ss_hidden = 0x8005DC80u, k_ss_hidden2 = 0x8005DC88u;
struct SsPick { uint8_t code, id, style, face, shown; uint16_t buttons; int8_t list; bool boss; const char* art; };   // art: Haohmaru's two only (ss_sprite_picture)
static const SsPick k_ss_picks[] = {   // code in the word, character, style; on the grid: character, style shown, buttons
    {0x0D, 0x0D, 1, 0x00, 0, 0x10, 0x1C, false, "deku.png"},
    {0x0E, 0x0E, 1, 0x00, 1, 0x20, 0x1D, false, "dekuina.png"},
    {0x0B, 0x0B, 0, 0x09, 0, 0x10, 0x1E, true, nullptr},
    {0x10, 0x0C, 0, 0x09, 1, 0x20, 0x1F, true, nullptr},
    {0x11, 0x0C, 1, 0x05, 0, 0x30, 0x1B, false, nullptr},
};
static const SsPick* ss_pick_code(uint32_t code) {
    for (const SsPick& k : k_ss_picks) if (k.code == code) return &k;
    return nullptr;
}
static const SsPick* ss_pick_of(uint32_t player) { return player < 2 ? ss_pick_code(hw_read32(k_ss_hidden + 4 * player)) : nullptr; }
static bool ss_pick_face(uint32_t face) { for (const SsPick& k : k_ss_picks) if (k.face == face) return true; return false; }
// The game's boss rules know 0D / 0E by number: Deku can't lose a match by rounds (only in the 一閃の極み duel), gets
// MAX at low health in any round, loses draws, and his opponent has a third win box. Fine for the computer's Deku; a
// picked one plays by the ordinary rules: where those rules read the character, the hooks below give them Haohmaru.
int ss_deku_plain(uint64_t s) {
    const uint32_t a = (uint32_t)s, p = a == 0x8003DBD0u ? 0 : a == 0x8003DEA8u ? 1 : 2;
    const SsPick* k = ss_pick_of(p);
    return k && hw_read16(a) == k->id && (hw_read16(a + 0x50) & 1);
}
void ss_deku_boxes_hook(recomp_context* ctx) {             // the win boxes: r19 the side's struct offset, r3 / r4 both sub ids
    const uint32_t own = 0x8003DBD0u + (uint32_t)ctx->r19, other = own == 0x8003DBD0u ? 0x8003DEA8u : 0x8003DBD0u;
    if (ss_deku_plain(own)) ctx->r3 = 0;
    if (ss_deku_plain(other)) ctx->r4 = 0;
}
static uint32_t ss_select_player(recomp_context* ctx, gpr obj) { return (uint32_t)MEM_W(0x10, obj); }
static uint16_t ss_pad(uint32_t p, int32_t off) {           // +A0 held, +A2 just pressed: A 10, B 20, C 40, D 80, Start 100
    return (uint16_t)MEM_HU(off + 10 * (int32_t)p, (gpr)(int32_t)hw_read32(0x8006DA40u));
}
// func_80124954, choosing: r2 = the "A pressed" test's result (1 or -1). B confirms too, on these characters with Start held.
void ss_deku_confirm_hook(recomp_context* ctx) {
    const uint32_t p = ss_select_player(ctx, ctx->r16);
    if (p > 1 || !ss_pick_face(hw_read32(0x8006A860u + 4 * p))) return;
    if ((ss_pad(p, 0xA0) & 0x100) && (ss_pad(p, 0xA2) & 0x20)) ctx->r2 = 1;
}
// func_80124954, the character confirmed (0x8006A860[player] = highlighted character, 0x8006A838 = random pick).
void ss_deku_pick_hook(recomp_context* ctx) {
    const uint32_t p = ss_select_player(ctx, ctx->r16);
    if (p > 1) return;
    if (ss_pick_of(p)) { hw_write32(k_ss_hidden + 4 * p, 0); hw_write32(k_ss_hidden2 + 4 * p, 0); }   // an earlier pick
    if (hw_read32(0x8006A838u + 4 * p) != 0) return;
    const uint32_t face = hw_read32(0x8006A860u + 4 * p);
    const uint16_t held = ss_pad(p, 0xA0);
    if (!(held & 0x100)) return;                           // Start, and A or B (both held: the first in the list)
    for (const SsPick& k : k_ss_picks)
        if (k.face == face && (held & k.buttons)) {
            hw_write32(k_ss_hidden + 4 * p, k.code);
            hw_write32(k_ss_hidden2 + 4 * p, 1);
            return;
        }
}
// func_80125B6C, the style step: chosen already (r2 = the "A or B pressed" test's result, 1 or -1).
void ss_deku_style_hook(recomp_context* ctx) {
    const uint32_t p = ss_select_player(ctx, ctx->r17);
    if (const SsPick* k = ss_pick_of(p)) { hw_write32(0x8006A898u + 4 * p, k->shown); ctx->r2 = 1; }
}
void ss_deku_beginner_hook(recomp_context* ctx) {          // Start held here means beginner mode: not for these
    if (ss_pick_of(ss_select_player(ctx, ctx->r17))) ctx->r2 = 0;
}
void ss_deku_colour_hook(recomp_context* ctx) {            // A picks the side's own colour, B the other: the side's own
    if (ss_pick_of(ss_select_player(ctx, ctx->r17))) ctx->r3 = 0x10;
}
// func_80122D10, state C7: r16 the player, r5 the character (0C) and r4 the style (1) about to be stored.
void ss_deku_swap_hook(recomp_context* ctx) {
    const SsPick* k = ss_pick_of((uint32_t)ctx->r16);      // (set for each side: the game's constants are outside its loop)
    ctx->r5 = k ? k->id : 0x0C;
    ctx->r4 = k ? k->style : 1;
}
// Its two compares with 0C: both sides the same hidden character (different colours), and which sides to load.
void ss_deku_same_hook(recomp_context* ctx) { if (ctx->r3 >= 0x0B && ctx->r3 <= 0x0E) ctx->r2 = ctx->r3; }
void ss_deku_load_hook(recomp_context* ctx) {
    ctx->r19 = 0x0C;
    if (const SsPick* k = ss_pick_of((uint32_t)ctx->r16)) if (ctx->r2 == k->id) ctx->r19 = k->id;
}
// func_800E237C (struct a0, character a1) sets a character up. State C7 calls it with a constant 0C. The style step
// calls it with the real pick, for the 3D figure that takes the portrait's place: there too it is the hidden one
// (0x8006A840[player]: style picked), and ss_deku_restore_hook puts the real pick back before state C7 keeps it.
void ss_deku_init_hook(recomp_context* ctx) {
    for (uint32_t p = 0; p < 2; p++) {
        if ((uint32_t)ctx->r4 != k_ss_char[p]) continue;
        const SsPick* k = ss_pick_of(p);
        if (!k) return;
        if (ctx->r5 == 0x0C) ctx->r5 = k->id;
        else if (ctx->r5 == k->face && hw_read32(0x8006A868u + 4 * p) && hw_read8(0x8006A503u) == 1) { ctx->r5 = k->id; MEM_H(8, ctx->r4) = k->style; }
    }
}
// func_80122D10, the stage map's turn: it has just copied the shown style (0x8006A898) into both structs and is about
// to load the figures' palettes: they go by the real style.
void ss_deku_map_hook(recomp_context* ctx) {
    for (uint32_t p = 0; p < 2; p++) {
        const SsPick* k = ss_pick_of(p);
        const gpr s = (gpr)(int32_t)k_ss_char[p];
        if (k && MEM_HU(0, s) == k->id) MEM_H(8, s) = k->style;
    }
}
void ss_deku_restore_hook(recomp_context* ctx) {           // func_80122D10, state C7, before its loop over both sides
    for (uint32_t p = 0; p < 2; p++) {
        const SsPick* k = ss_pick_of(p);
        const gpr s = (gpr)(int32_t)k_ss_char[p];
        if (!k || MEM_HU(0, s) != k->id) continue;
        MEM_H(0, s) = k->face;
        MEM_H(8, s) = (int16_t)hw_read32(0x8006A898u + 4 * p);
    }
}

// func_801176C4 (r17 = 1 or -1 by now, r16 the struct) has put the style step's 3D figure in its place and is about to start
// its pose (r5). Yuga and Gandara are too big for the spot, so they stand further back, and Gandara has no such pose: his
// fighting stance instead.
void ss_deku_place_hook(recomp_context* ctx) {
    const uint32_t p = (uint32_t)ctx->r16 == k_ss_char[1];
    const SsPick* k = ss_pick_of(p);
    if (!k || !k->boss || hw_read8(0x8006A503u) != 1) return;
    const bool yuga = k->id == 0x0B;
    union { float f; int32_t i; } v[3] = {{yuga ? -230.0f : -330.0f}, {yuga ? -140.0f : -230.0f}, {yuga ? -500.0f : -900.0f}};
    if (p) v[0].f = -v[0].f - 40.0f;                          // (player 2's spot is nearer the middle)
    const gpr pos = MEM_W(0xAC, ctx->r16);
    for (int i = 0; i < 3; i++) MEM_W(4 * i, pos) = v[i].i;
    if (!yuga) ctx->r5 = 0;
}
void ss_deku_place2_hook(recomp_context* ctx) {            // func_80117854 puts it there again (r16 = player * 2D8)
    const gpr s = ctx->r16;
    ctx->r16 = (gpr)(int32_t)(k_ss_char[0] + (uint32_t)s);
    ss_deku_place_hook(ctx);                               // (r5 is free there)
    ctx->r16 = s;
}

// Later select screens (a versus winner staying on, the next one-player opponent, a continue). As they start (state 0)
// or between one-player fights (state 6E), func_80122D10 gives a human side its kept pick back and clears the words.
// But a fight's start has overwritten the kept pick (+4) with the hidden one, which has no portrait: garbage on the screen.
// So: before its loop, the kept pick is the grid's character again, with ours noted in the high byte of the kept style; after it,
// the words are set again, so who stays on stays Deku. A new pick (ss_deku_pick_hook) or a computer side clears them.
void ss_deku_keep_hook(recomp_context* ctx) {
    for (uint32_t p = 0; p < 2; p++) {
        const SsPick* k = ss_pick_of(p);
        const gpr s = (gpr)(int32_t)k_ss_char[p];
        if (!k || !(MEM_HU(0x50, s) & 1)) continue;
        MEM_H(4, s) = k->face;
        MEM_H(0xA, s) = (int16_t)(k->code << 8 | k->shown);
    }
}
void ss_deku_kept_hook(recomp_context* ctx) {
    for (uint32_t p = 0; p < 2; p++) {
        const gpr s = (gpr)(int32_t)k_ss_char[p];
        const SsPick* k = ss_pick_code(MEM_HU(0xA, s) >> 8);
        if (!k) continue;
        MEM_H(0xA, s) = k->shown;
        MEM_H(8, s) = k->shown;
        hw_write32(k_ss_hidden + 4 * p, k->code);
        hw_write32(k_ss_hidden2 + 4 * p, 1);
    }
}
// The select screens' drawn portrait and name (game.h sprite_picture): Haohmaru's are sprites 0C074 (16x16 tiles, with
// 0C174, 16x3, below it; palette 0B player 1, 0C player 2) and 1AAB2 (4x8, player 1's at the left). For these picks:
// portraits\deku.png / dekuina.png beside the exe (256x304; not part of the project: without them Haohmaru's portrait
// stays), and the names of the game's own victory card for them: two of 5x12 tiles, only the last 5 rows different.
#define SS_DEKU_NAME 0x1E7AC, 0x1E7AD, 0x18000, 0x18000, 0x18000,  0x1E7AE, 0x1E7AF, 0x1E7B0, 0x1E7B1, 0x18000, \
                     0x1E7B2, 0x1E7B3, 0x1E7B4, 0x1E7B5, 0x1E7B6,  0x1E7B7, 0x1E7B8, 0x1E7B9, 0x1E7BA, 0x18000, \
                     0x1E7BB, 0x1E7BC, 0x1E7BD, 0x1E7BE, 0x1E7BF,  0x1E7C0, 0x1E7C1, 0x1E7C2, 0x1E7C3, 0x1E7C4, \
                     0x1E7C5, 0x1E7C6, 0x1E7C7, 0x1E7C8, 0x1E7C9
static const uint32_t k_deku_name[2][60] = {
    {SS_DEKU_NAME,  0x18000, 0x1E7CA, 0x1E7CB, 0x1E7CC, 0x18000,  0x18000, 0x1E7CD, 0x1E7CE, 0x1E7CF, 0x18000,
     0x1E7D0, 0x1E7D1, 0x1E7D2, 0x1E7D3, 0x18000,  0x1E7D4, 0x1E7D5, 0x1E7D6, 0x1E7D7, 0x18000,  0x18000, 0x1E7D8, 0x1E7D9, 0x18000, 0x18000},
    {SS_DEKU_NAME,  0x18000, 0x1E79B, 0x1E79C, 0x1E79D, 0x18000,  0x18000, 0x1E79E, 0x1E79F, 0x1E7A0, 0x1E7A1,
     0x18000, 0x1E7A2, 0x1E7A3, 0x1E7A4, 0x1E7A5,  0x18000, 0x1E7A6, 0x1E7A7, 0x1E7A8, 0x1E7A9,  0x18000, 0x18000, 0x1E7AA, 0x1E7AB, 0x18000},
};
// The portraits' folder: portraits next to the exe, or art_folder in sams64.ini.
static std::string ss_art_dir(void) { return fe_download_folder("art_folder", fe_file_path("portraits")) + "\\"; }
static const SpritePicture* ss_sprite_picture(uint32_t tile, int cols, int rows, int x, uint32_t pal) {
    static SpritePicture face[2], name[2];
    static const SpritePicture none;
    static int face_ok[2] = {-1, -1}, name_ok[2] = {-1, -1};
    if (tile != 0x0C074 && tile != 0x0C174 && tile != 0x1AAB2) return nullptr;
    const uint32_t p = tile == 0x1AAB2 ? (x >= 200 || x < -256) : pal == 0x0C;    // (x wraps while a name slides in)
    const SsPick* k = ss_pick_of(p);
    if (!k || k->face != 0 || hw_read8(0x8006A503u) != 1) return nullptr;
    const int i = k->id == 0x0E;
    if (tile == 0x1AAB2 && cols == 4 && rows == 8) {
        if (name_ok[i] < 0) name_ok[i] = sprite_art_tiles(k_deku_name[i], 5, 12, name[i]);
        return name_ok[i] ? &name[i] : nullptr;
    }
    if (face_ok[i] < 0) face_ok[i] = sprite_art_load((ss_art_dir() + k->art).c_str(), 256, 304, face[i]);
    if (!face_ok[i]) return nullptr;
    if (tile == 0x0C074 && cols == 16 && rows == 16) return &face[i];
    return tile == 0x0C174 && cols == 16 && rows == 3 ? &none : nullptr;
}

// The Moves page: the list has two sections per character, id * 2 + style (0 Slash, 1 Bust), for 00-0A; 1A / 1B are
// Kuroko (0C style 1), 1C Deku, 1D Dekuina, 1E Yuga, 1F Gandara. Between a pick and the fight the struct still holds
// the grid's character, so the pick itself is asked first.
static int ss_movelist_id(int player) {
    const uint32_t s = k_ss_char[player & 1], c = hw_read16(s), style = hw_read16(s + 8) & 1;
    if (const SsPick* k = (hw_read16(s + 0x50) & 1) ? ss_pick_of(player & 1) : nullptr) return k->list;
    if (c <= 0x0A) return (int)(c * 2 + style);
    if (c == 0x0B) return 0x1E;
    if (c == 0x0C) return style ? 0x1B : 0x1F;
    return style && (c == 0x0D || c == 0x0E) ? (c == 0x0E ? 0x1D : 0x1C) : -1;
}

// Achievements (achievements.h; NOTES.md "Achievements"). The human's struct has flag bit 0, the computer's bit 1. The
// stage index 0x8006A4C0 counts the one-player game's fights won: it goes up in the frame the last round is won, and is
// 10 once Yuga is beaten. Gandara (0C) steps in between rounds (func_800D6C0C) and the fight then counts as his.
static const AchCharacter k_ach_chars[] = {
    {"haohmaru", "Haohmaru"}, {"nakoruru", "Nakoruru"}, {"genjuro", "Kibagami Genjuro"}, {"ukyo", "Tachibana Ukyo"},
    {"galford", "Galford"}, {"hanzo", "Hattori Hanzo"}, {"kazuki", "Kazama Kazuki"}, {"sogetsu", "Kazama Sogetsu"},
    {"hanma", "Yagyu Hanma"}, {"shiki", "Shiki"}, {"rimururu", "Rimururu"}, {"deku", "Deku"}, {"dekuina", "Dekuina"},
};
static bool ss_ach_match(AchMatch* m) {
    if (hw_read8(0x8006A503u) != 1) return false;
    const uint16_t f0 = hw_read16(k_ss_char[0] + 0x50) & 3, f1 = hw_read16(k_ss_char[1] + 0x50) & 3;
    if (!((f0 == 1 && f1 == 2) || (f0 == 2 && f1 == 1))) return false;
    const int h = f0 == 1 ? 0 : 1;
    const uint32_t me = k_ss_char[h], cpu = k_ss_char[1 - h];
    const uint32_t c = ss_pick_of(h) ? ss_pick_of(h)->id : hw_read16(me);
    m->human = h;
    m->character = c <= 0x0A ? (int)c : c == 0x0D ? 11 : c == 0x0E ? 12 : -1;
    m->opponent = hw_read16(cpu);
    m->rounds[0] = hw_read16(me + 0x12);
    m->rounds[1] = hw_read16(cpu + 0x12);
    m->health = (int32_t)hw_read32(me + 0x204);
    m->match = hw_read32(0x8006A4C0u);
    m->last_match = 10;
    return true;
}
static bool ss_ach_dev_tools(void) {
    if (hw_read8(0x8006A387u)) return true;                  // the debug menu is up
    for (uint32_t p = 0; p < 2; p++) if (const SsPick* k = ss_pick_of(p)) if (k->boss) return true;   // Yuga, Gandara
    for (uint32_t o = 0x2010; o < 0x2018; o++) if (const uint8_t* d = ss_nv_byte((uint16_t)o)) if (*d) return true;
    return false;
}

// ---------------------------------------------------------------- training mode and the title-screen mode menu
// (as Warriors Rage's: NOTES.md "Training mode", "Title-screen mode menu"; SS64's addresses from RAM dumps over
// scripted attract, one- and two-player games, NOTES.md "SS64: training mode and the mode menu".)
//   0x8006A503: 1 while a game is played (also on the continue screen), 0 in the attract mode (demo fights too).
//   0x8006A403: the credits (shared by both slots).
//   select screen: 0x8006A86B / 0x8006A86F player 1 / 2 has picked a character; 0x8006A843 / 0x8006A847 its Slash /
//   Bust style; words 0x8006A874 / 0x8006A878 are 0xFFFFFFFF while that player is on the select screen.
// The stage map's turn: from both styles being picked (both flags rising) until the fight starts (stage flag 2 or 3).
// (Its screen id 0x8006A813 is 6, or 9 with the stage's preview card up, as in the English version: not used.)
static bool s_ss_stage_pick = false;
static void ss_stage_pick_frame(void) {
    static bool both_before = true;
    const bool both = hw_read8(0x8006A843u) && hw_read8(0x8006A847u);
    if (both && !both_before) s_ss_stage_pick = true;
    const uint8_t flag = hw_read8(0x8000DF28u);
    if (flag == 2 || flag == 3 || hw_read8(0x8006A503u) != 1) s_ss_stage_pick = false;
    both_before = both;
}
static bool ss_training_route(int player) {
    const uint32_t h = (uint32_t)(player & 1) * 4, d = (uint32_t)(1 - (player & 1)) * 4;
    if (hw_read8(0x8006A86Bu + h) && !hw_read8(0x8006A86Bu + d)) return true;
    if (hw_read8(0x8006A86Bu + h) && hw_read8(0x8006A86Bu + d) && hw_read8(0x8006A843u + h) && !hw_read8(0x8006A843u + d))
        return true;
    // then the stage map, where player 2 picks (in versus): with the dummy as player 2, the player's controls pick it
    // (s_ss_stage_pick, kept by ss_training_frame)
    if (player == 0 && s_ss_stage_pick) return true;
    return false;
}
static bool ss_versus_select_ready(void) { return hw_read32(0x8006A874u) == 0xFFFFFFFFu && hw_read32(0x8006A878u) == 0xFFFFFFFFu; }
// INSERT COIN: sprite 0x18CE8, 13 x 1 tiles (top of the screen for an empty side, and the attract mode).
static bool ss_hide_sprite(uint32_t tile, int cols, int rows) { return tile == 0x18CE8 && cols == 13 && rows == 1; }
// The menu's lettering: the yellow-to-red capitals of the prompts (13-tile strips from 0x18C9A; D, G and V are made
// from O, C and U by game_font.cpp).
static const FontStrip k_font_strips[] = {
    {0x18C9A, 13, "PRESS 2P BUTTON", 0}, {0x18CA7, 13, "PRESS 1P OR 2P BUTTON", 0}, {0x18CB4, 13, "PLEASE WAIT", 0},
    {0x18CC1, 13, "MORE COIN PLEASE", 0}, {0x18CDB, 13, "PRESS 1P BUTTON", 0}, {0x18CE8, 13, "INSERT COIN", 0},
};
// The credit count is hidden (the mode menu gives 99 credits; coins do nothing): the game's four formats for it
// ("CREDIT  % 2u+% 2u/% 2u" ... "CREDITS % 2u     ", 0x80291028 / 40 / 58 / 70) are blanked to spaces in RAM.
static void ss_hide_credits(void) {
    if (g_video_cfg.headless) return;               // picture only: headless runs (tests, fingerprints) keep RAM as it was
    static const uint32_t k_fmt[] = {0x80291028u, 0x80291040u, 0x80291058u, 0x80291070u};
    for (uint32_t a : k_fmt)
        for (uint32_t i = 0; i < 0x18; i++) {
            const uint8_t c = hw_read8(a + i);
            if (!c) break;
            if (c != ' ') hw_write8(a + i, ' ');
        }
}
// game.h training_frame: the dummy is player 2 (mode 1) or player 1 (mode 2). In a player's fight the player's health
// stays full and the dummy's goes down, never below 1 (game_damage_hook), and 2.5 s after the last hit fills up again
// within a second; the clock and the select screens' timer stand still.
static void ss_training_frame(int mode) {
    ss_hide_credits();
    ss_stage_pick_frame();
    static PracticeHold clock, select;
    static PracticeMeter dummy_hp;
    if (!mode) { clock.held = select.held = INT32_MIN; return; }
    practice_hold(select, 0x8006A87Cu, 2);
    static bool fight = false;
    static uint32_t last_select = 0;
    const uint8_t flag = hw_read8(0x8000DF28u);
    const uint32_t sel = hw_read32(0x8006A87Cu);
    // (0x8006A503: a game is on, so the attract demo's fights (flag 2) don't count; in a game the flag can read 2 too:
    // a training fight went 3, then 2 two seconds in)
    const bool game_on = hw_read8(0x8006A503u) == 1;
    if (game_on && (flag == 3 || flag == 2)) fight = true;
    else if (!game_on || (sel != last_select && sel != 0)) fight = false;
    last_select = sel;
    if (!fight) return;
    practice_hold(clock, 0x8006A48Cu, 1);
    const int dummy = mode == 1 ? 1 : 0;
    for (int p = 0; p < 2; p++) {
        const uint32_t c = k_ss_char[p];
        const int32_t hp = (int32_t)hw_read32(c + 0x204);
        if (hp <= 0) continue;
        if (p != dummy) { if (hp < 0x10000) hw_write32(c + 0x204, 0x10000u); continue; }
        const int32_t n = practice_meter(dummy_hp, 2, hp, 0x10000, 0x10000 / 60 + 1, 150);
        if (n != hp) hw_write32(c + 0x204, (uint32_t)n);
    }
}
// Clean screenshots (game.h dev_text_layers): the debug menu's and the viewer's text are tilemap 0.
static int ss_dev_text(void) { return ss_debug_view() ? 1 : 0; }

// Region layouts from MAME's ROM_START( sams64 ).
// Flat screens shown wide in widescreen (game.h WideScreen): the character select's Yuga picture (layer 3);
// its two scrolling panoramas (layers 1, 2) wrap and fill the margins by themselves.
// The Issen's ink pictures: layer 3 is a plain sheet of white paper (the same for every character; later in the
// Issen it is emptied: 0x9C1BDA7F8C872325 is an empty layer's hash, not usable), layer 2 the victim's picture on
// paper (any content: one per character), both 512 wide, so their
// margins carry the paper's edge instead of the empty map beyond it (black at the sides). Layer 1, the attacker's
// picture (752 wide, transparent at the left), slides in over them and keeps its own map.
static const WideScreen k_wide_screens[] = {
    {3, 0x59942C27BE67F22Dull, 64, true},
    {3, 0x80A5AA386403B125ull, 16, true, 1},
    {2, 0, 8, false, 1},
};

// [character + 0xAC] points at a fighter's position in his model object; 0x3C before it is the model's 3x4 matrix (rows =
// his front, up and side in the world), made from his angles, whatever the pose. The hardware's camera has the view's rotation.
static bool ss_fighter_axes(int p, const float* camera, float* rows) {
    const uint32_t pos = hw_read32(k_ss_char[p] + 0xAC);
    if (pos < 0x8000003Cu || pos >= 0x80800000u || (pos & 3)) return false;
    return axes_to_view(pos - 0x3C, camera, 4, rows);
}

// The hardware's camera only turns; its place, which the game takes off every position itself, is at 0x8001CE00.
static bool ss_view_camera(const float* camera, float* view, float* eye) {
    for (int i = 0; i < 3; i++) {
        for (int c = 0; c < 3; c++) view[3 * i + c] = camera[4 * i + c];
        const uint32_t w = hw_read32(0x8001CE00u + 4 * i); memcpy(&eye[i], &w, 4);
        if (!(eye[i] > -1e5f && eye[i] < 1e5f)) return false;
    }
    return true;
}

const GameInfo g_game = {
    "sams64", "Samurai Shodown 64", "sams64",
    {{"002-pro1a.81", 0x0000002}, {"002-pro2a.82", 0x0000000}, {"002-pro3a.83", 0x0800002}, {"002-pro4a.84", 0x0800000}},
    0x2000000,
    {{"002-sc01a.41", 0x0000000}, {"002-sc02a.42", 0x0000001}, {"002-sc05a.45", 0x0800000}, {"002-sc06a.46", 0x0800001},
     {"002-sc03a.43", 0x1000000}, {"002-sc04a.44", 0x1000001}, {"002-sc07a.47", 0x1800000}, {"002-sc08a.48", 0x1800001}},
    0x2000000,
    {{"002-sp01a.53", 0x0000000}, {"002-sp02a.54", 0x0000001}, {"002-sp03a.55", 0x0000002}, {"002-sp04a.56", 0x0000003},
     {"002-sp05a.57", 0x1000000}, {"002-sp06a.58", 0x1000001}, {"002-sp07a.59", 0x1000002}, {"002-sp08a.60", 0x1000003}},
    // textures0: MAME lists the same four chips (same CRCs) under four sets of names (.1-.4, .5-.8,
    // .9-.12, .13-.16); a zip keeps one copy, the .13-.16 names.
    {{"002-tx01a.13", 0x0000000}, {"002-tx02a.14", 0x0400000}, {"002-tx03a.15", 0x0800000}, {"002-tx04a.16", 0x0c00000}},
    0x1800000,
    {{"002-vt01a.17", 0x0000000}, {"002-vt02a.18", 0x0000002}, {"002-vt03a.19", 0x0000004},
     {"002-vt04a.20", 0x0c00000}, {"002-vt05a.21", 0x0c00002}, {"002-vt06a.22", 0x0c00004}},
    {{"002-sd01a.77", 0x0000000}, {"002-sd02a.78", 0x0400000}, {"002-sd03a.79", 0x0800000}},
    false,
    // Stage scenes: 0 on the title, select, continue and warning screens; 3 in a player's fight, 2 in the
    // demo and tutorial, 5 at a round's end (and 0 for 6 frames between rounds). NOTES.md, "Widescreen".
    0x8000DF28,
    k_settings, (int)(sizeof k_settings / sizeof k_settings[0]),
    0,              // debug_menu_ram: SS64's is opened through its trigger (debug_menu_request)
    0,              // stage_flag_settle
    nullptr,        // setting_written
    ss_training_frame,
    {0, 0},         // char_id_ram (ss_movelist_id instead)
    nullptr,        // remap_song
    nullptr,        // keep_music
    nullptr,        // character_of
    k_extra_chars, (int)(sizeof k_extra_chars / sizeof k_extra_chars[0]),
    2,              // only player 2: the boss replaces the one-player game's opponent
    "Makes the one-player game's opponent this boss, on its stage, played with player 2's controls (the game's own "
    "debug switches COM CHARA and PLAYER2 COM). Start a one-player game as usual. Not kept after quitting.",
    ss_debug_menu_request, 1, 6 /* player 2's C */, 0x8006A387,
    0x2011, 0x80,   // the animation viewer: debug DIP 2's SEQ TOOL
    ss_frame,
    1350,           // start-up over: BIOS tests and warning, just before "PRESENTED BY"
    ss_start_viewer,
    ss_p1_drives_p2,
    ss_debug_view,
    150,            // stage_flag_off: stay wide through the ~100-frame zeros of the flag while the camera turns
    k_wide_screens, (int)(sizeof k_wide_screens / sizeof k_wide_screens[0]),
    ss_dev_text,
    ss_practice_frame,
    true,                       // practice_extras: hit spheres and readouts (debug switches)
    false,                      // viewer_options
    nullptr,                    // skip_3d_block
    {"Off", "Player 1", "Player 2", "Both"},
    "The developers' collision display in fights (debug switch HIT AREA): the chosen player's spheres. Offline only; "
    "not kept.",
    k_readouts, (int)(sizeof k_readouts / sizeof k_readouts[0]),
    nullptr,                    // frame_data
    ss_training_route,
    k_font_strips, (int)(sizeof k_font_strips / sizeof k_font_strips[0]),
    0x8006A503u, 0x8006A403u, 0,   // game_on_ram, credits_ram, credits_split_ram (shared)
    ss_hide_sprite,
    ss_versus_select_ready,
    false,                      // fights_60fps
    false,                      // mirror_left
    0,                          // game_on2_ram
    ss_sprite_picture,
    ss_movelist_id,
    ss_ach_match, "ss64", k_ach_chars, (int)(sizeof k_ach_chars / sizeof k_ach_chars[0]), 0x0C, ss_ach_dev_tools,
    ss_fighter_axes, ss_view_camera,
};

// The engine's shared pieces are in sams_common.h; these map SS64's addresses onto them.
void game_irq_dispatch(uint8_t* rdram, recomp_context* ctx) { sams_irq_dispatch(rdram, ctx); }

// Start of func_800C1014, the view setter: saves the edges at 0x8000DF74/78 and builds the projection
// window (func_800C2D08: [gp+0xF24] + 0x4050..0x4056) and a 2D offset (func_800C13E4) from them.
float game_view_widen(void) { return s_view_widen; }
void game_view_hook(recomp_context* ctx) { sams_view_hook(ctx); }

// End of func_800C6F08 (hook before its return, recomp/sams64.toml): it stores, every frame, the screen bounds
// the game culls stage pieces against (func_800CD1CC -> func_800C709C projects each piece's box and drops it
// when it falls outside x [gp+0xF50]+0x15C .. +0x160, from the view edges at 0x8000DF74 / DF5C). In widescreen
// they are widened by the picture's extra width (hd3d_wide_factor: 1 in 4:3, so nothing changes), so the
// ground and the stage objects in the margins are drawn. Only these bounds change: the camera, the projection
// and the game are as the arcade has them. NOTES.md, "Culling in widescreen".
void game_cull_hook(recomp_context* ctx) {
    video_stage_drawn();                          // a stage is on screen this frame (widescreen, video.cpp)
    static const char* force = getenv("SAMS_CULL_WIDEN");   // tests (headless has no widescreen): a factor
    const float k = force ? (float)atof(force) : hd3d_wide_factor();
    if (!(k > 1.001f)) return;
    const gpr base = ctx->r2;                     // v0 = [gp+0xF50]
    for (int off = 0x15C; off <= 0x160; off += 4) {
        uint32_t bits = (uint32_t)MEM_W(off, base);
        float f; memcpy(&f, &bits, 4);
        f *= k;
        memcpy(&bits, &f, 4);
        MEM_W(off, base) = (int32_t)bits;
    }
}

// 80000800: the exception handler (crash screen at 0x800C0840 for a real exception).
void func_80000800(uint8_t* rdram, recomp_context* ctx) { (void)rdram; sams_exception_entered("func_80000800", ctx); }

// 800C9F90: TLB write.
void func_800C9F90(uint8_t* rdram, recomp_context* ctx) { (void)rdram; sams_tlb_write(ctx); }

// 800CA018, 800CA03C, 800CA124: set the cache mode in Config (some also invalidate cache lines).
// 800CA09C, 800CA0E0: write back / invalidate cache lines. The recomp has no caches: nothing to do.
void func_800CA018(uint8_t* rdram, recomp_context* ctx) { (void)rdram; (void)ctx; }
void func_800CA03C(uint8_t* rdram, recomp_context* ctx) { (void)rdram; (void)ctx; }
void func_800CA09C(uint8_t* rdram, recomp_context* ctx) { (void)rdram; (void)ctx; }
void func_800CA0E0(uint8_t* rdram, recomp_context* ctx) { (void)rdram; (void)ctx; }
void func_800CA124(uint8_t* rdram, recomp_context* ctx) { (void)rdram; (void)ctx; }

// 800D0B50: the developers' trigger for their debug menu (the same as Warriors Rage's, NOTES.md "SS64 debug
// menu"). Built for the developers' board it returned 1 when a button combination was held, with [gp-0x2698]
// = 0 (the SYSTEM MENU) or 1 (the Test menu); the release build skips that with a constant, and only sets
// [gp-0x2698] = 1 when [gp-0x27B0] (the Test switch request) is set, returning 0. The caller (0x800D0600) opens
// debug mode when this returns 1 or [gp-0x27B0] is set. This version does the same, and can also return 1
// once with [gp-0x2698] = 0: the SYSTEM MENU, as the developers' combination did (sams64_debug_menu_request).
static bool s_ss_debug_request = false;
static void ss_debug_menu_request(void) { s_ss_debug_request = true; }
void func_800D0B50(uint8_t* rdram, recomp_context* ctx) {
    TRACE_ENTRY()                                               // as the generated version: time and interrupts
    const gpr gp = (gpr)(int32_t)0x8006CA90;
    static const char* at = getenv("SAMS_DEBUG_AT");          // tests: request it at that frame
    if (at && hw_frame_number() == (uint32_t)atoi(at)) s_ss_debug_request = true;
    if (s_ss_debug_request) {
        s_ss_debug_request = false;
        MEM_W(-0x2698, gp) = 0;
        ctx->r5 = 1;
        HW_LABEL_TICK()
        ctx->r2 = 1;
        TRACE_RETURN()
        return;
    }
    // the release path, with the generated code's time points (labels 800D0BB8, 800D0BCC; return)
    ctx->r5 = 0;
    HW_LABEL_TICK()
    if (MEM_HU(-0x27B0, gp)) MEM_W(-0x2698, gp) = 1;
    HW_LABEL_TICK()
    ctx->r2 = 0;
    TRACE_RETURN()
}

} // extern "C"
