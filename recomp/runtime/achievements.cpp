// See achievements.h. The rules live here; where the values are in RAM is the game's business (games/<game>.cpp).
//
// Events (their names are what the list on recomplauncher.com refers to; docs/ACHIEVEMENTS.md has them all):
//   <prefix>_clear_<character>   the final boss beaten as that character, either style (continues allowed)
//   <prefix>_gandara             a match won against Gandara
//   <prefix>_double_perfect      a match against the computer won with no round lost and no damage taken, 2 rounds or more
//   <prefix>_final_no_loss       the final boss beaten without losing a round to him (a round lost before a continue counts)
// prefix: ss64, wr.
//
// A game doesn't count once a practice option, training mode, a boss pick ("plays as"), the developers' tools or the
// animation viewer has been used in it; the next game started without them does. Never online or in versus.
//
// SAMS_ACH_LOG=1 prints each round and match as it is judged (tests; also counts scripted and headless runs).
#include "achievements.h"
#include "game.h"
#include "hw.h"
#include "hw_mem.h"
#include "input.h"
#include "jukebox.h"
#include "netplay.h"
#include "video.h"
#include "frontend/frontend.h"
#include "rl_achievements.h"
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <string>

#ifndef SAMS_VERSION
#define SAMS_VERSION "dev"
#endif

namespace {

std::mutex g_lib;                             // library calls (the game's thread, and whichever ends the program)
bool g_ready = false, g_log = false;
std::map<std::string, std::string> g_have;    // event -> when
std::string g_file;

void load() {
    FILE* f = fopen(g_file.c_str(), "r");
    if (!f) return;
    char line[256], key[128], when[64];
    while (fgets(line, sizeof line, f))
        if (sscanf(line, " %127[a-z0-9_] = %63[^\r\n]", key, when) == 2) g_have[key] = when;
    fclose(f);
}
void save() {
    const std::string tmp = g_file + ".tmp";
    FILE* f = fopen(tmp.c_str(), "w");
    bool ok = f != nullptr;
    if (f) {
        fprintf(f, "# Achievements earned in %s, and when.\n", g_game.title);
        for (const auto& [k, t] : g_have) fprintf(f, "%s = %s\n", k.c_str(), t.c_str());
        ok = !ferror(f);
        if (fclose(f)) ok = false;
    }
    if (!ok || !MoveFileExA(tmp.c_str(), g_file.c_str(), MOVEFILE_REPLACE_EXISTING))
        fprintf(stderr, "[ach] can't write %s\n", g_file.c_str());
}

void unlock(const std::string& what, const std::string& title) {
    const std::string event = std::string(g_game.ach_prefix) + "_" + what;
    const bool had = g_have.count(event) != 0;
    fprintf(stderr, "[ach] %s (%s)%s, frame %u\n", event.c_str(), title.c_str(), had ? ", earned before" : "", hw_frame_number());
    {
        // Sent even when it was earned before: earned again live, an earlier Casual one can become Ranked.
        std::lock_guard<std::mutex> lib(g_lib);
        if (g_ready) rl_ach_event(event.c_str());
    }
    if (had) return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    char when[32];
    snprintf(when, sizeof when, "%04d-%02d-%02d %02d:%02d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute);
    g_have[event] = when;
    if (!g_video_cfg.headless || getenv("RL_ACH_TEST")) save();
    if (!g_video_cfg.headless && !rl_ach_quiet_toasts()) fe_toast(("Achievement: " + title).c_str());
}

// Something that helps, or that plays by itself.
const char* helped() {
    const Practice& p = g_practice;
    if (g_training_mode) return "training mode";
    if (p.timer || p.health[0] || p.health[1] || p.gauge[0] || p.gauge[1] || p.hitbox || p.readouts || p.framedata) return "a practice option";
    if (g_char_pick[0] || g_char_pick[1]) return "a boss pick";
    if (g_game.ach_dev_tools && g_game.ach_dev_tools()) return "the developers' tools";
    if (!g_log && (input_scripted() || g_video_cfg.headless)) return "a test run";
    return nullptr;
}

// One game (from the first match to the ending or the title screen) and the match in it.
bool s_on = false;
const char* s_helped = nullptr;
AchMatch s_last = {};
bool s_hurt = false, s_fresh = false;         // damage taken in this round; the health has been full since the round began
// Counted here, not read from the game's own round marks: in SS64 those run on from Deku's one-round fight into Yuga's.
int s_won = 0, s_perfect = 0, s_lost = 0;     // rounds of this match won, won without damage, and lost
int s_lost_all = 0;                           // rounds lost since the last match won: a continue doesn't clear these
int s_opp0 = -1;                              // the match's first opponent (Gandara can step in half way)

void new_match(const AchMatch& m) { s_won = s_perfect = s_lost = 0; s_hurt = false; s_fresh = false; s_opp0 = m.opponent; }

void judge(const AchMatch& m) {
    if (!s_on) {
        // (Warriors Rage leaves the game during its continue screen: the same match again is the same game)
        const bool same = m.match > 0 && m.match == s_last.match;
        s_on = true;
        if (!same) { s_helped = nullptr; s_lost_all = 0; }
        new_match(m);
        s_last = m;
        if (g_log) fprintf(stderr, same ? "[ach] the game goes on: character %d, side %d, frame %u\n" : "[ach] a game begins: character %d, side %d, frame %u\n", m.character, m.human + 1, hw_frame_number());
    }
    if (m.match < s_last.match) { s_helped = nullptr; s_lost_all = 0; new_match(m); }   // a new game, straight after another
    if (!s_helped && (s_helped = helped()) != nullptr) fprintf(stderr, "[ach] %s was used: this game doesn't count\n", s_helped);

    const bool won_match = m.match == s_last.match + 1;
    if (m.rounds[0] != s_last.rounds[0] || m.rounds[1] != s_last.rounds[1]) {
        if (m.rounds[0] == s_last.rounds[0] + 1 && m.rounds[1] == s_last.rounds[1]) {
            const bool perfect = s_fresh && !s_hurt && m.health >= 0x10000;
            s_won++;
            s_perfect += perfect;
            if (g_log) fprintf(stderr, "[ach] round won%s: %d-%d against %02X, frame %u\n", perfect ? ", perfect" : "", m.rounds[0], m.rounds[1], s_last.opponent, hw_frame_number());
        } else if (m.rounds[1] > s_last.rounds[1]) {
            s_lost++; s_lost_all++;
            if (g_log) fprintf(stderr, "[ach] round lost: %d-%d, frame %u\n", m.rounds[0], m.rounds[1], hw_frame_number());
        } else if (g_log) fprintf(stderr, "[ach] rounds %d-%d, frame %u\n", m.rounds[0], m.rounds[1], hw_frame_number());
        s_hurt = false; s_fresh = false;
        if (!won_match && !m.rounds[0] && !m.rounds[1]) new_match(m);   // a new match, or this one again after a continue
    } else if (m.health >= 0x10000) { if (!s_fresh) { s_fresh = true; s_hurt = false; } }
    else if (s_fresh) s_hurt = true;
    if (s_opp0 != m.opponent && !m.rounds[0] && !m.rounds[1]) new_match(m);

    if (won_match && !s_helped) {
        const int opp = s_last.opponent;
        const bool final_boss = m.match == m.last_match;
        if (g_log) fprintf(stderr, "[ach] match %u won against %02X, %d-%d, %d perfect, frame %u\n", m.match, opp, m.rounds[0], m.rounds[1], s_perfect, hw_frame_number());
        if (opp == g_game.ach_gandara) unlock("gandara", "Gandara defeated");
        if (s_won >= 2 && s_perfect == s_won && !s_lost) unlock("double_perfect", "Double Perfect");
        if (final_boss) {
            if (!s_lost_all) unlock("final_no_loss", "Final boss beaten without losing a round");
            if (m.character >= 0 && m.character < g_game.nach_characters) {
                const AchCharacter& c = g_game.ach_characters[m.character];
                unlock(std::string("clear_") + c.key, std::string("Cleared as ") + c.name);
            }
        }
    }
    if (won_match) { new_match(m); s_lost_all = 0; }
    s_last = m;
}

}  // namespace

void ach_init(void) {
    g_log = getenv("SAMS_ACH_LOG") != nullptr;
    if (!g_game.ach_match || jukebox_active()) return;
    g_file = fe_game_file("achievements", ".ini");
    load();
    std::lock_guard<std::mutex> lib(g_lib);
    rl_ach_set_info("", SAMS_VERSION);        // no id: the launcher knows which game it started
    const int on = rl_ach_init("", nullptr, nullptr);
    for (const auto& [k, t] : g_have) rl_ach_event_earlier(k.c_str());
    g_ready = true;
    fprintf(stderr, "[ach] %s; %zu earned before\n", on ? "connected to RecompLauncher" : "not connected to RecompLauncher", g_have.size());
}

void ach_frame(void) {
    if (!g_game.ach_match || netplay_replaying() || jukebox_active()) return;
    AchMatch m = {};
    const bool on = !netplay_active() && g_game.ach_match(&m);
    if (on) judge(m);
    else if (s_on) {
        s_on = false;
        if (g_log) fprintf(stderr, "[ach] the game is over, frame %u\n", hw_frame_number());
    }
    std::lock_guard<std::mutex> lib(g_lib);
    if (!g_ready) return;
    static uint32_t n = 0;
    if (n++ % 60 == 0) {
        char t[96] = "At the title screen";
        if (netplay_active()) snprintf(t, sizeof t, "Playing online");
        else if (g_training_mode) snprintf(t, sizeof t, "Training");
        else if (on && m.character >= 0 && m.character < g_game.nach_characters)
            snprintf(t, sizeof t, "Playing as %s, match %u", g_game.ach_characters[m.character].name, m.match + 1);
        rl_ach_presence(t);
    }
    rl_ach_frame();
}

void ach_shutdown(void) {
    std::lock_guard<std::mutex> lib(g_lib);
    if (g_ready) rl_ach_shutdown();
    g_ready = false;
}
