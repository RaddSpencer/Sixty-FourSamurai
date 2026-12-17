#pragma once

// A player's controls. The first ten are the arcade's own. The game's L and R buttons (FB_B1, FB_B2) step
// left and right in a fight and confirm on every other screen; FB_SELECT and FB_OTHER are those same two
// buttons on the other screens, so that the two jobs can be on different keys and buttons (fe_read_host).
// FB_GUARD holds L and R together in a fight, which is how the game guards.
enum { FB_UP, FB_DOWN, FB_LEFT, FB_RIGHT, FB_B1, FB_B2, FB_B3, FB_B4, FB_START, FB_COIN,
       FB_SELECT, FB_OTHER, FB_GUARD, FB_AB, FB_XY, FB_BX, FB_ABX, FB_COUNT, FB_ARCADE = FB_SELECT };

// Menu actions are local to the frontend. Only the first FB_ARCADE bits reach the board.
constexpr int binding_action(int player, int button) { return player * FB_COUNT + button; }
constexpr int action_pl(int action) { return action / FB_COUNT; }
constexpr int action_fb(int action) { return action % FB_COUNT; }
int bind_combos_enabled();
