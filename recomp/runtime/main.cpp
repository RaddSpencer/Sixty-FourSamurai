// Buriki One recomp: entry point.
//   buriki.exe [options]
//     --frames N            stop after N frames (default: run until the window is closed)
//     --headless            no window, run as fast as possible
//     --no-throttle         window, but don't limit to 60 fps
//     --scale N             window N x 448 lines tall for this run (default: settings.ini)
//     --dump-dir DIR        save frames as .bmp into DIR, chosen with:
//     --dump-frames A,B,C   ...these frame numbers
//     --dump-every N        ...every Nth frame
//     --input-script S      scripted controls instead of keyboard/pad, e.g.
//                           "600=coin1;604=;700=p1start;704=" (see input.cpp)
//     --wav FILE            also record the audio to a WAV file
//     --jukebox             jukebox mode: play the game's songs, effects and voices (jukebox.h)
//     --start-viewer        start straight in the game's animation viewer (the start-up runs unseen)
//     --jukebox-scan FILE   find every sound the game's sound driver plays, write FILE (tracks.ini), quit
//     --no-sound            don't play audio
//     --ticks-per-frame N   virtual time per frame (default 50000)
//     --io-log N            print the first N distinct hardware accesses (default 300)
//     --trace-io            print every hardware access
//     --roms DIR            folder with the game's folder (sams64/, sams64_2/) and hng64/ (default:
//                           "roms" next to the exe, as in the source tree's recomp\ and when installed,
//                           else one folder up)
//     --bios FILE           BIOS in hng64/ (default: the menu's region, USA; headless: brom1.bin, Japan)
//     --nvram FILE          keep the arcade's save memory in FILE (default: nvram.bin next to the exe
//                           with a window; off when headless)
//     --no-nvram            don't load or save the save memory
//     --set KEY=VALUE       change a settings.ini value for this run only (not saved)
//     --menu-test PAGE      tests: at frame --menu-test-at (default 600) open the menu on PAGE (display,
//                           audio, controls, game, system, capture; add ":pad" for controller hints; or
//                           "none" / "toast"), save the window's picture to --menu-shot FILE.bmp, quit.
//                           "pause": keep the menu open 4 s, save the picture, close it and carry on.
//     --test-keys "N:key,..."  tests: press keys (esc tab enter up down left right q e f9 f11) at displayed
//                           frame N (frames keep counting while the menu is open). Doesn't save settings.
//                           Doesn't write settings, controls or save memory.
//
// The game is built as a Windows program (installed, and by tools/recomp_sams.ps1), so it has no console
// window. What it prints goes to a redirected stderr if there is one, else to the terminal it was started
// from, else to <game>.log next to the exe (sams64.log, sams64_2.log: both games can share a folder; the run
// before is kept as <game>.old.log); a fatal error or
// crash shows a message box.
//
// Window keys: Tab / Esc menu (or Back + Start on a pad), Alt+Enter / F11 full screen, F2 Test, 9 Service.
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#include <io.h>
#endif
#include "hw.h"
#include "game.h"
#include "achievements.h"
#include "jukebox.h"
#include "savestate.h"
#include "frontend/settings.h"
#include "netplay.h"
#include "video.h"
#include "input.h"
#include "funcs.h"
#include "frontend/frontend.h"

extern "C" recomp_func_t* get_function(int32_t vram);

static recomp_context g_ctx;

#ifdef _WIN32
static bool g_log_to_file = false;     // no console: stderr goes to <game>.log
static bool g_no_console = false;      // no console at all (the installed game): errors are shown in a message box

static std::string exe_dir() {
    char exe[MAX_PATH];
    DWORD n = GetModuleFileNameA(nullptr, exe, sizeof exe);
    while (n > 0 && exe[n - 1] != '\\' && exe[n - 1] != '/') n--;
    return std::string(exe, n);
}

static void fatal_box(const char* message) {
    if (!g_no_console || getenv("RECOMPLAUNCHER")) return;   // (RecompLauncher shows the exit code and the log itself)
    std::string text = std::string(g_game.title) + " has to stop:\n\n" + message +
                       (g_log_to_file ? "\n\nThe details are in " + std::string(g_game.name) + ".log, in the game's folder." : "");
    MessageBoxA(nullptr, text.c_str(), g_game.title, MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
}

static LONG WINAPI on_crash(EXCEPTION_POINTERS* e) {
    fprintf(stderr, "\n[CRASH] host exception %08lX at %p (exe loaded at %p)\n",
            e->ExceptionRecord->ExceptionCode, e->ExceptionRecord->ExceptionAddress, (void*)GetModuleHandleA(nullptr));
    hw_dump_recent_functions();
    hw_report();
    fflush(stderr);
    if (hw_fatal_claim()) {             // (not while another error's message is already up)
        char msg[96];
        snprintf(msg, sizeof msg, "the program crashed (error %08lX).", e->ExceptionRecord->ExceptionCode);
        fatal_box(msg);
    }
    return EXCEPTION_EXECUTE_HANDLER;
}

// The installed game has no console. Send everything it prints to <game>.log next to the exe.
static void log_to_file_if_no_console() {
    HANDLE h = GetStdHandle(STD_ERROR_HANDLE);
    if (h != nullptr && h != INVALID_HANDLE_VALUE) return;      // a console, or redirected by a test
    g_no_console = true;
    // Started from a terminal: print there (the terminal doesn't wait for a Windows program, so the output comes
    // after its prompt). The game still has no console window of its own.
    if (AttachConsole(ATTACH_PARENT_PROCESS)) {
        if (freopen("CONOUT$", "w", stderr) && freopen("CONOUT$", "w", stdout)) return;
        FreeConsole();
    }
    const std::string log = exe_dir() + g_game.name + ".log", old = exe_dir() + g_game.name + ".old.log";
    MoveFileExA(log.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING);
    if (freopen(log.c_str(), "w", stderr)) {
        g_log_to_file = true;
        // Written straight through, so the file is complete even if the game is ended from Task Manager.
        // (Windows has no line buffering for files, and little is printed once the game is running.)
        setvbuf(stderr, nullptr, _IONBF, 0);
        // Not handed on to the copy that "Restart game" starts: it opens its own.
        SetHandleInformation((HANDLE)_get_osfhandle(_fileno(stderr)), HANDLE_FLAG_INHERIT, 0);
        fe_note_log_file(true);
    } else {
        freopen("NUL", "w", stderr);    // nowhere to write (a read-only folder): don't write to a dead handle
    }
    freopen("NUL", "w", stdout);
}

// "roms" next to the exe (recomp\roms in the source tree, and installed), else one folder up (the older layout).
static std::string default_rom_dir() {
    for (const char* rel : {"roms", "..\\roms"}) {
        const std::string d = exe_dir() + rel;
        const DWORD a = GetFileAttributesA(d.c_str());
        if (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY)) return d;
    }
    return exe_dir() + "roms";
}
#else
static std::string default_rom_dir() { return "roms"; }
#endif

#ifdef _WIN32
// Diagnostics (env BURIKI_PROFILE=file): a sampling profiler. A second thread stops the game thread about
// 5,000 times a second, notes where it is, and lets it go; at exit the addresses are written to the file with
// the program's load address in front. tools/profile_report.py turns that into time per function.
static std::vector<uint64_t> g_prof_samples;
static HANDLE g_prof_thread;
static void write_profile() {
    const char* path = getenv("BURIKI_PROFILE");
    if (!path || g_prof_samples.empty()) return;
    if (FILE* f = fopen(path, "wb")) {
        const uint64_t base = (uint64_t)GetModuleHandleA(nullptr), n = g_prof_samples.size();
        fwrite(&base, 8, 1, f);
        fwrite(&n, 8, 1, f);
        fwrite(g_prof_samples.data(), 8, g_prof_samples.size(), f);
        fclose(f);
    }
}
static void start_profiler() {
    if (!getenv("BURIKI_PROFILE")) return;
    DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &g_prof_thread, 0, FALSE, DUPLICATE_SAME_ACCESS);
    g_prof_samples.reserve(8u << 20);
    atexit(write_profile);
    static const bool replay_only = getenv("BURIKI_PROFILE_REPLAY") != nullptr;
    std::thread([] {
        LARGE_INTEGER freq, last, now;
        QueryPerformanceFrequency(&freq);
        QueryPerformanceCounter(&last);
        const LONGLONG step = freq.QuadPart / 5000;
        for (;;) {
            do { YieldProcessor(); QueryPerformanceCounter(&now); } while (now.QuadPart - last.QuadPart < step);
            last = now;
            if (g_prof_samples.size() >= g_prof_samples.capacity()) return;
            if (replay_only && !savestate_skip_video()) continue;   // BURIKI_PROFILE_REPLAY: the replay half only
            CONTEXT c;
            c.ContextFlags = CONTEXT_CONTROL;
            if (SuspendThread(g_prof_thread) == (DWORD)-1) return;
            if (GetThreadContext(g_prof_thread, &c)) g_prof_samples.push_back(c.Rip);
            ResumeThread(g_prof_thread);
        }
    }).detach();
}
#endif

int main(int argc, char** argv) {
    bool start_viewer = false;
#ifdef _WIN32
    log_to_file_if_no_console();
    g_fatal_hook = fatal_box;
#endif
    HwConfig cfg = {};
    static const std::string rom_dir_default = default_rom_dir();
    cfg.rom_dir = rom_dir_default.c_str();
    cfg.max_frames = 0;
    cfg.ticks_per_frame = 50000;
    cfg.io_log_limit = 300;
#ifdef _WIN32
    if (g_log_to_file) cfg.io_log_limit = 40;   // a player's <game>.log: enough to see the boot, without 300 lines of it
#endif
    bool no_sound = false;
    FeOptions fe;
    const char* nvram = nullptr;
    bool no_nvram = false, bios_given = false;
    std::vector<const char*> overrides;
    NetplayOptions net;
    bool netplay = false;
    int net_region = -1;
    for (int i = 1; i < argc; i++) {
        auto arg = [&](const char* name) { return !strcmp(argv[i], name) && i + 1 < argc; };
        if (arg("--frames")) cfg.max_frames = (uint32_t)atoi(argv[++i]);
        else if (arg("--ticks-per-frame")) cfg.ticks_per_frame = (uint32_t)atoi(argv[++i]);
        else if (arg("--io-log")) cfg.io_log_limit = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--trace-io")) cfg.trace_io = 1;
        else if (arg("--roms")) cfg.rom_dir = argv[++i];
        else if (!strcmp(argv[i], "--headless")) g_video_cfg.headless = true;
        else if (!strcmp(argv[i], "--no-throttle")) g_video_cfg.throttle = false;
        else if (arg("--scale")) g_video_cfg.scale = atoi(argv[++i]);
        else if (arg("--dump-dir")) g_video_cfg.dump_dir = argv[++i];
        else if (arg("--dump-every")) g_video_cfg.dump_every = (uint32_t)atoi(argv[++i]);
        else if (arg("--input-script")) input_set_script(argv[++i]);
        else if (arg("--wav")) cfg.wav_path = argv[++i];
        else if (!strcmp(argv[i], "--jukebox")) jukebox_set_mode(true, nullptr);
        else if (!strcmp(argv[i], "--start-viewer")) start_viewer = true;
        else if (arg("--jukebox-scan")) jukebox_set_mode(true, argv[++i]);
        else if (arg("--bios")) { cfg.bios_file = argv[++i]; bios_given = true; }
        else if (arg("--nvram")) nvram = argv[++i];
        else if (!strcmp(argv[i], "--no-nvram")) no_nvram = true;
        else if (arg("--set")) overrides.push_back(argv[++i]);
        else if (arg("--menu-test")) fe.menu_test = argv[++i];
        else if (arg("--menu-test-at")) fe.menu_test_at = (uint32_t)atoi(argv[++i]);
        else if (arg("--menu-shot")) fe.menu_shot = argv[++i];
        else if (arg("--shot-every")) { fe.shot_every = (uint32_t)atoi(argv[++i]); fe.no_save = true; }
        else if (arg("--shot-dir")) fe.shot_dir = argv[++i];
        else if (arg("--shot-from")) fe.shot_from = (uint32_t)atoi(argv[++i]);
        else if (arg("--test-keys")) { fe.test_keys = argv[++i]; fe.no_save = true; }
        else if (!strcmp(argv[i], "--no-sound")) no_sound = true;
        else if (arg("--netplay-host")) { netplay = true; net.host = true; net.port = atoi(argv[++i]); }
        else if (arg("--netplay-join")) { netplay = true; net.join = argv[++i]; }
        else if (arg("--netplay-delay")) net.delay = atoi(argv[++i]);
        else if (arg("--netplay-region")) net_region = atoi(argv[++i]);   // the host's region, for this session only
        else if (arg("--dump-frames")) {
            for (char* t = strtok(argv[++i], ","); t; t = strtok(nullptr, ",")) g_video_cfg.dump_frames.push_back((uint32_t)atoi(t));
        }
        else { fprintf(stderr, "unknown option %s\n", argv[i]); return 1; }
    }
    cfg.sound_play = !no_sound && !g_video_cfg.headless;
#ifdef _WIN32
    if (!g_log_to_file) setvbuf(stderr, nullptr, _IOLBF, 1 << 16);
    SetUnhandledExceptionFilter(on_crash);
#else
    setvbuf(stderr, nullptr, _IOLBF, 1 << 16);
#endif

    // Front end: settings.ini / controls.ini next to the exe. Headless runs keep their old defaults (Japanese
    // BIOS, no save memory) so automated runs don't depend on what a player last chose.
    fe.headless = g_video_cfg.headless;
    fe.throttle = g_video_cfg.throttle;
    fe.scale = g_video_cfg.scale;
    fe_init(fe);
    for (const char* o : overrides)
        if (!fe_override_setting(o)) fprintf(stderr, "[frontend] --set %s: unknown setting\n", o);
    // Online, joining a host whose game is in another region: its BIOS for this run (not saved in settings.ini;
    // it wins over --bios, which the restart keeps on the command line).
    if (netplay && net_region >= 0 && net_region < REGION_COUNT) {
        cfg.bios_file = settings_region_bios(net_region);
        bios_given = true;
    }
    if (!bios_given && !g_video_cfg.headless) {
        static std::string bios;
        bios = fe_bios_file();
        std::string path = std::string(cfg.rom_dir) + "/hng64/" + bios;
        if (FILE* f = fopen(path.c_str(), "rb")) { fclose(f); cfg.bios_file = bios.c_str(); }
        else fprintf(stderr, "[frontend] %s not found, booting with brom1.bin (Japan)\n", path.c_str());
    }
    // Unlock Silber: the menu's setting with a window (applied by the front end when the window opens);
    // headless runs leave the game as the arcade has it unless asked with --set unlock_silber=1.
    for (const char* o : overrides)
        if (g_video_cfg.headless && !strcmp(o, "unlock_silber=1")) hw_set_unlock_silber(true);
    fe_note_running_bios(cfg.bios_file);
    fprintf(stderr, "[boot] BIOS %s\n", cfg.bios_file ? cfg.bios_file : "brom1.bin");

    hw_init(&cfg);
    // The arcade's save memory (operator settings, high scores), before the game boots and reads it.
    static std::string nvram_default;
    if (!nvram && !g_video_cfg.headless && !fe.menu_test) { nvram_default = fe_default_nvram_path(); nvram = nvram_default.c_str(); }
    // Online play: neither copy loads or saves its save memory file. Both start blank (the game sets it up the
    // same way on both), and the host's game-play settings, read from its file, are applied for the session.
    if (netplay) { net.nvram_path = nvram; nvram = nullptr; }
    net.rom_dir = cfg.rom_dir;
    if (!no_nvram) fe_nvram_init(nvram);
    if (netplay) {
        net.max_frames = cfg.max_frames;
        net.unlock_silber = hw_get_unlock_silber();
        const char* why = "";
        if (!netplay_start(net, &why)) {
            // With a window: say why (unless the player cancelled), then start again for ordinary play.
            if (g_video_cfg.headless) hw_fatal("Online play could not start: %s", why);
            if (*why) while (!fe_dialog_frame("ONLINE PLAY COULD NOT START", why, "Enter", "Back to ordinary play")) {}
            fe_relaunch("");
        }
    }
    ach_init();
    hw_boot(&g_ctx);
    // Running the start-up unseen (video_set_turbo): jukebox mode up to the board being ready, --start-viewer up
    // to the viewer, otherwise the "Skip the start-up" setting. Only with a window and not in scripted tests.
    if (!g_video_cfg.headless && !fe.test_keys && !fe.menu_test && !input_scripted()) {
        uint32_t until = 0;
        if (jukebox_active()) until = jukebox_ready_frame();
        else if (start_viewer && g_game.start_viewer) until = g_game.start_viewer();
        else if (g_settings.skip_boot) until = g_game.boot_frames;
        if (until) video_set_turbo(until);
    } else if (start_viewer && g_game.start_viewer) {
        g_game.start_viewer();          // headless or scripted: the same inputs, every frame drawn (tests)
    }

    // Watchdog: if no recompiled function or loop label is reached for 3 s, the game is
    // stuck somewhere time can't advance. Report where.
    std::thread([] {
        uint64_t last = ~0ull, last_fe = 0;
        int still = 0;
        for (;;) {
            std::this_thread::sleep_for(std::chrono::seconds(1));
            if (hw_fatal_busy() || hw_exiting()) continue;     // an error is already being reported, or the player quit
            uint64_t now = g_ticks, fe_now = fe_activity();   // the pause menu stops game time on purpose
            still = (now == last && fe_now == last_fe) ? still + 1 : 0;
            last = now;
            last_fe = fe_now;
            if (still >= 3) hw_fatal("game stopped making progress for 3 s (stuck)");
        }
    }).detach();

#ifdef _WIN32
    start_profiler();
#endif
    // Jump to the entry point in the cart header (+0x5C), as the BIOS does: Buriki One's game code,
    // or the Samurai Shodown games' loader at 0x80001000.
    const uint32_t entry = hw_cart_read32(0x5C);
    recomp_func_t* start = get_function((int32_t)entry);
    if (!start) hw_fatal("no recompiled function at the cart's entry point %08X", entry);
    start(g_ram, &g_ctx);
    hw_fatal("game entry point returned");
}
