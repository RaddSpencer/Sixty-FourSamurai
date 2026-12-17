// Windows side of the overlay menu: turns keyboard and controller input into menu actions, implements the
// services the menu needs (settings, remapping, restart...), and applies settings to the presenter and audio.
//
// Adapted from ReLayer (port/pc/menu_host.c), Copyright (c) 2026 The ReLayer project, MIT License
// (see LICENSE-ReLayer.txt in this folder). Changes for Buriki One: keyboard remapping, region / restart,
// Back + Start opens the menu, restart relaunches the process.
#include "fe_internal.h"
#include "frontend.h"
#include "settings.h"
#include "ui.h"
#include "../hw.h"
#include "../game.h"
#include "../trail_opacity.h"
#include "../jukebox.h"
#include "../netplay.h"
#include "../input.h"
#include <cstdlib>
#include <cstring>

bool fe_game_buriki(void) { return g_game.buriki_extras; }
int fe_setting_count(void) { return g_game.settings ? g_game.nsettings : 0; }
void fe_setting_info(int i, const char** label, const char** help, int* count, const char* const** names, bool* game_page) {
    const GameSetting& s = g_game.settings[i];
    *label = s.label; *help = s.help; *count = s.count; *names = s.names; *game_page = s.game_page;
}
static uint8_t* setting_byte(int i) {
    const uint32_t nv = g_game.settings[i].nv;
    uint32_t* w = hw_phys_words(0x1F800000u + (nv & ~3u));
    return w ? (uint8_t*)w + ((nv & 3) ^ 3) : nullptr;   // the save memory is host-native 32-bit words
}
int fe_setting_get(int i) {
    if (i < 0 || i >= fe_setting_count()) return -1;
    const uint8_t* b = setting_byte(i);
    return b && *b < g_game.settings[i].count ? *b : -1;
}
void fe_setting_set(int i, int v) {
    if (i < 0 || i >= fe_setting_count() || netplay_active()) return;
    if (uint8_t* b = setting_byte(i)) {
        if (v < 0 || v >= g_game.settings[i].count) return;
        *b = (uint8_t)v;
        if (g_game.setting_written) g_game.setting_written(g_game.settings[i].nv, (uint8_t)v);
        fprintf(stderr, "[options] %s = %s\n", g_game.settings[i].label, g_game.settings[i].names[v]);
    }
}

int g_char_pick[2] = {0, 0};
int fe_char_pick_count(void) { return netplay_active() || jukebox_active() ? 0 : g_game.nextra_chars; }
const char* fe_char_pick_name(int i) { return i <= 0 || i > g_game.nextra_chars ? "As chosen" : g_game.extra_chars[i - 1].name; }
int fe_char_pick_get(int player) { return g_char_pick[player & 1]; }
void fe_char_pick_set(int player, int v) {
    if (netplay_active()) v = 0;
    g_char_pick[player & 1] = v;
    fprintf(stderr, "[options] player %d plays as %s\n", (player & 1) + 1, fe_char_pick_name(v));
}
int fe_training_available(void) { return g_game.training_frame != nullptr && !jukebox_active(); }
int fe_training_get(void) { return g_training_mode; }
void fe_training_set(int mode) {
    if (netplay_active()) mode = 0;   // both sides must run the same game
    if (mode < 0 || mode > 2) mode = 0;
    if (mode && mode != g_training_mode) input_dummy_join(mode == 1 ? 1 : 0);   // the dummy's side joins
    g_training_mode = mode;
    fprintf(stderr, "[options] training mode %d\n", mode);
}
Practice g_practice = {};
// Tests: SAMS_PRACTICE="timer=1,h1=2,h2=1,g1=1,g2=2" sets them from the start.
static struct PracticeEnv {
    PracticeEnv() {
        const char* e = getenv("SAMS_PRACTICE");
        if (!e) return;
        static const char* const keys[] = {"timer", "h1", "h2", "g1", "g2", "hb", "ro", "fd"};
        for (int i = 0; i < 8; i++) {
            char k[16];
            snprintf(k, sizeof k, "%s=", keys[i]);
            if (const char* f = strstr(e, k)) {
                const int v = atoi(f + strlen(k));
                if (i == 0) g_practice.timer = v; else if (i < 3) g_practice.health[i - 1] = v;
                else if (i < 5) g_practice.gauge[i - 3] = v; else if (i == 5) g_practice.hitbox = v;
                else if (i == 6) g_practice.readouts = v; else g_practice.framedata = v;
            }
        }
    }
} s_practice_env;
int fe_practice_available(void) { return g_game.practice_frame != nullptr && !jukebox_active(); }
int fe_practice_extras(void) { return g_game.practice_extras; }
int fe_frame_data_available(void) { return g_game.frame_data != nullptr; }
// which: 0 timer, 1 / 2 player 1 / 2 health, 3 / 4 player 1 / 2 gauge
int fe_practice_get(int which) {
    switch (which) {
    case 0: return g_practice.timer;
    case 1: case 2: return g_practice.health[which - 1];
    case 3: case 4: return g_practice.gauge[which - 3];
    case 5: return g_practice.hitbox;
    case 6: return g_practice.readouts;
    case 7: return g_practice.framedata;
    }
    return 0;
}
void fe_practice_set(int which, int v) {
    if (netplay_active()) v = 0;   // both sides must run the same game
    switch (which) {
    case 0: g_practice.timer = v; break;
    case 1: case 2: g_practice.health[which - 1] = v; break;
    case 3: case 4: g_practice.gauge[which - 3] = v; break;
    case 5: g_practice.hitbox = v; break;
    case 6: g_practice.readouts = v; break;
    case 7: g_practice.framedata = v; break;
    }
    static const char* const names[] = {"timer frozen", "player 1 health", "player 2 health", "player 1 gauge", "player 2 gauge",
                                        "hit spheres", "readouts", "frame data"};
    if (which >= 0 && which < 8) fprintf(stderr, "[options] practice: %s %d\n", names[which], v);
}
int fe_debug_menu_available(void) { return (g_game.debug_menu_ram != 0 || g_game.debug_menu_request) && !jukebox_active(); }
// The same write as MAME's (compiled out) debug key in hng64_v.cpp. The game picks it up in the attract mode.
// Its own "C = RETURN GAME" doesn't respond to any button (nor in MAME), and writing 00 back resumes the game
// but leaves the menu's text on screen. So closing puts back the tilemap words the menu wrote: a copy of the
// tilemap memory is taken on opening, and while the menu is up the game draws nothing else.
// The cart's word at 0x180 is 1 on the release board (0 on the developers'): with 1, the menu's SPECIAL LEVER
// LIST reboots the board (func_8011FE88), and the game's own button combination for the menu is off. While
// the menu is open the word reads 0, so its entries work as the developers' did; closing puts the 1 back.
constexpr uint32_t DBG_RELEASE_FLAG = 0x04000180u;
static uint32_t g_dbg_flag_saved = 0;
static std::vector<uint32_t> g_dbg_tiles;
static bool g_dbg_open = false;
extern int g_backdrop_override;   // video.cpp
static void dbg_backdrop(bool on) { g_backdrop_override = on ? (g_settings.debug_background & 0xFFFFFF) : -1; }
void fe_debug_background_changed(void) { if (g_dbg_open) dbg_backdrop(true); }
constexpr uint32_t DBG_TILEMAP = 0x20100000u, DBG_TILEMAP_WORDS = 0x80000u / 4;
int fe_debug_menu_is_open(void) { return g_dbg_open; }
static bool g_dbg_seen = false;      // request-style (SS64): the game has entered debug mode since the request
void fe_debug_menu_open(void) {
    if (!fe_debug_menu_available() || netplay_active() || g_dbg_open) return;
    if (g_game.debug_menu_request) {   // SS64: ask the game's trigger; its own C (player 2) returns to the game
        g_game.debug_menu_request();
        g_dbg_open = true;
        g_dbg_seen = false;
        dbg_backdrop(true);
        fprintf(stderr, "[options] debug menu requested\n");
        return;
    }
    if (const uint32_t* t = hw_phys_words(DBG_TILEMAP)) g_dbg_tiles.assign(t, t + DBG_TILEMAP_WORDS);
    if (uint32_t* w = hw_phys_words(DBG_RELEASE_FLAG)) { g_dbg_flag_saved = *w; *w = 0; }
    hw_write8(g_game.debug_menu_ram, 0x02);
    g_dbg_open = true;
    dbg_backdrop(true);
    fprintf(stderr, "[options] debug menu opened (%08X = 02)\n", g_game.debug_menu_ram);
}
// Every frame: if the game left the menu itself (SPECIAL LEVER LIST restarts the game, which clears the
// word), only the release flag goes back; the game has redrawn its screens.
void fe_debug_menu_frame(void) {
    if (g_dbg_open && g_game.debug_menu_request) {   // SS64: open until the game's debug-mode byte drops
        const bool on = g_game.debug_mode_ram && hw_read8(g_game.debug_mode_ram) != 0;
        if (on) g_dbg_seen = true;
        else if (g_dbg_seen) {
            g_dbg_open = false;
            dbg_backdrop(false);
            fprintf(stderr, "[options] the game left the debug menu\n");
        }
        return;
    }
    if (!g_dbg_open || hw_read32(g_game.debug_menu_ram & ~3u) != 0) return;
    if (uint32_t* w = hw_phys_words(DBG_RELEASE_FLAG)) *w = g_dbg_flag_saved;
    g_dbg_open = false;
    dbg_backdrop(false);
    fprintf(stderr, "[options] the game left the debug menu\n");
}
void fe_debug_menu_close(void) {
    if (!g_dbg_open) return;
    if (g_game.debug_menu_request) {   // SS64: the menu's own "C = RETURN GAME" (player 2's C)
        if (g_game.debug_close_button) input_press(g_game.debug_close_player, g_game.debug_close_button, 8);
        g_dbg_open = false;
        dbg_backdrop(false);
        fprintf(stderr, "[options] debug menu closed (its own return button)\n");
        return;
    }
    int restored = 0;
    if (uint32_t* t = hw_phys_words(DBG_TILEMAP))
        if (g_dbg_tiles.size() == DBG_TILEMAP_WORDS)
            for (uint32_t i = 0; i < DBG_TILEMAP_WORDS; i++)
                if (t[i] != g_dbg_tiles[i]) { t[i] = g_dbg_tiles[i]; restored++; }
    hw_write32(g_game.debug_menu_ram & ~3u, 0);
    if (uint32_t* w = hw_phys_words(DBG_RELEASE_FLAG)) *w = g_dbg_flag_saved;
    g_dbg_open = false;
    dbg_backdrop(false);
    fprintf(stderr, "[options] debug menu closed (%d tilemap words put back)\n", restored);
}

// The game's animation viewer (game.h viewer_nv / viewer_bit): a bit of the save memory.
static uint8_t* viewer_byte(void) {
    if (!g_game.viewer_nv) return nullptr;
    uint32_t* w = hw_phys_words(0x1F800000u + (g_game.viewer_nv & ~3u));
    return w ? (uint8_t*)w + ((g_game.viewer_nv & 3) ^ 3) : nullptr;
}
int fe_viewer_available(void) { return g_game.viewer_nv != 0 && !jukebox_active(); }
int fe_viewer_get(void) { const uint8_t* b = viewer_byte(); return b && (*b & g_game.viewer_bit) ? 1 : 0; }
void fe_viewer_set(int on) {
    if (uint8_t* b = viewer_byte()) {
        *b = on ? (uint8_t)(*b | g_game.viewer_bit) : (uint8_t)(*b & ~g_game.viewer_bit);
        fprintf(stderr, "[options] animation viewer %s\n", on ? "on" : "off");
    }
}
int fe_char_pick_side_shown(int player) {
    return !g_game.extra_chars_sides || (g_game.extra_chars_sides >> (player & 1) & 1);
}
const char* fe_char_pick_p2_help(void) { return g_game.extra_chars_p2_help; }

// ---- jukebox mode (jukebox.h) ----
int fe_running_region(void);
bool fe_jukebox(void) { return jukebox_active(); }
int fe_jukebox_count(void) { return (int)jukebox_tracks().size(); }
void fe_jukebox_track(int i, int* code, const char** label) {
    static std::vector<std::string> labels;
    const auto& t = jukebox_tracks();
    if (labels.size() != t.size()) {
        labels.clear();
        const bool ja_first = fe_running_region() == REGION_JAPAN;
        for (const JukeboxTrack& k : t) {
            const std::string& a = ja_first ? k.ja : k.en;
            const std::string& b = ja_first ? k.en : k.ja;
            char num[16];
            if ((k.code >> 8) == 0x01) snprintf(num, sizeof num, "%02X", k.code & 0xFF);
            else snprintf(num, sizeof num, "%02X %02X", k.code >> 8, k.code & 0xFF);
            const std::string& name = !a.empty() ? a : b;
            labels.push_back(name.empty() ? std::string(num) : std::string(num) + "   " + name);
        }
    }
    *code = t[i].code;
    *label = labels[i].c_str();
}
void fe_jukebox_play(int code) { jukebox_play((uint16_t)code); }
void fe_jukebox_stop(void) { jukebox_stop(); }
[[noreturn]] void fe_board_reset(void) {
    fe_log("[reset] the game rebooted the board");
    hw_dump_recent_functions();   // what led there (in the log)
    if (!fe_window_active()) {   // tests: keep the save memory, stop here
        fe_nvram_save();
        fflush(stderr);
        exit(0);
    }
    fe_relaunch("");
}
[[noreturn]] void fe_jukebox_enter(void) { fe_relaunch("--jukebox"); }
[[noreturn]] void fe_jukebox_leave(void) { fe_relaunch(""); }

const char* fe_game_heading(void) {
    static char heading[64];
    if (!heading[0]) {
        size_t i = 0;
        for (; g_game.title[i] && i + 1 < sizeof heading; i++) heading[i] = (char)toupper((unsigned char)g_game.title[i]);
        heading[i] = 0;
    }
    return heading;
}
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <shellapi.h>

int g_test_pulse;
int fe_running_region(void);
[[noreturn]] void fe_quit(void);

static int g_capture = -1;
static float g_capture_t;

// ---------------------------------------------------------------- settings
static int g_applied_display = -1, g_applied_size = -1, g_applied_monitor = -1, g_applied_pacing = -1, g_applied_wide = -1;

static void apply(int save) {
    if (g_settings.display_mode != g_applied_display || g_settings.window_size != g_applied_size ||
        g_settings.monitor != g_applied_monitor || (g_settings.aspect == ASPECT_WIDE) != g_applied_wide) {   // widescreen: a 16:9 window
        video_apply_display(g_settings.display_mode, g_settings.window_size, g_settings.monitor);
        g_applied_display = g_settings.display_mode;
        g_applied_size = g_settings.window_size;
        g_applied_monitor = g_settings.monitor;
        g_applied_wide = g_settings.aspect == ASPECT_WIDE;
    }
    if (g_settings.pacing != g_applied_pacing) { video_set_pacing(g_settings.pacing); g_applied_pacing = g_settings.pacing; }
    if (!netplay_active()) hw_set_unlock_silber(g_settings.unlock_silber != 0);     // from the next player select screen (online: the host's choice, fixed for the session)
    g_aspect_mode = g_settings.aspect;
    g_blit_smooth = g_settings.filter == FILTER_SMOOTH;
    g_blit_scan = g_settings.filter == FILTER_SCANLINES ? 1.0f : g_settings.filter == FILTER_SCANLINES_BRIGHT ? 2.0f : 0.0f;
    if (save && !g_no_save) settings_save(&g_settings, fe_path("settings.ini").c_str());
    // the log notes every change of the picture settings, so a report of a display problem shows what was set
    static int logged[6] = {-1, -1, -1, -1, -1, -1};
    int now[6] = {g_settings.display_mode, g_settings.enhanced, g_settings.quality, g_settings.filter,
                  g_settings.aspect, g_settings.pacing};
    if (memcmp(now, logged, sizeof now)) {
        fe_log("settings: display %d, enhanced %d, quality %d, filter %d, shape %d, pacing %d",
               now[0], now[1], now[2], now[3], now[4], now[5]);
        memcpy(logged, now, sizeof now);
    }
}

static void host_settings_changed(void) { apply(1); }
static const char* host_controller_name(int i) { return pad_player_name(i); }
static void host_start_capture(int action) { g_capture = action; g_capture_t = 0; }
static int host_capturing(void) { return g_capture; }
static void host_reset_bindings(void) { bind_defaults(); }
static void host_operator_menu(void) { ui_key(UI_CLOSE, UI_DEV_KEYBOARD); g_test_pulse = 8; }

// Restart: start a new copy of the program with the same command line, then quit. (The recompiled game runs
// on this thread's stack from its entry point, so a fresh process is the clean way to power-cycle the board.)
static bool g_log_file;
void fe_note_log_file(bool on) { g_log_file = on; }

[[noreturn]] static void relaunch(wchar_t* cmd) {
    if (!g_no_save) settings_save(&g_settings, fe_path("settings.ini").c_str());
    fe_nvram_save();
    netplay_finish();                // (before the log is let go of)
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    STARTUPINFOW si = {};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi;
    fe_log("restarting");
    fflush(stderr);
    d3d_shutdown();                  // give up exclusive full screen before the new copy wants it
    // Let go of the log file first: the new copy keeps this session's log as <game>.old.log and starts its own,
    // which it can't do while this copy still has the file open.
    if (g_log_file) freopen("NUL", "w", stderr);
    if (CreateProcessW(exe, cmd, nullptr, nullptr, g_log_file ? FALSE : TRUE, 0, nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
        exit(0);
    }
    fe_log("restart failed (%lu)", GetLastError());
    exit(1);
}
static void host_restart(void) { relaunch(_wcsdup(GetCommandLineW())); }

// One command-line argument, quoted the way Windows programs read it back.
static void append_arg(std::wstring& cmd, const wchar_t* a) {
    if (!cmd.empty()) cmd += L' ';
    if (*a && !wcspbrk(a, L" \t\"")) { cmd += a; return; }
    cmd += L'"';
    for (const wchar_t* p = a;; p++) {
        size_t slashes = 0;
        while (*p == L'\\') { p++; slashes++; }
        if (!*p) { cmd.append(slashes * 2, L'\\'); break; }
        if (*p == L'"') cmd.append(slashes * 2 + 1, L'\\');
        else cmd.append(slashes, L'\\');
        cmd += *p;
    }
    cmd += L'"';
}

// The same command line with the online-play options taken out and `netplay_args` (plain ASCII) put in.
[[noreturn]] void fe_relaunch(const char* netplay_args) {
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::wstring cmd;
    for (int i = 0; argv && i < argc; i++) {
        if (i > 0 && (!wcscmp(argv[i], L"--netplay-host") || !wcscmp(argv[i], L"--netplay-join") || !wcscmp(argv[i], L"--netplay-delay") || !wcscmp(argv[i], L"--netplay-region"))) { i++; continue; }
        if (i > 0 && !wcscmp(argv[i], L"--jukebox")) continue;   // (entering / leaving jukebox mode adds it back or not)
        append_arg(cmd, argv[i]);
    }
    if (netplay_args && *netplay_args) {
        cmd += L' ';
        for (const char* c = netplay_args; *c; c++) cmd += (wchar_t)(unsigned char)*c;
    }
    relaunch(_wcsdup(cmd.c_str()));
}

// ---------------------------------------------------------------- online play
static int host_online_active(void) { return netplay_active(); }
static const char* host_online_status(void) { return netplay_active() ? netplay_status() : "Not connected"; }
static int host_online_ping(void) { return netplay_ping(); }
static const char* host_local_address(void) {
    static char s[96];
    snprintf(s, sizeof s, "%s    port %d", netplay_local_address(), g_settings.online_port);
    return s;
}
static void host_online_host(void) {
    char a[96];
    snprintf(a, sizeof a, "--netplay-host %d --netplay-delay %d", g_settings.online_port, g_settings.online_delay);
    fe_relaunch(a);
}
static void host_online_join(void) {
    char a[160];
    if (strchr(g_settings.online_address, ':')) snprintf(a, sizeof a, "--netplay-join %s", g_settings.online_address);
    else snprintf(a, sizeof a, "--netplay-join %s:%d", g_settings.online_address, g_settings.online_port);
    fe_relaunch(a);
}
static void host_online_leave(void) { fe_relaunch(""); }

// Ctrl+V while typing an address
static void paste_text(void) {
    if (!OpenClipboard(nullptr)) return;
    if (HANDLE h = GetClipboardData(CF_TEXT)) {
        if (const char* t = (const char*)GlobalLock(h)) {
            for (int n = 0; *t && n < 80; t++, n++) {
                const char c = *t;
                if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == ':' || c == '-') ui_text_input(c);
                else if (c >= 'A' && c <= 'Z') ui_text_input(c + 32);
            }
            GlobalUnlock(h);
        }
    }
    CloseClipboard();
}
static void host_quit(void) { fe_quit(); }
static int host_monitor_count(void) { return video_monitor_count(); }
static const char* host_monitor_name(int i) { return video_monitor_name(i); }
static int host_gpu_count(void) { return d3d_gpu_count(); }
static const char* host_gpu_name(int i) { return d3d_gpu_name(i); }
static const char* host_save_info(void) { return fe_nvram_path() ? "nvram.bin" : "Not kept this run"; }

static const UiHost k_host = {
    host_settings_changed, host_controller_name, bind_pad_name, bind_key_name, host_start_capture, host_capturing,
    host_reset_bindings, bind_deadzone_percent, bind_set_deadzone_percent, host_operator_menu, host_restart, host_quit,
    host_monitor_count, host_monitor_name, host_gpu_count, host_gpu_name, fe_running_region, host_save_info,
    host_online_active, host_online_status, host_local_address, host_online_host, host_online_join, host_online_leave,
    host_online_ping,
    bind_pad_count, bind_pad_at, bind_stick, bind_set_stick, bind_scheme, bind_set_scheme,
};

void menu_host_init(void) {
    ui_init(&k_host);
    apply(0);
}

// ---------------------------------------------------------------- input
static uint32_t g_prev_held;
static int g_prev_dir;
static float g_dir_timer;
static bool g_combo_latched;
static int g_prev_connected[2];

// Open or close the menu. Without Direct3D it can't be drawn, and an invisible menu would pause the game
// for no visible reason (it looks like a freeze), so then it doesn't open.
static void menu_toggle(int dev) {
    if (!ui_menu_visible() && !video_menu_drawable()) {
        static bool told;
        if (!told) { told = true; fe_log("menu: can't be shown without Direct3D, not opened"); }
        return;
    }
    ui_menu_toggle(dev);
}

// Alt+Enter / F11: window <-> the full-screen mode last used (borderless unless exclusive was chosen)
static int g_last_full = DISPLAY_BORDERLESS;
static void toggle_fullscreen(void) {
    if (g_settings.display_mode == DISPLAY_WINDOW) g_settings.display_mode = g_last_full;
    else { g_last_full = g_settings.display_mode; g_settings.display_mode = DISPLAY_WINDOW; }
    apply(1);
    ui_toast(g_settings.display_mode == DISPLAY_WINDOW ? "Window" :
             g_settings.display_mode == DISPLAY_EXCLUSIVE ? "Exclusive full screen" : "Borderless full screen");
}

static void keyboard(void) {
    int k;
    while ((k = video_pop_key()) != 0) {
        int vk = k & 0xFFFF;
        bool repeat = (k & KEY_REPEAT) != 0;
        if (vk == VK_F11) { if (!repeat) toggle_fullscreen(); continue; }
        if (g_capture < 0 && !ui_text_editing()) {    // the capture and pause keys (controls.ini)
            bool hot = false;
            for (int i = 0; i < HOT_COUNT && !hot; i++)
                if (bind_hotkey(i) && vk == bind_hotkey(i)) { fe_hotkey(i, repeat); hot = true; }
            if (hot) continue;
            const bool plus = vk == VK_OEM_PLUS || vk == VK_ADD;
            const bool minus = vk == VK_OEM_MINUS || vk == VK_SUBTRACT;
            if ((plus || minus) && g_settings.enhanced_visual_effects && !ui_menu_visible() && !fe_jukebox() &&
                !std::strcmp(g_game.rom_folder, "sams64") && !bind_uses_game_key(vk)) {
                if (!repeat) {
                    trail_opacity::step(plus ? 1 : -1);
                    fe_log("Trail opacity level %d (%d%%)", trail_opacity::level, trail_opacity::percent());
                }
                continue;
            }
        }
        if (vk == VK_F9 && !repeat) {
            g_settings.enhanced = !g_settings.enhanced;
            apply(1);
            ui_toast(g_settings.enhanced ? "Enhanced graphics" : "Original arcade graphics");
            continue;
        }
        if (g_capture >= 0) {                         // the editing box: Esc or Enter closes it, another key becomes the key
            if (repeat) continue;
            if (vk == VK_ESCAPE || vk == VK_RETURN) { g_capture = -1; continue; }
            g_capture_t = 0;
            if (!bind_set_key(g_capture, vk)) ui_toast("That key is kept for the menu and hotkeys");
            continue;
        }
        if (!ui_menu_visible() || !(ui_menu_wants_pause() || fe_jukebox())) {   // (the jukebox is a menu that doesn't pause)
            if ((vk == VK_ESCAPE || vk == VK_TAB) && !repeat) menu_toggle(UI_DEV_KEYBOARD);
            continue;
        }
        if (ui_text_editing()) {                      // typing an address (Online page)
            const bool ctrl = GetKeyState(VK_CONTROL) < 0, shift = GetKeyState(VK_SHIFT) < 0;
            if (vk == VK_RETURN) { if (!repeat) ui_text_input(13); }
            else if (vk == VK_ESCAPE) { if (!repeat) ui_text_input(27); }
            else if (vk == VK_BACK) ui_text_input(8);
            else if (ctrl && vk == 'V') { if (!repeat) paste_text(); }
            else if (ctrl) {}
            else if (vk >= '0' && vk <= '9' && !shift) ui_text_input(vk);
            else if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) ui_text_input('0' + (vk - VK_NUMPAD0));
            else if (vk >= 'A' && vk <= 'Z') ui_text_input(vk + 32);
            else if (vk == VK_OEM_PERIOD || vk == VK_DECIMAL) ui_text_input('.');
            else if (vk == VK_OEM_MINUS || vk == VK_SUBTRACT) ui_text_input('-');
            else if (vk == VK_OEM_1 && shift) ui_text_input(':');
            continue;
        }
        switch (vk) {
        case VK_UP: ui_key(UI_UP, UI_DEV_KEYBOARD); break;
        case VK_DOWN: ui_key(UI_DOWN, UI_DEV_KEYBOARD); break;
        case VK_LEFT: ui_key(UI_LEFT, UI_DEV_KEYBOARD); break;
        case VK_RIGHT: ui_key(UI_RIGHT, UI_DEV_KEYBOARD); break;
        case VK_RETURN: case VK_SPACE: if (!repeat) ui_key(UI_OK, UI_DEV_KEYBOARD); break;
        case VK_ESCAPE: case VK_BACK: if (!repeat) ui_key(UI_BACK, UI_DEV_KEYBOARD); break;
        case VK_TAB: if (!repeat) ui_key(UI_CLOSE, UI_DEV_KEYBOARD); break;
        case 'Q': case VK_PRIOR: ui_key(UI_PREV_TAB, UI_DEV_KEYBOARD); break;
        case 'E': case VK_NEXT: ui_key(UI_NEXT_TAB, UI_DEV_KEYBOARD); break;
        }
    }
}

static void controller(float dt) {
    uint32_t held = pad_held_all();
    uint32_t pressed = held & ~g_prev_held;
    const uint32_t back_bit = 1u << SRC_BACK, start_bit = 1u << SRC_START;

    // hot-plug notices
    for (int i = 0; i < 2; i++) {
        int c = pad_player_connected(i);
        if (c != g_prev_connected[i]) {
            char b[64];
            snprintf(b, sizeof b, "Controller %d %s", i + 1, c ? "connected" : "disconnected");
            ui_toast(b);
            g_prev_connected[i] = c;
        }
    }

    // remapping: the next newly pressed button (not the one that started it)
    if (g_capture >= 0) {
        g_capture_t += dt;
        uint32_t p = pressed;
        if (p) {
            int src = 0;
            while (!(p & (1u << src))) src++;
            const int r = bind_toggle_pad(g_capture, src);
            char b[96];
            if (r > 0) snprintf(b, sizeof b, "%s added", bind_src_name(g_capture, src));
            else if (r == 0) snprintf(b, sizeof b, "%s taken off", bind_src_name(g_capture, src));
            else snprintf(b, sizeof b, "Three buttons at most: press one of them to take it off");
            if (r < 0) ui_toast(b);
            g_capture_t = 0;                      // the box stays open for more
            g_combo_latched = true;               // don't treat this press as anything else
        } else if (g_capture_t > 8.0f) {
            g_capture = -1;                       // nothing pressed for a while: done
        }
        g_prev_held = held;
        return;
    }

    // Back + Start together opens or closes the menu
    if ((held & back_bit) && (held & start_bit) && (pressed & (back_bit | start_bit)) && !g_combo_latched) {
        menu_toggle(UI_DEV_PAD);
        g_combo_latched = true;
    }
    if (!(held & (back_bit | start_bit))) g_combo_latched = false;

    if (ui_menu_visible() && (ui_menu_wants_pause() || fe_jukebox()) && !g_combo_latched) {
        if (pressed & (1u << SRC_A)) ui_key(UI_OK, UI_DEV_PAD);
        if (pressed & (1u << SRC_B)) ui_key(UI_BACK, UI_DEV_PAD);
        if (pressed & (1u << SRC_LB)) ui_key(UI_PREV_TAB, UI_DEV_PAD);
        if (pressed & (1u << SRC_RB)) ui_key(UI_NEXT_TAB, UI_DEV_PAD);
        if ((pressed & start_bit) && !(held & back_bit)) ui_key(UI_CLOSE, UI_DEV_PAD);
        // directions from the D-pad or the stick, with key repeat
        int dir = pad_stick_dir();
        if (held & (1u << SRC_DUP)) dir |= 1;
        if (held & (1u << SRC_DDOWN)) dir |= 2;
        if (held & (1u << SRC_DLEFT)) dir |= 4;
        if (held & (1u << SRC_DRIGHT)) dir |= 8;
        int fire = 0;
        if (dir != g_prev_dir) { fire = dir != 0; g_dir_timer = 0.38f; }
        else if (dir) { g_dir_timer -= dt; if (g_dir_timer <= 0) { fire = 1; g_dir_timer = 0.085f; } }
        if (fire) {
            if (dir & 1) ui_key(UI_UP, UI_DEV_PAD);
            else if (dir & 2) ui_key(UI_DOWN, UI_DEV_PAD);
            else if (dir & 4) ui_key(UI_LEFT, UI_DEV_PAD);
            else if (dir & 8) ui_key(UI_RIGHT, UI_DEV_PAD);
        }
        g_prev_dir = dir;
    } else {
        g_prev_dir = 0;
    }
    g_prev_held = held;
}

void menu_host_frame(float dt) {
    keyboard();
    controller(dt);
    if (fe_jukebox() && !ui_menu_visible()) ui_menu_toggle(UI_DEV_KEYBOARD);   // jukebox mode: the menu is the screen
    ui_update(dt);
    float b = ui_backdrop();
    g_blit_dim = b;
    g_blit_blur = b;
}

// While the menu is open, and just after it closes (until the button or key that closed it is let go),
// keep controls away from the game.
int menu_host_input_blocked(void) {
    // Only briefly: a controller that always reports something held (a resting trigger, a fight stick's
    // switch, a second device) would otherwise leave the game ignoring every control after the menu.
    static bool blocked;
    static int frames;
    if (ui_menu_wants_pause() || fe_jukebox()) { blocked = true; frames = 0; return 1; }   // (jukebox: the hidden game gets no controls)
    if (!blocked) return 0;
    uint32_t held = pad_held_all();
    if (!held && !keys_bound_held()) blocked = false;
    else if (++frames > 30) {
        fe_log("menu: controls still held %08X after closing the menu; controls back anyway", (unsigned)held);
        blocked = false;
    }
    return blocked;
}

void menu_host_cancel_capture(void) { g_capture = -1; }
int menu_host_capturing(void) { return g_capture >= 0; }
void menu_host_apply(void) { apply(1); }
