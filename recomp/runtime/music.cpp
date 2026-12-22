// Music files for the Soundtrack option (music.h). Files are decoded with Windows' Media Foundation (no extra
// libraries): any format it reads (MP3, WAV, FLAC, AAC / M4A, WMA), converted to 16-bit stereo at 44.1 kHz. A song
// is decoded on its own thread the first time it is asked for and kept, so the game never waits; the file starts
// as soon as it is ready. Mixing happens once per emulated frame (sound.cpp), so the music pauses with the game
// and is in --wav recordings.
// Loops (2026-11-28): a file with the tags LOOPSTART and LOOPLENGTH (in samples of the file's own rate; ID3v2
// TXXX frames in an MP3, or "LOOPSTART=" comments as in FLAC / Ogg) plays from its start to sample LOOPSTART +
// LOOPLENGTH, then from LOOPSTART again, until the music changes, fades or stops. A file without them loops whole
// (from its end back to its start).
// For an MP3 with a LAME header, the samples count from the start of the music itself: the encoder's delay and
// padding are cut off first (the gapless length), as players and loop tools count them.
#include "music.h"
#include "frontend/frontend.h"
#include "hw.h"

#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>

#include <algorithm>
#include <cmath>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

using Pcm = std::vector<int16_t>;           // interleaved stereo, 44.1 kHz
struct Audio {
    Pcm pcm;
    size_t loop_start = 0, loop_end = 0;    // in sample frames at 44.1 kHz; loop_end 0 = plays once
};

struct Track { bool decoding = false, failed = false, reported = false; std::shared_ptr<const Audio> pcm; std::string path; };
std::mutex g_mu;
std::map<int, Track> g_tracks;              // by song number; + ARRANGED for the song's arranged file (NNa.*)
constexpr int ARRANGED = 0x10000;
// Files for single sounds (music_effect_request): "81B9.mp3" and the like, by request number in g_tracks (0x8000 up).
bool g_effects_listed = false;
int g_effect = -1;                          // the sound's file playing now, beside the song (emulation thread only)
size_t g_effect_pos = 0;

// What plays now (emulation thread only).
int g_song = -1;                            // the track (g_tracks key) standing in for a song, -1 = none
size_t g_pos = 0;                           // in sample frames
float g_fade = 1.0f;                        // 1 = full; counts down to 0 when fading
bool g_fading = false;
std::shared_ptr<const Audio> g_pcm;
constexpr float FADE_FRAMES = 44100 * 1.5f;

// The file for a song: "NN.ext", or a name that starts with the two hex digits and then a space, '-', '_'
// or '.', such as "05 Character Select.mp3" (so tracks.ini's names can name the files). Not "050.mp3".
// arranged: the song's arranged version, "NNa.ext" (or "NNa Name.ext").
std::string find_file(int song, bool arranged) {
    const std::string dir = fe_music_dir();
    char prefix[8], pattern[32];
    snprintf(prefix, sizeof prefix, "%02X%s", song & 0xFF, arranged ? "a" : "");
    snprintf(pattern, sizeof pattern, "\\%s*", prefix);
    const size_t len = strlen(prefix);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA((dir + pattern).c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return "";
    std::string found;
    do {
        const char c = fd.cFileName[len];
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && (c == '.' || c == ' ' || c == '-' || c == '_')) {
            found = dir + "\\" + fd.cFileName;
            break;
        }
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    return found;
}

std::vector<uint8_t> read_file(const std::string& path) {
    std::vector<uint8_t> b;
    if (FILE* f = fopen(path.c_str(), "rb")) {
        fseek(f, 0, SEEK_END);
        const long n = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (n > 0) { b.resize((size_t)n); b.resize(fread(b.data(), 1, (size_t)n, f)); }
        fclose(f);
    }
    return b;
}
size_t id3_size(const std::vector<uint8_t>& b) {    // the ID3v2 tag at the start, 0 if none
    if (b.size() < 10 || memcmp(b.data(), "ID3", 3) != 0) return 0;
    return 10 + ((size_t)(b[6] & 127) << 21 | (size_t)(b[7] & 127) << 14 | (size_t)(b[8] & 127) << 7 | (b[9] & 127)) +
           ((b[5] & 0x10) ? 10 : 0);
}
// A tag's text as ASCII (digits are all we need): ID3 encodings 0 / 3 are bytes, 1 / 2 UTF-16 (BOM or big-endian).
std::string id3_text(const uint8_t* p, size_t n, int enc) {
    std::string t;
    if (enc == 1 || enc == 2) {
        bool le = false;
        if (n >= 2 && p[0] == 0xFF && p[1] == 0xFE) { le = true; p += 2; n -= 2; }
        else if (n >= 2 && p[0] == 0xFE && p[1] == 0xFF) { p += 2; n -= 2; }
        for (size_t i = 0; i + 1 < n; i += 2) t += (char)(le ? p[i] : p[i + 1]);
    } else t.assign((const char*)p, n);
    while (!t.empty() && t.back() == 0) t.pop_back();
    return t;
}
long long parse_count(const std::string& v) {
    const char* p = v.c_str();
    while (*p == ' ' || *p == '\t') p++;
    if (*p < '0' || *p > '9') return -1;
    return strtoll(p, nullptr, 10);
}
// LOOPSTART / LOOPLENGTH: ID3v2.3 / 2.4 TXXX frames (description, then value), else "LOOPSTART=n" near the
// file's start (Vorbis comments: FLAC, Ogg).
void loop_tags(const std::vector<uint8_t>& b, long long& start, long long& length) {
    start = length = -1;
    const size_t tag = id3_size(b);
    if (tag && tag <= b.size() && (b[3] == 3 || b[3] == 4)) {
        const bool v4 = b[3] == 4;
        size_t o = 10;
        if ((b[5] & 0x40) && b.size() >= 14) {     // extended header
            o += v4 ? ((size_t)(b[10] & 127) << 21 | (size_t)(b[11] & 127) << 14 | (size_t)(b[12] & 127) << 7 | (b[13] & 127))
                    : ((size_t)b[10] << 24 | (size_t)b[11] << 16 | (size_t)b[12] << 8 | b[13]) + 4;
        }
        while (o + 10 <= tag && b[o]) {
            const uint8_t* h = &b[o];
            const size_t n = v4 ? ((size_t)(h[4] & 127) << 21 | (size_t)(h[5] & 127) << 14 | (size_t)(h[6] & 127) << 7 | (h[7] & 127))
                                : ((size_t)h[4] << 24 | (size_t)h[5] << 16 | (size_t)h[6] << 8 | h[7]);
            if (o + 10 + n > tag) break;
            if (!memcmp(h, "TXXX", 4) && n > 1) {
                const uint8_t* d = h + 10;
                const int enc = d[0];
                const size_t wide = (enc == 1 || enc == 2) ? 2 : 1;
                size_t z = 1;                       // the description ends with a 0 (two in UTF-16)
                while (z + wide <= n && !(d[z] == 0 && (wide == 1 || d[z + 1] == 0))) z += wide;
                const std::string desc = id3_text(d + 1, z - 1, enc);
                const std::string val = z + wide <= n ? id3_text(d + z + wide, n - z - wide, enc) : "";
                if (!_stricmp(desc.c_str(), "LOOPSTART")) start = parse_count(val);
                else if (!_stricmp(desc.c_str(), "LOOPLENGTH")) length = parse_count(val);
            }
            o += 10 + n;
        }
    }
    if (start < 0 || length < 0) {                  // comments: KEY=value
        const size_t lim = std::min(b.size(), (size_t)(1 << 20));
        auto find = [&](const char* key) -> long long {
            const size_t k = strlen(key);
            for (size_t i = 0; i + k < lim; i++)
                if (!_strnicmp((const char*)&b[i], key, k))
                    return parse_count(std::string((const char*)&b[i + k], (const char*)&b[0] + std::min(lim, i + k + 20)));
            return -1;
        };
        if (start < 0) start = find("LOOPSTART=");
        if (length < 0) length = find("LOOPLENGTH=");
    }
}
// An MP3's LAME header (in the Xing / Info frame): frames, the encoder's delay and padding, samples per frame.
bool lame_header(const std::vector<uint8_t>& b, long long& frames, int& delay, int& padding, int& spf) {
    size_t o = id3_size(b);
    while (o + 4 < b.size() && !(b[o] == 0xFF && (b[o + 1] & 0xE0) == 0xE0)) o++;
    if (o + 200 > b.size()) return false;
    const int ver = (b[o + 1] >> 3) & 3, layer = (b[o + 1] >> 1) & 3, mode = b[o + 3] >> 6;
    if (layer != 1) return false;                   // layer III
    spf = ver == 3 ? 1152 : 576;
    const size_t x = o + 4 + (ver == 3 ? (mode != 3 ? 32 : 17) : (mode != 3 ? 17 : 9));
    if (memcmp(&b[x], "Xing", 4) && memcmp(&b[x], "Info", 4)) return false;
    const uint32_t fl = (uint32_t)b[x + 4] << 24 | (uint32_t)b[x + 5] << 16 | (uint32_t)b[x + 6] << 8 | b[x + 7];
    size_t p = x + 8;
    if (!(fl & 1)) return false;
    frames = (uint32_t)b[p] << 24 | (uint32_t)b[p + 1] << 16 | (uint32_t)b[p + 2] << 8 | b[p + 3];
    p += 4;
    if (fl & 2) p += 4;
    if (fl & 4) p += 100;
    if (fl & 8) p += 4;
    if (p + 24 > b.size() || (memcmp(&b[p], "LAME", 4) && memcmp(&b[p], "Lavc", 4) && memcmp(&b[p], "Lavf", 4))) return false;
    delay = b[p + 21] << 4 | b[p + 22] >> 4;
    padding = (b[p + 22] & 15) << 8 | b[p + 23];
    return frames > 0;
}

bool decode(const std::string& path, Audio& audio, std::string& why) {
    Pcm& out = audio.pcm;
    static std::once_flag mf_once;
    std::call_once(mf_once, [] { MFStartup(MF_VERSION, MFSTARTUP_LITE); });
    std::wstring wpath(path.size(), L' ');
    wpath.resize(MultiByteToWideChar(CP_ACP, 0, path.c_str(), (int)path.size(), &wpath[0], (int)wpath.size()));

    IMFAttributes* attr = nullptr;
    IMFSourceReader* reader = nullptr;
    UINT32 rate = 44100, channels = 2;          // what Windows decodes to (converted below if not 44.1 kHz stereo)
    IMFMediaType* type = nullptr;
    bool ok = false;
    do {
        if (FAILED(MFCreateAttributes(&attr, 1))) { why = "Media Foundation is not available"; break; }
        if (FAILED(MFCreateSourceReaderFromURL(wpath.c_str(), attr, &reader))) { why = "Windows can't open or decode this file"; break; }
        reader->SetStreamSelection((DWORD)MF_SOURCE_READER_ALL_STREAMS, FALSE);
        reader->SetStreamSelection((DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, TRUE);
        if (FAILED(MFCreateMediaType(&type))) { why = "out of memory"; break; }
        // Ask for 16-bit stereo at 44.1 kHz; if Windows won't convert to that, take 16-bit PCM in the file's
        // own rate and channels and convert it below.
        type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        type->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
        type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
        type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 44100);
        type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
        type->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 4);
        type->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 44100 * 4);
        if (FAILED(reader->SetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, nullptr, type))) {
            type->Release(); type = nullptr;
            if (FAILED(MFCreateMediaType(&type))) { why = "out of memory"; break; }
            type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
            type->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
            type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
            if (FAILED(reader->SetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, nullptr, type))) {
                why = "Windows can't decode this file to PCM"; break;
            }
        }
        IMFMediaType* got = nullptr;
        if (SUCCEEDED(reader->GetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, &got))) {
            UINT32 v = 0;
            if (SUCCEEDED(got->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &v))) rate = v;
            if (SUCCEEDED(got->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &v))) channels = v;
            got->Release();
        }
        for (;;) {
            DWORD flags = 0;
            IMFSample* sample = nullptr;
            if (FAILED(reader->ReadSample((DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0, nullptr, &flags, nullptr, &sample))) {
                why = "a decoding error part way through"; break;
            }
            if (sample) {
                IMFMediaBuffer* buf = nullptr;
                if (SUCCEEDED(sample->ConvertToContiguousBuffer(&buf))) {
                    BYTE* data = nullptr; DWORD len = 0;
                    if (SUCCEEDED(buf->Lock(&data, nullptr, &len))) {
                        const int16_t* s = (const int16_t*)data;
                        out.insert(out.end(), s, s + len / 2);
                        buf->Unlock();
                    }
                    buf->Release();
                }
                sample->Release();
            }
            if (flags & MF_SOURCE_READERF_ENDOFSTREAM) { ok = !out.empty(); if (!ok) why = "no sound in the file"; break; }
        }
    } while (false);
    if (type) type->Release();
    if (reader) reader->Release();
    if (attr) attr->Release();
    if (!ok) return false;
    const std::vector<uint8_t> bytes = read_file(path);
    // Gapless: cut an MP3's encoder delay and padding (LAME header). A plain decode is frames * spf samples, the
    // music starting at sample delay + 529 (the decoder's own delay) and lasting frames * spf - delay - padding.
    // Windows' decoder gives frames * spf - 528 (it takes the decoder delay, less one, off the start: measured on
    // the user's LAME 3.97 files); the other two cases are decoders that don't, or that decode the Info frame.
    if (channels > 0) {
        long long frames = 0; int delay = 0, padding = 0, spf = 1152;
        if (lame_header(bytes, frames, delay, padding, spf)) {
            const long long got = (long long)(out.size() / channels), full = frames * spf;
            const long long skip = got == full - 528 ? delay + 1 : got == full ? delay + 529 : got == full + spf ? spf + delay + 529 : -1;
            const long long keep = full - delay - padding;
            if (skip >= 0 && keep > 0 && skip < got) {
                const long long n = std::min(keep, got - skip);
                out.erase(out.begin(), out.begin() + (size_t)(skip * channels));
                out.resize((size_t)(n * channels));
            } else fprintf(stderr, "[music] %s: %lld samples decoded, LAME header says %lld frames: not trimmed\n",
                           path.c_str(), got, frames);
        }
    }
    long long loop_start = -1, loop_length = -1;
    loop_tags(bytes, loop_start, loop_length);
    // To stereo, then to 44.1 kHz (linear interpolation).
    if (channels != 2) {
        if (channels < 1) { why = "no audio channels"; return false; }
        Pcm st;
        const size_t frames = out.size() / channels;
        st.resize(frames * 2);
        for (size_t i = 0; i < frames; i++) {
            const int16_t l = out[i * channels], r = channels > 1 ? out[i * channels + 1] : l;
            st[i * 2] = l; st[i * 2 + 1] = r;
        }
        out.swap(st);
    }
    if (rate != 44100 && rate > 0) {
        const size_t in_frames = out.size() / 2;
        const size_t out_frames = (size_t)((double)in_frames * 44100.0 / rate);
        Pcm rs(out_frames * 2);
        for (size_t i = 0; i < out_frames; i++) {
            const double src = (double)i * rate / 44100.0;
            const size_t a = (size_t)src, b = std::min(a + 1, in_frames - 1);
            const double f = src - (double)a;
            for (int c = 0; c < 2; c++) rs[i * 2 + c] = (int16_t)lrint(out[a * 2 + c] * (1.0 - f) + out[b * 2 + c] * f);
        }
        out.swap(rs);
    }
    if (out.size() & 1) out.pop_back();
    const size_t n = out.size() / 2;
    if (loop_start >= 0 && loop_length > 0 && rate > 0) {   // tags in the file's rate, playback at 44.1 kHz
        const size_t ls = (size_t)llround((double)loop_start * 44100.0 / rate);
        const size_t le = (size_t)llround((double)(loop_start + loop_length) * 44100.0 / rate);
        if (le > n) fprintf(stderr, "[music] %s: LOOPSTART + LOOPLENGTH = %lld is past the end (%zu samples): loops at the end\n",
                            path.c_str(), loop_start + loop_length, n);
        if (ls < std::min(le, n)) { audio.loop_start = ls; audio.loop_end = std::min(le, n); }
    }
    if (loop_start >= 0 && loop_length == 0) return !out.empty();        // LOOPLENGTH 0: plays once (jingles, endings)
    if (!audio.loop_end) { audio.loop_start = 0; audio.loop_end = n; }   // no (usable) loop tags: the whole file loops
    // The last 10 ms before the loop's end fade into the 10 ms before its start, so the jump back can't click even
    // where the two passages aren't the same recording.
    constexpr size_t SEAM = 441;
    if (audio.loop_start >= SEAM && audio.loop_end - audio.loop_start > 4 * SEAM)
        for (size_t i = 0; i < SEAM; i++) {
            const float k = (float)(i + 1) / (float)SEAM;
            for (int c = 0; c < 2; c++) {
                int16_t& a = out[(audio.loop_end - SEAM + i) * 2 + c];
                a = (int16_t)lrintf(a * (1.0f - k) + out[(audio.loop_start - SEAM + i) * 2 + c] * k);
            }
        }
    return !out.empty();
}

void start_decoding(int song, const std::string& path) {
    std::thread([song, path] {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        auto pcm = std::make_shared<Audio>();
        std::string why;
        const bool ok = decode(path, *pcm, why);
        {
            std::lock_guard<std::mutex> lk(g_mu);
            Track& t = g_tracks[song];
            t.decoding = false;
            t.failed = !ok;
            if (ok) t.pcm = pcm;
        }
        const size_t n = pcm->pcm.size() / 2;
        const char* kind = (song & 0x8000) ? "sound" : "song";
        if (ok && pcm->loop_end)
            fprintf(stderr, "[music] %s %02X: %s, %d:%02d (%zu samples), loops %zu-%zu\n", kind, song & 0xFFFF, path.c_str(),
                    (int)(n / 44100 / 60), (int)(n / 44100 % 60), n, pcm->loop_start, pcm->loop_end);
        else if (ok) fprintf(stderr, "[music] %s %02X: %s, %d:%02d (%zu samples), plays once\n", kind, song & 0xFFFF, path.c_str(),
                             (int)(n / 44100 / 60), (int)(n / 44100 % 60), n);
        else fprintf(stderr, "[music] %s %02X: can't play %s (%s)\n", kind, song & 0xFFFF, path.c_str(), why.c_str());
        CoUninitialize();
    }).detach();
}

// diagnostics (env SAMS_LOGREQ, as sound.cpp's list of requests): when a file starts, and why it stops
bool logreq() { static const bool on = getenv("SAMS_LOGREQ") != nullptr; return on; }
void stop(const char* why = nullptr) {
    if (why && g_song >= 0 && logreq()) fprintf(stderr, "[music %u] song %02X: %s\n", hw_frame_number(), g_song & 0xFF, why);
    g_song = -1; g_pcm.reset(); g_pos = 0; g_fading = false; g_fade = 1.0f;
}

// The track that stands in for `song` (g_mu held): with Arranged, its arranged file if there is one, else its
// own file. Returns the key into g_tracks, or -1 when there is no file (or Windows can't play it).
int resolve(int song) {
    if (fe_arranged_versions()) {
        Track& a = g_tracks[song | ARRANGED];
        if (a.path.empty() && !a.failed) a.path = find_file(song, true);
        if (!a.path.empty() && !a.failed) return song | ARRANGED;
    }
    Track& t = g_tracks[song];
    if (t.path.empty() && !t.failed) t.path = find_file(song, false);
    if (t.path.empty() && !t.reported) {   // once per song: tells the player which numbers the game uses
        t.reported = true;
        fprintf(stderr, "[music] song %02X: no file %02X.* in the music folder, the game's own plays\n", song, song);
    }
    return t.path.empty() || t.failed ? -1 : song;
}

// The files named after a sound, looked for once and decoded at once: a jingle can't wait for its decoding.
void list_effects() {
    g_effects_listed = true;
    const std::string dir = fe_music_dir();
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA((dir + "\\????*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        const char* n = fd.cFileName;
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || strlen(n) < 5 || !strchr(". -_", n[4])) continue;
        if (strspn(n, "0123456789ABCDEFabcdef") != 4) continue;
        const int req = (int)strtol(std::string(n, 4).c_str(), nullptr, 16);
        if (req < 0x8000) continue;
        Track& t = g_tracks[req];
        if (!t.path.empty()) continue;
        t.path = dir + "\\" + n;
        t.decoding = true;
        start_decoding(req, t.path);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
}

} // namespace

bool music_effect_request(int req) {
    if (req < 0x8000 || !fe_arranged()) return false;
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_effects_listed) list_effects();
    auto it = g_tracks.find(req);
    if (it == g_tracks.end() || !it->second.pcm) return false;   // no file, or not ready: the board's own sound
    g_effect = req;
    g_effect_pos = 0;                                            // past the silence an album track starts with
    const Pcm& p = it->second.pcm->pcm;
    while (g_effect_pos + 1 < p.size() / 2 && std::abs(p[g_effect_pos * 2]) < 33 && std::abs(p[g_effect_pos * 2 + 1]) < 33) g_effect_pos++;
    if (logreq()) fprintf(stderr, "[music %u] sound %04X: the file plays\n", hw_frame_number(), req);
    return true;
}

bool music_request(int song) {
    if (!fe_arranged()) { stop(); return false; }
    std::lock_guard<std::mutex> lk(g_mu);
    const int key = resolve(song);
    stop("another song asked for");
    if (key < 0) return false;              // no file (or one Windows can't play): the game's own song
    Track& t = g_tracks[key];
    if (!t.pcm && !t.decoding) { t.decoding = true; start_decoding(key, t.path); }
    g_song = key;
    if (logreq()) fprintf(stderr, "[music %u] song %02X: the file plays%s\n", hw_frame_number(), song, key & ARRANGED ? " (arranged)" : "");
    return true;
}

bool music_has_file(int song) {
    if (!fe_arranged()) return false;
    std::lock_guard<std::mutex> lk(g_mu);
    return resolve(song) >= 0;
}

void music_fade(void) { if (g_song >= 0) g_fading = true; }

static void effect_mix(int16_t* stereo, int frames) {
    if (g_effect < 0) return;
    std::shared_ptr<const Audio> a;
    { std::lock_guard<std::mutex> lk(g_mu); a = g_tracks[g_effect].pcm; }
    const size_t end = a ? a->pcm.size() / 2 : 0;
    const float level = std::clamp(fe_arranged_volume(), 0, 100) / 100.0f;
    for (int i = 0; i < frames; i++) {
        if (g_effect_pos >= end) { g_effect = -1; return; }     // sounds play once, whatever their loop tags
        for (int c = 0; c < 2; c++) {
            const int v = stereo[i * 2 + c] + (int)(a->pcm[g_effect_pos * 2 + c] * level);
            stereo[i * 2 + c] = (int16_t)std::clamp(v, -32768, 32767);
        }
        g_effect_pos++;
    }
}

void music_mix(int16_t* stereo, int frames) {
    effect_mix(stereo, frames);
    if (g_song < 0) return;
    if (!g_pcm) {                              // still decoding?
        std::lock_guard<std::mutex> lk(g_mu);
        auto it = g_tracks.find(g_song);
        if (it == g_tracks.end() || it->second.failed) { stop(); return; }
        g_pcm = it->second.pcm;
        if (!g_pcm) return;
    }
    const Pcm& p = g_pcm->pcm;
    const bool loop = g_pcm->loop_end > 0;
    const size_t end = loop ? g_pcm->loop_end : p.size() / 2;
    const float level = std::clamp(fe_arranged_volume(), 0, 100) / 100.0f;
    for (int i = 0; i < frames; i++) {
        if (g_fading) {
            g_fade -= 1.0f / FADE_FRAMES;
            if (g_fade <= 0.0f) { stop("faded out"); return; }
        }
        const float g = level * g_fade;
        for (int c = 0; c < 2; c++) {
            const int v = stereo[i * 2 + c] + (int)(p[g_pos * 2 + c] * g);
            stereo[i * 2 + c] = (int16_t)std::clamp(v, -32768, 32767);
        }
        if (++g_pos >= end) {
            if (!loop) { stop("played to the end"); return; }
            g_pos = g_pcm->loop_start;         // LOOPSTART + LOOPLENGTH reached: back to LOOPSTART
        }
    }
}
