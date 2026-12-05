// Online play for two players: rollback netcode over a direct UDP link (netplay.cpp).
//
// Both copies run the whole game from power-on with the same save memory, options and clock, and feed it the
// same controls for every frame: each player's own, sent to the other and applied a few frames later
// (the input delay). While the other player's controls for a frame have not arrived yet the game carries on
// with a guess (the last ones seen); when the real ones turn out different, the machine is put back to its
// saved state from that frame and the frames since are played again, not drawn (a rollback).
// See NOTES.md, "Online play".
#pragma once
#include <stdint.h>

struct NetplayOptions {
    bool host = false;            // --netplay-host PORT
    const char* join = nullptr;   // --netplay-join ADDRESS[:PORT]
    int port = 7600;
    int delay = 2;                // --netplay-delay N: frames between pressing and the game seeing it (host decides)
    uint32_t max_frames = 0;      // --frames (tests): stop there, once every frame before it is settled
    bool unlock_silber = false;   // the host's setting; the joiner gets it from the host
    const char* nvram_path = nullptr;   // the host's save memory file: its settings are read from it (never written)
    const char* rom_dir = nullptr;      // for the joiner: is the host's region's BIOS here (to restart in it)?
};

// After hw_init (the ROMs are loaded), before the game boots. Online, neither copy loads or saves its save memory
// file: both start from blank and the game sets it up. Waits for the other player, checks both have the same
// program, game, ROMs and region (a joiner in another region is offered a restart in the host's, for the
// session only), and gives the joiner the host's game-play settings as option numbers, which both copies
// write into the session's save memory at the same frame. Returns false (with a message in *error) if that fails.
bool netplay_start(const NetplayOptions& opt, const char** error);

bool netplay_active(void);
// The running game has a known wait point (rollbacks work), so the menu offers online play.
bool netplay_supported(void);
bool netplay_replaying(void);     // inside a rollback: nothing is drawn, the sound board does not run
bool netplay_is_host(void);

// hw_events, once per frame, where the controls are read. May put the machine back to an earlier frame.
// `site` is where in the recompiled code the frame ended (see savestate.h).
void netplay_frame(void* recomp_ctx, const void* site, bool in_irq);
// Make every frame end at one place in the code (hw.cpp's vblank hold; NOTES.md "One frame-end place"), so a
// rollback always finds a state it can load. netplay_start does it; SAMS_VBLHOLD=1 does it in an ordinary run (the
// solo run that netplay tests compare with). No effect for a game without a known idle-loop function.
void netplay_set_vblank_hold(void);
// The program is about to end: the goodbye to the other player now (and the session's numbers in the log), before
// anything slow. Also done at exit; once only.
void netplay_finish(void);
// input.cpp: the two players' controls for the frame that is starting (bit i = control i of input.cpp's list).
void netplay_frame_inputs(uint16_t bits[2]);
// The agreed clock: seconds since 1970 as the host's local time, advancing with the frame number.
int64_t netplay_clock(uint32_t frame);
// While this copy stands still on purpose (its pause menu is open): keeps telling the other copy it is
// there, so that one waits instead of deciding the connection is lost.
void netplay_idle(void);
// For the Online page: who this player is, the ping, the rollbacks ("" when not playing online); the ping
// in ms (-1 unknown); and this PC's address on its own network.
const char* netplay_status(void);
int netplay_ping(void);
const char* netplay_local_address(void);

// sound.cpp: the game has sent the sound board a command (the latch's contents when the command interrupt
// is raised). During a rollback the board is not given it; see "Sound" in netplay.cpp.
void netplay_sound_command(uint32_t latch);
// sound.cpp, for netplay: give the board a command now.
void sound_inject_command(uint32_t latch);

// input.cpp, for netplay: this player's own controls (the Player 1 keys / pad, or the input script's p1
// names) as bits.
uint16_t input_read_local(void);
