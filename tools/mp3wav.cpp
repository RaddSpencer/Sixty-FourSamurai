// Decode an audio file (MP3, etc.) to a 16-bit stereo 44.1 kHz WAV with Windows Media Foundation, for comparing
// recordings with the recomp's output (tools/wav_compare.py).
//   clang++ -O2 tools/mp3wav.cpp -o work/mp3wav.exe -static -lmfplat -lmfreadwrite -lmfuuid -lole32
//   mp3wav in.mp3 out.wav
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <cstdio>
#include <cstdint>
#include <string>
#include <vector>

int main(int argc, char** argv) {
    if (argc != 3) { fprintf(stderr, "usage: mp3wav in out.wav\n"); return 2; }
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    MFStartup(MF_VERSION);
    std::wstring in(argv[1], argv[1] + strlen(argv[1]));
    IMFSourceReader* r = nullptr;
    if (FAILED(MFCreateSourceReaderFromURL(in.c_str(), nullptr, &r))) { fprintf(stderr, "can't open %s\n", argv[1]); return 1; }
    IMFMediaType* t = nullptr;
    MFCreateMediaType(&t);
    t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    t->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
    t->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
    t->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 44100);
    t->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    t->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 4);
    t->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 44100 * 4);
    if (FAILED(r->SetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, nullptr, t))) { fprintf(stderr, "can't convert\n"); return 1; }
    std::vector<uint8_t> pcm;
    for (;;) {
        DWORD flags = 0; IMFSample* s = nullptr;
        if (FAILED(r->ReadSample((DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0, nullptr, &flags, nullptr, &s))) break;
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM) { if (s) s->Release(); break; }
        if (!s) continue;
        IMFMediaBuffer* b = nullptr;
        if (SUCCEEDED(s->ConvertToContiguousBuffer(&b))) {
            BYTE* p; DWORD n;
            if (SUCCEEDED(b->Lock(&p, nullptr, &n))) { pcm.insert(pcm.end(), p, p + n); b->Unlock(); }
            b->Release();
        }
        s->Release();
    }
    FILE* f = fopen(argv[2], "wb");
    if (!f) return 1;
    auto u32 = [&](uint32_t v) { fwrite(&v, 4, 1, f); };
    auto u16 = [&](uint16_t v) { fwrite(&v, 2, 1, f); };
    fwrite("RIFF", 1, 4, f); u32(36 + (uint32_t)pcm.size()); fwrite("WAVEfmt ", 1, 8, f);
    u32(16); u16(1); u16(2); u32(44100); u32(44100 * 4); u16(4); u16(16);
    fwrite("data", 1, 4, f); u32((uint32_t)pcm.size());
    fwrite(pcm.data(), 1, pcm.size(), f);
    fclose(f);
    printf("%s: %.1f s\n", argv[2], pcm.size() / 4.0 / 44100);
    return 0;
}
