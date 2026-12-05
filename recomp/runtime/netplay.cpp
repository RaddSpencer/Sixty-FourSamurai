// Online play: rollback netcode over a direct UDP link (netplay.h; NOTES.md, "Online play" and "Rollback netplay
// for SS64 and Warriors Rage").
//
// Frames and controls. hw_events calls netplay_frame() at every frame boundary, where the controls used to
// be read. "Frame F's controls" are the ones latched at the boundary where the frame counter becomes F.
// A player's controls read at boundary F are used for frame F + delay, and are sent at once, so with a
// connection faster than the delay the other side has them in time and nothing is ever guessed.
//
// States. At a boundary the machine can be saved (savestate.h) when the game is waiting in its main loop:
// not inside an interrupt, stack pointer at the main loop's level (wait_sp(), one value per game). That is
// nearly every frame. A state saved at boundary k holds the machine before frame k's controls are applied. It
// can be put back at a later boundary that ended at the same place in the code (same `site`), because then
// the host's own stack is the same as when it was saved. (SS64 and Warriors Rage end their frames in two or
// three places at the same stack depth: states are kept per place, see save_slot.)
//
// Guessing. Frame F may be played with a guess for the other player only while a state from a frame no
// later than the first unconfirmed one is being kept (so a wrong guess can be undone) and no more than
// MAX_PRED frames are unconfirmed. Otherwise the game waits for the real controls. Start-up and scene
// changes, where the game is not at its wait point, therefore run in step and fights run ahead.
//
// Sound. The sound board is outside all this: it runs forward only (NOTES.md, "Sound board and rollback").
// What the game tells it is noted frame by frame ("told"). When a rollback plays frames again, the commands
// the game sends are compared with what the board was told for those frames the first time: the ones it has
// already had are dropped, and new ones (the other player's move that had not arrived yet) are given to it
// when the rollback ends, a few frames late. A sound that played on a wrong guess cannot be taken back.
//
// Security (NOTES.md, "Threat model and packet design"). What the other copy sends is trusted for nothing
// but controls, frame numbers, acknowledgements, ping times, memory fingerprints and, from the host once, the
// session's game-play settings as option numbers from this build's own table. Every packet type has one exact
// size; every field is range-checked; anything else is dropped (and counted: too many from the other player
// ends the session). No text, memory, state, path or file comes from the network, and nothing received is
// written anywhere but the running session's emulated save memory, which is not saved (main.cpp).
#define NOMINMAX
#define _CRT_RAND_S
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include "netplay.h"
#include "savestate.h"
#include "pagestate.h"
#include "hw.h"
#include "hw_mem.h"
#include "game.h"
#include "video.h"
#include "frontend/frontend.h"
#include "frontend/settings.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>

int fe_running_region(void);   // frontend/fe_window.cpp: the region of the BIOS the board booted, -1 if none

namespace {

constexpr uint32_t MAGIC = 0x32474E48;      // "HNG2"
constexpr uint8_t PROTO = 3;           // 3: INPUT carries the sender's lead (pace)
constexpr int MAX_PRED = 8;                 // frames played on a guess, at most
constexpr int RING = 16;                    // saved states kept
constexpr uint32_t BOOT_SAVEABLE = 60;      // saveable frames in a row that end the boot (netplay_frame)
constexpr uint32_t HIST = 1024;             // frames of controls remembered (a power of two)
constexpr uint32_t CHECK_EVERY = 60;        // frames between the two games comparing their memory
constexpr double FRAME_MS = 1000.0 / 59.43; // the arcade's frame
constexpr double TIMEOUT_MS = 10000;
constexpr uint32_t NVRAM_PHYS = 0x1F800000, NVRAM_SIZE = 0x4000;
constexpr int NUM_CONTROLS = 10;            // input.cpp's Btn list: stick, four buttons, start, coin
constexpr uint16_t CONTROL_MASK = (1u << NUM_CONTROLS) - 1;
constexpr int MAX_SETTINGS = 32;
constexpr uint8_t KEEP = 0xFF;              // a setting value meaning "the game's own default"
constexpr uint8_t FLAG_UNLOCK_SILBER = 1;   // Buriki One only
constexpr int MAX_DELAY = 8;
constexpr int64_t SESSION_CLOCK = 946684800;   // 2000-01-01 00:00: the clock both games read (bookkeeping dates only)
constexpr uint32_t AHEAD_LIMIT = 1000;      // frame numbers further ahead than this are nonsense
constexpr int POLL_MAX = 64;                // datagrams read per poll, at most
constexpr uint32_t MAX_BAD = 64;            // malformed packets from the other player before the session ends
constexpr uint32_t MAX_RATE = 600;          // packets a second from the other player (it sends about 60-190)

enum : uint8_t { T_HELLO = 1, T_REJECT, T_SETTINGS, T_READY, T_INPUT, T_BYE };
// Why the host turned a player away. The words shown are this copy's own (reason_text).
enum : uint8_t { R_NONE, R_VERSION, R_GAME, R_ROMS, R_BIOS, R_REGION, R_BUSY, R_COUNT };

#pragma pack(push, 1)
struct Hdr { uint32_t magic; uint8_t type, proto; uint16_t zero; uint64_t session; };
struct Hello { Hdr h; char game[16]; uint64_t build, roms, bios, nonce; uint8_t region, pad[7]; };
struct Reject { Hdr h; uint8_t reason, host_region, pad[6]; };
struct SettingsPkt {
    Hdr h;
    uint64_t joiner_nonce, host_nonce;
    uint8_t version, delay, count, flags, pad[4];
    uint8_t value[MAX_SETTINGS];   // option numbers, in the order of the game's own settings table
};
struct Plain { Hdr h; };           // READY, BYE
struct Check { uint32_t frame; uint64_t hash; };
struct InputPkt {
    Hdr h;
    uint32_t frame;        // the sender's current frame
    uint32_t ack;          // the sender has the receiver's controls up to this frame
    uint32_t first;        // frame of in[0]
    uint32_t t_send;       // sender's clock (ms), echoed back for the ping
    uint32_t t_echo;       // the receiver's t_send most recently seen, and
    uint16_t hold;         //   how long ago that was (ms)
    uint8_t count;
    int8_t lead;           // the sender's own lead over the receiver, in quarter frames (a pacing hint, see pace())
    Check checks[3];       // the sender's latest memory fingerprints
    uint16_t in[64];
};
#pragma pack(pop)
static_assert(sizeof(Reject) < sizeof(Hello), "a reply to a stranger must not be larger than what it answers");
constexpr int INPUT_FIXED = (int)offsetof(InputPkt, in);
constexpr int SETTINGS_VERSION = 1;

double now_ms() {
    static LARGE_INTEGER freq, start;
    LARGE_INTEGER t;
    if (!freq.QuadPart) { QueryPerformanceFrequency(&freq); QueryPerformanceCounter(&start); }
    QueryPerformanceCounter(&t);
    return (double)(t.QuadPart - start.QuadPart) * 1000.0 / (double)freq.QuadPart;
}

uint64_t fnv(const void* p, size_t n, uint64_t h = 1469598103934665603ull) {
    const uint8_t* b = (const uint8_t*)p;
    for (size_t i = 0; i < n; i++) { h ^= b[i]; h *= 1099511628211ull; }
    return h;
}
uint64_t mix(uint64_t x) {
    x ^= x >> 30; x *= 0xBF58476D1CE4E5B9ull; x ^= x >> 27; x *= 0x94D049BB133111EBull; x ^= x >> 31;
    return x;
}
uint64_t random64() {
    uint64_t v = 0;
    for (int i = 0; i < 2; i++) {
        unsigned r = 0;
        if (rand_s(&r)) r = (unsigned)GetTickCount();
        v = v << 32 | r;
    }
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return mix(v ^ (uint64_t)t.QuadPart ^ ((uint64_t)GetCurrentProcessId() << 40)) | 1;
}
uint64_t session_id(uint64_t joiner_nonce, uint64_t host_nonce) { return mix(joiner_nonce ^ mix(host_nonce)) | 1; }

// ---------------------------------------------------------------- the link
SOCKET g_sock = INVALID_SOCKET;
sockaddr_in g_peer = {};
bool g_have_peer = false;
uint64_t g_session = 0;            // both players' random numbers mixed: every packet after the handshake carries it

// BURIKI_NET_SIM=delay_ms,jitter_ms,loss_percent[,seed]: a bad connection for tests, applied to what this
// copy sends.
struct Sim { bool on = false; double delay = 0, jitter = 0, loss = 0; uint64_t rng = 0x9E3779B97F4A7C15ull; } g_sim;
struct Delayed { double at; std::vector<uint8_t> data; };
std::vector<Delayed> g_delayed;
double sim_rand() {
    g_sim.rng ^= g_sim.rng << 13; g_sim.rng ^= g_sim.rng >> 7; g_sim.rng ^= g_sim.rng << 17;
    return (double)(g_sim.rng >> 11) / (double)(1ull << 53);
}
void raw_send(const void* p, int len) {
    if (g_have_peer) sendto(g_sock, (const char*)p, len, 0, (const sockaddr*)&g_peer, sizeof g_peer);
}
void send_pkt(const void* p, int len) {
    if (!g_sim.on) { raw_send(p, len); return; }
    if (sim_rand() * 100.0 < g_sim.loss) return;
    g_delayed.push_back({now_ms() + g_sim.delay + sim_rand() * g_sim.jitter,
                         std::vector<uint8_t>((const uint8_t*)p, (const uint8_t*)p + len)});
}
void flush_sim() {
    if (g_delayed.empty()) return;
    const double t = now_ms();
    for (size_t i = 0; i < g_delayed.size();) {
        if (g_delayed[i].at <= t) { raw_send(g_delayed[i].data.data(), (int)g_delayed[i].data.size()); g_delayed.erase(g_delayed.begin() + i); }
        else i++;
    }
}
// One datagram, or 0 if nothing is waiting. Larger than `cap`: cut off by Windows and reported as an error,
// and dropped here (every valid packet is smaller).
int recv_pkt(uint8_t* buf, int cap, sockaddr_in* from) {
    int fl = sizeof *from;
    const int got = recvfrom(g_sock, (char*)buf, cap, 0, (sockaddr*)from, &fl);
    if (got > 0) return got;
    if (got < 0 && WSAGetLastError() == WSAEMSGSIZE) return -1;
    return 0;     // nothing waiting, or an error such as "port unreachable" from an earlier send
}
bool same_addr(const sockaddr_in& a, const sockaddr_in& b) {
    return a.sin_family == AF_INET && a.sin_addr.s_addr == b.sin_addr.s_addr && a.sin_port == b.sin_port;
}
template <class T> T make(uint8_t type, uint64_t session) {
    T t;
    memset(&t, 0, sizeof t);
    t.h.magic = MAGIC; t.h.type = type; t.h.proto = PROTO; t.h.session = session;
    return t;
}
// The header of a packet that is exactly sizeof(T) long: magic, protocol, the reserved field and the session.
template <class T> bool parse(const uint8_t* buf, int len, uint8_t type, uint64_t session, T* out) {
    if (len != (int)sizeof(T)) return false;
    memcpy(out, buf, sizeof(T));
    return out->h.magic == MAGIC && out->h.proto == PROTO && out->h.type == type && out->h.zero == 0 && out->h.session == session;
}

// ---------------------------------------------------------------- the session
// A saved state: the large memory areas (pagestate.h: only the pages that changed are copied) and
// everything else (savestate.h).
struct Slot { uint32_t frame = 0; bool valid = false; const void* site = nullptr; PageCopy pages; std::vector<uint8_t> buf; };

struct Net {
    bool active = false, host = false, replaying = false, peer_left = false;
    int delay = 2;
    int64_t clock = SESSION_CLOCK;
    uint32_t max_frames = 0;
    uint32_t wait_sp = 0;
    // controls, by frame
    uint16_t local[HIST] = {}, remote[HIST] = {}, used[HIST] = {};
    uint32_t local_have = 0;       // our controls are known up to this frame
    // The boot (until frames can be saved steadily): no controls on either side, so neither copy waits for the
    // other there (netplay_frame). boot_end: the frame it ended (the same on both: the boot is deterministic).
    bool booting = true; uint32_t boot_end = 0, boot_run = 0;
    bool connect_toast = false;   // "Connected" still to show (once the start-up is no longer running unseen)
    uint32_t remote_have = 0;      // theirs have arrived up to this frame
    uint32_t peer_ack = 0;         // they have ours up to this frame
    uint32_t applied = 0;          // newest frame whose controls the game has been given (on this timeline)
    uint32_t wrong_from = 0;       // earliest frame played with a wrong guess (0 = none)
    uint32_t sampled = 0;          // newest boundary where our controls were read
    uint32_t replay_until = 0;
    uint32_t postpone_since = 0;   // first boundary a pending rollback was put off at (0 = none)
    uint16_t frame_in[2] = {};
    Slot ring[RING];
    // the session's game-play settings (the host's), applied by both copies at apply_frame
    uint8_t setting[MAX_SETTINGS] = {};
    int nsetting = 0;
    uint8_t flags = 0;
    uint32_t apply_frame = 0;
    bool settings_logged = false;
    // the other side's clock and the ping
    uint32_t peer_frame = 0; double peer_frame_at = 0;
    uint32_t echo_t = 0; double echo_at = 0;
    double rtt = -1, last_recv = 0, next_tick = 0;
    // pacing (pace()): this copy's lead over the other, averaged; frames it stood still to let the other catch up
    double lead_sum = 0, lead_all = 0, lead_abs_all = 0; uint32_t lead_n = 0, lead_all_n = 0, slowed = 0;
    double lead_ema = 0, peer_lead = 0; bool peer_lead_known = false;   // ours smoothed (sent), and the other's
    // what arrives: malformed packets and the rate
    uint32_t bad = 0, rate_count = 0, rate_strikes = 0; double rate_t0 = 0;
    // memory fingerprints
    Check mine[16] = {}, theirs[16] = {};
    uint32_t mine_n = 0, theirs_n = 0, last_check = 0, compared = 0, checks_ok = 0, checks_bad = 0, first_bad = 0;
    // statistics
    uint32_t rollbacks = 0, replayed = 0, deepest = 0, waits = 0, postponed = 0, saves = 0, deep_logged = 0;
    double wait_ms = 0, replay_ms = 0, replay_t0 = 0, save_ms = 0, replay_worst = 0;
    uint32_t final_frame = 0;
    uint64_t pages_saved = 0;
    // sound commands
    struct Told { uint32_t frame; uint8_t count; uint32_t cmd[6]; } told[HIST] = {};
    std::vector<uint32_t> pool;                              // told in the frames being played again, not matched yet
    std::vector<std::pair<uint32_t, uint32_t>> late;         // (frame, command) new in the frames played again
    uint32_t sounds = 0, sounds_late = 0, sounds_wrong = 0;
} n;

// Where each game waits for the next frame in its main loop: its stack pointer there (NOTES.md: measured with
// BURIKI_LOGVBL). A frame that ends anywhere else cannot be saved or loaded at. 0: none known (play in step).
uint32_t wait_sp_for_game() {
    if (!strcmp(g_game.name, "buriki")) return 0x803FFFC0;     // func_800080B0
    if (!strcmp(g_game.name, "sams64")) return 0x80003F18;     // func_80000BD4 / func_800C3594 / func_800C3604
    if (!strcmp(g_game.name, "sams64_2")) return 0x80007F68;   // func_801003D4 / func_80102018 / func_80102088 (func_8010046C at 60)
    return 0;
}

uint64_t ram_fingerprint(const uint8_t* p) {
    // four interleaved FNV-style lanes over 64-bit words (fast: this runs on 16 MB once a second)
    uint64_t h[4] = {1469598103934665603ull, 0x9E3779B97F4A7C15ull, 0xC2B2AE3D27D4EB4Full, 0x165667B19E3779F9ull};
    for (uint32_t i = 0; i + 32 <= HW_RAM_SIZE; i += 32) {
        uint64_t w[4];
        memcpy(w, p + i, 32);
        for (int k = 0; k < 4; k++) h[k] = (h[k] ^ w[k]) * 1099511628211ull;
    }
    return h[0] ^ (h[1] * 3) ^ (h[2] * 5) ^ (h[3] * 7);
}

void bye() {
    if (!n.active || !g_have_peer) return;
    Plain b = make<Plain>(T_BYE, g_session);
    for (int i = 0; i < 3; i++) raw_send(&b, sizeof b);
}

void report() {
    fprintf(stderr, "[netplay] %s, delay %d: %u rollbacks, %u frames replayed (deepest %u, %.2f ms a frame, longest rollback %.1f ms), "
                    "%u postponed, waited %u times (%.0f ms in all), ping %.0f ms, %u saves (%.2f ms and %.0f KB each)\n",
            n.host ? "host" : "joined", n.delay, n.rollbacks, n.replayed, n.deepest,
            n.replayed ? n.replay_ms / n.replayed : 0.0, n.replay_worst, n.postponed, n.waits, n.wait_ms, n.rtt < 0 ? 0.0 : n.rtt,
            n.saves, n.saves ? n.save_ms / n.saves : 0.0, n.saves ? n.pages_saved * 4.0 / n.saves : 0.0);
    fprintf(stderr, "[netplay] pace: ahead of the other player by %.2f frames on average (%.2f either way), stood still %u frames\n",
            n.lead_all_n ? n.lead_all / n.lead_all_n : 0.0, n.lead_all_n ? n.lead_abs_all / n.lead_all_n : 0.0, n.slowed);
    fprintf(stderr, "[netplay] sound: %u commands, %u given late after a rollback, %u played on a wrong guess\n",
            n.sounds, n.sounds_late, n.sounds_wrong);
    fprintf(stderr, "[netplay] memory compared with the other player %u times: %u the same, %u different%s\n",
            n.checks_ok + n.checks_bad, n.checks_ok, n.checks_bad,
            n.checks_bad ? (" (first at frame " + std::to_string(n.first_bad) + ")").c_str() : "");
    fprintf(stderr, "[netplay] malformed packets from the other player: %u\n", n.bad);
}

// At exit, however the program ends: the session's numbers in the log, and a goodbye to the other player.
void finish() {
    static bool done = false;
    if (done || !n.active) return;
    done = true;
    report();
    bye();
}

// The session is over (the other player left, or the link dropped). With a window: say so, and go back to
// ordinary play, which means starting the game again (the player's own settings and save memory come back:
// nothing of the session was kept). Without one (tests): stop with the message.
[[noreturn]] void stop(const char* why) {
    fprintf(stderr, "[netplay] %s (frame %u)\n", why, hw_frame_number());
    finish();
    if (g_video_cfg.headless) hw_fatal("Online play ended: %s", why);
    fe_stall_end();
    while (!fe_dialog_frame("THE ONLINE GAME HAS ENDED", why, "Enter", "Back to ordinary play")) {}
    fe_relaunch("");
}

// A packet from the other player that breaks the rules: dropped; too many end the session.
void bad_packet(const char* what) {
    if (n.bad++ < 5) fprintf(stderr, "[netplay] dropped a malformed packet from the other player (%s)\n", what);
    if (n.bad >= MAX_BAD) stop("The other player's game sent data this game does not accept.");
}

void compare_checks() {
    for (uint32_t i = 0; i < 16; i++) {
        const Check& a = n.mine[i];
        if (!a.frame || a.frame <= n.compared) continue;
        for (uint32_t j = 0; j < 16; j++) {
            if (n.theirs[j].frame != a.frame) continue;
            if (n.theirs[j].hash == a.hash) n.checks_ok++;
            else {
                if (!n.checks_bad++) {
                    n.first_bad = a.frame;
                    fprintf(stderr, "[netplay] OUT OF STEP: the two games' memory differs at frame %u\n", a.frame);
                }
            }
            n.compared = std::max(n.compared, a.frame);
        }
    }
}

void handle_input(const uint8_t* buf, int len) {
    if (len < INPUT_FIXED || len > (int)sizeof(InputPkt)) return bad_packet("size");
    InputPkt p;
    memset(&p, 0, sizeof p);
    memcpy(&p, buf, (size_t)len);
    if (p.h.magic != MAGIC || p.h.proto != PROTO || p.h.zero || p.h.session != g_session) return bad_packet("header");
    if (p.count > 64 || len != INPUT_FIXED + p.count * 2) return bad_packet("count");
    for (int i = 0; i < p.count; i++) if (p.in[i] & ~CONTROL_MASK) return bad_packet("controls");
    // Frame numbers: the other copy can't have acknowledged controls not sent yet, its controls start right
    // after what it was told we have (never past what we have + 1), and nobody is a thousand frames ahead.
    const uint32_t here = std::max(n.sampled, hw_frame_number());
    if (p.ack > n.local_have) return bad_packet("ack");
    if (p.count && (p.first == 0 || p.first > n.remote_have + 1)) return bad_packet("first");
    if (p.frame > here + AHEAD_LIMIT) return bad_packet("frame");
    for (const Check& c : p.checks) if (c.frame > here + AHEAD_LIMIT) return bad_packet("check frame");

    const double t = now_ms();
    n.last_recv = t;
    if (p.frame >= n.peer_frame) { n.peer_frame = p.frame; n.peer_frame_at = t; }
    if (p.ack > n.peer_ack) n.peer_ack = p.ack;
    n.peer_lead = p.lead / 4.0; n.peer_lead_known = true;   // (any value is allowed: pace() clamps it)
    if (p.t_echo) {
        const double sample = (double)(uint32_t)((uint32_t)t - p.t_echo) - p.hold;
        if (sample >= 0 && sample < 5000) n.rtt = n.rtt < 0 ? sample : n.rtt * 0.9 + sample * 0.1;
    }
    n.echo_t = p.t_send; n.echo_at = t;
    for (int i = 0; i < p.count; i++) {
        const uint32_t f = p.first + (uint32_t)i;
        if (f != n.remote_have + 1) continue;          // already have it
        if (f > here + (uint32_t)n.delay + 2 * MAX_PRED + 64) break;   // too far ahead to keep in the ring
        // The boot's frames have no controls, by agreement (both sides sampled them as nothing; set_inputs uses
        // nothing there whatever arrives). Once this copy knows where the boot ended, anything else there is
        // malformed. While it is still booting, what arrives is kept as sent (the other copy may be past the boot
        // already) but can't count as a wrong guess: the frames played so far are all boot frames.
        const uint16_t v = p.in[i];
        if (!n.booting && f < n.boot_end + (uint32_t)n.delay && v) return bad_packet("controls in the boot");
        n.remote[f % HIST] = v;
        n.remote_have = f;
        if (!n.booting && f <= n.applied && n.used[f % HIST] != v && (!n.wrong_from || f < n.wrong_from)) n.wrong_from = f;
    }
    for (const Check& c : p.checks) {
        if (!c.frame) continue;
        bool known = false;
        for (const Check& k : n.theirs) known |= k.frame == c.frame;
        if (!known) n.theirs[n.theirs_n++ % 16] = c;
    }
    compare_checks();
}

void handle(const uint8_t* buf, int len) {
    Hdr h;
    if (len < (int)sizeof h) return bad_packet("size");
    memcpy(&h, buf, sizeof h);
    if (h.type == T_INPUT) return handle_input(buf, len);
    if (h.type == T_BYE) {
        Plain b;
        if (!parse(buf, len, T_BYE, g_session, &b)) return bad_packet("bye");
        n.peer_left = true;
        return;
    }
    // The handshake's last packets can still arrive (READY repeated, SETTINGS resent): valid, nothing to do.
    if (h.type == T_READY || h.type == T_SETTINGS) return;
    bad_packet("type");
}

// The other player's packets (from its address only; everything else is ignored), at most POLL_MAX at a time,
// and a check that it does not send far more than a game ever does.
void poll() {
    flush_sim();
    uint8_t buf[512];
    sockaddr_in from;
    for (int i = 0, got; i < POLL_MAX && (got = recv_pkt(buf, sizeof buf, &from)) != 0; i++) {
        if (!g_have_peer || !same_addr(from, g_peer)) continue;
        n.rate_count++;
        if (got < 0) { bad_packet("too long"); continue; }
        handle(buf, got);
    }
    const double t = now_ms();
    if (t - n.rate_t0 >= 1000) {
        n.rate_strikes = n.rate_count > MAX_RATE ? n.rate_strikes + 1 : 0;
        n.rate_count = 0; n.rate_t0 = t;
        if (n.rate_strikes >= 3) stop("The other player's game sent far more data than a game needs.");
    }
}

void send_inputs(uint32_t frame) {
    InputPkt p = make<InputPkt>(T_INPUT, g_session);
    const double t = now_ms();
    p.frame = frame;
    p.ack = n.remote_have;
    p.first = n.peer_ack + 1;
    const uint32_t count = std::min<uint32_t>(64, n.local_have - n.peer_ack);
    p.count = (uint8_t)count;
    for (uint32_t i = 0; i < count; i++) p.in[i] = n.local[(p.first + i) % HIST] & CONTROL_MASK;
    p.lead = (int8_t)std::max(-127.0, std::min(127.0, std::round(n.lead_ema * 4)));
    p.t_send = (uint32_t)t ? (uint32_t)t : 1;
    p.t_echo = n.echo_t;
    p.hold = (uint16_t)std::min(65535.0, std::max(0.0, t - n.echo_at));
    for (uint32_t i = 0; i < 3 && i < n.mine_n; i++) p.checks[i] = n.mine[(n.mine_n - 1 - i) % 16];
    send_pkt(&p, INPUT_FIXED + (int)count * 2);
}

// The two players' controls for frame f: ours (always known), and theirs, or a guess: the last ones seen.
void set_inputs(uint32_t f) {
    const uint16_t mine = f <= n.local_have ? n.local[f % HIST] : 0;
    const bool boot_frame = n.booting || f < n.boot_end + (uint32_t)n.delay;   // nothing pressed, by agreement
    const uint16_t theirs = boot_frame ? 0 : n.remote[(f <= n.remote_have ? f : n.remote_have) % HIST];
    n.used[f % HIST] = theirs;
    n.applied = f;
    n.frame_in[n.host ? 0 : 1] = mine;
    n.frame_in[n.host ? 1 : 0] = theirs;
}

// The state a wrong guess at or after frame `limit` would be undone from: the newest one not later than it
// (at `site`, or anywhere with nullptr).
Slot* newest_at_or_before(uint32_t limit, const void* site) {
    Slot* best = nullptr;
    for (Slot& s : n.ring)
        if (s.valid && s.frame <= limit && (!site || s.site == site) && (!best || s.frame > best->frame)) best = &s;
    return best;
}

void save_slot(uint32_t frame, const void* site, void* ctx) {
    // Replace an unused state or the oldest, but never one a rollback could start from: for each place in the
    // code where frames end, the newest state not later than the first frame that may still be undone.
    const uint32_t limit = n.wrong_from ? n.wrong_from : n.remote_have + 1;
    auto needed = [&](const Slot& s) {
        if (!s.valid || s.frame > limit) return false;
        for (const Slot& o : n.ring)
            if (o.valid && o.site == s.site && o.frame <= limit && o.frame > s.frame) return false;
        return true;
    };
    Slot* victim = nullptr;
    for (Slot& s : n.ring) if (s.valid && s.frame == frame) { victim = &s; break; }
    if (!victim) for (Slot& s : n.ring) if (!s.valid) { victim = &s; break; }
    if (!victim) for (Slot& s : n.ring) if (!needed(s) && (!victim || s.frame < victim->frame)) victim = &s;
    if (!victim) for (Slot& s : n.ring) if (!victim || s.frame < victim->frame) victim = &s;
    const double t = now_ms();
    pagestate_save(victim->pages);
    n.pages_saved += pagestate_last_pages();
    StateIO io{victim->buf, true};
    savestate_machine(io, ctx);
    victim->buf.resize(io.pos);
    victim->frame = frame; victim->site = site; victim->valid = true;
    n.saves++; n.save_ms += now_ms() - t;
    // Fingerprint of main RAM (the first thing in a state) every CHECK_EVERY frames, once the frame is
    // settled: see run_checks().
}

// A state at a check frame holds the true game once every frame before it has the other player's real
// controls and none of them was guessed wrong (a wrong guess makes later states invalid at the rollback).
void run_checks() {
    for (Slot& s : n.ring) {
        if (!s.valid || s.frame % CHECK_EVERY || s.frame <= n.last_check) continue;
        if (s.frame > n.remote_have + 1 || (n.wrong_from && n.wrong_from < s.frame)) continue;
        n.last_check = s.frame;
        n.mine[n.mine_n++ % 16] = {s.frame, ram_fingerprint(s.pages.data.empty() ? s.buf.data() : s.pages.data.data())};   // main RAM comes first
        compare_checks();
    }
    // With a window, games out of step are not worth playing on: say so. (Tests count and carry on.)
    if (n.checks_bad && !g_video_cfg.headless) stop("The two games went out of step\n(their memory differed when compared).");
}

void tell(uint32_t frame, uint32_t cmd) {
    Net::Told& t = n.told[frame % HIST];
    if (t.frame != frame) { t.frame = frame; t.count = 0; }
    if (t.count < 6) t.cmd[t.count++] = cmd;
}

void rollback(Slot* s, void* ctx, uint32_t now_frame) {
    n.replay_t0 = now_ms();
    n.pool.clear();
    n.late.clear();
    for (uint32_t f = s->frame; f < now_frame; f++) {
        const Net::Told& t = n.told[f % HIST];
        if (t.frame == f) n.pool.insert(n.pool.end(), t.cmd, t.cmd + t.count);
    }
    pagestate_load(s->pages);
    StateIO io{s->buf, false};
    savestate_machine(io, ctx);                 // the frame counter is s->frame again
    for (Slot& o : n.ring) if (o.valid && o.frame > s->frame) o.valid = false;
    n.rollbacks++;
    if (now_frame - s->frame > (uint32_t)(MAX_PRED + n.delay + 2) && n.deep_logged++ < 12)
        fprintf(stderr, "[netplay] deep rollback: %u frames, from frame %u to %u (wrong guess at %u)\n",
                now_frame - s->frame, s->frame, now_frame, n.wrong_from);
    n.replayed += now_frame - s->frame;
    n.deepest = std::max(n.deepest, now_frame - s->frame);
    n.replaying = true;
    n.replay_until = now_frame;
    n.wrong_from = 0;
    n.postpone_since = 0;
    set_inputs(s->frame);
}

// Keep to the arcade's frame rate when there is no window doing it, and let the other side catch up when
// this copy is ahead of it (each side works that out for itself from the frame numbers in the packets).
//
// How far ahead this copy is: its frame number minus the other's now, estimated from the newest packet's frame
// number, the time since it arrived and half the ping. Each side also sends its own figure (smoothed) in every INPUT
// packet; the lead used is half the difference of the two (GGPO's idea). Averaged over PACE_WINDOW frames; when this
// copy is ahead by PACE_LEAD or more, it stands still for one whole frame's time (the other catches up by a frame),
// then measures afresh. The other's figure is only a hint: clamped to +-8 frames, it can at worst make this copy
// stand still once a PACE_WINDOW (or never), nothing else. Frames where it
// had to wait for the other's controls count too (on a slow link that is when it is furthest ahead). At most one
// frame in PACE_WINDOW (~1.7 %), so a PC that can't keep up makes the other wait instead. The frame timers (the
// headless one here, the window's in fe_window.cpp) are moved on by that frame, or they would make the time up
// again by hurrying: that was the trouble with the first version, whose short sleeps every frame did nothing.
// SAMS_NETPACE=old: the first version (for comparisons).
constexpr uint32_t PACE_WINDOW = 60;
constexpr double PACE_LEAD = 0.75;          // (0.5 tried: more stand-stills, no better balance; NOTES.md)
void pace(uint32_t frame) {
    const double t = now_ms();
    double ahead = 0;
    const bool known = n.rtt >= 0 && n.peer_frame;
    if (known) {
        ahead = (double)frame - (n.peer_frame + (t - n.peer_frame_at + n.rtt / 2) / FRAME_MS);
        n.lead_all += ahead; n.lead_abs_all += fabs(ahead); n.lead_all_n++;
        n.lead_ema += (ahead - n.lead_ema) / 30;
    }
    if (!g_video_cfg.throttle) return;
    if (g_video_cfg.headless) {
        if (n.next_tick < t - 100) n.next_tick = t;
        while (now_ms() < n.next_tick) { poll(); Sleep(1); }
        n.next_tick += FRAME_MS;
    }
    if (!known) return;
    static const bool old = getenv("SAMS_NETPACE") && !strcmp(getenv("SAMS_NETPACE"), "old");
    if (old) {
        if (ahead > 0.5) Sleep((DWORD)std::min(8.0, ahead * 3.0));
        return;
    }
    n.lead_sum += ahead;
    if (++n.lead_n < PACE_WINDOW) return;
    double avg = n.lead_sum / n.lead_n;
    n.lead_sum = 0; n.lead_n = 0;
    // With the other side's own figure: half the difference. A bias both estimates share (each reads packets only
    // once a frame, so each sees the other about half a frame late) cancels out; the true lead remains.
    if (n.peer_lead_known) avg = (avg - std::max(-8.0, std::min(8.0, n.peer_lead))) / 2;
    if (avg < PACE_LEAD) return;
    const double until = now_ms() + FRAME_MS;
    while (now_ms() < until) { poll(); fe_wait_pump(); Sleep(1); }
    if (g_video_cfg.headless) n.next_tick += FRAME_MS;
    else fe_pace_skipped_frame();
    n.slowed++;
}

// ---------------------------------------------------------------- what both copies must have the same
uint64_t region_hash(uint32_t base, uint32_t size) {
    uint64_t h = 1469598103934665603ull;
    const uint32_t* w = hw_phys_words(base);
    if (!w) return 0;
    for (uint32_t i = 0; i + 1 < size / 4; i += 2) { h ^= (uint64_t)w[i] | (uint64_t)w[i + 1] << 32; h *= 1099511628211ull; }
    return h;
}
uint64_t roms_hash() { return region_hash(0x04000000, 0x02000000); }   // the game's program ROMs
uint64_t bios_hash() { return region_hash(0x1FC00000, 0x80000); }

// The program itself: a hash of this exe file. Two different builds don't play together, since the emulation
// (and so the game) may differ between them. Computed once.
uint64_t build_id() {
    static uint64_t id = 0;
    if (id) return id;
    wchar_t path[MAX_PATH * 2];
    const DWORD len = GetModuleFileNameW(nullptr, path, (DWORD)(sizeof path / sizeof path[0]));
    uint64_t h = 1469598103934665603ull;
    if (len && len < sizeof path / sizeof path[0]) {
        if (FILE* f = _wfopen(path, L"rb")) {
            std::vector<uint8_t> b(1 << 20);
            for (size_t got; (got = fread(b.data(), 1, b.size(), f)) > 0;) h = fnv(b.data(), got, h);
            fclose(f);
        }
    }
    id = mix(h) | 1;
    return id;
}

const char* region_name(int r) {
    switch (r) {
    case REGION_JAPAN: return "Japan (Japanese)";
    case REGION_USA: return "USA (English)";
    case REGION_WORLD: return "World (English)";
    }
    return "an unknown";
}

const char* reason_text(uint8_t r) {
    switch (r) {
    case R_VERSION: return "The two players have different versions of this game's program.\nBoth need the same release.";
    case R_GAME: return "The host is playing a different game.";
    case R_ROMS: return "The two players' game files differ.";
    case R_BIOS: return "The two players' board BIOS files differ.";
    case R_REGION: return "The two players' games are set to different languages.";
    case R_BUSY: return "The host is already playing with someone else.";
    }
    return "The host turned the connection down.";
}

// This copy's own table of game-play settings (the arcade operator's settings, game.h GameSetting).
int setting_count() { return g_game.settings ? std::min(g_game.nsettings, MAX_SETTINGS) : 0; }
uint8_t* save_memory_byte(uint32_t nv) {
    uint32_t* w = hw_phys_words(NVRAM_PHYS + (nv & ~3u));
    return w ? (uint8_t*)w + ((nv & 3) ^ 3) : nullptr;   // the save memory is host-native 32-bit words
}

// The host's settings for the session, from its own save memory file (read only: online, neither copy loads
// or writes its file; main.cpp). A value the file doesn't have: the game's default (KEEP).
void host_settings_from_file(const char* path, uint8_t* value, int count) {
    memset(value, KEEP, MAX_SETTINGS);
    if (!path) return;
    uint8_t b[NVRAM_SIZE];
    FILE* f = fopen(path, "rb");
    if (!f) return;
    const size_t got = fread(b, 1, sizeof b, f);
    fclose(f);
    if (got != sizeof b) return;
    for (int i = 0; i < count; i++) {
        const GameSetting& s = g_game.settings[i];
        if (s.nv < NVRAM_SIZE && b[s.nv] < s.count) value[i] = b[s.nv];
    }
}

// Both copies, at the same frame (once the game has set up its save memory at power on, which it does from
// blank on both sides): the session's settings written as the pause menu would. Again at that frame in a
// replay (the state put back is from before it).
void apply_settings(uint32_t frame) {
    if (frame != n.apply_frame) return;
    for (int i = 0; i < n.nsetting; i++) {
        if (n.setting[i] == KEEP) continue;
        const GameSetting& s = g_game.settings[i];
        if (uint8_t* b = save_memory_byte(s.nv)) {
            *b = n.setting[i];
            if (g_game.setting_written) g_game.setting_written(s.nv, n.setting[i]);
        }
    }
    if (!n.settings_logged) {
        n.settings_logged = true;
        std::string line;
        for (int i = 0; i < n.nsetting; i++) {
            const GameSetting& s = g_game.settings[i];
            const uint8_t* b = save_memory_byte(s.nv);
            line += std::string(i ? ", " : "") + s.label + " " + (b && *b < s.count ? s.names[*b] : "?");
        }
        fprintf(stderr, "[netplay] frame %u: the session's settings: %s\n", frame, line.c_str());
    }
}

// The joiner's view of the host's settings, in this copy's own words.
std::string settings_text(const uint8_t* value, int count) {
    std::string t;
    int shown = 0;
    for (int i = 0; i < count; i++) {
        if (value[i] == KEEP) continue;
        const GameSetting& s = g_game.settings[i];
        t += std::string(s.label) + ":  " + s.names[value[i]] + "\n";
        shown++;
    }
    if (!shown) t = "The game's own defaults.\n";
    return t;
}

// The joiner checks the host's SETTINGS packet against its own table.
bool settings_ok(const SettingsPkt& s, uint64_t my_nonce) {
    if (s.joiner_nonce != my_nonce || !s.host_nonce) return false;
    if (s.h.session != session_id(s.joiner_nonce, s.host_nonce)) return false;
    if (s.version != SETTINGS_VERSION || s.count != setting_count() || s.delay > MAX_DELAY) return false;
    const uint8_t known = g_game.buriki_extras ? FLAG_UNLOCK_SILBER : 0;
    if (s.flags & ~known) return false;
    for (int i = 0; i < MAX_SETTINGS; i++) {
        if (i >= s.count) { if (s.value[i]) return false; continue; }
        if (s.value[i] != KEEP && s.value[i] >= g_game.settings[i].count) return false;
    }
    for (uint8_t b : s.pad) if (b) return false;
    return true;
}

const char* g_error = "";
bool fail(const char* msg) { g_error = msg; return false; }

} // namespace

// The function in each game's idle loop (at the wait point's stack pointer) where a held vblank ends the frame:
// a leaf the loop calls once a pass. Measured 2026-12-04: the 30 fps idle wait is a 6-tick loop (SS64 calls
// func_800C3594 and func_800C3604 in it, WR func_80102018 and func_80102088); the other vblank of each game frame
// already lands at a single place (the wait for the vblank interrupt). Buriki: one place already.
extern "C" const char* g_vbl_hold_func;
extern "C" uint32_t g_vbl_hold_sp;
void netplay_set_vblank_hold(void) {
    const char* f = nullptr;
    if (!strcmp(g_game.name, "sams64")) f = "func_800C3604";
    if (!strcmp(g_game.name, "sams64_2")) f = "func_80102088";
    g_vbl_hold_sp = wait_sp_for_game();
    g_vbl_hold_func = g_vbl_hold_sp ? f : nullptr;
    if (g_vbl_hold_func) fprintf(stderr, "[netplay] frames end in %s (vblank hold)\n", g_vbl_hold_func);
}

void netplay_finish(void) { finish(); }
bool netplay_supported(void) { return wait_sp_for_game() != 0; }
bool netplay_active(void) { return n.active; }
bool netplay_replaying(void) { return n.replaying; }
bool netplay_is_host(void) { return n.host; }
int64_t netplay_clock(uint32_t frame) { return n.clock + (int64_t)(frame / 60); }
void netplay_frame_inputs(uint16_t bits[2]) { bits[0] = n.frame_in[0]; bits[1] = n.frame_in[1]; }

void netplay_sound_command(uint32_t latch) {
    if (!n.active) return;
    const uint32_t frame = hw_frame_number();
    if (!n.replaying) { n.sounds++; tell(frame, latch); return; }
    auto it = std::find(n.pool.begin(), n.pool.end(), latch);
    if (it != n.pool.end()) n.pool.erase(it);          // the board had this one the first time
    else n.late.push_back({frame, latch});
}

void netplay_idle(void) {
    if (!n.active || n.replaying) return;
    static double last = 0;
    poll();
    const double t = now_ms();
    if (t - last < 50) return;
    last = t;
    send_inputs(n.sampled);
}

const char* netplay_status(void) {
    static char s[128];
    if (!n.active) return "";
    if (n.rtt < 0) snprintf(s, sizeof s, "Connected: you are player %d", n.host ? 1 : 2);
    else snprintf(s, sizeof s, "Player %d    ping %.0f ms    %u rollbacks", n.host ? 1 : 2, n.rtt, n.rollbacks);
    return s;
}

int netplay_ping(void) { return n.active && n.rtt >= 0 ? (int)(n.rtt + 0.5) : -1; }

// This PC's address on its own network: the one a packet to the internet would leave from. (Asking Windows
// which that is sends nothing.)
const char* netplay_local_address(void) {
    static char ip[64] = "unknown";
    static double checked = -1e9;
    if (now_ms() - checked < 5000) return ip;
    checked = now_ms();
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa)) return ip;
    const SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s != INVALID_SOCKET) {
        sockaddr_in to = {}, me = {};
        to.sin_family = AF_INET; to.sin_port = htons(53);
        inet_pton(AF_INET, "192.0.2.1", &to.sin_addr);
        int len = sizeof me;
        if (!connect(s, (sockaddr*)&to, sizeof to) && !getsockname(s, (sockaddr*)&me, &len) && me.sin_addr.s_addr)
            inet_ntop(AF_INET, &me.sin_addr, ip, sizeof ip);
        closesocket(s);
    }
    WSACleanup();
    return ip;
}

bool netplay_start(const NetplayOptions& opt, const char** error) {
    static char reason[400];
    *error = "";
    auto failed = [&](bool) { *error = g_error; if (g_sock != INVALID_SOCKET) { closesocket(g_sock); g_sock = INVALID_SOCKET; } return false; };

    // Online, the log is written as it happens (a session can end in a stopped process: tests, crashes).
    setvbuf(stderr, nullptr, _IONBF, 0);
    if (const char* e = getenv("BURIKI_NET_SIM")) {
        unsigned long long seed = 0;
        if (sscanf(e, "%lf,%lf,%lf,%llu", &g_sim.delay, &g_sim.jitter, &g_sim.loss, &seed) >= 1) {
            g_sim.on = true;
            g_sim.rng ^= seed * 0x2545F4914F6CDD1Dull + GetCurrentProcessId();
            fprintf(stderr, "[netplay] simulated connection: %.0f ms + up to %.0f ms, %.0f%% of packets lost\n", g_sim.delay, g_sim.jitter, g_sim.loss);
        }
    }
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa)) return failed(fail("Windows networking could not be started."));
    g_sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (g_sock == INVALID_SOCKET) return failed(fail("A network connection could not be opened."));
    u_long nonblocking = 1;
    ioctlsocket(g_sock, FIONBIO, &nonblocking);

    // What this copy is: compared with the other copy's, never taken from it.
    Hello me = make<Hello>(T_HELLO, 0);
    snprintf(me.game, sizeof me.game, "%s", g_game.name);
    me.build = build_id();
    me.roms = roms_hash();
    me.bios = bios_hash();
    const int my_region = fe_running_region();
    me.region = my_region >= 0 && my_region < REGION_COUNT ? (uint8_t)my_region : 0xFF;
    me.nonce = random64();
    const int count = setting_count();

    uint8_t buf[512];
    sockaddr_in from;
    const double t0 = now_ms();

    if (opt.host) {
        sockaddr_in mine = {};
        mine.sin_family = AF_INET; mine.sin_addr.s_addr = htonl(INADDR_ANY); mine.sin_port = htons((u_short)opt.port);
        if (bind(g_sock, (sockaddr*)&mine, sizeof mine)) {
            snprintf(reason, sizeof reason, "Port %d is already in use on this PC,\nperhaps by another copy of the game.", opt.port);
            return failed(fail(reason));
        }
        fprintf(stderr, "[netplay] hosting on UDP port %d, waiting for the other player\n", opt.port);
        static char lobby[700];
        char news[300] = "";
        auto set_lobby = [&]() {
            snprintf(lobby, sizeof lobby,
                     "Waiting for the other player to join.\n \n"
                     "On the same network, they join:    %s\n"
                     "Over the internet they need your public address, and your\n"
                     "router must forward UDP port %d to this PC.%s%s", netplay_local_address(), opt.port, news[0] ? "\n \n" : "", news);
        };
        set_lobby();
        SettingsPkt cfg = make<SettingsPkt>(T_SETTINGS, 0);
        cfg.host_nonce = me.nonce;
        cfg.version = SETTINGS_VERSION;
        cfg.delay = (uint8_t)std::clamp(opt.delay, 0, MAX_DELAY);
        cfg.count = (uint8_t)count;
        cfg.flags = g_game.buriki_extras && opt.unlock_silber ? FLAG_UNLOCK_SILBER : 0;
        host_settings_from_file(opt.nvram_path, cfg.value, count);
        for (int i = count; i < MAX_SETTINGS; i++) cfg.value[i] = 0;
        // Players turned away: answered at most once a second each (so a flood of HELLOs gets no flood back).
        struct Answered { sockaddr_in addr; double at; } answered[8] = {};
        int answered_next = 0;
        double last = -1e9;
        for (bool ready = false; !ready;) {
            for (int i = 0, got; i < POLL_MAX && (got = recv_pkt(buf, sizeof buf, &from)) != 0; i++) {
                if (got < 0) continue;
                if (g_have_peer && same_addr(from, g_peer)) {
                    Plain r;
                    if (parse(buf, got, T_READY, g_session, &r)) ready = true;
                    continue;
                }
                Hello he;
                if (!parse(buf, got, T_HELLO, 0, &he)) continue;
                he.game[sizeof he.game - 1] = 0;
                uint8_t why = R_NONE;
                if (g_have_peer) why = R_BUSY;
                else if (he.build != me.build) why = R_VERSION;
                else if (strncmp(he.game, me.game, sizeof me.game)) why = R_GAME;
                else if (he.roms != me.roms) why = R_ROMS;
                else if (he.region != me.region && he.region < REGION_COUNT && me.region < REGION_COUNT) why = R_REGION;
                else if (he.bios != me.bios) why = R_BIOS;
                if (why != R_NONE) {
                    bool recent = false;
                    for (const Answered& a : answered) recent |= same_addr(a.addr, from) && now_ms() - a.at < 1000;
                    if (recent) continue;
                    answered[answered_next++ % 8] = {from, now_ms()};
                    Reject no = make<Reject>(T_REJECT, 0);
                    no.reason = why;
                    no.host_region = me.region;
                    sendto(g_sock, (const char*)&no, sizeof no, 0, (sockaddr*)&from, sizeof from);
                    char ip[64] = "";
                    inet_ntop(AF_INET, &from.sin_addr, ip, sizeof ip);
                    fprintf(stderr, "[netplay] turned a player away (%s): %s\n", ip, reason_text(why));
                    if (why == R_REGION) {
                        snprintf(news, sizeof news, "A player tried to join with their game in %s.\n"
                                 "Yours is in %s: they have been asked to restart in yours.",
                                 region_name(he.region), region_name(me.region));
                        set_lobby();
                        if (!g_video_cfg.headless) fe_toast("A player is restarting in your game's language");
                    } else if (why != R_BUSY) {
                        snprintf(news, sizeof news, "A player could not join: %s", reason_text(why));
                        set_lobby();
                    }
                    continue;
                }
                g_peer = from; g_have_peer = true;
                cfg.joiner_nonce = he.nonce;
                g_session = session_id(he.nonce, me.nonce);
                cfg.h.session = g_session;
                char ip[64] = "";
                inet_ntop(AF_INET, &from.sin_addr, ip, sizeof ip);
                fprintf(stderr, "[netplay] a player is joining from %s\n", ip);
                last = -1e9;
            }
            if (g_have_peer && now_ms() - last > 200) {
                last = now_ms();
                raw_send(&cfg, sizeof cfg);
            }
            if (g_video_cfg.headless && now_ms() - t0 > 60000) return failed(fail("Nobody joined."));
            if (fe_dialog_frame("HOSTING AN ONLINE GAME", lobby, "Esc", "Cancel") == 2) return failed(fail(""));
        }
        n.delay = cfg.delay;
        memcpy(n.setting, cfg.value, MAX_SETTINGS);
        n.flags = cfg.flags;
    } else {
        std::string addr = opt.join ? opt.join : "";
        int port = opt.port;
        const size_t colon = addr.rfind(':');
        if (colon != std::string::npos) { port = atoi(addr.c_str() + colon + 1); addr.resize(colon); }
        addrinfo hints = {}, *res = nullptr;
        hints.ai_family = AF_INET; hints.ai_socktype = SOCK_DGRAM;
        if (port <= 0 || port > 65535 || getaddrinfo(addr.c_str(), std::to_string(port).c_str(), &hints, &res) || !res) {
            snprintf(reason, sizeof reason, "The address \"%.80s\" was not found.", addr.c_str());
            return failed(fail(reason));
        }
        memcpy(&g_peer, res->ai_addr, sizeof g_peer);
        freeaddrinfo(res);
        g_have_peer = true;
        fprintf(stderr, "[netplay] joining %s, port %d\n", addr.c_str(), port);
        static char lobby[200];
        snprintf(lobby, sizeof lobby, "Looking for the game at  %.80s  (port %d).\n \nThe host should be on the waiting screen.", addr.c_str(), port);
        SettingsPkt cfg = {};
        bool have_cfg = false, accepted = false, started = false;
        double last = -1e9;
        while (!started) {
            for (int i = 0, got; i < POLL_MAX && (got = recv_pkt(buf, sizeof buf, &from)) != 0; i++) {
                if (got < 0 || !same_addr(from, g_peer)) continue;
                Reject no;
                SettingsPkt s;
                if (!have_cfg && parse(buf, got, T_REJECT, 0, &no)) {
                    if (no.reason == R_NONE || no.reason >= R_COUNT) continue;
                    if (no.reason == R_REGION && no.host_region < REGION_COUNT && me.region < REGION_COUNT) {
                        const int theirs = no.host_region;
                        fprintf(stderr, "[netplay] the host's game is in %s, this one in %s\n", region_name(theirs), region_name(me.region));
                        snprintf(reason, sizeof reason,
                                 "The host plays the %s version.\nYour game is set to %s.\n"
                                 "Both players need the same one.", region_name(theirs), region_name(me.region));
                        if (g_video_cfg.headless) return failed(fail(reason));
                        // The BIOS for the host's region must be here to restart in it.
                        const std::string bios = std::string(opt.rom_dir ? opt.rom_dir : "roms") + "/hng64/" + settings_region_bios(theirs);
                        if (FILE* f = fopen(bios.c_str(), "rb")) fclose(f);
                        else {
                            snprintf(reason + strlen(reason), sizeof reason - strlen(reason),
                                     "\n \nThis PC does not have the board's %s BIOS\n(%s),\nso it can't restart in it.",
                                     region_name(theirs), settings_region_bios(theirs));
                            return failed(fail(reason));
                        }
                        static char ask[500];
                        snprintf(ask, sizeof ask, "%s\n \nRestart in %s to join?\n(For this online game only: your own setting is not changed.)",
                                 reason, region_name(theirs));
                        for (;;) {
                            const int k = fe_dialog_frame("THE HOST'S GAME IS IN ANOTHER LANGUAGE", ask, "Enter", "Restart and join\tEsc\tDon't join");
                            if (k == 2) return failed(fail(""));
                            if (k == 1) break;
                        }
                        static char args[160];
                        snprintf(args, sizeof args, "--netplay-join %s:%d --netplay-region %d", addr.c_str(), port, theirs);
                        fe_relaunch(args);
                    }
                    return failed(fail(reason_text(no.reason)));
                }
                if (!have_cfg && got == (int)sizeof(SettingsPkt)) {
                    memcpy(&s, buf, sizeof s);
                    if (s.h.magic != MAGIC || s.h.proto != PROTO || s.h.type != T_SETTINGS || s.h.zero) continue;
                    if (!settings_ok(s, me.nonce)) {
                        snprintf(reason, sizeof reason, "The host's game sent settings this game does not accept.");
                        return failed(fail(reason));
                    }
                    cfg = s;
                    have_cfg = true;
                    g_session = s.h.session;
                    fprintf(stderr, "[netplay] the host's settings for this session:\n%s", settings_text(cfg.value, count).c_str());
                    continue;
                }
                if (accepted && got >= INPUT_FIXED) {
                    Hdr h;
                    memcpy(&h, buf, sizeof h);
                    if (h.magic == MAGIC && h.proto == PROTO && h.type == T_INPUT && h.session == g_session) started = true;
                }
            }
            // The host's settings, shown before joining (in this copy's own words); the player may say no.
            if (have_cfg && !accepted) {
                if (g_video_cfg.headless) accepted = true;
                else {
                    static std::string text;
                    text = "The host's settings for this online game:\n \n" + settings_text(cfg.value, count) +
                           " \nThey apply to this game only and are not kept.";
                    const int k = fe_dialog_frame("JOINING AN ONLINE GAME", text.c_str(), "Enter", "Join\tEsc\tDon't join");
                    if (k == 2) return failed(fail(""));
                    if (k == 1) { accepted = true; last = -1e9; }
                    continue;
                }
            }
            if (now_ms() - last > (accepted ? 100 : 250)) {
                last = now_ms();
                if (accepted) { Plain r = make<Plain>(T_READY, g_session); raw_send(&r, sizeof r); }
                else if (!have_cfg) raw_send(&me, sizeof me);
            }
            if (!have_cfg && now_ms() - t0 > 30000)
                return failed(fail("There was no answer from that address.\n \nCheck the address, that the host is on the waiting screen,\nand (over the internet) that their router lets the port through."));
            if (!have_cfg || accepted)
                if (fe_dialog_frame("JOINING AN ONLINE GAME", lobby, "Esc", "Cancel") == 2) return failed(fail(""));
        }
        n.delay = cfg.delay;
        memcpy(n.setting, cfg.value, MAX_SETTINGS);
        n.flags = cfg.flags;
    }

    n.host = opt.host;
    n.max_frames = opt.max_frames;
    n.nsetting = count;
    n.clock = SESSION_CLOCK;
    n.wait_sp = wait_sp_for_game();
    n.booting = n.wait_sp != 0;                        // (no known wait point: nothing is ever saveable; play in step)
    netplay_set_vblank_hold();
    n.apply_frame = g_game.boot_frames ? g_game.boot_frames : 600;
    if (g_game.buriki_extras) hw_set_unlock_silber((n.flags & FLAG_UNLOCK_SILBER) != 0);
    g_practice = Practice{};                       // online: no practice options on either side (memory only)
    n.local_have = n.remote_have = n.peer_ack = (uint32_t)n.delay;   // frames 1..delay: nothing pressed, by agreement
    n.last_recv = now_ms();
    n.rate_t0 = now_ms();
    n.active = true;
    savestate_set_without_sound(true);
    savestate_set_pages_separate(true);
    atexit(finish);
    fprintf(stderr, "[netplay] connected: %s, input delay %d frames, settings at frame %u, wait point stack %08X\n",
            n.host ? "hosting (player 1)" : "joined (player 2)", n.delay, n.apply_frame, n.wait_sp);
    fe_dialog_off();
    n.connect_toast = true;
    return true;
}

void netplay_frame(void* ctx, const void* site, bool in_irq) {
    if (!n.active) return;
    const uint32_t frame = hw_frame_number();
    if (n.connect_toast && !n.replaying && !video_turbo_active()) {   // (a toast during the unseen start-up would be gone)
        n.connect_toast = false;
        fe_toast(n.host ? "Connected: you are player 1" : "Connected: you are player 2");
    }
    const bool saveable = !in_irq && n.wait_sp && (uint32_t)((recomp_context*)ctx)->r29 == n.wait_sp;

    if (n.replaying) {
        if (frame < n.replay_until) {
            apply_settings(frame);
            // Only the states a later rollback (or a memory check) could need.
            if (saveable && (frame > n.remote_have || frame % CHECK_EVERY == 0)) save_slot(frame, site, ctx);
            set_inputs(frame);
            return;
        }
        n.replaying = false;                           // back at the present
        // Sound: what the game sent this time that the board has not had, it gets now.
        for (auto& [f, cmd] : n.late) { sound_inject_command(cmd); tell(f, cmd); }
        n.sounds_late += (uint32_t)n.late.size();
        n.sounds_wrong += (uint32_t)n.pool.size();
        n.late.clear(); n.pool.clear();
        const double took = now_ms() - n.replay_t0;
        n.replay_ms += took;
        n.replay_worst = std::max(n.replay_worst, took);
    }
    // The boot is over once BOOT_SAVEABLE frames in a row could be saved (from then on a guess can be undone).
    // Not the first saveable frame: SS64 has a short saveable stretch (frames 123-165) inside its boot, then none
    // until ~603; both games are steadily saveable from ~608, so the boot ends at ~667 (11 s; boot screens only).
    if (n.booting && !n.replaying) n.boot_run = saveable ? n.boot_run + 1 : 0;
    if (n.booting && n.boot_run >= BOOT_SAVEABLE) {
        n.booting = false; n.boot_end = frame;
        fprintf(stderr, "[netplay] boot played without waiting up to frame %u; controls count from here\n", frame);
    }

    if (n.sampled < frame) {                           // first time at this boundary: our controls, for frame + delay
        n.sampled = frame;
        if (frame % 600 == 0)
            fprintf(stderr, "[netplay] frame %u: theirs to %u, %u rollbacks (%u postponed), waited %u times (%.0f ms), stood still %u, %u saves, ping %.0f ms\n",
                    frame, n.remote_have, n.rollbacks, n.postponed, n.waits, n.wait_ms, n.slowed, n.saves, n.rtt);
        pace(frame);
        const uint16_t bits = n.booting ? 0 : input_read_local() & CONTROL_MASK;   // (boot: nothing pressed, by agreement)
        for (uint32_t f = n.local_have + 1; f <= frame + (uint32_t)n.delay; f++) n.local[f % HIST] = bits;
        n.local_have = frame + (uint32_t)n.delay;
    }
    send_inputs(frame);

    const bool last = n.max_frames && frame >= n.max_frames;
    const double t0 = now_ms();
    double resent = t0, settled_at = 0;
    bool waited = false, told = false;
    for (;;) {
        poll();
        run_checks();
        // A wrong guess: put the machine back and play the frames again. Only where this boundary and the
        // saved one ended at the same place in the game's code; otherwise carry on and try at the next.
        if (n.wrong_from && n.wrong_from < frame) {
            // SS64 and Warriors Rage end their frames at two or three places in the code, one of them every
            // other frame and the others now and then. At a rare one the newest state of that place can be many
            // frames old, so the rollback waits (a few frames at most) for a boundary whose place has a state
            // close to the wrong guess.
            Slot* s = saveable ? newest_at_or_before(n.wrong_from, site) : nullptr;
            const Slot* any = newest_at_or_before(n.wrong_from, nullptr);
            if (!n.postpone_since) n.postpone_since = frame;
            const bool close = s && any && s->frame + 2 >= any->frame;
            if (s && (close || frame >= n.postpone_since + 4)) { rollback(s, ctx, frame); break; }
            if (!told) { told = true; n.postponed++; }
        }
        if (last) {
            // Tests (--frames): finish only when every frame before this one is settled on both sides.
            const bool settled = n.remote_have + 1 >= frame && (!n.wrong_from || n.wrong_from >= frame);
            if (settled && !settled_at) settled_at = now_ms();
            if (settled && (n.peer_ack + 1 >= frame || n.peer_left || now_ms() - settled_at > 3000)) break;
            if (n.wrong_from && n.wrong_from < frame && now_ms() - t0 > 3000) {
                fprintf(stderr, "[netplay] a wrong guess can't be undone at the last frame: the result below is not settled\n");
                break;
            }
        } else {
            // (Tests: the other copy may finish its last frame first; play on with the controls it sent.)
            if (n.peer_left && (!n.max_frames || frame > n.remote_have)) stop("The other player left the game.");
            // The boot: both sides' controls are nothing by agreement, so there is nothing to wait for (and no state
            // to undo a guess from). Each copy plays it at its own pace; they meet again at the first saveable frame.
            if (n.booting) break;
            if (frame <= n.remote_have) break;                                   // the real controls are here
            // A guess needs a state to undo it from, and a recent one: through frames that can't be saved
            // (scene changes) an old state would make the rollback very deep, so there the game waits instead.
            const Slot* s = newest_at_or_before(n.remote_have + 1, nullptr);
            const bool anchor = (saveable && frame <= n.remote_have + 1) || (s && s->frame + (uint32_t)MAX_PRED >= n.remote_have + 1);
            // (Tests: no guesses in the last 30 frames, so the last one is settled whatever place it ends at.)
            const bool draining = n.max_frames && frame + 30 >= n.max_frames;
            if (anchor && !draining && frame - n.remote_have <= (uint32_t)MAX_PRED) break;   // play on with a guess
        }
        waited = true;
        const double t = now_ms();
        if (t - resent > 8) { send_inputs(frame); resent = t; }
        if (t - n.last_recv > TIMEOUT_MS) stop("The connection to the other player was lost.");
        if (t - t0 > 400 && !last) fe_stall_frame("Waiting for the other player");   // long enough to be worth saying
        else { fe_wait_pump(); Sleep(1); }
    }
    fe_stall_end();
    if (waited) { n.waits++; n.wait_ms += now_ms() - t0; }
    if (n.replaying) return;                           // a rollback has just started (its first frame is set up)

    if (last && !n.final_frame) {
        n.final_frame = frame;
        send_inputs(frame);
    }
    apply_settings(frame);
    if (saveable) save_slot(frame, site, ctx);
    set_inputs(frame);
}
