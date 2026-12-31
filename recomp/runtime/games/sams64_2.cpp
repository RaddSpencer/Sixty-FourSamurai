// Samurai Shodown 64: Warriors Rage (MAME "sams64_2"): ROM layout and the functions N64Recomp can't
// translate (listed as "ignored" in recomp/sams64_2.toml). The engine is Samurai Shodown 64's: the same
// interrupt dispatch, TLB and cache functions, word for word, at other addresses (sams_common.h; NOTES.md,
// "Warriors Rage").
#include <cstring>
#include "../achievements.h"
#include "sams_common.h"
#include "../video.h"
#include <algorithm>
#include "../frontend/settings.h"
#include "../netplay.h"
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
// The credit count is hidden (the mode menu gives 99 credits; coins do nothing): the game's three formats for it,
// "CREDITS  % 1u/ % 1u" (per side, VS mode), "CREDIT   % 1u     " and "CREDITS  % 1u     ", printed at the bottom
// corners (positions 0x801AFB90..), are blanked in RAM to spaces of the same length, so the game prints blanks there.
static void wr_hide_credits(void) {
    if (g_video_cfg.headless) return;               // picture only: headless runs (tests, fingerprints) keep RAM as it was
    static const uint32_t k_fmt[] = {0x801AFC00u, 0x801AFC18u, 0x801AFC30u};
    for (uint32_t a : k_fmt)
        for (uint32_t i = 0; i < 0x18; i++) {
            const uint8_t c = hw_read8(a + i);
            if (!c) break;
            if (c != ' ') hw_write8(a + i, ' ');
        }
}
// INSERT COIN (sprite 0x28C13, 9 x 1 tiles; in the attract mode and at the top of the screen for an empty side in a
// game) is hidden: coins do nothing, the mode menu gives the credits (game.h hide_sprite).
static bool wr_hide_sprite(uint32_t tile, int cols, int rows) { return tile == 0x28C13 && cols == 9 && rows == 1; }
// Is a round live (60 FPS fights run only then)? The game steps the fight clock [gp-0x5638] once per update while a round
// is being fought, and not in the round's intro, its knockout and messages, or between fights. Training and the practice
// timer put the clock back after the game has stepped it, so the step is looked for before them: at the start of the
// frame's hooks (training_frame runs first), against the clock as the last hook left it the frame before.
static int32_t s_clock_end = -1;
static uint32_t s_clock_tick_frame = 0;
static void wr_clock_watch(void) {
    const int32_t v = (int32_t)hw_read32(0x802F7FD8u - 0x5638u);
    if (s_clock_end >= 0 && v < s_clock_end && v > 0) s_clock_tick_frame = hw_frame_number();
}
static bool wr_round_live(void) { return s_clock_tick_frame && hw_frame_number() - s_clock_tick_frame < 12; }
// "Versus: both pick again" (settings versus_reselect; user, 2026-11-29: in the arcade the winner can't change
// character when a challenger joins). Each player's select record, 0x8026EC00 + 0x94 * player (see wr_training_route):
// +0x37 1 choosing on the wheel, 3 picked; +0x3F character picked; +0x47 style picked. When a challenger's select
// screen opens, the game puts the challenger at 1 with its picks cleared and the player already in the game straight at
// 3, its picks kept (both 0 -> in the same frame; logged over scripted challenges). Here the player in the game is put
// back to choosing (+0x37 = 1, picks cleared): its cursor comes back on the wheel and it picks a character, then a
// style, as the challenger does, and the fight uses the new picks (checked: Asura's winner picked Morozumi Taizan, the
// fight had 0x21). Nothing else is touched, so the game's own records (wins and the rest) carry on. Offline only.
static void wr_versus_reselect(void) {
    static uint8_t last[2] = {0, 0};
    uint8_t cur[2];
    for (int p = 0; p < 2; p++) cur[p] = hw_read8(0x8026EC37u + 0x94u * (uint32_t)p);
    if (g_settings.versus_reselect && !netplay_active())
        for (int w = 0; w < 2; w++) {
            const int c = 1 - w;
            const uint32_t rw = 0x8026EC00u + 0x94u * (uint32_t)w, rc = 0x8026EC00u + 0x94u * (uint32_t)c;
            if (last[w] == 0 && cur[w] == 3 && last[c] == 0 && cur[c] == 1 && !hw_read8(rc + 0x3F) && hw_read8(rw + 0x3F)) {
                hw_write8(rw + 0x37, 1);
                hw_write8(rw + 0x3F, 0);
                hw_write8(rw + 0x47, 0);
                cur[w] = 1;
                fprintf(stderr, "[options] versus: a challenger joined; player %d picks again (frame %u)\n", w + 1, hw_frame_number());
            }
        }
    last[0] = cur[0]; last[1] = cur[1];
}
static void wr_training_frame(int mode) {
    wr_clock_watch();
    wr_themes_frame();
    wr_pick_frame();
    wr_hide_credits();
    wr_versus_reselect();
    if (!mode) return;
    static PracticeHold select;
    practice_hold(select, 0x8026EB30u, 2);           // the select screens' timer stands still (time to pick)
    if (!hw_read8(0x802FB9BFu)) return;
    const uint32_t gp = 0x802F7FD8u;
    // The player's health stays full; the dummy's goes down as it is hit, never below 1 (game_damage_hook stops the
    // knockout), and 2.5 s after the last hit fills up again within a second.
    static PracticeMeter dummy_hp;
    const uint32_t dummy = mode == 1 ? 1 : 0;
    for (uint32_t who = 0; who < 2; who++) {
        const uint32_t p = hw_read32(gp + 0x3448u + who * 4);
        if (p < 0x80000000u || p >= 0x80800000u) continue;
        const int32_t hp = (int32_t)hw_read32(p);
        if (hp <= 0) continue;
        if (who != dummy) { if (hp < 0x10000) hw_write32(p, 0x10000u); continue; }
        const int32_t n = practice_meter(dummy_hp, 2, hp, 0x10000, 0x10000 / 60 + 1, 150);
        if (n != hp) hw_write32(p, (uint32_t)n);
    }
    const int32_t clock = (int32_t)hw_read32(gp - 0x5638u);
    if (clock > 0 && clock < 1800) hw_write32(gp - 0x5638u, 1800u);
}
// Training mode's select screen (game.h training_route). Each player's select record: 0x8026EC00 + 0x94 * player
// (found by RAM dumps around scripted picks, NOTES.md "Training mode"): +0x37 1 while choosing on the wheel, 3 once
// picked; +0x3F 0 -> 1 as the character is picked; +0x47 0 -> 1 as the Slash / Bust style is picked (both players
// choose on the shared wheel, then each their style).
// Both players choosing on the select wheel (select records +0x37 == 1; game.h versus_select_ready).
static bool wr_versus_select_ready(void) { return hw_read8(0x8026EC37u) == 1 && hw_read8(0x8026ECCBu) == 1; }
static bool wr_training_route(int player) {
    const uint32_t h = 0x8026EC00u + 0x94u * (uint32_t)(player & 1), d = 0x8026EC00u + 0x94u * (uint32_t)(1 - (player & 1));
    if (hw_read8(h + 0x3F) && !hw_read8(d + 0x3F)) return true;     // you have picked your character, the dummy hasn't
    if (hw_read8(h + 0x3F) && hw_read8(d + 0x3F) && hw_read8(h + 0x47) && !hw_read8(d + 0x47)) return true;   // its style
    return false;
}

// Practice options (game.h practice_frame, g_practice; NOTES.md, "Practice options"):
//   fight clock [gp-0x5638] (ticks, 30 a second); the select screens' timer: word 0x8026EB30 (ticks, 600 per
//   screen; 0x80007D04 is a copy on the stack).
//   player state [gp+0x3448 + 4 * player]: +0x0 health (0x10000 full), +0x8 the rage gauge (0x10000 full: the hit
//   that fills it starts rage, func_8016387C), +0x28 rage on.
//   damage: func_80175514 subtracts it (0x8017557C) and knocks out at hp <= 0 unless its s1 ("can't die") is set:
//   game_damage_hook sets s1 for a protected player, and the game itself keeps it at 1.
static uint32_t wr_state(int p) {
    const uint32_t s = hw_read32(0x802F7FD8u + 0x3448u + 4u * p);
    return s >= 0x80000000u && s < 0x80800000u ? s : 0;
}
// Hit spheres and readouts: the developers' debug switches, bytes 0x80242390 + n - 1 for DEBUG DIP n (0 normally;
// the debug menu edits them): DIP 4 bits 0x06 HIT BALL (2: player 1's attack spheres and player 2's body, 4: the
// other way round, 6: all; drawn by func_8017E2BC in fights), DIP 6 bit 0x02 BOX HIT (a readout per player: D, G, A,
// AA, AD, TD), DIP 10 (0x80242399) bits 0x01 PRACTICE (GUARD TIME), 0x02 DISTANCE, 0x04 SCORE, DIP 12 (0x8024239B)
// bit 0x10 DAMAGE (RANGE / SET / GET). Only the bits the options own are touched (kept set while on, cleared once when turned off), so the
// debug menu still works.
static void wr_dip(uint32_t addr, uint8_t mask, uint8_t bits) {
    const uint8_t v = hw_read8(addr);
    if ((v & mask) != bits) hw_write8(addr, (uint8_t)((v & ~mask) | bits));
}
// BOX HIT's readout, translated. func_8018C348 prints, per player, seven numbers from the table at 0x802AC1B0 +
// 0x24 * player, which func_8018C6E8 fills each tick (func_8017E70C(object, set): the farthest any sphere of that set
// reaches from the character, centre distance + radius; shown x 0.005, the DIST readout's unit):
//   D  +0x00  the body (hurt) spheres' reach        G  +0x04  the guard spheres' reach
//   A  +0x0C  the attack (hit) spheres' reach
//   AA +0x10 / AD +0x14  the same, attack / body, for the player's helper object ([obj+0x88] with type 5: the
//                        GUARD TIME readout's A1 / A2; Nakoruru's hawk and the like)
//   TA +0x1C  the nearest live projectile's attack reach ([obj+0x1A4] list, func_80189CE4)
//   TD +0x18  that projectile's distance to the opponent (both 0 with none)
// (+0x08, the larger of D and G, isn't shown; func_801893B0 uses it as the defender's size in its range tests.)
// With the player's object in state 5 ([obj+0xAC]) the game also prints, at column 22, rows 50 / 51, func_8018995C: the
// distance to a point of the current move (from the move's data, func_8016F118), or ----- when it has none; here it
// goes to row 55 under each block, labelled Pt. (The game's %W.Pf takes W as the digits before the point.)
// The labels are the game's format strings (16 bytes each, in RAM), rewritten while the readout is on and put back
// when it goes off; the two blocks (columns 28 and 37, 9 wide) move to columns 19 and 33 to fit the longer labels
// (the GUARD TIME rows end at column 18, SCORE starts at 47).
static const struct { uint32_t addr; const char* text; } k_boxhit_text[] = {
    {0x801C66F8u, "@B0AHP19,55@Pt "}, {0x801C6708u, "@B0AHP33,55@Pt "},
    {0x801C6718u, "@B0AHP19,48@"}, {0x801C6728u, "@B0AHP33,48@"},
    {0x801C6738u, "Body    %2.2f\n"}, {0x801C6748u, "Guard   %2.2f\n"}, {0x801C6758u, "Attack  %2.2f\n"},
    {0x801C6768u, "Ally atk%2.2f\n"}, {0x801C6778u, "Ally bdy%2.2f\n"}, {0x801C6788u, "Shot atk%2.2f\n"},
    {0x801C6798u, "Shot to %2.2f\n"},
};
static void wr_boxhit_text(bool on) {
    static uint8_t saved[sizeof k_boxhit_text / sizeof k_boxhit_text[0]][16];
    static bool have = false, patched = false;
    if (on == patched) {
        if (!on) return;
        // still ours? (a reset reloads the program): check one byte of each
        bool ok = true;
        for (const auto& t : k_boxhit_text) ok = ok && hw_read8(t.addr + 1) == (uint8_t)t.text[1];
        if (ok) return;
        have = false;
    }
    if (on) {
        if (!have) {
            for (size_t i = 0; i < sizeof saved / sizeof saved[0]; i++)
                for (int k = 0; k < 16; k++) saved[i][k] = hw_read8(k_boxhit_text[i].addr + k);
            have = true;
        }
        for (const auto& t : k_boxhit_text) {
            size_t n = strlen(t.text);
            for (size_t k = 0; k < 16; k++) hw_write8(t.addr + (uint32_t)k, k < n ? (uint8_t)t.text[k] : 0);
        }
    } else if (have) {
        for (size_t i = 0; i < sizeof saved / sizeof saved[0]; i++)
            for (int k = 0; k < 16; k++) hw_write8(k_boxhit_text[i].addr + k, saved[i][k]);
    }
    patched = on;
}
static void wr_practice_dips(void) {
    // While an option is on its bits are kept set (the game clears these bytes as it starts up); turned off, they are
    // cleared once, so the debug menu's own settings stay as the player left them.
    static int last_hit = 0, last_read = 0;
    static const uint8_t k_hit[4] = {0, 2, 4, 6};
    const int h = g_practice.hitbox & 3, r = g_practice.readouts;
    if (h || last_hit) wr_dip(0x80242393u, 0x06, k_hit[h]);
    if (r || last_read) {
        wr_dip(0x80242395u, 0x02, r & 1 ? 0x02 : 0);                                              // BOX HIT
        wr_boxhit_text((r & 1) != 0);
        wr_dip(0x80242399u, 0x07, (r & 2 ? 0x01 : 0) | (r & 4 ? 0x02 : 0) | (r & 8 ? 0x04 : 0));   // PRACTICE, DISTANCE, SCORE
        wr_dip(0x8024239Bu, 0x10, r & 16 ? 0x10 : 0);                                             // DAMAGE
    }
    last_hit = h; last_read = r;
}
// 60 game updates a second in fights (setting fights_60fps, or env SAMS_WR60=1 for tests; NOTES.md "Warriors Rage at
// 60 FPS"). Only while the stage flag (0x802FB9BF) shows a fight; leaving one puts the arcade's 30 back. The debug menu's
// GUSO TOOL > DISPLAY > FRAME RATE calls func_8011A6C4(1): 0x80201260 = vblanks per update (1; normally 2; func_801022D4,
// which also sets 0x80201264 = twice that) and 0x80242298 = the time step (0x8000 = half; 0x10000 normally). The game
// itself switches to 1 for some scenes. Animations advance by the time step (half a frame an update), so they keep their
// speed; counters that step once an update don't, e.g. the fight clock [gp-0x5638], which is put back every other
// update here. Other such counters (hit stun, guard, AI, input windows) have not been checked.
// Measured (NOTES.md "60 FPS measured"): moves, stun, walking, jumps and input windows keep their speed; per-update
// counters don't: the fight clock and rage's time (player state +0xC while +0x28 is on: 900 frames at 30, 450 at 60),
// so half of their steps are undone here.
// The fight display's per-update handler (func_8012901C, hook at its entry): at 60 it is skipped every other update,
// so its animations (the shake after a hit, the gauges, ...) keep the arcade's speed. s_wr60_on: 60 is being forced.
static bool s_wr60_on = false;
extern "C" int game_hud_hook(recomp_context* ctx) {
    (void)ctx;
    // at 60 there is one update per displayed frame: run on even frames only (the handler can be entered more than
    // once in an update, so a toggle per call won't do)
    return s_wr60_on && (hw_frame_number() & 1) ? 1 : 0;
}
// Keyframes at 60 (NOTES.md "60 FPS fights"): func_8010D900 decodes an animation's keyframes as its own position passes
// them (struct a0: +0x8 position 16.16, advanced by the object's time step; +0x6 the length). When it loops, the stream
// is reset and keyframe 0 decoded, but the keyframe after it only once the position reaches 1: the poses are blended
// between the two with the position's fraction, which is always 0 at 30, so the stale one never shows. At 60 the update
// at 0.5 blends keyframe 0 half way to data left from the end of the last pass (Bust Sogetsu's stance turned into a
// different pose, crouched with the arms out, for a frame each loop; found by frame differences: none at 30). The same
// can happen at the end (length - 1 + 0.5). For those updates the position's fraction is taken away when the decoder
// returns, so the poses are made from the whole keyframe, as at 30, and put back as the decoder is next entered, so the
// animation's timing is the game's.
struct KeyHold { uint32_t dec, pos; };
static KeyHold s_key_hold[32];
extern "C" void game_keyframe_hold(recomp_context* ctx) {
    if (!s_wr60_on) return;
    const uint32_t d = (uint32_t)ctx->r17;            // s1 = the decoder's struct
    if (d < 0x80000000u || d >= 0x80800000u) return;
    const uint32_t p = hw_read32(d + 8);
    const int len = (int16_t)hw_read16(d + 6);
    if (p == 0xFFFFFFFFu || !(p & 0xFFFF) || len <= 0) return;
    const int whole = (int)(p >> 16);
    if (whole != 0 && whole != len - 1) return;
    for (KeyHold& h : s_key_hold)
        if (!h.dec || h.dec == d) { h.dec = d; h.pos = p; hw_write32(d + 8, p & 0xFFFF0000u); return; }
}
extern "C" void game_keyframe_restore(recomp_context* ctx) {
    const uint32_t d = (uint32_t)ctx->r4;
    for (KeyHold& h : s_key_hold)
        if (h.dec == d) {
            if (hw_read32(d + 8) == (h.pos & 0xFFFF0000u)) hw_write32(d + 8, h.pos);   // (unless the game reset it)
            h.dec = 0;
        }
}
static void wr60_frame(void) {
    static const bool env = getenv("SAMS_WR60") != nullptr;
    static bool forced = false;
    // in a fight: from the stage flag being set until it has been clear for half a second (at 60 it is set and
    // cleared every other frame)
    static int clear_frames = 0;
    clear_frames = hw_read8(0x802FB9BFu) ? 0 : clear_frames + 1;
    // only while a round is being fought: its intro, knockout and messages and the screens between fights are counted
    // in updates (measured: the round call 108 frames at 30, 57 at 60), so they stay at 30
    const bool want = (env || g_settings.fights_60fps) && !netplay_active() && clear_frames < 30 && wr_round_live();
    if (!want) {
        if (forced) {                                // back to the arcade's 30 (as func_8011A6C4(2) sets it)
            if (hw_read32(0x80201260u) == 1) { hw_write32(0x80201260u, 2); hw_write32(0x80201264u, 4); }
            if (hw_read32(0x80242298u) == 0x8000) hw_write32(0x80242298u, 0x10000);
            forced = false;
        }
        s_wr60_on = false;
        return;
    }
    forced = true;
    s_wr60_on = true;
    if (hw_read32(0x80201260u) != 1) { hw_write32(0x80201260u, 1); hw_write32(0x80201264u, 2); }
    if (hw_read32(0x80242298u) != 0x8000) hw_write32(0x80242298u, 0x8000);
    // the clock: each step down undone every other time
    static int32_t last = 0;
    static bool odd = false;
    const uint32_t clk = 0x802F7FD8u - 0x5638u;
    const int32_t v = (int32_t)hw_read32(clk);
    if (v == last - 1) { odd = !odd; if (odd) hw_write32(clk, (uint32_t)last); else last = v; }
    else last = v;
    // rage: its time, player state +0xC (about 448 when it starts, 1 off each update), runs while +0x28 is on; every
    // other step is undone, as for the clock
    static int32_t rage_last[2] = {0, 0};
    static bool rage_odd[2] = {false, false};
    for (int p = 0; p < 2; p++) {
        const uint32_t st = wr_state(p);
        if (!st) continue;
        const int32_t t = (int32_t)hw_read32(st + 0xC);
        if (hw_read32(st + 0x28) && t == rage_last[p] - 1 && t > 0) {
            rage_odd[p] = !rage_odd[p];
            if (rage_odd[p]) { hw_write32(st + 0xC, (uint32_t)rage_last[p]); continue; }
        }
        rage_last[p] = t;
    }
    // life recovery (2026-11-28; the user saw it run twice as fast): after some hits part of the damage comes back,
    // the yellow part of the life bar. Player state +0 (health) climbs 17 an update (0x11, every 2 frames at 30)
    // until it reaches +4, the top of the yellow part (found by logging the state's words over a scripted fight);
    // every other step is undone, as for the clock
    static int32_t hp_last[2] = {0, 0};
    static bool hp_odd[2] = {false, false};
    for (int p = 0; p < 2; p++) {
        const uint32_t st = wr_state(p);
        if (!st) continue;
        const int32_t hp = (int32_t)hw_read32(st), top = (int32_t)hw_read32(st + 4);
        if (hp > hp_last[p] && hp - hp_last[p] <= 0x40 && hp_last[p] < top && hp_last[p] > 0) {
            hp_odd[p] = !hp_odd[p];
            if (hp_odd[p]) { hw_write32(st, (uint32_t)hp_last[p]); continue; }
        }
        hp_last[p] = hp;
    }
}
// ---------------------------------------------------------------- frame data
// (NOTES.md, "Frame data".) Player object [0x801C0160 + 4p]: +0xAC its state (0 standing, 2 walking, 5 attacking,
// 6 hit stun, 7 block stun), +0x194 the hit stop (the freeze on contact, in ticks), +0x1E4 the contact of the current
// move (cleared as it starts; 1 hit, 2 blocked), +4 its model, whose collision set ([model+0x1D3C]) byte +2 is the
// "attack live" flag the move scripts switch through func_8017E204 (game_attack_hook) and a hit clears. Damage:
// func_80175514 (game_damage_hook) gets the dealt damage (s3) for the defender's object (s0), whose +0x138 holds the
// attack's base damage (the hit record +0x128.., copied from the attacker's +0xEC.. on contact, func_8017D824);
// health is 0x10000 when full.
// Counted per displayed frame (two per game update at 30 a second), leaving out the frames in hit stop. Read-only:
// nothing here changes the game.
struct FdMove {
    bool valid = false, done = false, seen_live = false, armed = false;   // armed: +0x1E4 seen cleared
    int phase = 0;                    // 0 startup, 1 active, 2 recovery
    int startup = 0, active = 0, recovery = 0, hitstop = 0;
    int contact = 0;                  // 0 none, 1 hit, 2 blocked
    int stun = -1;                    // the defender's hit / block stun (frames), -1 not yet
    bool adv_known = false;
    int adv = 0;
    int raw = 0, dealt = 0;
    bool damage = false;
};
static FdMove g_fd[2];
static bool g_fd_live[2];
static uint32_t wr_obj(int p) {
    const uint32_t o = hw_read32(0x801C0160u + 4 * p);
    return o >= 0x80000000u && o < 0x80800000u ? o : 0;
}
// Mirror image when facing left (setting mirror_left; NOTES.md "Mirrored player 2 side"). A fighter's model faces +X with
// Y up, and in fights its yaw ([obj+0x30] = model +0x38, 0x10000 a turn) is 0 facing right and 0x8000 facing left: turned
// round, so the left one shows his back. Every matrix made from a fighter's angles comes from func_80109624 (a0 the
// 3x4 matrix, rows = the model's axes in the world; a1 the angles), so at its end the row of the axis towards the viewer (Z) is
// negated for a fighter who faces left: the figure, the bones, the hit spheres on them, the animation's own movement
// and effects placed relative to him are all mirrored. In a throw the game copies the attacker's angles to the victim, so
// both are mirrored alike. Nothing is kept: it follows from the game's own state.
extern "C" void game_mirror_hook(recomp_context* ctx) {
    if (!g_settings.mirror_left || netplay_active()) return;
    const uint32_t ang = (uint32_t)ctx->r16, m = (uint32_t)ctx->r17;      // s0 = a1, s1 = a0
    for (int p = 0; p < 2; p++) {
        const uint32_t o = wr_obj(p);
        if (!o || hw_read32(o + 4) + 0x34 != ang) continue;
        const uint32_t yaw = hw_read32(ang + 4) & 0xFFFF;
        if (yaw > 0x4000 && yaw < 0xC000)
            for (int i = 6; i < 9; i++) hw_write32(m + 4 * i, hw_read32(m + 4 * i) ^ 0x80000000u);
        return;
    }
}
// func_801062E8 (a model's matrix -> 1 when it faces right on the screen; the input code turns left / right into back /
// forward by it) looks at that same Z row, times the camera (its product, 3x4, at sp+0x20). Seen from a mirrored matrix it
// says the opposite, so the row is put back: a matrix is a mirror image when its determinant is negative.
extern "C" void game_facing_hook(recomp_context* ctx) {
    if (!g_settings.mirror_left || netplay_active()) return;
    const uint32_t s = (uint32_t)ctx->r29 + 0x20;
    float m[9];
    for (int i = 0; i < 9; i++) { const uint32_t w = hw_read32(s + 4 * i); memcpy(&m[i], &w, 4); }
    const float det = m[0] * (m[4] * m[8] - m[5] * m[7]) - m[1] * (m[3] * m[8] - m[5] * m[6]) + m[2] * (m[3] * m[7] - m[4] * m[6]);
    if (det < 0)
        for (int i = 6; i < 9; i++) hw_write32(s + 4 * i, hw_read32(s + 4 * i) ^ 0x80000000u);
}
// For a fighter facing left the input code also turns the stick into his own frame: func_8016D970 swaps left / right and
// into / out of the screen, as a half turn does (func_8016D990: left / right only), and the table at 0x801C1D80 does the
// same for the counters of the eight directions (up, down, left, right, then up-left, up-right, down-left, down-right).
// A mirror image has into and out of the screen the right way round already, so that half is undone where the results are
// used (r2). Without this a mirrored fighter sidesteps the wrong way.
extern "C" void game_stick_hook(recomp_context* ctx) {
    if (!g_settings.mirror_left || netplay_active()) return;
    const uint32_t v = (uint32_t)ctx->r2;
    ctx->r2 = (v & ~3u) | (v & 1) << 1 | (v >> 1 & 1);
}
extern "C" void game_stick_table_hook(recomp_context* ctx) {
    static const uint8_t k_flip[8] = {1, 0, 2, 3, 6, 7, 4, 5};
    if (g_settings.mirror_left && !netplay_active() && (uint32_t)ctx->r2 < 8) ctx->r2 = k_flip[ctx->r2];
}
// The sidestep (func_8016BE70) picks its direction from the stick by itself (0 forward, 1 into the screen, 2 back, 3 out)
// and adds half a turn for a fighter facing left (a0 before, v0 after): for a mirror image only forward / back change.
extern "C" void game_step_hook(recomp_context* ctx) {
    if (g_settings.mirror_left && !netplay_active() && (ctx->r4 & 1)) ctx->r2 = ctx->r4;
}
// Other places that turn that direction (+0xDC) round for a fighter facing left (+0x4C = 0), when a sidestep's 1 / 3 mean the
// same for both sides here: func_80191270, func_80191380 and func_80197164 take their "facing right" branch (v0), ...
extern "C" void game_step_side_hook(recomp_context* ctx) {
    if (g_settings.mirror_left && !netplay_active()) ctx->r2 = 1;
}
// ... func_80192A74 (where the computer expects a sidestepping opponent: his angle a0 plus or minus a quarter turn, v0), ...
extern "C" void game_step_aim_hook(recomp_context* ctx) {
    if (!g_settings.mirror_left || netplay_active()) return;
    const uint32_t opp = hw_read32((uint32_t)ctx->r17 + 0x84);
    if (hw_read32(opp + 0x4C) == 0) ctx->r2 = (int32_t)(2 * (uint32_t)ctx->r4 - (uint32_t)ctx->r2);
}
// ... and the roll after a knockdown (func_80176604; direction +0x214 in quarter turns from where he lies).
extern "C" void game_roll_hook(recomp_context* ctx) {
    if (!g_settings.mirror_left || netplay_active()) return;
    const uint32_t o = (uint32_t)ctx->r16, yaw = hw_read32(hw_read32(o + 0x30) + 4) & 0xFFFF;
    if (yaw > 0x4000 && yaw < 0xC000 && (hw_read16(o + 0x214) & 1)) hw_write16(o + 0x214, hw_read16(o + 0x214) ^ 2);
}
// The close-up cameras of throws and special moves are scripted (0x802335CC..) as distance / yaw / pitch from a fighter, and
// the yaw is added to his (func_801157CC): a mirror image needs it subtracted. `sum` = his yaw + the script's.
static bool mirror_yaw(uint32_t yaw) {
    yaw &= 0xFFFF;
    return g_settings.mirror_left && !netplay_active() && yaw > 0x4000 && yaw < 0xC000;
}
static bool mirror_fighter(uint32_t obj) { return obj != 0 && mirror_yaw(hw_read32(hw_read32(obj + 0x30) + 4)); }
extern "C" void game_shot_hook(recomp_context* ctx) {  // v0 = sum, v1 = his yaw
    if (mirror_yaw((uint32_t)ctx->r3)) ctx->r2 = (int32_t)(2 * (uint32_t)ctx->r3 - (uint32_t)ctx->r2);
}
extern "C" void game_shot2_hook(recomp_context* ctx) {  // the other way round
    if (mirror_yaw((uint32_t)ctx->r2)) ctx->r3 = (int32_t)(2 * (uint32_t)ctx->r2 - (uint32_t)ctx->r3);
}
extern "C" void game_shot_turn_hook(recomp_context* ctx) {  // v0 = the camera's yaw + a step (v1) per frame
    if (mirror_fighter(hw_read32((uint32_t)ctx->r18 + 0x38))) ctx->r2 = (int32_t)((uint32_t)ctx->r2 - 2 * (uint32_t)ctx->r3);
}
extern "C" void game_shot_from_hook(recomp_context* ctx) {  // v0 = the camera's yaw less his (v1): where a move starts from
    if (mirror_yaw((uint32_t)ctx->r3)) ctx->r2 = (int32_t)(0u - (uint32_t)ctx->r2);
}
// Some shots already turn the script's yaw round when the performer (0x802335DC) faces left (v0 = 0x802335E0): not twice.
extern "C" void game_shot_side_hook(recomp_context* ctx) {
    if (mirror_fighter(hw_read32(0x802335DC))) ctx->r2 = 0;
}
extern "C" void game_attack_hook(recomp_context* ctx) {
    for (int p = 0; p < 2; p++)
        if (const uint32_t o = wr_obj(p))
            if (hw_read32(o + 4) == (uint32_t)ctx->r4) g_fd_live[p] = ctx->r5 != 0;
}
static void wr_fd_frame(void) {
    static int prev_ac[2] = {0, 0};
    static int def_state[2] = {0, 0};     // per attacker: 0 no stun yet, 1 the defender is in stun, 2 it has ended
    static uint32_t def_ready[2] = {0, 0}, att_ready[2] = {0, 0};
    static int stun_count[2] = {0, 0};
    static FdMove last_shown[2];
    if (!g_practice.framedata || !hw_read8(0x802FB9BFu)) {
        g_fd[0] = g_fd[1] = last_shown[0] = last_shown[1] = FdMove();
        return;
    }
    const uint32_t now = hw_frame_number();
    for (int p = 0; p < 2; p++) {
        const uint32_t o = wr_obj(p), d = wr_obj(1 - p);
        if (!o || !d) continue;
        const int ac = (int)hw_read32(o + 0xAC), dac = (int)hw_read32(d + 0xAC);
        const bool frozen = hw_read32(o + 0x194) != 0;
        FdMove& m = g_fd[p];
        if (ac == 5 && prev_ac[p] != 5) {          // a move starts
            m = FdMove();
            m.valid = true;
            def_state[p] = 0;
            att_ready[p] = def_ready[p] = 0;
        }
        if (ac == 5 && m.valid && !m.done) {
            const int c = (int)hw_read32(o + 0x1E4);
            if (c == 0) m.armed = true;
            else if (!m.contact && m.armed && (c == 1 || c == 2)) m.contact = c;
            if (frozen) m.hitstop++;
            else if (g_fd_live[p]) { m.phase = 1; m.active++; m.seen_live = true; }
            else if (m.phase == 0) m.startup++;
            else { m.phase = 2; m.recovery++; }
        }
        if (ac != 5 && prev_ac[p] == 5 && m.valid && !m.done) {
            m.done = true;
            // the round intro's pose (state 5, then 0x11) is no move: drop it, keeping whatever was shown before
            if (!m.seen_live && ac != 0 && ac != 2) m = last_shown[p];
        }
        if (m.valid && m.done) last_shown[p] = m;
        // the defender's stun from this move, and who can act first afterwards (standing or walking)
        if (m.valid && m.contact) {
            if (def_state[p] == 0 && (dac == 6 || dac == 7)) { def_state[p] = 1; stun_count[p] = 0; }
            if (def_state[p] == 1) {
                if (dac == 6 || dac == 7) { if (!hw_read32(d + 0x194)) stun_count[p]++; }
                else { m.stun = stun_count[p]; def_state[p] = 2; }
            }
            const bool att_free = ac == 0 || ac == 2, def_free = dac == 0 || dac == 2;
            if (def_state[p] == 2 && !def_ready[p] && def_free) def_ready[p] = now;
            if (m.done && !att_ready[p] && att_free) att_ready[p] = now;
            if (def_ready[p] && att_ready[p] && !m.adv_known) { m.adv_known = true; m.adv = (int)def_ready[p] - (int)att_ready[p]; }
        }
        // tests: SAMS_FDLOG=1 prints each finished move
        static const bool probe = getenv("SAMS_FDLOG") != nullptr;
        static bool logged[2];
        if (ac == 5 && prev_ac[p] != 5) logged[p] = false;
        if (probe && m.valid && m.done && !logged[p] && (!m.contact || m.adv_known)) {
            logged[p] = true;
            fprintf(stderr, "[fd] f%u p%d move: startup %d active %d recovery %d contact %d adv %d stun %d hitstop %d dealt %X raw %X\n",
                    now, p, m.startup + 1, m.active, m.recovery, m.contact, m.adv, m.stun, m.hitstop, m.dealt, m.raw);
        }
        prev_ac[p] = ac;
    }
}
// game.h frame_data: the panel's rows for player p.
static int wr_frame_data(int p, char label[][24], char value[][24], int max) {
    if (p < 0 || p > 1 || !g_fd[p].valid) return 0;
    const FdMove m = g_fd[p];
    int n = 0;
    auto row = [&](const char* l, const char* v) {
        if (n < max) { snprintf(label[n], 24, "%s", l); snprintf(value[n], 24, "%s", v); n++; }
    };
    char b[24];
    row(p == 0 ? "1P last move" : "2P last move", m.done ? "" : "...");
    if (m.seen_live) {
        snprintf(b, sizeof b, "%d", m.startup + 1); row("Startup", b);
        snprintf(b, sizeof b, "%d", m.active); row("Active", b);
    } else if (m.done) row("Startup", "no attack");
    if (m.done) {
        snprintf(b, sizeof b, "%d", m.recovery); row("Recovery", b);
        snprintf(b, sizeof b, "%d", m.startup + m.active + m.recovery); row("Total", b);
    }
    if (m.contact) {
        if (m.adv_known) snprintf(b, sizeof b, "%+d", m.adv);
        else snprintf(b, sizeof b, "...");
        row(m.contact == 1 ? "On hit" : "On block", b);
        if (m.stun >= 0) { snprintf(b, sizeof b, "%d", m.stun); row(m.contact == 1 ? "Hit stun" : "Block stun", b); }
        snprintf(b, sizeof b, "%d", m.hitstop); row("Hit stop", b);
    } else if (m.done) row("Result", "Whiff");
    if (m.damage) {
        snprintf(b, sizeof b, "%.1f%%", m.dealt * 100.0 / 65536.0); row("Damage", b);
        snprintf(b, sizeof b, "%.1f%%", m.raw * 100.0 / 65536.0); row("Base damage", b);
    }
    return n;
}
static void wr_practice_frame(void) {
    wr_fd_frame();
    wr60_frame();
    wr_practice_dips();
    static PracticeHold clock, select;
    static PracticeMeter hp[2], rage[2];
    if (g_practice.timer) { practice_hold(clock, 0x802F7FD8u - 0x5638u, 2); practice_hold(select, 0x8026EB30u, 2); }
    else clock.held = select.held = INT32_MIN;
    if (!hw_read8(0x802FB9BFu)) return;             // only in stage scenes
    for (int p = 0; p < 2; p++) {
        const uint32_t s = wr_state(p);
        if (!s) continue;
        if (g_practice.health[p]) {
            const int32_t v = (int32_t)hw_read32(s), n = practice_meter(hp[p], g_practice.health[p], v, 0x10000, 0x800);
            if (n != v && v > 0) hw_write32(s, (uint32_t)n);
        }
        if (g_practice.gauge[p]) {
            const int32_t v = (int32_t)hw_read32(s + 8), n = practice_meter(rage[p], g_practice.gauge[p], v, 0x10000, 0x800);
            if (n != v) hw_write32(s + 8, (uint32_t)n);
        }
    }
    s_clock_end = (int32_t)hw_read32(0x802F7FD8u - 0x5638u);
}
// func_80175514 at 0x801755FC (recomp/sams64_2.toml): v1 = the hit player's state, s1 = "can't be knocked out".
extern "C" void game_damage_hook(recomp_context* ctx) {
    const uint32_t s = (uint32_t)ctx->r3;
    if (g_practice.framedata) {
        const uint32_t def = (uint32_t)ctx->r16;          // s0 = the hit player's object
        for (int p = 0; p < 2; p++)
            if (wr_obj(1 - p) == def && g_fd[p].valid) {
                g_fd[p].damage = true;
                g_fd[p].dealt += (int)(int32_t)ctx->r19;  // s3 = the damage dealt
                g_fd[p].raw += (int)(int32_t)hw_read32(def + 0x138);
            }
    }
    for (int p = 0; p < 2; p++)
        if ((g_practice.health[p] || g_training_mode) && s && s == wr_state(p)) ctx->r17 = 1;
}
// The animation viewer (GUSO TOOL > MOTION; NOTES.md, "Warriors Rage: the animation viewer"): its rows are words at
// 0x80200AF0: DISP, CHARA, DOUBLE, MAIN, SECOND, OVERLAP, (+0x18 ?), MODE, FRAME, RATE (%). The model is the object
// at [0x80200B18] (0x802221E0): +0x20 / 24 / 28 POS X / Y / Z (floats), +0x34 / 38 / 3C ROT X / Y / Z (0x10000 = a
// turn; the rows show degrees). func_8010CA60 (object, animation, ...) starts an animation and sets ROT from it
// (MAIN 22 of Haohmaru turns it 60 degrees about Y). game_anim_hook, at its end, puts ROT back to 0 for the viewer's
// model when "Viewer: hold ROT at 0" is on, before the frame is drawn.
static bool wr_viewer_up(void) { return hw_read8(0x802F27C8u) == 2 && hw_read32(0x80200AF0u) != 0; }
extern "C" void game_anim_hook(recomp_context* ctx) {
    if (!g_settings.viewer_rot_zero || hw_read8(0x802F27C8u) != 2) return;
    const uint32_t obj = (uint32_t)ctx->r17;          // s1 = the object
    if (obj != hw_read32(0x80200B18u) || obj < 0x80000000u || obj >= 0x80800000u) return;
    for (uint32_t off = 0x34; off <= 0x3C; off += 4) hw_write32(obj + off, 0);
}
// The shadow under each fighter is ten flat blob blocks from the polygon ROM's 0x25Bxxx pieces (texture page 8,
// palette 0x400), one set per character (Haohmaru 25B8B8-25B913, Nakoruru 25B921-25B97C; flags word 0). The
// viewer's option leaves them out of the picture.
static bool wr_skip_3d_block(uint32_t rom, uint16_t flags) {
    return g_settings.viewer_no_shadow && flags == 0 && (rom >> 12) == 0x25B && wr_viewer_up();
}

// The character names' capitals (and INSERT COIN, the same letters in another palette): the title-screen menu's
// lettering (game.h font_strips).
static const FontStrip k_font_strips[] = {
    {0x28653, 6, "GALFORD"}, {0x28659, 6, "GENJURO"}, {0x286F3, 7, "NAKORURU"}, {0x28708, 7, "HAOHMARU"},
    {0x286FA, 7, "RIMURURU"}, {0x01000, 6, "SOGETSU"}, {0x28554, 5, "TAIZAN"}, {0x28559, 5, "HANZO"},
    {0x28545, 5, "KAZUKI"}, {0x2854F, 5, "HANMA"}, {0x2830D, 4, "SHIKI"}, {0x28311, 4, "YUGA"}, {0x28315, 4, "ASRA"},
    {0x28309, 4, "UKYO"}, {0x28C13, 9, "INSERT COIN", 1},
};
// The developers' readouts (debug switches BOX HIT, PRACTICE, DISTANCE, SCORE, DAMAGE; g_practice.readouts bits 0-4,
// SAMS_PRACTICE ro=) are no longer in the pause menu (user, 2026-11-28: Frame data covers them).

// Clean screenshots (game.h dev_text_layers): while the debug menu (and its tools) is up, its text layer.
static int wr_dev_text(void) { return hw_read8(0x802F27C8u) == 2 ? 1 : 0; }

// "Use character themes in Arcade Mode" (game.h remap_song, settings char_themes). In versus mode the game plays the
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
// quiet. Those are let through: any fade once a fight (the flag on for FIGHT frames or more) against the opponent
// whose theme plays has taken place. The fades as a stage's theme starts (the first stage's jingle, the next
// opponent's theme) come before its fight: they stay ignored. After one, the theme is silent until a song is asked
// for or the opponent changes.
// (Fixed 2026-11-28, user: the music sometimes carried on into the cutscenes. Only fades within 200 frames of the
// flag having been on for 120 frames in a row were let through; at 60 FPS the flag is set and cleared every other
// frame, so in a live round that count started over each frame, and a round of more than ~200 frames at 60 had its
// end-of-fight fade ignored. The flag is now latched for 30 frames, as wr60_frame does, and there is no time limit.)
constexpr int FIGHT = 120, FLAG_LATCH = 30;
static int s_stage_frames = 0;                  // frames the stage flag has been on (latched)
static int s_flag_off = 100000;                 // frames since the stage flag was last seen set
static bool s_fought = false;                   // a fight against s_opp since its theme began
static bool s_faded = false;                    // a fade got through: the theme isn't playing
static int s_opp = -1;                          // the opponent whose theme it was
// "Use character themes in Arcade Mode" applies with a file soundtrack only (Original (CD) / Arranged): with System
// Audio the arcade's own music plays as it was (user, 2026-11-28).
static bool wr_themes_on(void) { return g_settings.char_themes && g_settings.soundtrack != SOUNDTRACK_SYSTEM; }
static int wr_remap_song(int song) {
    const bool generic = song == 0x11 || song == 0x12 || song == 0x14 || song == 0x17 || song == 0x1A;
    if (!wr_themes_on() || !generic) { s_generic = -1; s_theme_on = false; return -1; }
    const int theme = wr_theme_for(wr_character(hw_read8(0x802FC867u)), song);
    if (s_theme_on && theme == s_playing && !s_faded) { s_generic = song; return -2; }   // already playing: don't restart it
    s_faded = false;
    if (hw_read8(0x802FC867u) != s_opp) { s_fought = false; s_stage_frames = 0; }
    s_opp = hw_read8(0x802FC867u);
    s_generic = song;
    s_playing = theme;
    s_theme_on = s_playing != song;
    return s_theme_on ? s_playing : -1;
}
static bool wr_keep_music(void) {
    if (!s_theme_on || !wr_themes_on()) return false;
    if (s_fought) {                            // after (or late in) the fight: the game ends the music
        fprintf(stderr, "[sound] fade in a fight: the theme stops (a fight just ended)\n");
        s_faded = true;
        return false;
    }
    return true;
}
static void wr_themes_frame(void) {
    s_flag_off = hw_read8(0x802FB9BFu) ? 0 : std::min(s_flag_off + 1, 100000);
    s_stage_frames = s_flag_off < FLAG_LATCH ? std::min(s_stage_frames + 1, 100000) : 0;
    if (s_stage_frames >= FIGHT && hw_read8(0x802FC867u) == s_opp) s_fought = true;
    if (s_generic < 0) return;
    if (s_faded) {                              // silent after a fight's fade, until the opponent changes
        if (hw_read8(0x802FC867u) == s_opp) return;
        s_faded = false;
        s_playing = -1;
    }
    if (!wr_themes_on()) { s_generic = -1; s_theme_on = false; return; }
    const int want = wr_theme_for(wr_character(hw_read8(0x802FC867u)), s_generic);
    if (want == s_playing) return;
    s_fought = false;                           // a new opponent: the last fight's fades are over
    s_stage_frames = 0;                         // (and its fight is counted from now)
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

// Achievements (achievements.h; NOTES.md "Achievements"). Which sides people play: the words 0x802438EC / 0x80243908. A
// player's state ([gp+0x3448 + 4 * player]) has the health at +0, the rounds won in this fight at +0x14 and the one-player
// game's fights won at +0x18, which goes up in the frame the last round is won: 10 once Yuga is beaten. Gandara (0C) steps
// in when both sides are a round from winning (func_8015F124) and the fight then counts as his.
static const AchCharacter k_ach_chars[] = {
    {"haohmaru", "Haohmaru"}, {"nakoruru", "Nakoruru"}, {"genjuro", "Kibagami Genjuro"}, {"ukyo", "Tachibana Ukyo"},
    {"galford", "Galford"}, {"hanzo", "Hattori Hanzo"}, {"kazuki", "Kazama Kazuki"}, {"sogetsu", "Kazama Sogetsu"},
    {"hanma", "Yagyu Hanma"}, {"shiki", "Shiki"}, {"rimururu", "Rimururu"}, {"asura", "Asura"}, {"taizan", "Morozumi Taizan"},
};
static bool wr_ach_match(AchMatch* m) {
    const uint32_t in0 = hw_read32(0x802438ECu), in1 = hw_read32(0x80243908u);
    if (in0 + in1 != 1) return false;                        // nobody, or two players
    const int h = in0 ? 0 : 1;
    const uint32_t gp = 0x802F7FD8u, me = hw_read32(gp + 0x3448u + 4u * h), cpu = hw_read32(gp + 0x3448u + 4u * (1 - h));
    if ((me >> 24) != 0x80 || (cpu >> 24) != 0x80 || (me | cpu) & 3) return false;
    const int c = wr_character(hw_read8(0x802FC863u + 4u * h));
    m->human = h;
    m->character = c <= 0x0A ? c : c == 0x20 ? 11 : c == 0x21 ? 12 : -1;
    m->opponent = hw_read8(0x802FC863u + 4u * (1 - h));
    m->rounds[0] = (int)hw_read32(me + 0x14);
    m->rounds[1] = (int)hw_read32(cpu + 0x14);
    m->health = (int32_t)hw_read32(me);
    m->match = hw_read32(me + 0x18);
    m->last_match = 10;
    return true;
}
static bool wr_ach_dev_tools(void) {
    if (hw_read32(0x802F27C8u)  & 0x02) return true;         // the debug menu is up
    for (uint32_t a = 0x80242390u; a < 0x802423A0u; a++) if (hw_read8(a)) return true;   // DEBUG DIP 1-16
    return false;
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
};

// A fighter's model ([object + 4]) has its 3x4 matrix at +0x4C (rows = his front, up and side in the world), made from his
// angles, whatever the pose. The game does the camera itself: its matrix is at [0x802FB328].
static bool wr_fighter_axes(int p, const float*, float* rows) {
    const uint32_t o = wr_obj(p), m = o ? hw_read32(o + 4) : 0, cam = hw_read32(0x802FB328);
    if (m < 0x80000000u || m >= 0x80800000u || cam < 0x80000000u || cam >= 0x80800000u || ((m | cam) & 3)) return false;
    float v[9];
    for (int i = 0; i < 9; i++) { const uint32_t w = hw_read32(cam + 4 * i); memcpy(&v[i], &w, 4); }
    return axes_to_view(m + 0x4C, v, 3, rows);
}

// [0x802FB328]: 3 rows of rotation, then what is added after it.
static bool wr_view_camera(const float*, float* view, float* eye) {
    const uint32_t cam = hw_read32(0x802FB328);
    if (cam < 0x80000000u || cam >= 0x80800000u || (cam & 3)) return false;
    float v[12];
    for (int i = 0; i < 12; i++) { const uint32_t w = hw_read32(cam + 4 * i); memcpy(&v[i], &w, 4); if (!(v[i] > -1e5f && v[i] < 1e5f)) return false; }
    for (int i = 0; i < 3; i++) {
        const float l = v[3 * i] * v[3 * i] + v[3 * i + 1] * v[3 * i + 1] + v[3 * i + 2] * v[3 * i + 2];
        if (!(l > 0.9f && l < 1.1f)) return false;
        eye[i] = -(v[9] * v[3 * i] + v[10] * v[3 * i + 1] + v[11] * v[3 * i + 2]);
    }
    memcpy(view, v, 9 * sizeof(float));
    return true;
}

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
    wr_dev_text,
    wr_practice_frame,
    true,                       // practice_extras: hit spheres and readouts
    true,                       // viewer_options
    wr_skip_3d_block,
    {"Off", "Player 1 attacking", "Player 2 attacking", "All"},
    "The developers' collision display in fights (debug switch HIT BALL): Player 1 attacking shows player 1's attack "
    "spheres and player 2's body; All shows every sphere of both. Offline only; not kept.",
    nullptr, 0,                 // readouts: none in the menu
    wr_frame_data,
    wr_training_route,
    k_font_strips, (int)(sizeof k_font_strips / sizeof k_font_strips[0]),
    // game_on_ram: 0 in the attract mode (title, demo fights, also after a game over) and on the continue screen,
    // 1 from the Start that begins a game. (2026-11-29: it is player 1's "in the game" byte: it drops to 0 when player 1
    // loses a versus match while player 2 plays on; player 2's is game_on2_ram, 0x8024390B. Found by RAM dumps of
    // mirrored versus runs, either side winning.) credits_ram: the credit count (0x80007F27 / 2F are copies). Found by RAM
    // dumps over attract, demo fights, a one-player game and its game over; checked in a window with the settings
    // and save memory in use (0x80242C8B, tried first, goes non-zero there during start-up: not a "playing" flag).
    // credits_split_ram: the live copy of VS MODE (save memory +3517): on, each side has its own credits (player 2's at
    // 0x802F27A7) and the screen shows both; off, both slots feed 0x802F27A3.
    0x802438EFu, 0x802F27A3u, 0x802423ABu,
    wr_hide_sprite,
    wr_versus_select_ready,
    true,                       // fights_60fps
    true,                       // mirror_left
    0x8024390Bu,                // game_on2_ram: player 2 in the game
    nullptr, nullptr,           // sprite_picture, movelist_id
    wr_ach_match, "wr", k_ach_chars, (int)(sizeof k_ach_chars / sizeof k_ach_chars[0]), 0x0C, wr_ach_dev_tools,
    wr_fighter_axes, wr_view_camera,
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
