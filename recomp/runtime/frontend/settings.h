// Player settings, saved to settings.ini next to the exe. Platform independent.
//
// Adapted from ReLayer (port/ui/settings.h), Copyright (c) 2026 The ReLayer project, MIT License
// (see LICENSE-ReLayer.txt in this folder).
#pragma once

enum { DISPLAY_WINDOW, DISPLAY_BORDERLESS, DISPLAY_EXCLUSIVE };
enum { ASPECT_ARCADE, ASPECT_STRETCH, ASPECT_INTEGER, ASPECT_WIDE };
enum { QUALITY_AUTO, QUALITY_PERFORMANCE, QUALITY_BALANCED, QUALITY_HIGH, QUALITY_ULTRA, QUALITY_EXTREME };
enum { FILTER_SHARP, FILTER_SMOOTH, FILTER_SCANLINES, FILTER_SCANLINES_BRIGHT };
// The Soundtrack option: the board's own music, the player's files (music/NN.*), or the same with arranged
// versions (music/NNa.*) taking a song's place where there is one.
enum { SOUNDTRACK_SYSTEM, SOUNDTRACK_ORIGINAL, SOUNDTRACK_ARRANGED };
enum { PACING_ARCADE, PACING_VSYNC };
enum { REGION_JAPAN, REGION_USA, REGION_WORLD, REGION_COUNT };

struct Settings {
    int display_mode;     // DISPLAY_*
    int window_size;      // index into the window sizes (fe_window.cpp)
    int monitor;          // 0 = the monitor the window is on / primary, else 1-based display number
    int aspect;           // ASPECT_*
    int hud_edges;        // widescreen: 1 = the fight display (health bars, boxes) sits at the screen edges, 0 = arcade position
    int enhanced;         // 1 = high-resolution renderer (when one is plugged in, see hd_hook.h), 0 = original picture
    int quality;          // QUALITY_* (render scale for the high-resolution renderer; Auto adapts)
    int filter;           // FILTER_*
    int layers2d;         // the 2D layers in Enhanced graphics: 0 as the screen filter, 1 sharp, 2 bilinear, 3 smooth
                          // scaling (sharp pixels, soft edges between them), 4 smoothed edges (Scale2x twice, then 3)
    int cel;              // Enhanced graphics' cel shading of the fighters
    int models;           // Enhanced graphics: draw models (models/*.hnm) in place of the fighters: 0 no, 1 the drawn ones first, 2 the others first
    int cloth;            // ... with clothes and hair that move by themselves (cloth3d.cpp)
    int glow;             // Enhanced graphics: slashes, fire, lightning glow and light the fighters
    int pacing;           // PACING_*: the arcade's 59.43 Hz, or the display's vsync when it runs at ~60 Hz
    int gpu;              // 0 = automatic (most video memory), else 1-based adapter number; applies after restart
    int show_fps;
    int volume;           // 0-100
    int mute;
    int soundtrack;       // SOUNDTRACK_*: 0 the game's own songs; 1 the player's music files (music/NN.*) instead;
                          // 2 the same, but music/NNa.* in place of NN.* where it exists
    int arranged_volume;  // 0-100: those files' level against the game's sound
    int debug_background; // 0xRRGGBB: the picture's empty background while the debug menu is open (model viewer)
    int skip_boot;        // 1 = run the start-up (BIOS tests, warning screen) unseen, straight to the attract mode
    int char_themes;      // 1 = Arcade Mode fights play the character themes of versus mode (game.h remap_song), with
                          // a file soundtrack (Original (CD) / Arranged) only
    int fights_60fps;     // 1 = fights at 60 updates a second (game.h fights_60fps; Warriors Rage), offline
    int mirror_left;      // 1 = a fighter facing left is a mirror image (game.h mirror_left; Warriors Rage), offline
    int versus_reselect;  // 1 = when a challenger joins, both players pick their characters again; in a Versus from
                          // the mode menu the loser rejoins after each match (game.h game_on2_ram; Warriors Rage)
    int viewer_rot_zero;  // 1 = the animation viewer keeps ROT X / Y / Z at 0 when an animation starts (game.h viewer_options)
    int viewer_no_shadow; // 1 = the animation viewer draws no shadow under the character
    int unlock_silber;    // 1 = the hidden twelfth fighter is selectable from the start (hw_set_unlock_silber)
    int region;           // REGION_*: which BIOS the board boots with (the game's language); applies after restart
    int online_delay;     // online play: frames between pressing a button and the game seeing it (the host's is used)
    int online_port;      // online play: the UDP port a hosted game listens on
    char online_address[64];   // online play: the address last typed for Join (letters, digits, . : -)
};

extern Settings g_settings;

void settings_defaults(Settings* s);
int  settings_load(Settings* s, const char* path);     // 0 if the file doesn't exist
int  settings_save(const Settings* s, const char* path);
int  settings_set(Settings* s, const char* key_eq_value);   // "key=value" (command line --set); 0 if unknown
int  settings_quality_scale(int quality);              // render scale for a preset, 0 = auto
const char* settings_region_bios(int region);          // BIOS file name in hng64/
void settings_set_address(Settings* s, const char* text);   // online_address, keeping only what an address can hold
