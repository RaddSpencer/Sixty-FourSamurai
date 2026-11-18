// Jukebox mode (jukebox.h).
#include "jukebox.h"
#include "hw.h"
#include "frontend/frontend.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>

namespace {

bool g_on = false;
std::string g_scan_file;                    // --jukebox-scan: write here, then quit

// The game sets its sound driver up early on (its request FF at about frame 600); after that the game's own
// requests are ignored and the board is the jukebox's.
constexpr uint32_t TAKE_BOARD_AT = 700;

std::mutex g_mu;
std::vector<uint16_t> g_queue;              // from the menu (front end) to the emulation thread
std::vector<JukeboxTrack> g_tracks;
bool g_loaded = false;

// ---- tracks.ini --------------------------------------------------------------------------------------
//   [song 05]          one section per code: "song NN" (request 01 NN) or "effect TT NN" (request TT NN)
//   en = ...           the names (UTF-8); empty until the player fills them in
//   ja = ...
std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}
std::string section_name(uint16_t code) {
    char b[32];
    if ((code >> 8) == 0x01) snprintf(b, sizeof b, "song %02X", code & 0xFF);
    else snprintf(b, sizeof b, "effect %02X %02X", code >> 8, code & 0xFF);
    return b;
}
bool parse_section(const std::string& s, uint16_t* code) {
    unsigned t = 0, n = 0;
    if (sscanf(s.c_str(), "song %x", &n) == 1 && n < 256) { *code = (uint16_t)(0x0100 | n); return true; }
    if (sscanf(s.c_str(), "effect %x %x", &t, &n) == 2 && t < 256 && n < 256) { *code = (uint16_t)(t << 8 | n); return true; }
    return false;
}

std::vector<JukeboxTrack> load(const std::string& path) {
    std::vector<JukeboxTrack> out;
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return out;
    char line[1024];
    JukeboxTrack* cur = nullptr;
    bool first = true;
    while (fgets(line, sizeof line, f)) {
        std::string l = line;
        if (first && l.size() >= 3 && (uint8_t)l[0] == 0xEF && (uint8_t)l[1] == 0xBB && (uint8_t)l[2] == 0xBF) l = l.substr(3);
        first = false;
        l = trim(l);
        if (l.empty() || l[0] == ';' || l[0] == '#') {
            unsigned n = 0;   // "; NN notes in the scan"
            if (cur && sscanf(l.c_str(), "; %u notes", &n) == 1) cur->notes = (int)n;
            continue;
        }
        if (l[0] == '[') {
            uint16_t code;
            cur = nullptr;
            if (parse_section(trim(l.substr(1, l.find(']') - 1)), &code)) { out.push_back({code, "", "", 0}); cur = &out.back(); }
            continue;
        }
        const size_t eq = l.find('=');
        if (!cur || eq == std::string::npos) continue;
        const std::string k = trim(l.substr(0, eq)), v = trim(l.substr(eq + 1));
        if (k == "en") cur->en = v;
        else if (k == "ja") cur->ja = v;
    }
    fclose(f);
    return out;
}

bool save(const std::string& path, const std::vector<JukeboxTrack>& tracks) {
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return false;
    fputs("\xEF\xBB\xBF", f);   // UTF-8, so Japanese names work in any editor
    fprintf(f, "; Track names for the jukebox (and for naming arranged-soundtrack files).\n"
               "; One section per sound the game's sound driver plays, by its request code:\n"
               ";   [song NN]        a song (request 01 NN). Arranged files: music\\NN.mp3 or \"music\\NN Name.mp3\".\n"
               ";   [effect TT NN]   an effect or voice (request TT NN).\n"
               "; en / ja: the English and Japanese names (UTF-8). Empty names show the code.\n"
               "; Written by --jukebox-scan, which keeps names already filled in.\n\n");
    for (const JukeboxTrack& t : tracks) {
        fprintf(f, "[%s]\n", section_name(t.code).c_str());
        if (t.notes) fprintf(f, "; %d notes in the scan, loudness %d\n", t.notes, t.loudness);
        if (!t.same.empty()) {
            fprintf(f, "; the same sound is also played by:");
            for (uint16_t c : t.same) fprintf(f, " %02X %02X", c >> 8, c & 0xFF);
            fprintf(f, "\n");
        }
        fprintf(f, "en = %s\nja = %s\n\n", t.en.c_str(), t.ja.c_str());
    }
    fclose(f);
    return true;
}

// ---- the scan ------------------------------------------------------------------------------------------
struct Scan {
    std::vector<uint16_t> codes;            // still to try
    size_t next = 0;
    uint16_t cur = 0;
    uint64_t keyons_before = 0;
    uint32_t until = 0;                     // frame the current step ends
    enum { WAIT, PLAYING, QUIET } step = WAIT;
    std::map<uint16_t, JukeboxTrack> found; // code -> what was heard
    std::map<uint64_t, uint16_t> by_print;  // effects: fingerprint -> the first code that played it
};
// A code counts as a sound when the board's output reaches this RMS (silence is 0; the quietest real
// effects measured a few hundred).
constexpr double AUDIBLE_RMS = 40.0;
Scan g_scan;

void scan_frame(uint32_t f) {
    Scan& s = g_scan;
    if (s.step == Scan::WAIT) {
        if (f < TAKE_BOARD_AT + 60) return;
        for (int n = 0; n < 256; n++) s.codes.push_back((uint16_t)(0x0100 | n));
        for (int t : {0x20, 0x21, 0x22, 0x23, 0x24, 0x25})
            for (int n = 0; n < 256; n++) s.codes.push_back((uint16_t)(t << 8 | n));
        fprintf(stderr, "[jukebox] scanning %zu request codes\n", s.codes.size());
        s.step = Scan::QUIET; s.until = f;
    }
    if (f < s.until) return;
    if (s.step == Scan::PLAYING) {
        const int notes = (int)(sound_keyons() - s.keyons_before);
        double rms = 0; uint64_t print = 0;
        sound_measure_take(&rms, &print);
        const bool song = (s.cur >> 8) == 0x01;
        if (notes > 0 && rms >= AUDIBLE_RMS) {
            auto dup = s.by_print.find(print);
            if (!song && dup != s.by_print.end()) s.found[dup->second].same.push_back(s.cur);   // the same sound again
            else {
                JukeboxTrack t{s.cur, "", "", notes};
                t.loudness = (int)rms;
                s.found[s.cur] = t;
                if (!song) s.by_print[print] = s.cur;
            }
        }
        sound_request(0x0081);              // fade out whatever plays, before the next one
        s.step = Scan::QUIET; s.until = f + (song ? 90 : 60);
        return;
    }
    if (s.next >= s.codes.size()) {
        // Done: keep any names already in the file, add what was found.
        std::vector<JukeboxTrack> old = load(g_scan_file), out;
        for (auto& [code, found] : s.found) {
            JukeboxTrack t = found;
            for (const JukeboxTrack& o : old) if (o.code == code) { t.en = o.en; t.ja = o.ja; }
            out.push_back(t);
        }
        for (const JukeboxTrack& o : old)   // names for codes this scan didn't hear are kept too
            if (!s.found.count(o.code)) out.push_back(o);
        std::sort(out.begin(), out.end(), [](const JukeboxTrack& a, const JukeboxTrack& b) { return a.code < b.code; });
        const bool ok = save(g_scan_file, out);
        size_t songs = 0;
        for (auto& [code, t] : s.found) if ((code >> 8) == 0x01) songs++;
        fprintf(stderr, "[jukebox] scan done: %zu songs, %zu effects / voices -> %s%s\n", songs, s.found.size() - songs,
                g_scan_file.c_str(), ok ? "" : " (COULD NOT WRITE)");
        hw_report();
        fflush(stderr);
        exit(ok ? 0 : 1);
    }
    s.cur = s.codes[s.next++];
    s.keyons_before = sound_keyons();
    { double r; uint64_t fp; sound_measure_take(&r, &fp); }   // start listening afresh
    sound_request(s.cur);
    s.step = Scan::PLAYING;
    s.until = f + (((s.cur >> 8) == 0x01) ? 120 : 45);
    if ((s.next & 63) == 0) fprintf(stderr, "[jukebox] %zu / %zu, %zu found\n", s.next, s.codes.size(), s.found.size());
}

} // namespace

uint32_t jukebox_ready_frame(void) { return TAKE_BOARD_AT + 60; }

void jukebox_set_mode(bool on, const char* scan_file) {
    g_on = on || scan_file;
    if (scan_file) g_scan_file = scan_file;
}
bool jukebox_active(void) { return g_on; }

std::string jukebox_tracks_path(void) {
    if (const char* e = getenv("SAMS_TRACKS")) return e;
    return fe_game_file("tracks", ".ini");
}

const std::vector<JukeboxTrack>& jukebox_tracks(void) {
    if (!g_loaded) { g_loaded = true; g_tracks = load(jukebox_tracks_path()); }
    return g_tracks;
}

void jukebox_play(uint16_t code) { std::lock_guard<std::mutex> lk(g_mu); g_queue.push_back(code); }
void jukebox_stop(void) { jukebox_play(0x0081); }

extern "C" void jukebox_frame(void) {
    if (!g_on) return;
    const uint32_t f = hw_frame_number();
    if (f == TAKE_BOARD_AT) { sound_block_game_requests(true); fprintf(stderr, "[jukebox] the board is the jukebox's now\n"); }
    if (f < TAKE_BOARD_AT || !sound_ready()) return;
    if (!g_scan_file.empty()) { scan_frame(f); return; }
    // Tests (env SAMS_JUKEBOX_PLAY=0105, a request code in hex): play it once the board is ready, e.g. with
    // --headless --wav to record a song for comparing with a hardware recording.
    // A comma-separated list plays one request every 300 frames (e.g. 0101,8840,8800).
    static const char* autoplay = getenv("SAMS_JUKEBOX_PLAY");
    if (autoplay && f >= TAKE_BOARD_AT + 60 && (f - TAKE_BOARD_AT - 60) % 300 == 0) {
        const char* p = autoplay;
        for (uint32_t k = (f - TAKE_BOARD_AT - 60) / 300; k && p; k--) { p = strchr(p, ','); if (p) p++; }
        if (p && *p) {
            const uint16_t code = (uint16_t)strtoul(p, nullptr, 16);
            if ((code >> 8) == 0x01) jukebox_play(code); else sound_request(code);   // songs fade the last one first
            fprintf(stderr, "[jukebox] test request %04X at frame %u\n", code, f);
        }
    }
    std::vector<uint16_t> q;
    { std::lock_guard<std::mutex> lk(g_mu); q.swap(g_queue); }
    for (uint16_t code : q) {
        if ((code >> 8) == 0x01) sound_request(0x0081);   // a new song: the one playing fades first
        sound_request(code);
    }
}
