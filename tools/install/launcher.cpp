// SixtyFourSamurai.exe: the launcher. The one program a player (or RecompLauncher) starts.
//
//   no arguments              the launcher's window: play either game, set them up from the player's ROMs, download the
//                             extra music and artwork from the addresses in each game's ini, open the folders
//   --game=<id> [args]        play that game (sams64 or sams64_2) without the window; the exit code is the game's
//   --game=<id> --menu        the window all the same
//   --prepare --rom=<zip> [--rom=<zip>] --bios=<zip>    build the games without a window (RecompLauncher's setup step):
//                             prints "progress <0-1> <text>", "wrong-input <id> <why>"; without --rom, builds again from
//                             the ROM data an earlier build kept. Nothing to do: "progress 1 Already built".
//   --download=<id>           download that game's music and art without a window (prints what it did)
//
// Where the games are: next to this program when Setup installed them there (or in a developer's recomp folder), else in
// recompdata\game (RECOMPLAUNCHER_DATA\game under RecompLauncher). The build itself is build_from_rom.py, run by the
// Python in the files folder; its messages are described there.
//
// Downloads: [downloads] in <game folder>\<game>.ini has the addresses and the folders. Only http and https, or a mega.nz
// link to one file (Mega below). A .zip is unpacked to a temporary folder, and only music (mp3 flac ogg wav m4a) or
// pictures (png) are taken from it, by file name, never over a file that is already there.
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <wincodec.h>
#include <winhttp.h>
#include <bcrypt.h>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

#include "product.h"   // P_PRODUCT, P_EXE1/2, P_NAME1/2, P_VERSION (written by make_package.py from product.py)

using std::wstring;

struct Game { const wchar_t *id, *input, *exe, *dev_exe, *name; };
static const Game k_games[2] = {
    {L"sams64", L"sams64", P_EXE1, L"sams64.exe", P_NAME1},
    {L"sams64_2", L"sams64wr", P_EXE2, L"sams64_2.exe", P_NAME2},
};
static wstring g_dir;          // this program's folder
static wstring g_data;         // recompdata
static bool g_hosted = false;  // under RecompLauncher
static HANDLE g_job;

// ---------------------------------------------------------------- small things
static bool is_file(const wstring& p) { DWORD a = GetFileAttributesW(p.c_str()); return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY); }
static wstring dir_of(const wstring& p) { return p.substr(0, p.find_last_of(L"\\/")); }
static wstring base_of(const wstring& p) { return p.substr(p.find_last_of(L"\\/") + 1); }
static void make_dirs(const wstring& p) { SHCreateDirectoryExW(nullptr, p.c_str(), nullptr); }
static std::string utf8(const wstring& w) {
    std::string s(WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr), 0);
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), (int)s.size(), nullptr, nullptr);
    return s;
}
static wstring wide(const std::string& s) {
    wstring w(MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0), 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), (int)w.size());
    return w;
}
static void print(const wstring& w) {
    const std::string s = utf8(w) + "\n";
    DWORD n;
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    if (h && h != INVALID_HANDLE_VALUE) WriteFile(h, s.data(), (DWORD)s.size(), &n, nullptr);
}
static wstring env(const wchar_t* name) {
    wchar_t v[MAX_PATH * 2];
    DWORD n = GetEnvironmentVariableW(name, v, MAX_PATH * 2);
    return n && n < MAX_PATH * 2 ? wstring(v, n) : L"";
}
static wstring quoted(const wstring& a) {      // one argument, by the C runtime's rules
    if (!a.empty() && a.find_first_of(L" \t\"") == wstring::npos) return a;
    wstring o = L"\"";
    size_t bs = 0;
    for (wchar_t c : a) {
        if (c == L'\\') { bs++; continue; }
        o.append(c == L'"' ? bs * 2 + 1 : bs, L'\\'); bs = 0;
        o += c;
    }
    return o.append(bs * 2, L'\\') + L"\"";
}
static void delete_tree(const wstring& d) {    // (only ever this program's own temporary folders)
    WIN32_FIND_DATAW f;
    HANDLE h = FindFirstFileW((d + L"\\*").c_str(), &f);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            const wstring n = f.cFileName, p = d + L"\\" + n;
            if (n == L"." || n == L"..") continue;
            if (f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                if (f.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) RemoveDirectoryW(p.c_str()); else delete_tree(p);
            } else { SetFileAttributesW(p.c_str(), FILE_ATTRIBUTE_NORMAL); DeleteFileW(p.c_str()); }
        } while (FindNextFileW(h, &f));
        FindClose(h);
    }
    RemoveDirectoryW(d.c_str());
}

static wstring built_dir() { return g_data + L"\\game"; }
static wstring game_exe(int g) {               // "" when it isn't built
    for (const wstring& p : {g_dir + L"\\" + k_games[g].exe, built_dir() + L"\\" + k_games[g].exe, g_dir + L"\\" + k_games[g].dev_exe})
        if (is_file(p)) return p;
    return L"";
}
static wstring ini_file(int g) { const wstring e = game_exe(g); return (e.empty() ? built_dir() : dir_of(e)) + L"\\" + k_games[g].id + L".ini"; }
static wstring ini_value(int g, const wchar_t* key, const wchar_t* def) {
    wchar_t v[2048];
    GetPrivateProfileStringW(L"downloads", key, def, v, 2048, ini_file(g).c_str());
    return v;
}
static wstring ini_folder(int g, const wchar_t* key, const wchar_t* def) {   // as the game reads it (fe_download_folder)
    wstring d = ini_value(g, key, def);
    for (wchar_t& c : d) if (c == L'/') c = L'\\';
    while (!d.empty() && (d.back() == L'\\' || d.back() == L'/')) d.pop_back();
    if (d.empty()) d = def;
    const bool full = (d.size() > 1 && d[1] == L':') || d[0] == L'\\' || d[0] == L'/';
    return full ? d : dir_of(ini_file(g)) + L"\\" + d;
}

// ---------------------------------------------------------------- running programs
// Starts a program in a job, so everything it starts ends with this one. on_line: its output, line by line.
static bool run_lines(const wstring& cmd, const wstring& dir, const std::function<void(const std::string&)>& on_line, DWORD* code) {
    SECURITY_ATTRIBUTES sa = {sizeof sa, nullptr, TRUE};
    HANDLE rd, wr;
    if (!CreatePipe(&rd, &wr, &sa, 0)) return false;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si = {sizeof si};
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = si.hStdError = wr;
    PROCESS_INFORMATION pi;
    wstring c = cmd;
    const BOOL ok = CreateProcessW(nullptr, c.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, dir.c_str(), &si, &pi);
    CloseHandle(wr);
    if (!ok) { CloseHandle(rd); return false; }
    AssignProcessToJobObject(g_job, pi.hProcess);
    ResumeThread(pi.hThread);
    char buf[4096];
    std::string line;
    DWORD n;
    while (ReadFile(rd, buf, sizeof buf, &n, nullptr) && n)
        for (DWORD i = 0; i < n; i++) {
            if (buf[i] == '\n') { on_line(line); line.clear(); } else if (buf[i] != '\r') line += buf[i];
        }
    if (!line.empty()) on_line(line);
    WaitForSingleObject(pi.hProcess, INFINITE);
    GetExitCodeProcess(pi.hProcess, code);
    CloseHandle(rd); CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    return true;
}

// Plays a game and waits until it has closed. A game starts itself again for some settings and for online play, so this
// waits for every process of the job, and the exit code is that of the last copy of the game.
static DWORD play(int g, const std::vector<wstring>& args) {
    const wstring exe = game_exe(g);
    HANDLE job = CreateJobObjectW(nullptr, nullptr), port = CreateIoCompletionPort(INVALID_HANDLE_VALUE, nullptr, 0, 1);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION li = {};
    li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(job, JobObjectExtendedLimitInformation, &li, sizeof li);
    JOBOBJECT_ASSOCIATE_COMPLETION_PORT ap = {job, port};
    SetInformationJobObject(job, JobObjectAssociateCompletionPortInformation, &ap, sizeof ap);
    wstring cmd = quoted(exe);
    for (const wstring& a : args) cmd += L" " + quoted(a);
    STARTUPINFOW si = {sizeof si};
    PROCESS_INFORMATION pi;
    DWORD code = 1;
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, TRUE, CREATE_SUSPENDED, nullptr, dir_of(exe).c_str(), &si, &pi)) {
        CloseHandle(job); CloseHandle(port);
        return 5;
    }
    AssignProcessToJobObject(job, pi.hProcess);
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    HANDLE last = pi.hProcess;
    DWORD msg;
    ULONG_PTR key;
    LPOVERLAPPED ov;
    while (GetQueuedCompletionStatus(port, &msg, &key, &ov, INFINITE)) {
        if (msg == JOB_OBJECT_MSG_NEW_PROCESS && (DWORD)(ULONG_PTR)ov != pi.dwProcessId) {
            if (HANDLE h = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)(ULONG_PTR)ov)) {
                wchar_t image[MAX_PATH * 2];
                DWORD n = MAX_PATH * 2;
                if (QueryFullProcessImageNameW(h, 0, image, &n) && !_wcsicmp(base_of(image).c_str(), base_of(exe).c_str())) std::swap(h, last);
                CloseHandle(h);
            }
        }
        if (msg == JOB_OBJECT_MSG_ACTIVE_PROCESS_ZERO) break;
    }
    WaitForSingleObject(last, 5000);
    GetExitCodeProcess(last, &code);
    CloseHandle(last); CloseHandle(job); CloseHandle(port);
    return code;
}

// ---------------------------------------------------------------- building the games
struct BuildResult { bool ok = false; wstring error, wrong; };
using Report = std::function<void(int, const wstring&)>;   // percent (-1: unknown), what it is doing

static wstring files_dir() { return g_dir + L"\\files"; }
static bool can_build() { return is_file(files_dir() + L"\\python\\python.exe") && is_file(files_dir() + L"\\source\\tools\\install\\build_from_rom.py"); }

static BuildResult build(const std::vector<wstring>& roms, const wstring& bios, const Report& report) {
    BuildResult r;
    if (!can_build()) { r.error = L"The files folder next to this program is missing or incomplete. Unpack the whole download again."; return r; }
    const wstring dest = built_dir(), f = files_dir();
    make_dirs(dest);
    FILE* log = _wfopen((dest + L"\\setup.log").c_str(), L"wb");
    if (!log) { r.error = L"This program can't write to " + dest + L". Unpack it into a folder of your own, not Program Files."; return r; }
    wstring cmd = quoted(f + L"\\python\\python.exe") + L" -u -B -X utf8 " + quoted(f + L"\\source\\tools\\install\\build_from_rom.py") +
                  L" --update --dest " + quoted(dest) + L" --clang " + quoted(f + L"\\clang\\bin") + L" --n64recomp " + quoted(f + L"\\n64recomp");
    for (const wstring& z : roms) cmd += L" --rom " + quoted(z);
    if (!bios.empty()) cmd += L" --bios " + quoted(bios);
    DWORD code = 1;
    const bool started = run_lines(cmd, dest, [&](const std::string& l) {
        fprintf(log, "%s\r\n", l.c_str()); fflush(log);
        if (!l.compare(0, 11, "@@progress ")) {
            char* end;
            const long pct = strtol(l.c_str() + 11, &end, 10);
            while (*end == ' ') end++;
            report((int)pct, wide(end));
        } else if (!l.compare(0, 8, "@@error ")) r.error = wide(l.substr(8));
        else if (!l.compare(0, 8, "@@wrong ")) r.wrong = wide(l.substr(8));
    }, &code);
    fclose(log);
    r.ok = started && code == 0;
    if (!r.ok && r.error.empty()) r.error = started ? L"The build stopped. The details are in setup.log, in the game's folder." : L"The build couldn't be started.";
    return r;
}

// ---------------------------------------------------------------- downloading music and art
struct Http { HINTERNET h = nullptr; ~Http() { if (h) WinHttpCloseHandle(h); } operator HINTERNET() const { return h; } };

// Opens a request (post: its body, sent as JSON; else a GET). Returns what went wrong.
static wstring http_open(const wstring& url, const std::string* post, Http& s, Http& c, Http& r, wstring& name) {
    URL_COMPONENTS u = {sizeof u};
    wchar_t host[256], path[2048], extra[2048];
    u.lpszHostName = host; u.dwHostNameLength = 256;
    u.lpszUrlPath = path; u.dwUrlPathLength = 2048;
    u.lpszExtraInfo = extra; u.dwExtraInfoLength = 2048;
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &u) || (u.nScheme != INTERNET_SCHEME_HTTP && u.nScheme != INTERNET_SCHEME_HTTPS))
        return L"isn't a web address (http or https)";
    if (wchar_t* hash = wcschr(extra, L'#')) *hash = 0;
    name = base_of(path);
    s.h = WinHttpOpen(L"SixtyFourSamurai", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0);
    if (s) c.h = WinHttpConnect(s, host, u.nPort, 0);
    if (c) r.h = WinHttpOpenRequest(c, post ? L"POST" : L"GET", (wstring(path) + extra).c_str(), nullptr, nullptr, nullptr, u.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0);
    const DWORD n = post ? (DWORD)post->size() : 0;
    if (!r || !WinHttpSendRequest(r, post ? L"Content-Type: application/json" : nullptr, post ? (DWORD)-1 : 0, post ? (void*)post->data() : nullptr, n, n, 0) || !WinHttpReceiveResponse(r, nullptr))
        return L"couldn't be reached (error " + std::to_wstring(GetLastError()) + L")";
    DWORD status = 0, k = sizeof status;
    WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &k, nullptr);
    if (status == 509) return L"was refused: MEGA's free download limit for your connection is used up. Try again in a few hours";
    if (status != 200) return L"answered with error " + std::to_wstring(status);
    return L"";
}

// ---------------------------------------------------------------- MEGA links (https://mega.nz/file/ID#KEY)
// MEGA has no direct links: its API gives a temporary address for the ID, and the file there is encrypted. KEY holds 32
// bytes k: the AES-128 key is k[0..15] ^ k[16..31], the counter starts at k[16..23] (then the block number), and
// k[24..31] is a checksum over the whole decrypted file, checked at the end.
struct Aes {
    BCRYPT_ALG_HANDLE a = nullptr; BCRYPT_KEY_HANDLE k = nullptr;
    ~Aes() { if (k) BCryptDestroyKey(k); if (a) BCryptCloseAlgorithmProvider(a, 0); }
    bool open(const uint8_t* key, bool cbc) {
        const wchar_t* mode = cbc ? BCRYPT_CHAIN_MODE_CBC : BCRYPT_CHAIN_MODE_ECB;
        return BCryptOpenAlgorithmProvider(&a, BCRYPT_AES_ALGORITHM, nullptr, 0) >= 0 &&
               BCryptSetProperty(a, BCRYPT_CHAINING_MODE, (PUCHAR)mode, (ULONG)(wcslen(mode) + 1) * 2, 0) >= 0 &&
               BCryptGenerateSymmetricKey(a, &k, nullptr, 0, (PUCHAR)key, 16, 0) >= 0;
    }
    bool crypt(bool enc, uint8_t* p, size_t n, uint8_t* iv = nullptr) {      // whole blocks, in place
        ULONG got = 0;
        return (enc ? BCryptEncrypt(k, p, (ULONG)n, nullptr, iv, iv ? 16 : 0, p, (ULONG)n, &got, 0)
                    : BCryptDecrypt(k, p, (ULONG)n, nullptr, iv, iv ? 16 : 0, p, (ULONG)n, &got, 0)) >= 0 && got == n;
    }
};
static std::vector<uint8_t> base64url(const std::string& s) {
    std::vector<uint8_t> o; uint32_t v = 0; int bits = 0;
    for (char c : s) {
        const int d = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52 : c == '-' || c == '+' ? 62 : c == '_' || c == '/' ? 63 : -1;
        if (d < 0) break;
        v = v << 6 | (uint32_t)d; bits += 6;
        if (bits >= 8) { bits -= 8; o.push_back((uint8_t)(v >> bits)); }
    }
    return o;
}
static std::string json_text(const std::string& j, const char* key) {       // "key":"text"
    const std::string k = std::string("\"") + key + "\":\"";
    size_t i = j.find(k);
    std::string o;
    if (i == std::string::npos) return o;
    for (i += k.size(); i < j.size() && j[i] != '"'; i++) { if (j[i] == '\\' && i + 1 < j.size()) i++; o += j[i]; }
    return o;
}
struct Mega {
    Aes ctr, cbc;
    uint8_t k[32] = {}, mac[16] = {};
    uint64_t block = 0, size = 0;
    std::vector<uint8_t> part;                 // decrypted data of the checksum's present chunk
    size_t chunk = 0x20000;                    // 128 KB, 256 KB ... 1 MB, then 1 MB each
    bool failed = false;

    static bool is_link(const wstring& u) {
        for (const wchar_t* h : {L"https://mega.nz/", L"https://www.mega.nz/", L"https://mega.co.nz/", L"https://mega.io/"}) if (!_wcsnicmp(u.c_str(), h, wcslen(h))) return true;
        return false;
    }
    // The link's temporary address and file name.
    wstring ask(const wstring& link, wstring& url, wstring& name) {
        const std::string l = utf8(link);
        size_t i = l.find("/file/"), j;
        if (i != std::string::npos) { i += 6; j = l.find('#', i); }
        else if ((i = l.find("/#!")) != std::string::npos) { i += 3; j = l.find('!', i); }       // the old form
        else return L"is a MEGA link of a kind this program doesn't know (it takes links to one file)";
        const std::string id = l.substr(i, j == std::string::npos ? j : j - i);
        const std::vector<uint8_t> key = j == std::string::npos ? std::vector<uint8_t>() : base64url(l.substr(j + 1));
        if (key.size() != 32 || id.empty() || id.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_") != std::string::npos)
            return L"has an incomplete MEGA link (it needs the key, the part after #)";
        memcpy(k, key.data(), 32);
        uint8_t aes[16];
        for (int b = 0; b < 16; b++) aes[b] = k[b] ^ k[b + 16];
        if (!ctr.open(aes, false) || !cbc.open(aes, true)) return L"can't be decrypted on this PC";
        const std::string body = "[{\"a\":\"g\",\"g\":1,\"ssl\":2,\"p\":\"" + id + "\"}]";
        std::string j2;
        for (int tries = 0;; tries++) {
            Http s, c, r; wstring n;
            const wstring err = http_open(L"https://g.api.mega.co.nz/cs?id=" + std::to_wstring(GetTickCount()), &body, s, c, r, n);
            if (!err.empty()) return err;
            char buf[4096]; DWORD got = 0;
            j2.clear();
            while (WinHttpReadData(r, buf, sizeof buf, &got) && got && j2.size() < 65536) j2.append(buf, got);
            if ((j2 != "-3" && j2 != "[-3]") || tries == 4) break;       // -3: busy, ask again
            Sleep(500u << tries);
        }
        url = wide(json_text(j2, "g"));
        const size_t z = j2.find("\"s\":");
        if (url.empty() || z == std::string::npos) {
            const int code = atoi(j2.c_str() + (j2[0] == '['));
            return code == -9 || code == -16 ? L"is no longer on MEGA" : code == -17 || code == -18 || code == -24 ? L"isn't available from MEGA just now. Try again later"
                 : L"was refused by MEGA (" + wide(j2.substr(0, 40)) + L")";
        }
        size = strtoull(j2.c_str() + z + 4, nullptr, 10);
        std::vector<uint8_t> at = base64url(json_text(j2, "at"));
        uint8_t iv[16] = {};
        at.resize(at.size() / 16 * 16);
        if (at.empty() || !cbc.crypt(false, at.data(), at.size(), iv) || memcmp(at.data(), "MEGA{", 5)) return L"has a MEGA link with the wrong key";
        name = wide(json_text(std::string(at.begin(), at.end()), "n"));
        return L"";
    }
    void end_chunk() {
        if (part.empty()) return;
        std::vector<uint8_t> p = part;
        p.resize((p.size() + 15) / 16 * 16);
        uint8_t iv[16];
        memcpy(iv, k + 16, 8); memcpy(iv + 8, k + 16, 8);
        failed |= !cbc.crypt(true, p.data(), p.size(), iv);
        for (int i = 0; i < 16; i++) mac[i] ^= p[p.size() - 16 + i];
        failed |= !ctr.crypt(true, mac, 16);
        part.clear();
        if (chunk < 0x100000) chunk += 0x20000;
    }
    // Decrypts in place. Every call but the last has a whole number of blocks.
    void data(uint8_t* p, size_t n) {
        std::vector<uint8_t> pad((n + 15) / 16 * 16);
        for (size_t i = 0; i < pad.size(); i += 16, block++) {
            memcpy(&pad[i], k + 16, 8);
            for (int b = 0; b < 8; b++) pad[i + 8 + b] = (uint8_t)(block >> (56 - 8 * b));
        }
        if (!pad.empty()) failed |= !ctr.crypt(true, pad.data(), pad.size());
        for (size_t i = 0; i < n; i++) p[i] ^= pad[i];
        while (n) {
            const size_t t = std::min(n, chunk - part.size());
            part.insert(part.end(), p, p + t);
            p += t; n -= t;
            if (part.size() == chunk) end_chunk();
        }
    }
    bool good() {
        end_chunk();
        for (int i = 0; i < 4; i++) failed |= (mac[i] ^ mac[i + 4]) != k[24 + i] || (mac[i + 8] ^ mac[i + 12]) != k[28 + i];
        return !failed;
    }
};

static wstring http_get(const wstring& link, const wstring& file, wstring& name, const Report& report) {
    wstring url = link, err;
    Mega mega;
    const bool is_mega = Mega::is_link(link);
    wstring mega_name;
    if (is_mega) {
        report(-1, L"Asking MEGA for the file");
        err = mega.ask(link, url, mega_name);
        if (!err.empty()) return err;
    }
    Http s, c, r;
    err = http_open(url, nullptr, s, c, r, name);
    if (!err.empty()) return err;
    if (is_mega) name = mega_name;
    wchar_t len[32] = L"";
    DWORD n = sizeof len;
    WinHttpQueryHeaders(r, WINHTTP_QUERY_CONTENT_LENGTH, nullptr, len, &n, nullptr);
    const uint64_t total = is_mega ? mega.size : _wcstoui64(len, nullptr, 10);
    constexpr uint64_t LIMIT = 4ull << 30;
    if (total > LIMIT) return L"is far too large";
    HANDLE f = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return L"couldn't be saved to the temporary folder";
    std::vector<uint8_t> buf(1 << 16);
    uint64_t got = 0;
    for (bool more = true; more;) {
        DWORD k = 0, w = 0;
        while (k < buf.size()) {                // full buffers, so that MEGA's blocks stay whole
            DWORD t = 0;
            if (!WinHttpReadData(r, buf.data() + k, (DWORD)buf.size() - k, &t)) { err = L"stopped part of the way"; break; }
            if (!t) { more = false; break; }
            k += t;
        }
        if (!err.empty()) break;
        if (!k) break;
        if (is_mega) mega.data(buf.data(), k);
        if (!WriteFile(f, buf.data(), k, &w, nullptr) || w != k) { err = L"couldn't be saved (is the disk full?)"; break; }
        if ((got += k) > LIMIT) { err = L"is far too large"; break; }
        report(total ? (int)(got * 100 / total) : -1, L"Downloading " + name + L" (" + std::to_wstring(got >> 20) + L" MB)");
    }
    CloseHandle(f);
    if (err.empty() && total && got != total) err = L"stopped part of the way";
    if (err.empty() && is_mega && !mega.good()) err = L"arrived damaged. Try again";
    return err;
}

static bool wanted(const wstring& name, bool art) {
    const size_t dot = name.find_last_of(L'.');
    if (dot == wstring::npos || dot == 0 || name.find_first_of(L"\\/:*?\"<>|") != wstring::npos) return false;
    const wchar_t* e = name.c_str() + dot;
    if (art) return !_wcsicmp(e, L".png");
    for (const wchar_t* k : {L".mp3", L".flac", L".ogg", L".wav", L".m4a"}) if (!_wcsicmp(e, k)) return true;
    return false;
}
static void take(const wstring& from, const wstring& to, bool art, int& added, int& kept, int& failed) {
    WIN32_FIND_DATAW f;
    HANDLE h = FindFirstFileW((from + L"\\*").c_str(), &f);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        const wstring n = f.cFileName, p = from + L"\\" + n;
        if (n == L"." || n == L".." || (f.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        if (f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) { take(p, to, art, added, kept, failed); continue; }
        if (!wanted(n, art)) continue;
        if (CopyFileW(p.c_str(), (to + L"\\" + n).c_str(), TRUE)) added++;
        else if (GetLastError() == ERROR_FILE_EXISTS) kept++;
        else failed++;
    } while (FindNextFileW(h, &f));
    FindClose(h);
}

// One address into one folder. Returns a sentence saying what happened.
static wstring fetch(const wstring& what, const wstring& url, const wstring& folder, bool art, const Report& report, bool& ok) {
    ok = false;
    const wstring tmp = g_data + L"\\download-" + std::to_wstring(GetCurrentProcessId());
    delete_tree(tmp);
    make_dirs(tmp + L"\\x");
    make_dirs(folder);
    wstring name, err = http_get(url, tmp + L"\\file", name, report);
    int added = 0, kept = 0, failed = 0;
    if (err.empty()) {
        char head[2] = {};
        if (FILE* f = _wfopen((tmp + L"\\file").c_str(), L"rb")) { if (fread(head, 1, 2, f) != 2) head[0] = 0; fclose(f); }
        if (head[0] == 'P' && head[1] == 'K') {
            report(-1, L"Unpacking " + name);
            wchar_t sys[MAX_PATH];
            GetSystemDirectoryW(sys, MAX_PATH);
            DWORD code = 1;
            // Windows' own tar reads zip files; it refuses absolute paths and "..".
            if (!run_lines(quoted(wstring(sys) + L"\\tar.exe") + L" -xf " + quoted(tmp + L"\\file") + L" -C " + quoted(tmp + L"\\x"), tmp, [](const std::string&) {}, &code) || code)
                err = L"isn't a zip file that can be unpacked";
        } else if (wanted(name, art)) MoveFileW((tmp + L"\\file").c_str(), (tmp + L"\\x\\" + name).c_str());
        else err = art ? L"is neither a zip nor a .png file" : L"is neither a zip nor a music file";
        if (err.empty()) take(tmp + L"\\x", folder, art, added, kept, failed);
        if (err.empty() && !(added + kept + failed)) err = art ? L"has no .png files in it" : L"has no music files in it";
        if (err.empty() && failed) err = L"arrived, but " + std::to_wstring(failed) + L" files couldn't be saved to " + folder;
    }
    delete_tree(tmp);
    RemoveDirectoryW(g_data.c_str());          // (only when empty: an installed game keeps nothing there)
    if (!err.empty()) return what + L": the download " + err + L".";
    ok = true;
    return what + L": " + std::to_wstring(added) + (added == 1 ? L" new file" : L" new files") + (kept ? L", " + std::to_wstring(kept) + L" already there and kept" : L"") + L".";
}

// Everything the ini files of these games have an address for. ok: at least one download, and all of them worked.
static wstring download(int first, int last, const Report& report, bool& ok) {
    wstring out;
    int tried = 0, good = 0;
    for (int g = first; g <= last; g++) {
        if (game_exe(g).empty()) continue;
        const wstring game = k_games[g].name;
        const struct { const wchar_t *url, *folder; wstring def; bool art; const wchar_t* what; } k[2] = {
            {L"music_url", L"music_folder", g ? L"music_sams64_2" : L"music", false, L" music"},
            {L"art_url", L"art_folder", g ? L"portraits_sams64_2" : L"portraits", true, L" art"}};
        for (const auto& d : k) {
            const wstring url = ini_value(g, d.url, L"");
            if (url.empty()) continue;
            bool one;
            tried++;
            out += (out.empty() ? L"" : L"\n") + fetch(game + d.what, url, ini_folder(g, d.folder, d.def.c_str()), d.art, report, one);
            good += one;
        }
    }
    ok = tried && good == tried;
    if (!tried) out = L"No download addresses are set. Enter them in " + wstring(k_games[0].id) + L".ini and " + k_games[1].id + L".ini, in the games' folder.";
    return out;
}

// ---------------------------------------------------------------- the window
#define C_BG     RGB(0x12, 0x13, 0x1A)
#define C_BUTTON RGB(0x27, 0x2A, 0x38)
#define C_FOCUS  RGB(0x39, 0x3D, 0x50)
#define C_TEXT   RGB(0xEC, 0xED, 0xF1)
#define C_DIM    RGB(0x8E, 0x91, 0x9E)
#define C_OFF    RGB(0x5C, 0x5F, 0x6C)
#define C_GOLD   RGB(0xE8, 0xB6, 0x4C)
#define C_ON     RGB(0x15, 0x16, 0x1B)

enum { ID_PLAY1 = 100, ID_PLAY2, ID_SETUP, ID_DOWNLOAD, ID_INI, ID_FOLDER, ID_COUNT_END };
enum { WM_REPORT = WM_APP + 1, WM_FINISHED };
static const int WIN_W = 860, WIN_H = 470, BTN_X = 28, BTN_W = 330, BTN_H = 46;
static HWND g_wnd, g_btn[ID_COUNT_END - ID_PLAY1];
static HFONT g_font, g_font_small;
static HBITMAP g_art;
static int g_art_w, g_art_h, g_dpi = 96, g_pct = -2;   // -2: no progress bar
static wstring g_status;
static bool g_busy = false;
static int S(int v) { return MulDiv(v, g_dpi, 96); }

static void refresh() {
    const bool any = !game_exe(0).empty() || !game_exe(1).empty();
    for (int i = 0; i < ID_COUNT_END - ID_PLAY1; i++) {
        const int id = ID_PLAY1 + i;
        bool on = !g_busy;
        if (id == ID_PLAY1 || id == ID_PLAY2) on = on && !game_exe(id - ID_PLAY1).empty();
        else if (id == ID_SETUP) on = on && can_build();
        else on = on && any;
        EnableWindow(g_btn[i], on);
        InvalidateRect(g_btn[i], nullptr, FALSE);
    }
    InvalidateRect(g_wnd, nullptr, FALSE);
}
static void status(const wstring& s, int pct) { g_status = s; g_pct = pct; InvalidateRect(g_wnd, nullptr, FALSE); }

static void work(std::function<wstring(const Report&)> job) {   // on a thread of its own; its result is the status line
    g_busy = true;
    refresh();
    auto* fn = new std::function<wstring(const Report&)>(std::move(job));
    CloseHandle(CreateThread(nullptr, 0, [](LPVOID p) -> DWORD {
        auto* f = (std::function<wstring(const Report&)>*)p;
        const wstring r = (*f)([](int pct, const wstring& t) {
            static ULONGLONG last = 0;
            const ULONGLONG now = GetTickCount64();
            if (now - last < 100 && pct < 100) return;
            last = now;
            PostMessageW(g_wnd, WM_REPORT, (WPARAM)pct, (LPARAM) new wstring(t));
        });
        delete f;
        PostMessageW(g_wnd, WM_FINISHED, 0, (LPARAM) new wstring(r));
        return 0;
    }, fn, 0, nullptr));
}

static std::vector<wstring> pick_zips() {
    std::vector<wchar_t> buf(32768);
    OPENFILENAMEW o = {sizeof o};
    o.hwndOwner = g_wnd;
    o.lpstrFilter = L"MAME ROM sets (*.zip)\0*.zip\0";
    o.lpstrFile = buf.data(); o.nMaxFile = (DWORD)buf.size();
    o.lpstrTitle = L"Choose sams64.zip and / or sams64_2.zip (hng64.zip in the same folder, or chosen too)";
    o.Flags = OFN_ALLOWMULTISELECT | OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY;
    std::vector<wstring> out;
    if (!GetOpenFileNameW(&o)) return out;
    const wstring first = buf.data();
    const wchar_t* p = buf.data() + first.size() + 1;
    if (!*p) out.push_back(first);
    for (; *p; p += wcslen(p) + 1) out.push_back(first + L"\\" + p);
    return out;
}

static void command(int id) {
    if (g_busy) return;
    if (id == ID_PLAY1 || id == ID_PLAY2) {
        const int g = id - ID_PLAY1;
        ShowWindow(g_wnd, SW_HIDE);
        const DWORD code = play(g, {});
        ShowWindow(g_wnd, SW_SHOW);
        SetForegroundWindow(g_wnd);
        status(code ? wstring(k_games[g].name) + L" stopped with an error (" + std::to_wstring(code) + L"). Its log is in the games' folder." : L"", -2);
        refresh();
    } else if (id == ID_SETUP) {
        std::vector<wstring> z = pick_zips(), roms;
        wstring bios;
        if (z.empty()) return;
        for (const wstring& p : z) if (!_wcsicmp(base_of(p).c_str(), L"hng64.zip")) bios = p; else roms.push_back(p);
        if (roms.empty()) { status(L"That is only the system set. Choose sams64.zip or sams64_2.zip as well.", -2); return; }
        work([=](const Report& r) { const BuildResult b = build(roms, bios, r); return b.ok ? wstring(L"The games are ready to play.") : b.error; });
    } else if (id == ID_DOWNLOAD) {
        work([](const Report& r) { bool ok; return download(0, 1, r, ok); });
    } else if (id == ID_INI) {
        for (int g = 0; g < 2; g++) if (is_file(ini_file(g))) ShellExecuteW(g_wnd, L"open", L"notepad.exe", quoted(ini_file(g)).c_str(), nullptr, SW_SHOWNORMAL);
    } else if (id == ID_FOLDER) {
        ShellExecuteW(g_wnd, L"open", dir_of(ini_file(game_exe(0).empty() ? 1 : 0)).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
}

static HBITMAP load_art(int max_w, int max_h, int& w, int& h) {   // the title logo, blended over the background colour
    IWICImagingFactory* f = nullptr;
    IWICBitmapDecoder* dec = nullptr;
    IWICBitmapFrameDecode* fr = nullptr;
    IWICBitmapScaler* sc = nullptr;
    IWICFormatConverter* cv = nullptr;
    HBITMAP bmp = nullptr;
    UINT iw = 0, ih = 0;
    wstring art = files_dir() + L"\\title_art.png";
    if (!is_file(art)) art = g_dir + L"\\title_art.png";
    if (!is_file(art)) art = dir_of(g_dir) + L"\\64samurai.png";      // a developer's copy
    if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f))) &&
        SUCCEEDED(f->CreateDecoderFromFilename(art.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec)) &&
        SUCCEEDED(dec->GetFrame(0, &fr)) && SUCCEEDED(fr->GetSize(&iw, &ih)) && iw && ih) {
        const double k = std::min((double)max_w / iw, (double)max_h / ih);
        w = (int)(iw * k); h = (int)(ih * k);
        std::vector<uint32_t> px((size_t)w * h);
        void* bits = nullptr;
        BITMAPINFO bi = {{sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB}};
        if (w > 0 && h > 0 && SUCCEEDED(f->CreateBitmapScaler(&sc)) && SUCCEEDED(sc->Initialize(fr, w, h, WICBitmapInterpolationModeFant)) &&
            SUCCEEDED(f->CreateFormatConverter(&cv)) &&
            SUCCEEDED(cv->Initialize(sc, GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)) &&
            SUCCEEDED(cv->CopyPixels(nullptr, w * 4, (UINT)px.size() * 4, (BYTE*)px.data())) &&
            (bmp = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0))) {
            for (size_t i = 0; i < px.size(); i++) {
                const uint32_t c = px[i], a = c >> 24;
                auto mix = [&](int s, int bg) { return (((c >> s) & 255) * a + bg * (255 - a)) / 255; };
                ((uint32_t*)bits)[i] = mix(16, GetRValue(C_BG)) << 16 | mix(8, GetGValue(C_BG)) << 8 | mix(0, GetBValue(C_BG));
            }
        }
    }
    if (cv) cv->Release();
    if (sc) sc->Release();
    if (fr) fr->Release();
    if (dec) dec->Release();
    if (f) f->Release();
    return bmp;
}

static void paint(HDC dc) {
    RECT all;
    GetClientRect(g_wnd, &all);
    HBRUSH bg = CreateSolidBrush(C_BG);
    FillRect(dc, &all, bg);
    DeleteObject(bg);
    SetBkMode(dc, TRANSPARENT);
    if (g_art) {
        HDC m = CreateCompatibleDC(dc);
        HGDIOBJ old = SelectObject(m, g_art);
        BitBlt(dc, S(386) + (S(446) - g_art_w) / 2, S(30) + (S(320) - g_art_h) / 2, g_art_w, g_art_h, m, 0, 0, SRCCOPY);
        SelectObject(m, old);
        DeleteDC(m);
    }
    if (g_pct != -2) {
        RECT bar = {S(BTN_X), S(362), S(WIN_W - BTN_X), S(368)};
        HBRUSH b = CreateSolidBrush(C_BUTTON), g = CreateSolidBrush(C_GOLD);
        FillRect(dc, &bar, b);
        if (g_pct > 0) { bar.right = bar.left + MulDiv(bar.right - bar.left, std::min(g_pct, 100), 100); FillRect(dc, &bar, g); }
        DeleteObject(b); DeleteObject(g);
    }
    SelectObject(dc, g_font_small);
    SetTextColor(dc, C_DIM);
    RECT t = {S(BTN_X), S(378), S(WIN_W - BTN_X), S(WIN_H - 12)};
    DrawTextW(dc, g_status.c_str(), -1, &t, DT_WORDBREAK | DT_NOPREFIX | DT_END_ELLIPSIS);
}

static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(w, &ps);
        RECT r;
        GetClientRect(w, &r);
        HDC mem = CreateCompatibleDC(dc);
        HBITMAP bmp = CreateCompatibleBitmap(dc, r.right, r.bottom);
        HGDIOBJ old = SelectObject(mem, bmp);
        paint(mem);
        BitBlt(dc, 0, 0, r.right, r.bottom, mem, 0, 0, SRCCOPY);
        SelectObject(mem, old); DeleteObject(bmp); DeleteDC(mem);
        EndPaint(w, &ps);
        return 0;
    }
    case WM_DRAWITEM: {
        const auto* d = (const DRAWITEMSTRUCT*)lp;
        const bool off = d->itemState & ODS_DISABLED, focus = d->itemState & ODS_FOCUS, down = d->itemState & ODS_SELECTED;
        const bool gold = !off && (d->CtlID == ID_PLAY1 || d->CtlID == ID_PLAY2);
        HBRUSH bg = CreateSolidBrush(gold ? C_GOLD : focus || down ? C_FOCUS : C_BUTTON), line = CreateSolidBrush(focus ? C_TEXT : C_BG);
        FillRect(d->hDC, &d->rcItem, bg);
        if (focus) FrameRect(d->hDC, &d->rcItem, line);
        DeleteObject(bg); DeleteObject(line);
        wchar_t text[128];
        GetWindowTextW(d->hwndItem, text, 128);
        SetBkMode(d->hDC, TRANSPARENT);
        SetTextColor(d->hDC, off ? C_OFF : gold ? C_ON : C_TEXT);
        SelectObject(d->hDC, g_font);
        RECT r = d->rcItem;
        DrawTextW(d->hDC, text, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        return TRUE;
    }
    case WM_COMMAND:
        if (LOWORD(wp) >= ID_PLAY1 && LOWORD(wp) < ID_COUNT_END) command(LOWORD(wp));
        else if (LOWORD(wp) == IDCANCEL) SendMessageW(w, WM_CLOSE, 0, 0);
        return 0;
    case WM_REPORT: { auto* s = (wstring*)lp; status(*s, (int)wp); delete s; return 0; }
    case WM_FINISHED: { auto* s = (wstring*)lp; g_busy = false; status(*s, -2); delete s; refresh(); return 0; }
    case WM_CLOSE:
        if (g_busy && MessageBoxW(w, L"Stop what it is doing and close?", P_PRODUCT, MB_YESNO | MB_ICONQUESTION) != IDYES) return 0;
        DestroyWindow(w);
        return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(w, m, wp, lp);
}

static int window(HINSTANCE inst) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    SetProcessDPIAware();
    HDC dc = GetDC(nullptr);
    g_dpi = GetDeviceCaps(dc, LOGPIXELSY);
    ReleaseDC(nullptr, dc);
    WNDCLASSW c = {};
    c.lpfnWndProc = proc; c.hInstance = inst; c.lpszClassName = L"SixtyFourSamuraiLauncher";
    c.hCursor = LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW); c.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    RegisterClassW(&c);
    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
    RECT r = {0, 0, S(WIN_W), S(WIN_H)};
    AdjustWindowRect(&r, style, FALSE);
    const int w = r.right - r.left, h = r.bottom - r.top;
    g_wnd = CreateWindowExW(0, c.lpszClassName, P_PRODUCT, style, (GetSystemMetrics(SM_CXSCREEN) - w) / 2, (GetSystemMetrics(SM_CYSCREEN) - h) / 2, w, h, nullptr, nullptr, inst, nullptr);
    g_font = CreateFontW(-S(16), 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    g_font_small = CreateFontW(-S(14), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    g_art = load_art(S(446), S(320), g_art_w, g_art_h);
    static const wchar_t* const k_text[] = {P_NAME1, L"Warriors Rage", L"Set Up from Your ROMs...", L"Download Music and Art", L"Edit Download Locations", L"Open the Games' Folder"};
    for (int i = 0; i < ID_COUNT_END - ID_PLAY1; i++)
        g_btn[i] = CreateWindowExW(0, L"BUTTON", k_text[i], WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, S(BTN_X), S(28 + i * 54), S(BTN_W), S(BTN_H), g_wnd, (HMENU)(INT_PTR)(ID_PLAY1 + i), inst, nullptr);
    if (game_exe(0).empty() && game_exe(1).empty())
        g_status = can_build() ? L"Choose Set Up and pick your MAME ROM sets (sams64.zip, sams64_2.zip, with hng64.zip next to them). The games are built on this PC: a few minutes each, about 2 GB of free space."
                               : L"The games aren't here. Put this program in the folder the games are installed in, or unpack the whole download.";
    refresh();
    ShowWindow(g_wnd, SW_SHOW);
    for (HWND b : g_btn) if (IsWindowEnabled(b)) { SetFocus(b); break; }
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0)
        if (!IsDialogMessageW(g_wnd, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    return 0;
}

// ---------------------------------------------------------------- the command line
int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, LPWSTR, int) {
    wchar_t self[MAX_PATH * 2];
    GetModuleFileNameW(nullptr, self, MAX_PATH * 2);
    g_dir = dir_of(self);
    g_hosted = !env(L"RECOMPLAUNCHER").empty();
    g_data = env(L"RECOMPLAUNCHER_DATA");
    if (g_data.empty()) g_data = g_dir + L"\\recompdata";
    g_job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION li = {};
    li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(g_job, JobObjectExtendedLimitInformation, &li, sizeof li);

    int argc = 0, game = -1, dl = -1;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    bool prepare = false, menu = false;
    std::vector<wstring> roms, rest;
    wstring bios;
    for (int i = 1; i < argc; i++) {
        const wstring a = argv[i];
        auto val = [&](const wchar_t* key) { const size_t n = wcslen(key); return a.compare(0, n, key) == 0 ? a.substr(n) : wstring(); };
        auto id = [](const wstring& v) { return v == k_games[0].id ? 0 : v == k_games[1].id ? 1 : -1; };
        if (a == L"--prepare") prepare = true;
        else if (a == L"--menu") menu = true;
        else if (!val(L"--rom=").empty()) roms.push_back(val(L"--rom="));
        else if (!val(L"--bios=").empty()) bios = val(L"--bios=");
        else if (!val(L"--game=").empty()) { if ((game = id(val(L"--game="))) < 0) { print(L"No such game: " + val(L"--game=")); return 2; } }
        else if (!val(L"--download=").empty()) { if ((dl = id(val(L"--download="))) < 0) { print(L"No such game: " + val(L"--download=")); return 2; } }
        else rest.push_back(a);
    }
    if (prepare) {
        const wstring mark = built_dir() + L"\\.complete";
        const BuildResult b = build(roms, bios, [](int pct, const wstring& t) {
            wchar_t n[32];
            swprintf(n, 32, L"progress %.2f ", pct / 100.0);
            print((pct >= 100 ? wstring(L"progress 1 ") : wstring(n)) + t);
        });
        if (b.ok) {
            if (FILE* f = _wfopen(mark.c_str(), L"w")) { fputs(utf8(P_VERSION).c_str(), f); fclose(f); return 0; }
            print(L"The game's folder can't be written to.");
            return 1;
        }
        if (game_exe(0).empty() && game_exe(1).empty()) DeleteFileW(mark.c_str());
        wstring which;
        auto same = [&](const wstring& p) { wchar_t f[MAX_PATH * 2]; return !p.empty() && GetFullPathNameW(p.c_str(), MAX_PATH * 2, f, nullptr) && !_wcsicmp(f, b.wrong.c_str()); };
        if (same(bios)) which = L"hng64";
        for (const wstring& r : roms) if (same(r)) which = _wcsicmp(base_of(r).c_str(), L"sams64_2.zip") ? k_games[0].input : k_games[1].input;
        if (!which.empty()) print(L"wrong-input " + which + L" " + b.error);
        else print(b.error);
        return 1;
    }
    if (dl >= 0) {
        bool ok;
        const wstring s = download(dl, dl, [](int, const wstring&) {}, ok);
        print(s);
        return ok ? 0 : 1;
    }
    if (game >= 0 && !menu) {
        if (!game_exe(game).empty()) return (int)play(game, rest);
        if (g_hosted) { print(wstring(k_games[game].name) + L" isn't set up yet."); return 4; }
    }
    return window(inst);
}
