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
    // 0 = off, 1 = the opponent on the right (player 2) can't lose and the clock stays full, 2 = the same
    // with the opponent on the left, 3 = as 1 with player 2 a versus-mode dummy that does nothing (input.cpp). nullptr: the game has no training mode.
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
};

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
