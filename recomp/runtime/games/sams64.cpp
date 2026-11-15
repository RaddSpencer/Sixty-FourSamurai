// Samurai Shodown 64 (MAME "sams64"): ROM layout, interrupt dispatch, and the functions N64Recomp
// can't translate (listed as "ignored" in recomp/sams64.toml). Each one mirrors the original MIPS
// code, described in the comments. Addresses are from NOTES.md, "The loaders" and "First recompile".
#include "sams_common.h"
#include "../video.h"
#include "../frontend/hd_hook.h"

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

// Region layouts from MAME's ROM_START( sams64 ).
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
};

// The engine's shared pieces are in sams_common.h; these map SS64's addresses onto them.
void game_irq_dispatch(uint8_t* rdram, recomp_context* ctx) { sams_irq_dispatch(rdram, ctx); }

// Start of func_800C1014, the view setter: saves the edges at 0x8000DF74/78 and builds the projection
// window (func_800C2D08: [gp+0xF24] + 0x4050..0x4056) and a 2D offset (func_800C13E4) from them.
float game_view_widen(void) { return s_view_widen; }
void game_view_hook(recomp_context* ctx) { sams_view_hook(ctx); }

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

} // extern "C"
