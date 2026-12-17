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
//
// Conditions go in braces in the input and are drawn as coloured chips where they are written, before or after
// the input: "{air} 236S" (in the air), "{close} 63214C", "{max} 236236D" (gauge at MAX). Known tags (k_tags below:
// air, close, far, max, rage, down, crouch, run, back, guard, hit, counter, hold, unarmed, taunt) get their own
// colour and a Japanese label, and their meaning is added to the row's help line; any other word in braces is drawn
// as a grey chip in capitals ("{2 hits}"). Several can be combined: "{air} {max} 214D". "{English|日本語}" is a chip
// with a text per language ("|" inside braces doesn't end the field).
//
// Kinds: the page groups the moves under four headings, each with its own colour, that the player can fold away:
// normal moves, command normals, special moves, super moves. "kind = normal | command | special | super" sets the
// kind of the moves below it in the section (until the next "kind ="); a follow-up is always its parent's kind.
// A move with no kind given is guessed from its input (guess_kind): a motion of three or more directions and two
// buttons together is a super ("623BC"), a motion and a button a special ("236A", "[4]6A"), one or two directions and
// a button a command normal ("3B", "66A"), a button alone a normal move.
//
// Icons: "&name;" in the input draws the picture icons\<name>.png next to the exe (fe_ui_d3d11.cpp uip_icon), the
// height of a button badge; without the file, a chip with the icon's text (k_icons below: &close; &air; &ex; &gc;
// &ub;; any other name in capitals). Known icons' meaning is added to the help line, like the conditions'.
//
// Follow-ups may also be written as a tree, as copied from command lists: box-drawing marks before the name
// ("┣ Second hit", "┃  ┗ Third hit", "┗ ..."), removed from both names. The level is where the last mark
// stands: further right than the one above, a level deeper; under an earlier mark's column, that mark's level.
//
// One move's kind can also be given by its key: "normal = ...", "command = ...", "special = ...", "super = ..."
// instead of "move = ...". "group = English | Japanese" starts a group of the section's own (the common actions'),
// listed after the four kinds, for the moves below it.
//
// Two more fields: "move = English | Japanese | input | note | height | cancel": height high / mid / low / throw (or
// any word, drawn as a grey chip), cancel yes / no. Drawn in a column of their own at the right.
//
// "[common]": the actions every character has (buttons, steps, throws...), shown as "Common actions" (Moves of).
#include "ui.h"
#include "settings.h"
#include "../netplay.h"
#include "frontend.h"
#include "../game.h"
#include "../hw.h"
#include "../hw_mem.h"

#include <cctype>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

struct Move { std::string en, ja, input, note, height, cancel; int depth = 0, kind = -1; };
struct Character {
    int id = -1;
    std::string en, ja;
    std::vector<Move> moves;
    std::vector<std::string> groups_en, groups_ja;     // "group =": kinds FE_MOVE_KINDS + index
};
enum { COMMON_ID = 0x1000, MAX_GROUPS = 64 };

std::vector<Character> g_chars;
bool g_loaded = false;
int g_side = 0, g_japanese = 0;
int g_shown_id = -2;                       // the character the page was last filled for
const Character* g_cur = nullptr;
std::vector<std::string> g_rows;           // per move: its name in the chosen language
std::vector<std::string> g_inputs;         // per move: the input, drawn with arrows
std::vector<std::string> g_notes;
std::vector<int> g_depths;                 // per move: 0, or how many levels it is a follow-up
std::vector<int> g_kinds;                  // per move: FE_MOVE_*
std::string g_title;
// What the page shows: per kind that has moves a heading, then (unless folded) its moves in the file's order.
struct ViewRow { int heading, kind, move; };
std::vector<ViewRow> g_view;
bool g_folded[MAX_GROUPS];                 // kept for the session, for every character
int g_kind_moves[MAX_GROUPS];
bool g_attrs;                              // some move has a height or cancel

// The kinds' headings (English, Japanese), colours and help.
struct Kind { const char* key; const char* en; const char* ja; uint32_t colour; const char* help; };
const Kind k_kinds[FE_MOVE_KINDS] = {
    {"normal", "Normal moves", "\xE9\x80\x9A\xE5\xB8\xB8\xE6\x8A\x80", 0x7C8BA8FFu, "The buttons on their own."},                       // 通常技
    {"command", "Command normals", "\xE7\x89\xB9\xE6\xAE\x8A\xE6\x8A\x80", 0x2FA39AFFu, "A direction and a button."},                   // 特殊技
    {"special", "Special moves", "\xE5\xBF\x85\xE6\xAE\xBA\xE6\x8A\x80", 0xD8902EFFu, "The character's special moves."},               // 必殺技
    {"super", "Super moves", "\xE8\xB6\x85\xE5\xBF\x85\xE6\xAE\xBA\xE6\x8A\x80", 0xC8202EFFu, "The strongest moves."},          // 超必殺技
};
int kind_of(const std::string& name) {
    std::string l;
    for (char c : name) l += (char)(c >= 'A' && c <= 'Z' ? c + 32 : c);
    for (int k = 0; k < FE_MOVE_KINDS; k++) if (l == k_kinds[k].key) return k;
    if (l == "normals") return FE_MOVE_NORMAL;
    if (l == "command normal" || l == "command normals" || l == "unique") return FE_MOVE_COMMAND;
    if (l == "specials") return FE_MOVE_SPECIAL;
    if (l == "supers" || l == "super special") return FE_MOVE_SUPER;
    return -1;
}

// The inline icons ("&close;"): file name, fallback text (English, Japanese), chip colour, help.
struct Icon { const char* name; const char* en; const char* ja; uint32_t colour; const char* help; };
const Icon k_icons[] = {
    {"close", "CLOSE", "\xE8\xBF\x91", 0xE0873AFFu, "Close to the opponent."},                                                       // 近
    {"air", "AIR", "\xE7\xA9\xBA\xE4\xB8\xAD", 0x3E9BE0FFu, "In the air."},                                                      // 空中
    {"ex", "EX", "EX", 0xD8392FFFu, "With POW at MAX, A+B together gives a powered-up version, but POW ends sooner."},
    {"gc", "GC", "GC", 0x5BAA3EFFu, "Guard cancellable: can be done straight out of guarding an attack."},
    {"ub", "UNBLOCKABLE", "\xE3\x82\xAC\xE3\x83\xBC\xE3\x83\x89\xE4\xB8\x8D\xE8\x83\xBD", 0x8E5CC7FFu, "Unblockable."},   // ガード不能
};
const Icon* find_icon(const std::string& name) {
    std::string l;
    for (char c : name) l += (char)(c >= 'A' && c <= 'Z' ? c + 32 : c);
    for (const Icon& t : k_icons) if (l == t.name) return &t;
    return nullptr;
}
// "&name;" at s[i]: its length (0: not one) and the name. Names are letters, digits, "_" and "-".
size_t icon_at(const std::string& s, size_t i, std::string* name) {
    if (s[i] != '&') return 0;
    size_t e = i + 1;
    while (e < s.size() && (isalnum((unsigned char)s[e]) || s[e] == '_' || s[e] == '-')) e++;
    if (e == i + 1 || e >= s.size() || s[e] != ';') return 0;
    if (name) *name = s.substr(i + 1, e - i - 1);
    return e - i + 1;
}

// The condition tags: name in the file, chip text (English, Japanese), colour, and what the help line says.
struct Tag { const char* name; const char* en; const char* ja; uint32_t colour; const char* help; };
const Tag k_tags[] = {
    {"air", "AIR", "\xE7\xA9\xBA\xE4\xB8\xAD", 0x3E9BE0FFu, "In the air (during a jump)."},                       // 空中
    {"close", "CLOSE", "\xE8\xBF\x91", 0xE0873AFFu, "Close to the opponent."},                                       // 近
    {"far", "FAR", "\xE9\x81\xA0", 0x2FA39AFFu, "Away from the opponent."},                                         // 遠
    {"max", "MAX", "MAX", 0xD8392FFFu, "With the rage (POW) gauge at MAX."},
    {"rage", "RAGE", "\xE6\x80\x92", 0xB0221AFFu, "While in rage."},                                                // 怒
    {"down", "DOWN", "\xE3\x83\x80\xE3\x82\xA6\xE3\x83\xB3", 0x8E5CC7FFu, "On a knocked-down opponent."},         // ダウン
    {"crouch", "CROUCH", "\xE3\x81\x97\xE3\x82\x83\xE3\x81\x8C\xE3\x81\xBF", 0x6C7A99FFu, "Crouching."},          // しゃがみ
    {"run", "RUN", "\xE3\x83\x80\xE3\x83\x83\xE3\x82\xB7\xE3\x83\xA5", 0x5BAA3EFFu, "While running (dashing)."},   // ダッシュ
    {"back", "BEHIND", "\xE8\x83\x8C\xE5\xBE\x8C", 0x7D6B4FFFu, "Behind the opponent."},                            // 背後
    {"guard", "GUARD", "\xE3\x82\xAC\xE3\x83\xBC\xE3\x83\x89\xE4\xB8\xAD", 0x4F6FA8FFu, "While guarding."},         // ガード中
    {"hit", "ON HIT", "\xE3\x83\x92\xE3\x83\x83\xE3\x83\x88\xE6\x99\x82", 0xC2A23AFFu, "Only when the move above hits."},   // ヒット時
    {"counter", "COUNTER", "\xE5\x8F\x8D\xE6\x92\x83", 0xC2457AFFu, "As the opponent attacks (a counter)."},       // 反撃
    {"hold", "HOLD", "\xE6\xBA\x9C\xE3\x82\x81", 0x9A8A5AFFu, "Charge: hold the first direction for a moment."},   // 溜め
    {"unarmed", "NO WEAPON", "\xE7\xB4\xA0\xE6\x89\x8B", 0x7A7F8AFFu, "Without the weapon."},                       // 素手
    {"turned", "BACK TURNED", "\xE8\x83\x8C\xE9\x9D\xA2", 0x7D6B4FFFu, "With your back to the opponent."},          // 背面
    {"taunt", "TAUNT", "\xE6\x8C\x91\xE7\x99\xBA", 0x9A9FAAFFu, "A taunt."},                                         // 挑発
    // heights (the height field)
    {"high", "HIGH", "\xE4\xB8\x8A\xE6\xAE\xB5", 0x4F86C6FFu, "Hits high: blocked standing or crouching."},           // 上段
    {"mid", "MID", "\xE4\xB8\xAD\xE6\xAE\xB5", 0xD08A2EFFu, "Hits mid: block it standing."},                         // 中段
    {"low", "LOW", "\xE4\xB8\x8B\xE6\xAE\xB5", 0x4DA35AFFu, "Hits low: block it crouching."},                        // 下段
    {"throw", "THROW", "\xE6\x8A\x95\xE3\x81\x92", 0x8E5CC7FFu, "A throw: can't be blocked."},                       // 投げ
};
const Tag* find_tag(const std::string& name) {
    std::string l;
    for (char c : name) l += (char)(c >= 'A' && c <= 'Z' ? c + 32 : c);
    for (const Tag& t : k_tags) if (l == t.name) return &t;
    return nullptr;
}

std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}

// The fields of "a | b | c": a "|" inside braces ("{English|日本語}") belongs to its chip.
std::vector<std::string> split_bar(const std::string& s) {
    std::vector<std::string> out;
    std::string cur;
    int brace = 0;
    for (char c : s) {
        if (c == '{') brace++;
        else if (c == '}' && brace) brace--;
        if (c == '|' && !brace) { out.push_back(trim(cur)); cur.clear(); }
        else cur += c;
    }
    out.push_back(trim(cur));
    return out;
}

// Box-drawing marks (U+2500-257F) and spaces at the start: removed. Returns the column (in characters) of the last
// mark, or -1 when there is none.
int strip_tree(std::string* s) {
    int col = -1, c = 0;
    size_t i = 0;
    for (;; c++) {
        if (i < s->size() && ((*s)[i] == ' ' || (*s)[i] == '\t')) { i++; continue; }
        if (i + 2 < s->size() && (uint8_t)(*s)[i] == 0xE2 && ((uint8_t)(*s)[i + 1] == 0x94 || (uint8_t)(*s)[i + 1] == 0x95)) {
            col = c;
            i += 3;
            continue;
        }
        break;
    }
    if (col >= 0) *s = s->substr(i);
    return col;
}

// A move's kind from its input, when the file doesn't say (see the top of the file).
int guess_kind(const std::string& in) {
    int best = -1, dirs = 0;
    auto letter = [](char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); };
    auto button = [](char c) { return c && strchr("ABCDS", c) != nullptr; };
    for (size_t i = 0; i < in.size(); i++) {
        const char c = in[i];
        if (c == '{') { const size_t e = in.find('}', i); if (e != std::string::npos) { i = e; continue; } }
        if (const size_t n = icon_at(in, i, nullptr)) { i += n - 1; continue; }
        if (c >= '1' && c <= '9') { dirs++; continue; }
        if (c == '[') continue;
        if (c == ']') { dirs += 2; continue; }   // "[4]6A": a charge counts as a motion
        if (c == ' ' || c == '+' || c == '/') continue;   // "236A/B": the same motion
        if (letter(c)) {
            size_t e = i;
            bool all = true;
            while (e < in.size() && letter(in[e])) all &= button(in[e++]);
            if (all) {                       // a run of buttons: what comes before it says the kind
                const int b = (int)(e - i);
                const int k = dirs >= 3 ? (b >= 2 ? FE_MOVE_SUPER : FE_MOVE_SPECIAL) : dirs ? FE_MOVE_COMMAND : FE_MOVE_NORMAL;
                if (k > best) best = k;
            }
            i = e - 1;
            dirs = 0;
            continue;
        }
        dirs = 0;
    }
    return best < 0 ? FE_MOVE_SPECIAL : best;
}

void load() {
    g_loaded = true;
    g_chars.clear();
    FILE* f = fopen(fe_game_file("movelist", ".ini").c_str(), "rb");
    if (!f) return;
    char line[2048];
    Character* cur = nullptr;
    bool first = true;
    int kind = -1;                          // set by "kind =", for the moves below it
    std::vector<int> cols;                  // a tree's marks: the column of each level's
    while (fgets(line, sizeof line, f)) {
        std::string l = line;
        if (first && l.size() >= 3 && (uint8_t)l[0] == 0xEF && (uint8_t)l[1] == 0xBB && (uint8_t)l[2] == 0xBF) l = l.substr(3);
        first = false;
        l = trim(l);
        if (l.empty() || l[0] == ';' || l[0] == '#') continue;
        if (l[0] == '[') {
            unsigned id = 0;
            cur = nullptr;
            kind = -1;
            cols.clear();
            if (sscanf(l.c_str(), "[character %x]", &id) == 1) { g_chars.push_back({}); cur = &g_chars.back(); cur->id = (int)id; }
            else if (trim(l) == "[common]") { g_chars.push_back({}); cur = &g_chars.back(); cur->id = COMMON_ID; }
            continue;
        }
        const size_t eq = l.find('=');
        if (!cur || eq == std::string::npos) continue;
        const std::string k = trim(l.substr(0, eq)), v = trim(l.substr(eq + 1));
        if (k == "en") cur->en = v;
        else if (k == "ja") cur->ja = v;
        else if (k == "kind") kind = kind_of(v);
        else if (k == "group") {
            std::vector<std::string> p = split_bar(v);
            p.resize(2);
            if (FE_MOVE_KINDS + (int)cur->groups_en.size() < MAX_GROUPS) {
                cur->groups_en.push_back(p[0].empty() ? p[1] : p[0]);
                cur->groups_ja.push_back(p[1].empty() ? p[0] : p[1]);
                kind = FE_MOVE_KINDS + (int)cur->groups_en.size() - 1;
            }
        }
        else if (k == "move" || k == "followup" || kind_of(k) >= 0) {
            std::vector<std::string> p = split_bar(v);
            p.resize(6);
            int depth = k == "followup";
            size_t n = 0;
            while (n < p[0].size() && (p[0][n] == '>' || p[0][n] == ' ' || p[0][n] == '	')) depth += p[0][n++] == '>';
            p[0] = p[0].substr(n);
            // a tree drawn with box-drawing marks ("┣ ", "┃  ┗ "): the last mark's column gives the level
            const int col = strip_tree(&p[0]);
            strip_tree(&p[1]);
            if (col >= 0) {
                while (!cols.empty() && cols.back() > col) cols.pop_back();
                if (cols.empty() || cols.back() < col) cols.push_back(col);
                if ((int)cols.size() > depth) depth = (int)cols.size();
            } else if (!depth) cols.clear();
            // a follow-up needs a move above it, at most one level further in
            const int most = cur->moves.empty() ? 0 : cur->moves.back().depth + 1;
            Move mv{p[0], p[1], p[2], p[3], p[4], p[5], depth < most ? depth : most, kind};
            if (kind_of(k) >= 0) mv.kind = kind_of(k);
            for (char& ch : mv.cancel) ch = (char)tolower((unsigned char)ch);
            cur->moves.push_back(mv);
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
        if (c == '{') {                               // a condition tag: kept as written, drawn as a chip
            const size_t e = in.find('}', i);
            if (e != std::string::npos) { out += in.substr(i, e - i + 1); i = e; continue; }
        }
        if (const size_t n = icon_at(in, i, nullptr)) { out += in.substr(i, n); i += n - 1; continue; }   // an icon
        if (c >= '1' && c <= '9') {
            out += k_dir[c - '0'];
            size_t j = i + 1;
            while (j < in.size() && in[j] == ' ') j++;        // "236 B" too
            const char n = j < in.size() ? in[j] : 0;
            if ((n >= 'A' && n <= 'D') || n == 'S' || n == '[') { out += " + "; i = j - 1; }
        } else if (c == '+') {
            if (!out.empty() && out.back() != ' ') out += ' ';
            out += "+ ";
            while (i + 1 < in.size() && in[i + 1] == ' ') i++;
        } else out += c;
    }
    return out;
}

int current_id(void) {
    if (g_side == 2) return COMMON_ID;
    // SS64's file uses two consecutive sections per regular fighter (Slash, Bust).
    if (!std::strcmp(g_game.rom_folder, "sams64") && mem_r8(0x8006A503) == 1) {
        const uint32_t player = g_side ? 0x8003DEA8 : 0x8003DBD0;
        const int fighter = mem_r16(player), style = mem_r16(player + 8);
        if (fighter <= 10 && style <= 1 && mem_r32(player + 0x14) == (g_side ? 0x8003DBD0u : 0x8003DEA8u))
            return fighter * 2 + style;
    }
    const uint32_t a = g_game.char_id_ram[g_side ? 1 : 0];
    if (!a) return -1;
    return hw_read8(a);
}

// The rows on show: per kind with moves, its heading, then its moves unless the group is folded.
void build_view(void) {
    g_view.clear();
    const int groups = FE_MOVE_KINDS + (g_cur ? (int)g_cur->groups_en.size() : 0);
    for (int k = 0; k < groups && k < MAX_GROUPS; k++) {
        g_kind_moves[k] = 0;
        for (int kk : g_kinds) g_kind_moves[k] += kk == k;
        if (!g_kind_moves[k]) continue;
        g_view.push_back({1, k, -1});
        if (!g_folded[k])
            for (int i = 0; i < (int)g_kinds.size(); i++) if (g_kinds[i] == k) g_view.push_back({0, k, i});
    }
}

void refresh(void) {
    if (!g_loaded) load();
    const int id = current_id();
    static int last_lang = -1;
    const bool remap = g_settings.supers_236bc && !netplay_active() && !std::strcmp(g_game.rom_folder, "sams64")
                       && (id == 0 || id == 1 || (id >= 4 && id <= 7));
    static bool last_remap = false;
    if (id == g_shown_id && last_lang == g_japanese && last_remap == remap) return;
    last_remap = remap;
    g_shown_id = id; last_lang = g_japanese;
    // The id's own section (Warriors Rage: 18 is Yagyu Hanma's Bust version, with its own moves), else the
    // character's (game.h character_of: 08).
    g_cur = nullptr;
    for (const Character& c : g_chars) if (c.id == id) g_cur = &c;
    if (!g_cur && g_game.character_of && id >= 0)
        for (const Character& c : g_chars) if (c.id == g_game.character_of(id)) g_cur = &c;
    g_rows.clear(); g_inputs.clear(); g_notes.clear(); g_depths.clear(); g_kinds.clear();
    g_attrs = false;
    char t[160];
    if (!g_cur) {
        if (id == COMMON_ID) snprintf(t, sizeof t, "No common actions listed yet");
        else if (id < 0) snprintf(t, sizeof t, "Which character is playing isn't known in this game yet");
        else snprintf(t, sizeof t, "Character %02X: no moves listed yet", id & 0xFF);
        g_title = t;
        build_view();
        return;
    }
    const std::string& name = g_japanese && !g_cur->ja.empty() ? g_cur->ja : (!g_cur->en.empty() ? g_cur->en : g_cur->ja);
    if (name.empty()) snprintf(t, sizeof t, "Character %02X", id & 0xFF);
    g_title = name.empty() ? (id == COMMON_ID ? (g_japanese ? "\xE5\x85\xB1\xE9\x80\x9A\xE5\x8B\x95\xE4\xBD\x9C" : "Common actions") : t) : name;   // 共通動作
    for (const Move& m : g_cur->moves) {
        g_rows.push_back(g_japanese && !m.ja.empty() ? m.ja : (!m.en.empty() ? m.en : m.ja));
        const bool replace = remap && m.kind == FE_MOVE_SUPER && m.input == "4632+AB";
        g_inputs.push_back(arrows(replace ? "236+BC" : m.input));
        // the known conditions' meaning, after the note
        std::string note = m.note;
        for (size_t p = m.input.find('{'); p != std::string::npos; p = m.input.find('{', p + 1)) {
            const size_t e = m.input.find('}', p);
            if (e == std::string::npos) break;
            if (const Tag* t = find_tag(trim(m.input.substr(p + 1, e - p - 1)))) {
                if (!note.empty() && note.back() != '.') note += ".";
                if (!note.empty()) note += " ";
                note += t->help;
            }
        }
        // and the known icons'
        std::string icon;
        for (size_t p = 0; p < m.input.size(); p++)
            if (const size_t n = icon_at(m.input, p, &icon)) {
                if (const Icon* ic = find_icon(icon)) {
                    if (!note.empty() && note.back() != '.') note += ".";
                    if (!note.empty()) note += " ";
                    note += ic->help;
                }
                p += n - 1;
            }
        // the height and whether it cancels
        auto add = [&](const char* s) {
            if (!note.empty() && note.back() != '.') note += ".";
            if (!note.empty()) note += " ";
            note += s;
        };
        if (!m.height.empty()) {
            if (const Tag* t = find_tag(m.height)) add(t->help);
        }
        if (m.cancel == "yes" || m.cancel == "y" || m.cancel == "o") add("Can be cancelled into a special move.");
        else if (m.cancel == "no" || m.cancel == "n" || m.cancel == "x") add("Can't be cancelled.");
        if (!m.height.empty() || !m.cancel.empty()) g_attrs = true;
        g_notes.push_back(note);
        g_depths.push_back(m.depth);
        // a follow-up is its parent's kind; else as the file says, or guessed from the input
        int kind = m.kind >= 0 ? m.kind : guess_kind(m.input);
        if (m.depth > 0)
            for (size_t j = g_depths.size() - 1; j-- > 0;) if (g_depths[j] < m.depth) { kind = g_kinds[j]; break; }
        g_kinds.push_back(kind);
    }
    build_view();
}

} // namespace

// The page is there when the game says where it keeps the characters' ids, or the list has common actions.
int fe_movelist_available(void) {
    if (!g_loaded) load();
    if (g_game.char_id_ram[0]) return 1;
    for (const Character& c : g_chars) if (c.id == COMMON_ID) return 1;
    return 0;
}
int fe_movelist_side(void) { return g_side; }
void fe_movelist_set_side(int s) { g_side = s >= 0 && s <= 2 ? s : 0; }
int fe_movelist_japanese(void) { return g_japanese; }
void fe_movelist_set_japanese(int j) { g_japanese = j ? 1 : 0; }
void fe_movelist_reload(void) { g_loaded = false; g_shown_id = -2; refresh(); }
const char* fe_movelist_title(void) { refresh(); return g_title.c_str(); }
// Rows are those of the view: group headings and the moves of the unfolded groups.
static const ViewRow* view_row(int i) { return i >= 0 && i < (int)g_view.size() ? &g_view[i] : nullptr; }
int fe_movelist_count(void) { refresh(); return (int)g_view.size(); }
int fe_movelist_moves(void) { refresh(); return (int)g_rows.size(); }
int fe_movelist_heading(int i) { const ViewRow* r = view_row(i); return r && r->heading; }
int fe_movelist_kind(int i) { const ViewRow* r = view_row(i); return r ? r->kind : 0; }
const char* fe_movelist_name(int i) {
    const ViewRow* r = view_row(i);
    if (!r) return "";
    if (r->heading) {
        const char *en, *ja; uint32_t c;
        fe_movelist_kind_info(r->kind, &en, &ja, &c);
        return g_japanese ? ja : en;
    }
    return g_rows[r->move].c_str();
}
const char* fe_movelist_input(int i) { const ViewRow* r = view_row(i); return r && !r->heading ? g_inputs[r->move].c_str() : ""; }
const char* fe_movelist_note(int i) {
    const ViewRow* r = view_row(i);
    if (!r) return "";
    if (r->heading) return r->kind < FE_MOVE_KINDS ? k_kinds[r->kind].help : "";
    return g_notes[r->move].c_str();
}
void fe_movelist_kind_info(int kind, const char** en, const char** ja, uint32_t* colour) {
    const int g = kind - FE_MOVE_KINDS;
    if (g_cur && g >= 0 && g < (int)g_cur->groups_en.size()) {   // a section's own group: slate blues in turn
        static const uint32_t k_cols[] = {0x5D6F94FFu, 0x4E7E8CFFu, 0x6E6496FFu};
        *en = g_cur->groups_en[g].c_str(); *ja = g_cur->groups_ja[g].c_str(); *colour = k_cols[g % 3];
        return;
    }
    if (kind < 0 || kind >= FE_MOVE_KINDS) kind = 0;
    *en = k_kinds[kind].en; *ja = k_kinds[kind].ja; *colour = k_kinds[kind].colour;
}
int fe_movelist_group_moves(int kind) { return kind >= 0 && kind < MAX_GROUPS ? g_kind_moves[kind] : 0; }
int fe_movelist_group_open(int kind) { return kind >= 0 && kind < MAX_GROUPS && !g_folded[kind]; }
int fe_movelist_attrs(void) { refresh(); return g_attrs; }
void fe_movelist_attr(int i, const char** height, const char** cancel) {
    const ViewRow* r = view_row(i);
    *height = *cancel = "";
    if (!r || r->heading || !g_cur) return;
    const Move& m = g_cur->moves[r->move];
    *height = m.height.c_str();
    *cancel = m.cancel.c_str();
}
void fe_movelist_group_set_open(int kind, int open) {
    if (kind < 0 || kind >= MAX_GROUPS || g_folded[kind] == !open) return;
    g_folded[kind] = !open;
    build_view();
}
void fe_movelist_icon(const char* name, const char** text, uint32_t* colour) {
    static std::string upper;
    if (const Icon* t = find_icon(trim(name))) {
        *text = g_japanese ? t->ja : t->en;
        *colour = t->colour;
        return;
    }
    upper.clear();
    for (const char* p = name; *p; p++) upper += (char)(*p >= 'a' && *p <= 'z' ? *p - 32 : *p);
    *text = upper.c_str();
    *colour = 0x5A5F6CFFu;
}
void fe_movelist_tag(const char* tag, const char** text, uint32_t* colour) {
    static std::string upper;
    if (const Tag* t = find_tag(trim(tag))) {
        *text = g_japanese ? t->ja : t->en;
        *colour = t->colour;
        return;
    }
    const std::string s = trim(tag);
    if (const char* bar = strchr(s.c_str(), '|')) {           // "{English|日本語}"
        const size_t b = (size_t)(bar - s.c_str());
        upper = g_japanese ? trim(s.substr(b + 1)) : trim(s.substr(0, b));
        if (upper.empty()) upper = trim(g_japanese ? s.substr(0, b) : s.substr(b + 1));
        *text = upper.c_str();
        *colour = 0x5A5F6CFFu;
        return;
    }
    if (s.find_first_of(",/") != std::string::npos) {         // a height per hit, "high,high,mid", or choices, "high/mid"
        upper.clear();
        size_t p = 0;
        for (;;) {
            const size_t q = s.find_first_of(",/", p);
            const std::string w = trim(s.substr(p, q == std::string::npos ? std::string::npos : q - p));
            const Tag* t = find_tag(w);
            if (g_japanese) upper += t ? std::string(t->ja).substr(0, 3) : w;       // 上 中 下 投
            else upper += t ? std::string(1, t->en[0]) : w;                          // H M L T
            if (q == std::string::npos) break;
            upper += s[q] == ',' ? (g_japanese ? "\xE3\x83\xBB" : "\xC2\xB7") : " / ";   // ・ ·
            p = q + 1;
        }
        *text = upper.c_str();
        *colour = 0x5A6A88FFu;
        return;
    }
    upper.clear();
    for (const char* p = tag; *p; p++) upper += (char)(*p >= 'a' && *p <= 'z' ? *p - 32 : *p);
    upper = trim(upper);
    *text = upper.c_str();
    *colour = 0x5A5F6CFFu;
}
int fe_movelist_depth(int i) { const ViewRow* r = view_row(i); return r && !r->heading ? g_depths[r->move] : 0; }
int fe_movelist_parent_rows(int i) {
    const int d = fe_movelist_depth(i);
    for (int j = i - 1; j >= 0; j--) if (fe_movelist_depth(j) < d) return i - j;
    return 0;
}
