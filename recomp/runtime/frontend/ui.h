// Overlay UI: the pause menu, toast notifications and the frame-rate counter.
// Platform independent: it lays everything out in a virtual space 1080 units tall (width follows the window)
// and draws through the small uip_* interface, implemented per platform (fe_ui_d3d11.cpp).
// Colours are 0xRRGGBBAA.
//
// Adapted from ReLayer (port/ui/ui.h), Copyright (c) 2026 The ReLayer project, MIT License
// (see LICENSE-ReLayer.txt in this folder).
#pragma once
#include <stdint.h>

enum { UI_FONT_BODY, UI_FONT_VALUE, UI_FONT_SMALL, UI_FONT_HEAD, UI_FONT_TITLE, UI_FONT_COUNT };

// ---- drawing, provided by the platform ----
// rounded rectangle with a vertical gradient, optional border; feather > 0 makes a soft shadow
void  uip_rect(float x, float y, float w, float h, float radius, uint32_t top, uint32_t bottom,
               float border, uint32_t border_col, float feather);
void  uip_text(float x, float y, int font, uint32_t col, const char* utf8);   // y = top of the line
float uip_text_w(int font, const char* utf8);
float uip_line_h(int font);
// horizontal gradient rectangle (left -> right)
void  uip_rect_hgrad(float x, float y, float w, float h, float radius, uint32_t left, uint32_t right);
// menu art: the fighting-style portraits (whole, against the right edge), or menu_art.png next to the exe
// (drawn to cover the rectangle); clipped to the rectangle's rounded corners
int   uip_art_available(void);  // 0 none, 1 menu_art.png, 2 a portrait
void  uip_art_next(void);     // show the next portrait (shuffled; called each time the menu opens)
void  uip_art(float x, float y, float w, float h, float radius, float alpha);

// ---- input ----
enum { UI_UP, UI_DOWN, UI_LEFT, UI_RIGHT, UI_OK, UI_BACK, UI_PREV_TAB, UI_NEXT_TAB, UI_CLOSE };
enum { UI_DEV_KEYBOARD, UI_DEV_PAD };
enum { UI_PAGE_DISPLAY, UI_PAGE_AUDIO, UI_PAGE_CONTROLS, UI_PAGE_GAME, UI_PAGE_RULES, UI_PAGE_ONLINE, UI_PAGE_SYSTEM, UI_PAGE_COUNT };

// ---- services the menu needs from the platform ----
// Remappable actions: player * 10 + {0-3 stick up down left right, 4 5 the L and R buttons, 6 7 buttons 3 and 4,
// 8 start, 9 coin}.
struct UiHost {
    void        (*settings_changed)(void);          // apply g_settings and save them
    const char* (*controller_name)(int index);      // NULL when not connected
    const char* (*pad_binding_name)(int action);    // "X", "RB", "VIEW"...
    const char* (*key_binding_name)(int action);    // "Z", "Enter"...
    void        (*start_capture)(int action);       // remap: wait for the next key or button press
    int         (*capturing)(void);                 // action being captured, or -1
    void        (*reset_bindings)(void);
    int         (*get_deadzone)(void);              // percent
    void        (*set_deadzone)(int percent);
    void        (*operator_menu)(void);
    void        (*restart)(void);
    void        (*quit)(void);
    int         (*monitor_count)(void);
    const char* (*monitor_name)(int index);
    int         (*gpu_count)(void);
    const char* (*gpu_name)(int index);
    int         (*running_region)(void);            // the region the board booted with
    const char* (*save_memory_info)(void);          // where the arcade's save memory goes
    // online play (the Online page)
    int         (*online_active)(void);             // an online game is running
    const char* (*online_status)(void);             // "Not connected", or who you are, the ping, the rollbacks
    const char* (*local_address)(void);             // this PC's address on its network, and the port
    void        (*online_host)(void);               // restart as the host of an online game
    void        (*online_join)(void);               // restart and join the game at g_settings.online_address
    void        (*online_leave)(void);              // restart for ordinary play
    int         (*online_ping)(void);               // ms, or -1
    // controls: every controller button on an action; what a stick does in a fight (index = player * 2 +
    // 0 left / 1 right; 0 steps, 1 attacks, 2 off); the controller scheme (0 Modern, 1 Classic, 2 Buttons attack, 3 Custom)
    int         (*pad_binding_count)(int action);
    const char* (*pad_binding_at)(int action, int index);
    int         (*get_stick)(int index);
    void        (*set_stick)(int index, int v);
    int         (*get_scheme)(int player);
    void        (*set_scheme)(int player, int v);
};

void ui_init(const UiHost* host);
void ui_menu_toggle(int device);
void ui_menu_set_page(int page);
// The page with this name in the running game's menu ("display", "controls", ...), or -1. The pages differ
// per game (UI_PAGE_* are Buriki One's order), so look them up by name.
int ui_menu_page_index(const char* name);
// True when the running game is Buriki One, whose menu has its own Game, Rules and Controls pages
// (fe_menu_host.cpp, from game.h).
bool fe_game_buriki(void);
// The running game's title in capitals, for the menu's heading.
const char* fe_game_heading(void);
// The running game's operator settings (game.h GameSetting): how many, what each is, and its value in the
// save memory (-1 while the game hasn't set its save memory up yet). Setting one writes the save memory.
int  fe_setting_count(void);
int  fe_movelist_available(void);     // the Moves page (frontend/movelist.cpp)
int  fe_movelist_side(void);
void fe_movelist_set_side(int side);
int  fe_movelist_japanese(void);
void fe_movelist_set_japanese(int japanese);
void fe_movelist_reload(void);
const char* fe_movelist_title(void);
int  fe_movelist_count(void);
const char* fe_movelist_name(int i);
const char* fe_movelist_input(int i);
const char* fe_movelist_note(int i);
int  fe_movelist_depth(int i);           // 0, or how many levels the move is a follow-up of the one above
int  fe_movelist_parent_rows(int i);     // a follow-up: how many rows up the move it follows is
int  fe_viewer_available(void);       // the game's animation viewer switch (game.h viewer_nv)
int  fe_viewer_get(void);
void fe_viewer_set(int on);
int  fe_char_pick_side_shown(int player);
const char* fe_char_pick_p2_help(void);
int  fe_char_pick_count(void);        // characters the game doesn't offer (game.h extra_chars); 0: no rows
const char* fe_char_pick_name(int i); // 0 = "As chosen"
int  fe_char_pick_get(int player);
void fe_char_pick_set(int player, int v);
int  fe_training_available(void);     // the game has a training mode (game.h training_frame)
int  fe_training_get(void);
void fe_training_set(int mode);
int  fe_debug_menu_available(void);   // the game has a hidden debug menu (game.h debug_menu_ram)
void fe_debug_menu_open(void);
void fe_debug_menu_close(void);
void fe_debug_background_changed(void);   // settings debug_background was changed
int  fe_debug_menu_is_open(void);
void fe_setting_info(int i, const char** label, const char** help, int* count, const char* const** names, bool* game_page);
int  fe_setting_get(int i);
void fe_setting_set(int i, int v);
// Jukebox mode (jukebox.h): the menu becomes the jukebox. Tracks come from tracks.ini; the label is
// "code   name" (the running region's language first).
bool fe_jukebox(void);
int  fe_jukebox_count(void);
void fe_jukebox_track(int i, int* code, const char** label);
void fe_jukebox_play(int code);
void fe_jukebox_stop(void);
[[noreturn]] void fe_jukebox_enter(void);   // restart in jukebox mode
[[noreturn]] void fe_jukebox_leave(void);   // restart for ordinary play
int  ui_menu_visible(void);      // drawn (including the closing animation)
int  ui_menu_wants_pause(void);  // the game should stay paused
void ui_key(int key, int device);
void ui_toast(const char* msg);
// A line of text being typed in the menu (the address on the Online page). While ui_text_editing(), the
// platform sends characters here instead of menu keys: printable ASCII, 8 = backspace, 13 = accept, 27 = cancel.
int  ui_text_editing(void);
void ui_text_input(int ch);
// A message box over everything (online play: waiting for the other player, the game has ended...). The body
// may have several lines. key / label: the hint at the bottom ("Esc", "Cancel"). title = NULL takes it away.
void ui_dialog(const char* title, const char* body, const char* key, const char* label);
// A small notice at the top of the picture until it is set to NULL ("Waiting for the other player").
void ui_notice(const char* text);
void ui_update(float dt);
void ui_draw(float vw, float vh, float fps);
float ui_backdrop(void);         // 0..1: how much to darken and blur the game behind the menu
