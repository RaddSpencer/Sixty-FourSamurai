// Arranged soundtrack: the player's own music files played instead of the game's songs.
//
// The game asks the sound board for a song with the request 01 NN (NN = song number; NOTES.md, "Arranged
// soundtrack"). If the folder music/ next to the game has a file named after that number in two hex digits
// (05.mp3, 0A.flac, ...: anything Windows' Media Foundation decodes), that file plays instead: the request
// becomes 00 81, which fades out whatever the board was playing, and the file is mixed into the game's own
// sound, looping. Songs without a file play the game's own music as usual. The game's 00 8x requests fade
// the file out too. The game doesn't depend on its music (same RAM either way), so this changes nothing
// else.
#pragma once
#include <stdint.h>

// The game asked for song `song`. True: a file plays it, so the board should not (sound.cpp then sends the
// board 00 81 instead). False: no file (or the option is off): the board plays the song.
bool music_request(int song);
// Whether the player has a file for song `song` (and the arranged soundtrack is on). For songs the game
// doesn't have: Warriors Rage's extra character themes (games/sams64_2.cpp, wr_remap_song).
bool music_has_file(int song);
// The game asked for a single sound, request 80 00 or up (effects, voices, the jingle after a match). True: the
// music folder has a file named after the request in four hex digits (81B9.mp3), which plays once beside the
// song, so the board should not play it.
bool music_effect_request(int req);
// The game asked the board to fade its music out (00 8x).
void music_fade(void);
// Mix the playing file into one frame's worth of the game's sound (interleaved stereo, 44.1 kHz).
void music_mix(int16_t* stereo, int frames);
