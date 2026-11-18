// Samurai Shodown 64: Warriors Rage (MAME "sams64_2"): ROM layout and the functions N64Recomp can't
// translate (listed as "ignored" in recomp/sams64_2.toml). The engine is Samurai Shodown 64's: the same
// interrupt dispatch, TLB and cache functions, word for word, at other addresses (sams_common.h; NOTES.md,
// "Warriors Rage").
#include "sams_common.h"
#include <algorithm>
#include "../frontend/settings.h"
#include "../frontend/ui.h"
#include "../input.h"
#include "../music.h"

extern "C" {

// The operator settings (Test menu > GAME OPTION, and SYSTEM OPTION > COIN/CREDIT SETTING), found by
// cycling each in the Test menu (NOTES.md, "Warriors Rage: operator settings"). The game works from a copy in
// RAM (0x802423A0, one 32-bit word per setting) and keeps it in the save memory twice, at +350C and +3564,
// with the sum of the 22 words at +35BC. The nv offsets below are the first copy's; wr_setting_written does
// the rest. Left out: LANGUAGE (set by the region's BIOS) and the coin rates.
static const GameSetting k_settings[] = {
    {"Free play", "On: Start alone begins a game, no coin needed. Off: insert a coin first, as in the arcade.",
     0x351B, 2, {"Off", "On"}, true},
    {"Difficulty", "How well the computer fights. Applies from the next fight.",
     0x354F, 4, {"Easy", "Normal", "Hard", "Hardest"}, false},
    {"Continue", "Whether you can carry on after losing.", 0x3557, 2, {"Off", "On"}, false},
    {"Rounds to win, 1 player", "The arcade's MATCH COUNT (CPU): how many rounds win a fight against the computer.",
     0x3547, 5, {"1", "2", "3", "4", "5"}, false},
    {"Rounds to win, versus", "The arcade's MATCH COUNT (VS): how many rounds win a two-player fight.",
     0x354B, 5, {"1", "2", "3", "4", "5"}, false},
    {"Violence", "The arcade's VIOLENCE level (blood and finishing effects).",
     0x3553, 3, {"Level 1", "Level 2", "Level 3"}, false},
    {"VS mode", "The arcade's COIN/CREDIT SETTING > VS MODE.", 0x3517, 2, {"Off", "On"}, false},
    {"1 coin VS", "The arcade's 1 COIN VS: what a two-player game costs.", 0x350F, 2, {"Off", "On"}, false},
    {"Sound in the attract demo", "Whether the demo plays sound while nobody is playing.", 0x3563, 2, {"Off", "On"}, false},
};

static void wr_setting_written(uint32_t nv, uint8_t value) {
    const uint32_t off = nv - 0x350C;
    if (off >= 0x58) return;
    uint32_t* copy2 = hw_phys_words(0x1F803564u + (off & ~3u));
    if (copy2) ((uint8_t*)copy2)[(off & 3) ^ 3] = value;           // the save memory is host-native words
    hw_write8(0x802423A0u + off, value);                            // the game's live copy: applies at once
    uint32_t sum = 0;
    for (uint32_t a = 0x1F80350Cu; a < 0x1F803564u; a += 4) if (const uint32_t* w = hw_phys_words(a)) sum += *w;
    if (uint32_t* c = hw_phys_words(0x1F8035BCu)) *c = sum;
}

// Training mode (game.h training_frame). Found by RAM searches and write-watches over scripted fights (NOTES.md,
// "Warriors Rage: training mode"):
//   gp = 0x802F7FD8. [gp+0x3448 + 4 * player] points to each player's state; its word 0 is the health,
//   65536 = full, 0 = knocked out (0x802116E0 / 0x8021174C in practice). The health bars (0x8026D4C8 / 52C)
//   only display it.
//   [gp-0x5638] (0x802F29A0) is the clock in game ticks, 30 a second (1800 shows 60). 0x8026D588 only
//   displays it.
// Only while a stage scene is on (the stage flag), and only through pointers that point into main RAM.
static void wr_themes_frame(void);
static void wr_pick_frame(void);
// (Also the per-frame hook for the character themes below.)
static void wr_training_frame(int mode) {
    wr_themes_frame();
    wr_pick_frame();
    if (!mode) return;
    if (!hw_read8(0x802FB9BFu)) return;
    const uint32_t gp = 0x802F7FD8u;
    const uint32_t who = mode == 2 ? 0 : 1;
    const uint32_t p = hw_read32(gp + 0x3448u + who * 4);
    if (p >= 0x80000000u && p < 0x80800000u) {
        const int32_t hp = (int32_t)hw_read32(p);
        if (hp > 0 && hp < 0x10000) hw_write32(p, 0x10000u);
    }
    const int32_t clock = (int32_t)hw_read32(gp - 0x5638u);
    if (clock > 0 && clock < 1800) hw_write32(gp - 0x5638u, 1800u);
}

// "Character themes in 1-player" (game.h remap_song, settings char_themes). In versus mode the game plays the
// theme of player 2's character; in one-player mode a few generic tracks instead (11, 12, 14, 17, 1A seen).
// With the option on, those become player 2's theme (the opponent's, when the player is on the left). Found by
// logging the song requests of versus fights for each character on player 2 (NOTES.md, "Warriors Rage:
// character themes"). Eight characters have one; the others' versus fights request no song at all, so for
// them the player can supply a file: song 80 + the character's id in the music folder (83.mp3 for character
// 03, ...). Without one, the arcade's track plays.
// The character ids (the user's list, from the debug menu's model viewer): 00-0A Slash versions, 0B Yuga,
// 0C Gandara, 0D-0F support characters (Poppy, Shikuruu, Mamahaha), 10-1A Bust versions, 1B / 1C Yuga's
// second and third forms, 1D / 1E special Nakoruru, 1F Mamahaha again, 20 / 21 Asura / Taizan (Slash),
// 22 / 23 their Bust versions. This maps each to its character (the Slash id), which shares the theme.
static int wr_character(int id) {
    switch (id) {
    case 0x1B: case 0x1C: return 0x0B;          // Yuga's later forms
    case 0x1D: case 0x1E: return 0x01;          // Nakoruru, special cases
    case 0x1F: return 0x0F;                     // Mamahaha
    case 0x22: return 0x20;                     // Asura (Bust)
    case 0x23: return 0x21;                     // Taizan (Bust)
    }
    if (id >= 0x10 && id < 0x1B) return id - 0x10;   // Bust versions
    return id;
}
// What to play for the generic track `song` against character c: its theme, the player's file, or the track.
static int wr_theme_for(int c, int song) {
    switch (c) {
    case 0x00: return 0x00;
    case 0x01: return 0x02;
    case 0x02: return 0x01;
    case 0x04: return 0x04;
    case 0x09: return 0x05;
    case 0x0A: return 0x03;
    case 0x20: return 0x06;
    case 0x21: return 0x07;
    default: return music_has_file(0x80 + c) ? 0x80 + c : song;   // the player's file, if there is one
    }
}
// The first stage's track is asked for before the opponent's id is written (it still holds the attract
// mode's), so while a generic track is in play wr_themes_frame switches to the right theme when the id changes.
// In one-player mode the game plays little music: a short jingle (1A) on the first stage's chapter card, which
// it fades (00 81, 00 82) as the fight starts, so that fight is silent; later stages' tracks come well after
// their fights begin. So once a theme is swapped in, it stays: the game's fades are ignored (keep_music), and
// when the opponent changes (the next stage) the theme follows at once. Any other song the game asks for (the
// continue screen, an ending, the attract mode) ends this. The first stage's jingle is asked for before the
// opponent's id is written, so the theme also follows the id when it changes just after.
static int s_generic = -1, s_playing = -1;      // the generic track swapped, and what plays instead
static bool s_theme_on = false;                 // a theme (or the player's file) is playing in its place
// A fade as a fight ends is the game ending the music: for a fatality's cinematic (00 81, ~110 frames after the
// killing blow, when the stage flag 0x802FB9BF has gone off) or at the end of a match, and the hardware goes
// quiet. Those are let through: a fade within AFTER_FIGHT frames of a fight (the flag on for FIGHT frames or
// more) ending, while the opponent is still the one fought. The fades as the first stage's fight starts come
// long after any fight, and those between stages after the next opponent's theme has started: both stay
// ignored. After one, the theme is silent until a song is asked for or the opponent changes.
constexpr int FIGHT = 120, AFTER_FIGHT = 200;
static int s_stage_frames = 0;                  // frames the stage flag has been on
static int s_since_fight = 100000;              // frames since a fight was in progress
static bool s_faded = false;                    // a fade got through: the theme isn't playing
static int s_opp = -1;                          // the opponent whose theme it was
static int wr_remap_song(int song) {
    const bool generic = song == 0x11 || song == 0x12 || song == 0x14 || song == 0x17 || song == 0x1A;
    if (!g_settings.char_themes || !generic) { s_generic = -1; s_theme_on = false; return -1; }
    const int theme = wr_theme_for(wr_character(hw_read8(0x802FC867u)), song);
    if (s_theme_on && theme == s_playing && !s_faded) { s_generic = song; return -2; }   // already playing: don't restart it
    s_faded = false;
    s_opp = hw_read8(0x802FC867u);
    s_generic = song;
    s_playing = theme;
    s_theme_on = s_playing != song;
    return s_theme_on ? s_playing : -1;
}
static bool wr_keep_music(void) {
    if (!s_theme_on || !g_settings.char_themes) return false;
    if (s_since_fight <= AFTER_FIGHT) {        // a fight just ended (or goes on): the game ends the music
        fprintf(stderr, "[sound] fade in a fight: the theme stops (a fight just ended)\n");
        s_faded = true;
        return false;
    }
    return true;
}
static void wr_themes_frame(void) {
    s_stage_frames = hw_read8(0x802FB9BFu) ? std::min(s_stage_frames + 1, 100000) : 0;
    s_since_fight = s_stage_frames >= FIGHT ? 0 : std::min(s_since_fight + 1, 100000);
    if (s_generic < 0) return;
    if (s_faded) {                              // silent after a fight's fade, until the opponent changes
        if (hw_read8(0x802FC867u) == s_opp) return;
        s_faded = false;
        s_playing = -1;
    }
    if (!g_settings.char_themes) { s_generic = -1; s_theme_on = false; return; }
    const int want = wr_theme_for(wr_character(hw_read8(0x802FC867u)), s_generic);
    if (want == s_playing) return;
    s_since_fight = 100000;                     // a new opponent: the last fight's fades are over
    fprintf(stderr, "[sound] opponent changed: song %02X -> %02X\n", s_playing, want);
    s_playing = want;
    s_opp = hw_read8(0x802FC867u);
    s_theme_on = want != s_generic;
    sound_request(0x0081);                      // fade what plays, then the theme (as the jukebox does)
    sound_request((uint16_t)(0x0100 | want));
}

// "Player 1 / 2 plays as" (game.h extra_chars, g_char_pick): the bosses in a player's place. The game keeps
// each player's character id in the word at 0x802FC860 / 64 (low byte at +3); writing a boss's id there just
// after the select screen sets it makes that player the boss, with normal health and controls (checked:
// Gandara and Yuga as player 1 through a one-player fight). So each frame, when the game has just written a
// new id for a player with a pick, the pick goes in its place. 1B / 1C are Yuga's later forms; 1B turns into
// 1C through a move (func_8016FEE0, a handler of the moves' table at 0x801C1FA4).
static const GameExtraCharacter k_extra_chars[] = {
    {"Gandara", 0x0C}, {"Yuga (first form)", 0x0B}, {"Yuga (second form)", 0x1B}, {"Yuga (third form)", 0x1C},
};
static void wr_pick_frame(void) {
    static int last[2] = {-1, -1};
    for (int p = 0; p < 2; p++) {
        const uint32_t a = 0x802FC863u + 4u * p;
        const int cur = hw_read8(a);
        const int pick = g_char_pick[p];
        if (pick > 0 && pick <= (int)(sizeof k_extra_chars / sizeof k_extra_chars[0]) && cur != last[p]) {
            const int id = k_extra_chars[pick - 1].id;
            // a new character from the game (not the boss's later forms turning into one another)
            if (cur != id && !(id == 0x0B && (cur == 0x1B || cur == 0x1C)) && !(id == 0x1B && cur == 0x1C)) {
                hw_write8(a, (uint8_t)id);
                fprintf(stderr, "[options] player %d: character %02X -> %02X (%s)\n", p + 1, cur, id, k_extra_chars[pick - 1].name);
            }
        }
        last[p] = hw_read8(a);
    }
}

// --start-viewer (game.h start_viewer): the debug menu, then GUSO TOOL (18th entry) > MOTION (8th) > DISP on,
// the model viewer showing Haohmaru. The same steps as by hand (A enters, B goes back), timed as tested.
static void wr_viewer_open_menu(void) { fe_debug_menu_open(); }
static uint32_t wr_start_viewer(void) {
    enum { DOWN = 1, A = 4, B = 5 };
    uint32_t f = 1350;
    input_schedule_call(f, wr_viewer_open_menu);
    f = 1600;
    for (int i = 0; i < 17; i++, f += 16) input_schedule_press(f, 0, DOWN, 6);   // to GUSO TOOL
    input_schedule_press(f + 20, 0, A, 6);
    f += 100;
    for (int i = 0; i < 7; i++, f += 16) input_schedule_press(f, 0, DOWN, 6);    // to MOTION
    input_schedule_press(f + 20, 0, A, 6);
    f += 100;
    input_schedule_press(f, 0, DOWN, 6);                                          // DISP
    input_schedule_press(f + 30, 0, A, 6);                                        // on
    input_schedule_press(f + 60, 0, B, 6);                                        // back to choosing rows
    return f + 100;
}

// Region layouts from MAME's ROM_START( sams64_2 ) (mame -listxml sams64_2).
// Flat screens shown wide in widescreen (game.h WideScreen; hashes from SAMS_PALDUMP vram dumps): the
// character select's gold frame on purple (layer 3; the strip stops before the frame, ~43 columns in), its side
// ornaments (layer 2: repeats past 512, so its margins mirror its own edge instead) and the Japanese / English
// logo over it (layer 1).
static const WideScreen k_wide_screens[] = {
    {3, 0xDAFB3EB31F111925ull, 40, true},
    {2, 0x9C1BDA7F8C872325ull, 32, false},   // (this is the hash of an all-zero layer: helper only)
    {1, 0x24CB65817CB0FD65ull, 64, true},
    {1, 0xED5F72E228EBC26Dull, 64, true},
};

const GameInfo g_game = {
    "sams64_2", "Samurai Shodown 64: Warriors Rage", "sams64_2",
    {{"005pr01a.81", 0x0000002}, {"005pr02a.82", 0x0000000}, {"005pr03a.83", 0x0800002}, {"005pr04a.84", 0x0800000},
     {"005pr05a.85", 0x1000002}, {"005pr06a.86", 0x1000000}, {"005pr07a.87", 0x1800002}, {"005pr08a.88", 0x1800000}},
    0x4000000,
    {{"005sc01a.97", 0x0000000}, {"005sc02a.99", 0x0000001}, {"005sc05a.98", 0x1000000}, {"005sc06a.100", 0x1000001},
     {"005sc03a.101", 0x2000000}, {"005sc04a.103", 0x2000001}, {"005sc07a.102", 0x3000000}, {"005sc08a.104", 0x3000001}},
    0x4000000,
    {{"005sp01a.105", 0x0000000}, {"005sp02a.109", 0x0000001}, {"005sp03a.113", 0x0000002}, {"005sp04a.117", 0x0000003},
     {"005sp05a.106", 0x2000000}, {"005sp06a.110", 0x2000001}, {"005sp07a.114", 0x2000002}, {"005sp08a.118", 0x2000003}},
    // textures0 (MAME lists the same four chips under four sets of names; any one set will do).
    {{"005tx01a.1", 0x0000000}, {"005tx02a.2", 0x0400000}, {"005tx03a.3", 0x0800000}, {"005tx04a.4", 0x0c00000}},
    0x1800000,
    {{"005vt01a.17", 0x0000000}, {"005vt02a.18", 0x0000002}, {"005vt03a.19", 0x0000004},
     {"005vt04a.20", 0x0c00000}, {"005vt05a.21", 0x0c00002}, {"005vt06a.22", 0x0c00004}},
    {{"005sd01a.77", 0x0000000}, {"005sd02a.78", 0x0400000}, {"005sd03a.79", 0x0800000}, {"005sd04a.80", 0x0c00000}},
    false,
    // Stage scenes: 1 from the pre-fight chapter card through the fight and the round ends (0 for 2 frames
    // between rounds), in the attract mode's tutorial; 0 on the title, select, continue and attract screens.
    // NOTES.md, "Warriors Rage: stage flag".
    0x802FB9BF,
    k_settings, (int)(sizeof k_settings / sizeof k_settings[0]),
    // The developers' SYSTEM MENU (debug DIPs, AI, demo, task display): MAME's hng64_v.cpp has the write
    // compiled out ("press in sams64_2 attract mode for a nice debug screen").
    0x802F27C8,
    10,             // the stage flag blips on for 1-2 frames on the game-over screen
    wr_setting_written,
    wr_training_frame,
    // Character ids, player 1 and 2 (32-bit words at 0x802FC860 / 64): Haohmaru 00, Asura 20, ... found by
    // picking each slot of the select wheel (NOTES.md, "Warriors Rage: training mode and move list").
    {0x802FC863, 0x802FC867},
    wr_remap_song,
    wr_keep_music,
    wr_character,
    k_extra_chars, (int)(sizeof k_extra_chars / sizeof k_extra_chars[0]),
    0, nullptr,                 // "plays as" for both players; the usual help
    nullptr, 0, 0, 0,           // the debug menu opens through debug_menu_ram
    0, 0,                       // no viewer switch (the debug menu's GUSO TOOL has it)
    nullptr,                    // frame_hook
    1200,                       // start-up over: BIOS tests and warning, before the HNG64 logo
    wr_start_viewer,
    nullptr,                    // p1_drives_p2
    nullptr,                    // debug_view
    0,                          // stage_flag_off: the usual 30 frames
    k_wide_screens, (int)(sizeof k_wide_screens / sizeof k_wide_screens[0]),
};

void game_irq_dispatch(uint8_t* rdram, recomp_context* ctx) { sams_irq_dispatch(rdram, ctx); }

// The view setter isn't hooked in Warriors Rage yet.
float game_view_widen(void) { return 1.0f; }

// 80100000: the exception handler (the first function of the game's code; differs from SS64's only in the
// address of the crash path).
void func_80100000(uint8_t* rdram, recomp_context* ctx) { (void)rdram; sams_exception_entered("func_80100000", ctx); }

// 80100D3C: the crash screen (a0 = exception code?, a1 = the saved registers, a2): disables interrupts and
// shows the registers forever. Here: stop with what it would have shown.
void func_80100D3C(uint8_t* rdram, recomp_context* ctx) {
    (void)rdram;
    const gpr regs = ctx->r5;
    hw_fatal("the game's crash screen (func_80100D3C): a0=%08X a2=%08X EPC?=%08X ra=%08X", (uint32_t)ctx->r4,
             (uint32_t)ctx->r6, (uint32_t)MEM_W(0x84, regs), (uint32_t)ctx->r31);
}

// 80107A30: TLB write.
void func_80107A30(uint8_t* rdram, recomp_context* ctx) { (void)rdram; sams_tlb_write(ctx); }

// 80107AB8, 80107ADC, 80107BC4: cache mode (Config; some also invalidate lines). 80107B3C, 80107B80: write
// back / invalidate cache lines. No caches here: nothing to do.
void func_80107AB8(uint8_t* rdram, recomp_context* ctx) { (void)rdram; (void)ctx; }
void func_80107ADC(uint8_t* rdram, recomp_context* ctx) { (void)rdram; (void)ctx; }
void func_80107B3C(uint8_t* rdram, recomp_context* ctx) { (void)rdram; (void)ctx; }
void func_80107B80(uint8_t* rdram, recomp_context* ctx) { (void)rdram; (void)ctx; }
void func_80107BC4(uint8_t* rdram, recomp_context* ctx) { (void)rdram; (void)ctx; }

} // extern "C"
