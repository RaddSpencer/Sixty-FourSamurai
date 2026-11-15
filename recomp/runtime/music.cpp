// Arranged soundtrack (music.h). Files are decoded with Windows' Media Foundation (no extra libraries):
// any format it reads (MP3, WAV, FLAC, AAC / M4A, WMA), converted to 16-bit stereo at 44.1 kHz. A song is
// decoded on its own thread the first time it is asked for and kept, so the game never waits; the file
// starts as soon as it is ready. Mixing happens once per emulated frame (sound.cpp), so the music pauses
// with the game and is in --wav recordings.
#include "music.h"
#include "frontend/frontend.h"

#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>

#include <algorithm>
#include <cmath>
#include <atomic>
#include <cstdio>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

using Pcm = std::vector<int16_t>;           // interleaved stereo, 44.1 kHz

struct Track { bool decoding = false, failed = false, reported = false; std::shared_ptr<const Pcm> pcm; std::string path; };
std::mutex g_mu;
std::map<int, Track> g_tracks;              // by song number

// What plays now (emulation thread only).
int g_song = -1;                            // the song a file is standing in for, -1 = none
size_t g_pos = 0;                           // in sample frames
float g_fade = 1.0f;                        // 1 = full; counts down to 0 when fading
bool g_fading = false;
std::shared_ptr<const Pcm> g_pcm;
constexpr float FADE_FRAMES = 44100 * 1.5f;

// The file for a song: "NN.ext", or a name that starts with the two hex digits and then a space, '-', '_'
// or '.', such as "05 Character Select.mp3" (so tracks.ini's names can name the files). Not "050.mp3".
std::string find_file(int song) {
    const std::string dir = fe_music_dir();
    char pattern[32];
    snprintf(pattern, sizeof pattern, "\\%02X*", song);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA((dir + pattern).c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return "";
    std::string found;
    do {
        const char c = fd.cFileName[2];
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && (c == '.' || c == ' ' || c == '-' || c == '_')) {
            found = dir + "\\" + fd.cFileName;
            break;
        }
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    return found;
}

bool decode(const std::string& path, Pcm& out, std::string& why) {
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
    return !out.empty();
}

void start_decoding(int song, const std::string& path) {
    std::thread([song, path] {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        auto pcm = std::make_shared<Pcm>();
        std::string why;
        const bool ok = decode(path, *pcm, why);
        {
            std::lock_guard<std::mutex> lk(g_mu);
            Track& t = g_tracks[song];
            t.decoding = false;
            t.failed = !ok;
            if (ok) t.pcm = pcm;
        }
        if (ok) fprintf(stderr, "[music] song %02X: %s, %d:%02d\n", song, path.c_str(),
                        (int)(pcm->size() / 2 / 44100 / 60), (int)(pcm->size() / 2 / 44100 % 60));
        else fprintf(stderr, "[music] song %02X: can't play %s (%s)\n", song, path.c_str(), why.c_str());
        CoUninitialize();
    }).detach();
}

void stop() { g_song = -1; g_pcm.reset(); g_pos = 0; g_fading = false; g_fade = 1.0f; }

} // namespace

bool music_request(int song) {
    if (!fe_arranged()) { stop(); return false; }
    std::lock_guard<std::mutex> lk(g_mu);
    Track& t = g_tracks[song];
    if (t.path.empty() && !t.failed) t.path = find_file(song);
    if (t.path.empty() && !t.reported) {   // once per song: tells the player which numbers the game uses
        t.reported = true;
        fprintf(stderr, "[music] song %02X: no file %02X.* in the music folder, the game's own plays\n", song, song);
    }
    if (t.path.empty() || t.failed) {   // no file (or one Windows can't play): the game's own song
        stop();
        return false;
    }
    if (!t.pcm && !t.decoding) { t.decoding = true; start_decoding(song, t.path); }
    stop();
    g_song = song;
    return true;
}

bool music_has_file(int song) {
    if (!fe_arranged()) return false;
    std::lock_guard<std::mutex> lk(g_mu);
    Track& t = g_tracks[song];
    if (t.path.empty() && !t.failed) t.path = find_file(song);
    return !t.path.empty() && !t.failed;
}

void music_fade(void) { if (g_song >= 0) g_fading = true; }

void music_mix(int16_t* stereo, int frames) {
    if (g_song < 0) return;
    if (!g_pcm) {                              // still decoding?
        std::lock_guard<std::mutex> lk(g_mu);
        auto it = g_tracks.find(g_song);
        if (it == g_tracks.end() || it->second.failed) { stop(); return; }
        g_pcm = it->second.pcm;
        if (!g_pcm) return;
    }
    const Pcm& p = *g_pcm;
    const size_t n = p.size() / 2;
    const float level = std::clamp(fe_arranged_volume(), 0, 100) / 100.0f;
    for (int i = 0; i < frames; i++) {
        if (g_fading) {
            g_fade -= 1.0f / FADE_FRAMES;
            if (g_fade <= 0.0f) { stop(); return; }
        }
        const float g = level * g_fade;
        for (int c = 0; c < 2; c++) {
            const int v = stereo[i * 2 + c] + (int)(p[g_pos * 2 + c] * g);
            stereo[i * 2 + c] = (int16_t)std::clamp(v, -32768, 32767);
        }
        if (++g_pos >= n) g_pos = 0;           // loop
    }
}
