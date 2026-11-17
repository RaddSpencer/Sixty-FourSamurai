// Jukebox mode: the game's songs, effects and voices, played by its own sound driver on the sound board.
//
// The game still boots (it uploads its sound driver to the board), but its picture is hidden and its own
// requests to the board are ignored; the jukebox sends the requests instead (NOTES.md, "Jukebox"):
// 01 NN = song NN, 20-25 NN = effects and voices, 00 81 = fade the music out.
// Track names come from tracks.ini next to the game (English and Japanese, filled in by the player);
// --jukebox-scan writes that file with every code that makes a sound and empty names.
#pragma once
#include <cstdint>
uint32_t jukebox_ready_frame(void);   // the frame by which the board is the jukebox's (the start-up can run unseen)
#include <stdint.h>
#include <string>
#include <vector>

struct JukeboxTrack {
    uint16_t code;            // the request: 0x01NN song, 0x20NN-0x25NN effect / voice
    std::string en, ja;       // names from tracks.ini (may be empty)
    int notes;                // notes the board started for it in the scan (a hint)
    int loudness = 0;         // its RMS level in the scan (a hint)
    std::vector<uint16_t> same;   // other codes the scan heard play the same sound
};

// --jukebox: jukebox mode. --jukebox-scan FILE: find every code that plays something, write FILE, quit.
void jukebox_set_mode(bool on, const char* scan_file);
bool jukebox_active(void);
// The track list (tracks.ini), loaded on the first call.
const std::vector<JukeboxTrack>& jukebox_tracks(void);
// Play one (stops a song that is playing first), or stop the music.
void jukebox_play(uint16_t code);
void jukebox_stop(void);
// tracks.ini next to the game (or $SAMS_TRACKS).
std::string jukebox_tracks_path(void);
