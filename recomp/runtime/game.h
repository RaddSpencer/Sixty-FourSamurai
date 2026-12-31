// What differs between the Hyper Neo Geo 64 games this runtime can run. Exactly one file from
// runtime/games/ is built (the build script picks it from the game being built); it defines g_game
// and the game hooks below. Everything else in the runtime is the same board.
#pragma once
#include <stdint.h>
#include "recomp.h"

#ifdef __cplusplus
extern "C" {
#endif

// One ROM file of a MAME region: the file name and its MAME load offset.
struct GameRom { const char* file; uint32_t offset; };

// One of the arcade operator's settings (the game's Test menu), shown in the pause menu. It is one byte of
// the save memory (nvram), which the game reads directly when it needs it, so writing the byte is all it
// takes (the game picks it up at its next screen or fight). Value v is shown as names[v].
struct GameSetting {
    const char* label;
    const char* help;
    uint16_t nv;            // offset in the save memory (0x1F800000 + nv)
    uint8_t count;          // values 0 .. count - 1
    const char* names[5];
    bool game_page;         // on the Game page (else the Rules page)
};

// A character the select screen doesn't offer (Warriors Rage's bosses), which the pause menu can put in a
// player's place (GameInfo::extra_chars, g_char_pick).
struct GameExtraCharacter { const char* name; uint8_t id; };

// GameInfo::wide_screens. A primary entry decides that the screen is shown wide; a helper entry (primary = false)
// only mirrors its layer's margins on a screen a primary entry matched (e.g. an empty or common layer). A helper
// with hash 0 matches whatever its layer shows. group: a helper in a group (not 0) applies only when a primary entry
// of the same group matched.
struct WideScreen { int layer; uint64_t hash; int strip; bool primary; int group = 0; };

// One of the developers' on-screen readouts a practice option can turn on (GameInfo::readouts).
struct PracticeReadout { const char* label; const char* help; };

// A strip of the game's lettering in the sprite ROMs (GameInfo::font_strips): the 8bpp sprite tile code of its first
// 16x16 tile (as the sprite dumps name it), how many tiles wide, the capitals it shows (spaces between words), and
// whether it is in another style than the first strips (its letters are scaled to their height; used only for
// letters they lack).
struct FontStrip { uint32_t code; int cols; const char* text; int other_style; };

struct GameInfo {
    const char* name;            // MAME set name, e.g. "sams64"
    const char* title;           // window title and messages
    const char* rom_folder;      // the game's ROMs: <rom dir>/<rom_folder>/
    // Program: MAME ROM_LOAD32_WORD_SWAP into the 32 MB cart region (offset 0 = upper half of each word).
    GameRom prg[8];
    // Tiles: ROM_LOAD16_BYTE into a region of scrtile_size bytes.
    uint32_t scrtile_size;
    GameRom scrtile[8];
    // Sprites: ROM_LOAD32_BYTE into a region of sprtile_size bytes.
    uint32_t sprtile_size;
    GameRom sprtile[8];
    // 3D textures, region "textures0": plain ROM_LOADs, 16 MB.
    GameRom textures[4];
    // Polygon data: ROMX_LOAD with ROM_GROUPWORD | ROM_SKIP(4), groups of three chips, verts_size bytes.
    uint32_t verts_size;
    GameRom verts[6];
    // Sound samples (L7A1045): plain ROM_LOADs, 16 MB region (missing chips read as zero).
    GameRom sound[4];
    // Buriki One's extras found in its RAM (fight state, Silber, the operator settings in the pause menu).
    // Off for other games until the same things are found in them.
    bool buriki_extras;
    // Widescreen: a RAM byte that is non-zero while a stage scene (fight, intro, demo) is on screen, or 0
    // for none. (Buriki One instead looks for its perspective floor tilemap, video.cpp.)
    uint32_t stage_flag_ram;
    // The operator settings the pause menu offers (none for Buriki One: it has its own table in hw.cpp).
    const GameSetting* settings;
    int nsettings;
    // A debug menu the developers left in: writing 02 to this RAM byte (KSEG0 address) in the attract mode
    // opens it. 0 for none. The pause menu offers it (Game page).
    uint32_t debug_menu_ram;
    // Frames the stage flag must stay set before the picture goes wide (0: at once).
    int stage_flag_settle;
    // Called after the pause menu writes a setting's save-memory byte (nv offset, value), for games that
    // keep more than that one byte (Warriors Rage: a second copy, a checksum and a live copy in RAM).
    void (*setting_written)(uint32_t nv, uint8_t value);
    // Training mode (pause menu, Game page; offline only): called every frame with g_training_mode,
    // 0 = off, 1 = the dummy is player 2 (the player is player 1), 2 = the dummy is player 1. The dummy joins as a
    // second player (input.cpp) and in fights presses nothing; both players' health and the clock stay full.
    // nullptr: the game has no training mode.
    void (*training_frame)(int mode);
    // The RAM bytes holding each player's character id (KSEG0 addresses), for the pause menu's Moves page
    // (frontend/movelist.cpp). 0: no Moves page.
    uint32_t char_id_ram[2];
    // A song the game asks for (request 01 NN) -> the song to play instead, -1 to keep it, or -2 to drop the
    // request (the song it would be swapped for is already playing). Called for every
    // song request (sound.cpp); Warriors Rage's swaps the one-player tracks for character themes when the
    // player turns that on (settings char_themes). nullptr: no such option.
    int (*remap_song)(int song);
    // True while the game's music fades (requests 00 8x) are to be ignored: Warriors Rage's theme swap keeps
    // the opponent's theme through a fight the game would play silent. nullptr: never.
    bool (*keep_music)(void);
    // A character id as the game keeps it -> the character (Warriors Rage: 1x is the Rasetsu / "Bust" version
    // of character 0x). For the themes, and for the Moves page when a version has no section of its own.
    // nullptr: the ids are the characters.
    int (*character_of)(int id);
    // Characters the pause menu can put in a player's place ("Player 1 plays as"), and how many. The game's
    // file applies g_char_pick in its per-frame hook (training_frame).
    const GameExtraCharacter* extra_chars;
    int nextra_chars;
    // Which players' "plays as" rows the pause menu shows: bit 0 player 1, bit 1 player 2 (0: both), and the
    // help line for player 2's (nullptr: the usual one).
    uint8_t extra_chars_sides;
    const char* extra_chars_p2_help;
    // A debug menu opened by asking the game's code rather than writing debug_menu_ram (SS64: its trigger
    // function, sams64.cpp), closed by pressing a button (player, input index of input.cpp, 0 = none), and a
    // RAM byte that is non-zero while it is open (so the pause menu sees the game leave it).
    void (*debug_menu_request)(void);
    int debug_close_player, debug_close_button;
    uint32_t debug_mode_ram;
    // The game's animation viewer, switched by a bit of the save memory (SS64: debug DIP 2's SEQ TOOL, +2011
    // bit 0x80); 0 for none. Shown as "Animation viewer (in fights)" on the Game page.
    uint16_t viewer_nv;
    uint8_t viewer_bit;
    // Called every frame (hw.cpp), for games that need it without a training mode (SS64's "plays as").
    void (*frame_hook)(void);
    // The frame by which the start-up (BIOS tests, warning screen) is over: the "Skip the start-up" setting
    // runs up to here unseen (video.cpp video_set_turbo). 0: no skipping.
    uint32_t boot_frames;
    // --start-viewer: schedule what gets the game into its animation viewer (input.h input_schedule_*) and
    // return the frame by which it is there (run up to it unseen). nullptr: no such shortcut.
    uint32_t (*start_viewer)(void);
    // The developers' tools read player 2's buttons (SS64): while this returns true, player 1's directions and
    // buttons (not Start or coin) are copied to player 2, so one controller works them (input.cpp).
    bool (*p1_drives_p2)(void);
    // What of the picture to draw while a developers' tool is up (video.cpp): 0 everything, 1 only tilemap 0
    // (the debug menu's text) on the backdrop, 2 tilemap 0 and the 3D layer (the animation viewer).
    int (*debug_view)(void);
    // How many frames stage_flag_ram must stay 0 before a widescreen picture goes back to 4:3 (video.cpp);
    // 0 = 30. SS64's flag is 0 for ~100 frames at a time while the camera turns with the fighters
    // sidestepping (D held), which dropped the picture to 4:3 mid-fight.
    int stage_flag_off;
    // Widescreen for flat 2D screens (menus, select screens): when an enabled tilemap layer's 16K tile words
    // hash (FNV-1a 64 over the big-endian words, video.cpp) to one of these, the screen is shown wide and that
    // layer's margins are filled by mirroring its outermost `strip` columns back and forth. Other layers draw
    // their own map in the margins as usual (wrapping panoramas fill in by themselves).
    const WideScreen* wide_screens;
    int n_wide_screens;
    // The developers' text on screen right now, as a mask of tilemap layers (bit n = layer n), which the clean
    // screenshot leaves out (the debug menu, the animation viewer's rows). nullptr / 0: none.
    int (*dev_text_layers)(void);
    // Practice options (pause menu, Game page; offline; g_practice): called every frame to apply them. The game's
    // file also clamps damage in its damage hook (game_damage_hook) so a protected player can't be knocked out.
    // nullptr: no such options.
    void (*practice_frame)(void);
    // The game has the hit spheres and readouts of Practice (Warriors Rage's debug switches).
    bool practice_extras;
    // The animation viewer's options (settings viewer_rot_zero / viewer_no_shadow) apply to this game.
    bool viewer_options;
    // The 3D renderer leaves out a polygon block when this returns true (rom = its offset in the polygon ROM,
    // flags = the packet's flags word). Picture only. nullptr: draw everything.
    bool (*skip_3d_block)(uint32_t rom, uint16_t flags);
    // With practice_extras: the "Hit spheres" choices (Off and three more) and their help, and the readouts
    // (Practice::readouts bit n = readouts[n]; at most 5).
    const char* hitbox_names[4];
    const char* hitbox_help;
    const PracticeReadout* readouts;
    int nreadouts;
    // Frame data (Practice::framedata): fills up to max rows (label, value) about player's last move; returns how
    // many (0: nothing to show). Called by the overlay as it draws. nullptr: the game has none.
    int (*frame_data)(int player, char label[][24], char value[][24], int max);
    // Training mode, on the select screen: true while the player's (side `player`) controls should steer the dummy
    // (side 1 - player) instead: after the player has picked, until the dummy has. nullptr: the dummy picks with
    // its own side's controls.
    bool (*training_route)(int player);
    // Strips of the game's own lettering, for the title-screen menu (frontend/game_font.cpp). nullptr: none.
    const FontStrip* font_strips;
    int nfont_strips;
    // A RAM byte that is 1 while a game is being played (0 in the attract mode, the demo fights included), and
    // the credit count's byte. With game_on_ram, Start outside a game opens the front end's mode menu (Arcade / Versus
    // / Training, input.cpp), which puts in coins only while credits_ram reads 0. 0: no mode menu.
    uint32_t game_on_ram;
    uint32_t credits_ram;
    // Non-zero while credits are kept per side (player 2's at credits_ram + 4): 0 = shared, at credits_ram.
    uint32_t credits_split_ram;
    // The 2D renderer leaves out a sprite when this returns true (tile = its first 16x16 tile as the sprite dumps
    // name it, 8bpp; cols x rows its chain). Picture only. nullptr: draw every sprite.
    bool (*hide_sprite)(uint32_t tile, int cols, int rows);
    // True once both players are choosing on the character select screen: the mode menu's Versus / Training run
    // unseen (fast) from the choice up to here (input.cpp). nullptr: no skipping.
    bool (*versus_select_ready)(void);
    // The game can run its fights at 60 updates a second (setting fights_60fps; games/<game>.cpp does it).
    bool fights_60fps;
    // The game can draw and play a fighter facing left as a mirror image (setting mirror_left; games/<game>.cpp does it).
    bool mirror_left;
    // Warriors Rage: game_on_ram is player 1's "in the game" byte and this is player 2's (1 while that side plays). The
    // game is on while either is 1, and in a Versus from the mode menu the side whose byte drops after a match is the
    // loser, who rejoins for the next one (setting versus_reselect; input.cpp). 0: game_on_ram covers the whole game.
    uint32_t game_on2_ram;
    // A picture to draw in a sprite's place, with its position, zoom, depth and fades (video.cpp; sprite_art.h). tile,
    // cols, rows as for hide_sprite; x = its left edge, pal its palette bank. nullptr: the sprite itself. Picture only.
    const struct SpritePicture* (*sprite_picture)(uint32_t tile, int cols, int rows, int x, uint32_t pal);
    // The section of the move list ([character XX]) for a player's character, -1 for none, where the character id
    // alone doesn't tell (SS64: the style is a byte of its own). nullptr: the byte at char_id_ram.
    int (*movelist_id)(int player);
    // Achievements (achievements.h). ach_match fills in the one-player game against the computer being played and
    // returns true, or returns false (attract mode, two players). ach_prefix: the event names' first part; ach_gandara:
    // Gandara's character id; ach_dev_tools: true while the developers' switches are set. nullptr: no achievements.
    bool (*ach_match)(struct AchMatch* m);
    const char* ach_prefix;
    const struct AchCharacter* ach_characters;
    int nach_characters;
    int ach_gandara;
    bool (*ach_dev_tools)(void);
    // Cel shading: which way fighter p (0, 1) is aligned, whatever the pose: three unit rows, his front, up and side, as
    // the camera sees them. camera = the 3D hardware's camera rotation (4x4, rows). Reads RAM only. false / nullptr: not
    // known (video3d.cpp then goes by the hips).
    bool (*fighter_axes)(int p, const float* camera, float* rows);
    // The view of the picture being drawn, for moving clothes (cloth3d.cpp): the rotation from the world (Y up) to the camera
    // (3 rows) and the camera's place in it, in game units. camera: as above. Reads RAM only. false / nullptr: not known.
    bool (*view_camera)(const float* camera, float* view, float* eye);
};

// The practice options, set by the pause menu. timer: 1 = the fight clock and the select screen's timer stand
// still. health, gauge (per player): 0 normal, 1 infinite (always full), 2 recover (health: never below 1, and
// refills shortly after the last hit; gauge: refills shortly after it is spent or has drained).
// hitbox: the developers' collision display in fights (0 off, 1-3 as GameInfo::hitbox_names); readouts: bits of
// the developers' on-screen numbers (GameInfo::readouts). Both only for games with GameInfo::practice_extras.
// framedata: 1 = the frame data panels (GameInfo::frame_data).
struct Practice { int timer; int health[2]; int gauge[2]; int hitbox; int readouts; int framedata; };
extern struct Practice g_practice;

extern const struct GameInfo g_game;
extern int g_training_mode;
extern int g_char_pick[2];    // per player: 0 = as chosen, else 1 + an index into g_game.extra_chars (pause menu)   // set by the pause menu (hw.cpp calls g_game.training_frame with it)

// Deliver the pending interrupt (hw.cpp has already checked the CPU accepts it and saved the CPU
// state; it restores it afterwards). Each game's exception handler does this its own way.
void game_irq_dispatch(uint8_t* rdram, recomp_context* ctx);

// How much wider than the arcade's the game was told its view is (1 = not widened). For widescreen the
// game's own culling is widened (games/<game>.cpp, game_view_hook); its projection packets then carry
// the wider edges and video3d.cpp divides them by this to keep the 4:3 picture as it was.
float game_view_widen(void);

#ifdef __cplusplus
}
#endif

// For GameInfo::fighter_axes: the 3x3 rotation at RAM address m times a view rotation (rows, `stride` floats apart).
// false when either isn't a rotation. (video3d.cpp)
bool axes_to_view(uint32_t m, const float* view, int stride, float* rows);
