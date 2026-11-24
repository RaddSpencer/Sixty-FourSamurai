// Samurai Shodown 64 (MAME "sams64"): ROM layout, interrupt dispatch, and the functions N64Recomp
// can't translate (listed as "ignored" in recomp/sams64.toml). Each one mirrors the original MIPS
// code, described in the comments. Addresses are from NOTES.md, "The loaders" and "First recompile".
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
    nullptr,        // training_frame
    {0, 0},         // char_id_ram (no Moves page yet)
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
