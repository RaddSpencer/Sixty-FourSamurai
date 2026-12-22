// Achievements (achievements.cpp): clearing the game with each character, defeating Gandara, a double perfect against the
// computer, and beating the final boss without losing a round. Sent to RecompLauncher when it started the game (Recomp
// Achievements, thirdparty/recompachievements); always kept in achievements.ini / achievements_<game>.ini.
#pragma once
#include <stdint.h>

// What a game's file reports about a one-player game against the computer, once per emulated frame (GameInfo::ach_match).
struct AchMatch {
    int human;            // the side the human plays (0 / 1)
    int character;        // the human's character: an index into GameInfo::ach_characters, -1 = none of them
    int opponent;         // the computer's character id
    int rounds[2];        // rounds won in this match: [0] the human's, [1] the computer's
    int32_t health;       // the human's health, 0x10000 = full
    uint32_t match;       // matches won in this game: goes up in the frame a match is won
    uint32_t last_match;  // `match` once the final boss is beaten
};
struct AchCharacter { const char* key; const char* name; };

void ach_init(void);              // once, before the game boots
void ach_frame(void);             // once per emulated frame, after the game's own hooks
void ach_shutdown(void);          // before the program ends or restarts
