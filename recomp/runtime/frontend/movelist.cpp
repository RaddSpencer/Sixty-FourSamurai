// The pause menu's Moves page (ui.h fe_movelist_*): the moves of the character a player is using, from an
// editable UTF-8 file next to the game, movelist_<game>.ini (movelist.ini for SS64), by character id:
//
//   [character 00]                      the id the game keeps for the character (game.h char_id_ram)
//   en = Haohmaru
//   ja = 覇王丸
//   move = Senpuu Retsuzan | 旋風裂斬 | 236S | a note
//
// A move is "English name | Japanese name | input | note" (the last three may be empty). Inputs use numpad
// notation, drawn as arrows: 1 ↙ 2 ↓ 3 ↘ 4 ← 6 → 7 ↖ 8 ↑ 9 ↗ (5 = neutral); the buttons are the arcade's
// A B C D (S = any slash, A, B or C). "+" and spaces are kept, e.g. "236A", "41236 + C", "AB", "[4] 6A".
// The buttons are drawn as round badges in the Neo Geo colours (A red, B yellow, C green, D blue, S grey):
// any run of the capitals A B C D S that doesn't touch another letter ("AB", "236S", "C, C, C"); other words
// stay text ("Close", "hold", "N"). To keep such a capital as a letter, write it in lower case.
//
// A follow-up (a move done after the one above it: a rekka's second and third hits, a throw's extra input) is
// marked with ">" at the start of its name, one ">" per level, and is drawn indented under its parent:
//
//   move = Rekka | | 236S
//   move = > Second hit | | 236S
//   move = >> Third hit | | 236S
//
// "followup = ..." is the same as "move = > ...". (Leading spaces can't indent a line: they are trimmed.)
#include "ui.h"
#include "frontend.h"
#include "../game.h"
#include "../hw.h"
#include "../hw_mem.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

struct Move { std::string en, ja, input, note; int depth = 0; };
struct Character { int id = -1; std::string en, ja; std::vector<Move> moves; };

std::vector<Character> g_chars;
bool g_loaded = false;
int g_side = 0, g_japanese = 0;
int g_shown_id = -2;                       // the character the page was last filled for
const Character* g_cur = nullptr;
std::vector<std::string> g_rows;           // per move: its name in the chosen language
std::vector<std::string> g_inputs;         // per move: the input, drawn with arrows
std::vector<std::string> g_notes;
std::vector<int> g_depths;                 // per move: 0, or how many levels it is a follow-up
std::string g_title;

std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}

std::vector<std::string> split_bar(const std::string& s) {
    std::vector<std::string> out;
    size_t p = 0;
    for (;;) {
        size_t q = s.find('|', p);
        out.push_back(trim(s.substr(p, q == std::string::npos ? std::string::npos : q - p)));
        if (q == std::string::npos) break;
        p = q + 1;
    }
    return out;
}

void load() {
    g_loaded = true;
    g_chars.clear();
    FILE* f = fopen(fe_game_file("movelist", ".ini").c_str(), "rb");
    if (!f) return;
    char line[2048];
    Character* cur = nullptr;
    bool first = true;
    while (fgets(line, sizeof line, f)) {
        std::string l = line;
        if (first && l.size() >= 3 && (uint8_t)l[0] == 0xEF && (uint8_t)l[1] == 0xBB && (uint8_t)l[2] == 0xBF) l = l.substr(3);
        first = false;
        l = trim(l);
        if (l.empty() || l[0] == ';' || l[0] == '#') continue;
        if (l[0] == '[') {
            unsigned id = 0;
            cur = nullptr;
            if (sscanf(l.c_str(), "[character %x]", &id) == 1) { g_chars.push_back({}); cur = &g_chars.back(); cur->id = (int)id; }
            continue;
        }
        const size_t eq = l.find('=');
        if (!cur || eq == std::string::npos) continue;
        const std::string k = trim(l.substr(0, eq)), v = trim(l.substr(eq + 1));
        if (k == "en") cur->en = v;
        else if (k == "ja") cur->ja = v;
        else if (k == "move" || k == "followup") {
            std::vector<std::string> p = split_bar(v);
            p.resize(4);
            int depth = k == "followup";
            size_t n = 0;
            while (n < p[0].size() && (p[0][n] == '>' || p[0][n] == ' ' || p[0][n] == '	')) depth += p[0][n++] == '>';
            p[0] = p[0].substr(n);
            // a follow-up needs a move above it, at most one level further in
            const int most = cur->moves.empty() ? 0 : cur->moves.back().depth + 1;
            cur->moves.push_back({p[0], p[1], p[2], p[3], depth < most ? depth : most});
        }
    }
    fclose(f);
}

// "236A" -> "↓↘→ + A"
std::string arrows(const std::string& in) {
    static const char* const k_dir[10] = {"", "\xE2\x86\x99", "\xE2\x86\x93", "\xE2\x86\x98", "\xE2\x86\x90", "N",
                                          "\xE2\x86\x92", "\xE2\x86\x96", "\xE2\x86\x91", "\xE2\x86\x97"};
    std::string out;
    for (size_t i = 0; i < in.size(); i++) {
        const char c = in[i];
        if (c >= '1' && c <= '9') {
            out += k_dir[c - '0'];
            const char n = i + 1 < in.size() ? in[i + 1] : 0;
            if ((n >= 'A' && n <= 'Z') || n == '[' ) out += " + ";
        } else if (c == '+') {
            if (!out.empty() && out.back() != ' ') out += ' ';
            out += "+ ";
            while (i + 1 < in.size() && in[i + 1] == ' ') i++;
        } else out += c;
    }
    return out;
}

int current_id(void) {
    const uint32_t a = g_game.char_id_ram[g_side ? 1 : 0];
    if (!a) return -1;
    return hw_read8(a);
}

void refresh(void) {
    if (!g_loaded) load();
    const int id = current_id();
    static int last_lang = -1;
    if (id == g_shown_id && last_lang == g_japanese) return;
    g_shown_id = id; last_lang = g_japanese;
    // The id's own section (Warriors Rage: 18 is Yagyu Hanma's Bust version, with its own moves), else the
    // character's (game.h character_of: 08).
    g_cur = nullptr;
    for (const Character& c : g_chars) if (c.id == id) g_cur = &c;
    if (!g_cur && g_game.character_of && id >= 0)
        for (const Character& c : g_chars) if (c.id == g_game.character_of(id)) g_cur = &c;
    g_rows.clear(); g_inputs.clear(); g_notes.clear(); g_depths.clear();
    char t[160];
    if (!g_cur) {
        snprintf(t, sizeof t, "Character %02X: no moves listed yet", id & 0xFF);
        g_title = t;
        return;
    }
    const std::string& name = g_japanese && !g_cur->ja.empty() ? g_cur->ja : (!g_cur->en.empty() ? g_cur->en : g_cur->ja);
    if (name.empty()) snprintf(t, sizeof t, "Character %02X", id & 0xFF);
    g_title = name.empty() ? t : name;
    for (const Move& m : g_cur->moves) {
        g_rows.push_back(g_japanese && !m.ja.empty() ? m.ja : (!m.en.empty() ? m.en : m.ja));
        g_inputs.push_back(arrows(m.input));
        g_notes.push_back(m.note);
        g_depths.push_back(m.depth);
    }
}

} // namespace

int fe_movelist_available(void) { return g_game.char_id_ram[0] != 0; }
int fe_movelist_side(void) { return g_side; }
void fe_movelist_set_side(int s) { g_side = s ? 1 : 0; }
int fe_movelist_japanese(void) { return g_japanese; }
void fe_movelist_set_japanese(int j) { g_japanese = j ? 1 : 0; }
void fe_movelist_reload(void) { g_loaded = false; g_shown_id = -2; refresh(); }
const char* fe_movelist_title(void) { refresh(); return g_title.c_str(); }
int fe_movelist_count(void) { refresh(); return (int)g_rows.size(); }
const char* fe_movelist_name(int i) { return i < (int)g_rows.size() ? g_rows[i].c_str() : ""; }
const char* fe_movelist_input(int i) { return i < (int)g_inputs.size() ? g_inputs[i].c_str() : ""; }
const char* fe_movelist_note(int i) { return i < (int)g_notes.size() ? g_notes[i].c_str() : ""; }
int fe_movelist_depth(int i) { return i < (int)g_depths.size() ? g_depths[i] : 0; }
int fe_movelist_parent_rows(int i) {
    const int d = fe_movelist_depth(i);
    for (int j = i - 1; j >= 0; j--) if (g_depths[j] < d) return i - j;
    return 0;
}
