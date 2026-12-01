// Player controls: keyboard + XInput gamepads -> the 8 input ports the HNG64 I/O board reads.
#pragma once
#include <stdint.h>

// Bit layout of MAME's INPUT_PORTS(hng64_fight), all active low (0 = pressed):
//   IN4: P1 up 01, down 02, left 04, right 08, button 1-4 10/20/40/80
//   IN5: P2 up 02, down 04, left 08, right 10, button 1-3 20/40/80
//   IN6: P2 button 4 01
//   IN7: service 01, test 02, coin 1 04, coin 2 08, start 1 40, start 2 80
//   IN0-IN3: unused (0xFF)
struct InputFrame {
    uint8_t port[8];
};

// Sample the host keyboard/gamepads. Called once per emulated frame (at vblank), so the game
// sees one consistent input state per frame. This is also the hook for replays and netplay.
void input_sample_frame(void);
// Training mode (g_training_mode 1: the dummy is player 2, 2: player 1): put the dummy's side in the game (a coin
// and Start, over the next frames), so the opponent is a second player who, in fights, presses nothing.
void input_dummy_join(int side);
// The title-screen mode menu (GameInfo::game_on_ram): the side steering it (-1: closed) and the chosen row
// (0 Arcade, 1 Versus, 2 Training).
int input_title_menu(int* row);
// Hold one control of a player (0 / 1; button as input.cpp's Btn: 0 up .. 4-7 buttons A-D, 8 start) for some
// frames, on top of the player's own controls (the pause menu's "Close the debug menu" on SS64).
void input_press(int player, int button, int frames);
// Scripted steps on top of the player's own controls, by emulated frame: hold a control (button as input.cpp's
// Btn: 0 up, 1 down, 2 left, 3 right, 4-7 A-D, 8 start, 9 coin) for some frames, or call a function then.
void input_schedule_press(uint32_t frame, int player, int button, int frames);
void input_schedule_call(uint32_t frame, void (*fn)(void));
const InputFrame& input_current(void);
void input_print_help(void);

// Replace host input with a script: "frame=control,control;frame=..." (see input.cpp).
void input_set_script(const char* script);
bool input_scripted(void);   // an --input-script is driving the controls (tests)
