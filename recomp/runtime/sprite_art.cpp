// Pictures that stand in for a game's own sprites: see sprite_art.h.
#include "sprite_art.h"
#include "video.h"

#include <windows.h>
#include <wincodec.h>
#include <cstdio>
#include <string>

bool sprite_art_load(const char* file, int w, int h, SpritePicture& out) {
    wchar_t path[MAX_PATH * 2];
    std::wstring p;
    if (!(file[0] && file[1] == ':') && file[0] != '\\') {      // not a full path: next to the exe
        const DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH);
        p.assign(path, n);
        p.erase(p.find_last_of(L"\\/") + 1);
    }
    if (MultiByteToWideChar(CP_ACP, 0, file, -1, path, MAX_PATH * 2)) p += path;
    if (GetFileAttributesW(p.c_str()) == INVALID_FILE_ATTRIBUTES) return false;

    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IWICImagingFactory* fac = nullptr;
    IWICBitmapDecoder* dec = nullptr;
    IWICBitmapFrameDecode* fr = nullptr;
    IWICBitmapScaler* sc = nullptr;
    IWICFormatConverter* cv = nullptr;
    out.px.assign((size_t)w * h, 0);
    UINT pw = 0, ph = 0;
    bool ok = SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&fac))) &&
              SUCCEEDED(fac->CreateDecoderFromFilename(p.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec)) &&
              SUCCEEDED(dec->GetFrame(0, &fr)) && SUCCEEDED(fr->GetSize(&pw, &ph)) && SUCCEEDED(fac->CreateFormatConverter(&cv)) &&
              SUCCEEDED(cv->Initialize(fr, GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom));
    if (ok && ((int)pw != w || (int)ph != h))
        ok = SUCCEEDED(fac->CreateBitmapScaler(&sc)) && SUCCEEDED(sc->Initialize(cv, w, h, WICBitmapInterpolationModeFant));
    if (ok) ok = SUCCEEDED((sc ? (IWICBitmapSource*)sc : (IWICBitmapSource*)cv)
                               ->CopyPixels(nullptr, (UINT)w * 4, (UINT)out.px.size() * 4, (BYTE*)out.px.data()));
    if (sc) sc->Release();
    if (cv) cv->Release();
    if (fr) fr->Release();
    if (dec) dec->Release();
    if (fac) fac->Release();
    if (SUCCEEDED(co)) CoUninitialize();
    if (!ok) { fprintf(stderr, "[art] can't read %s\n", file); return false; }
    out.w = w; out.h = h;
    fprintf(stderr, "[art] %s (%ux%u)\n", file, pw, ph);
    return true;
}

bool sprite_art_tiles(const uint32_t* tiles, int cols, int rows, SpritePicture& out) {
    uint32_t index[256];
    for (uint32_t i = 0; i < 256; i++) index[i] = i;
    std::vector<SpritePiece> p;
    for (int i = 0; i < cols * rows; i++) p.push_back({tiles[i] * 2, i % cols * 16, i / cols * 16, 1, 1});
    if (!video_build_sprite_picture(p.data(), (int)p.size(), index, out.px, out.w, out.h)) return false;
    out.indexed = true;
    return true;
}
