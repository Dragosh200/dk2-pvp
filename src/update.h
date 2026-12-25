// Automatic update: reads update.txt of the latest release, checks its signature and installs the files it lists.
//   sig=<ECDSA P-256 signature, hex>      signs everything after this line
//   version=0.2.0
//   file=<sha256, hex> <name>             downloaded from <base>download/v<version>/<name>
// Every failure leaves the installed version as it was.
#pragma once
#include <windows.h>
#include <winhttp.h>
#include <bcrypt.h>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "version.h"
#include "update_config.h"
namespace update {
struct File { std::string sha, name, data; };
struct Manifest { std::string version; std::vector<File> files; };

inline bool Fetch(const std::wstring& url, std::string& out, size_t max, int timeout) {
    wchar_t host[256], path[2048]; URL_COMPONENTS u = {}; u.dwStructSize = sizeof u;
    u.lpszHostName = host; u.dwHostNameLength = 256; u.lpszUrlPath = path; u.dwUrlPathLength = 2048;
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &u)) return false;
    bool tls = u.nScheme == INTERNET_SCHEME_HTTPS;
#ifndef LOADER_TEST
    if (!tls) return false;
#endif
    bool ok = false; out.clear();
    HINTERNET s = WinHttpOpen(L"DK2-PvP-loader", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0), c = nullptr, r = nullptr;
    if (s) { WinHttpSetTimeouts(s, timeout, timeout, timeout, timeout); c = WinHttpConnect(s, host, u.nPort, 0); }
    if (c) r = WinHttpOpenRequest(c, L"GET", path, nullptr, nullptr, nullptr, WINHTTP_FLAG_REFRESH | (tls ? WINHTTP_FLAG_SECURE : 0));
    if (r && WinHttpSendRequest(r, nullptr, 0, nullptr, 0, 0, 0) && WinHttpReceiveResponse(r, nullptr)) {
        DWORD code = 0, n = sizeof code;
        WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &code, &n, nullptr);
        std::vector<char> buf(65536);
        while (code == 200) {
            if (!WinHttpReadData(r, buf.data(), (DWORD)buf.size(), &n)) break;
            if (!n) { ok = true; break; }
            if (out.size() + n > max) break;
            out.append(buf.data(), n);
        }
    }
    if (r) WinHttpCloseHandle(r);
    if (c) WinHttpCloseHandle(c);
    if (s) WinHttpCloseHandle(s);
    return ok;
}
inline bool Sha256(const std::string& d, unsigned char out[32]) {
    BCRYPT_ALG_HANDLE a = nullptr; BCRYPT_HASH_HANDLE h = nullptr;
    if (BCryptOpenAlgorithmProvider(&a, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0) return false;
    bool ok = BCryptCreateHash(a, &h, nullptr, 0, nullptr, 0, 0) >= 0 && BCryptHashData(h, (PUCHAR)d.data(), (ULONG)d.size(), 0) >= 0 && BCryptFinishHash(h, out, 32, 0) >= 0;
    if (h) BCryptDestroyHash(h);
    BCryptCloseAlgorithmProvider(a, 0); return ok;
}
inline std::string Hex(const unsigned char* p, size_t n) { std::string s; char b[3]; while (n--) { snprintf(b, 3, "%02x", *p++); s += b; } return s; }
inline bool Unhex(const std::string& s, unsigned char* out, size_t n) {
    if (s.size() != n * 2 || s.find_first_not_of("0123456789abcdef") != std::string::npos) return false;
    for (size_t i = 0; i < n; i++) out[i] = (unsigned char)std::stoi(s.substr(i * 2, 2), nullptr, 16);
    return true;
}
inline bool SignatureOk(const std::string& body, const std::string& sigHex) {
    unsigned char sig[64], hash[32]; if (!Unhex(sigHex, sig, 64) || !Sha256(body, hash)) return false;
    struct { BCRYPT_ECCKEY_BLOB h; unsigned char xy[64]; } k; k.h.dwMagic = BCRYPT_ECDSA_PUBLIC_P256_MAGIC; k.h.cbKey = 32; memcpy(k.xy, UPDATE_KEY, 64);
    BCRYPT_ALG_HANDLE a = nullptr; BCRYPT_KEY_HANDLE key = nullptr;
    if (BCryptOpenAlgorithmProvider(&a, BCRYPT_ECDSA_P256_ALGORITHM, nullptr, 0) < 0) return false;
    bool ok = BCryptImportKeyPair(a, nullptr, BCRYPT_ECCPUBLIC_BLOB, &key, (PUCHAR)&k, sizeof k, 0) >= 0 && BCryptVerifySignature(key, nullptr, hash, 32, sig, 64, 0) == 0;
    if (key) BCryptDestroyKey(key);
    BCryptCloseAlgorithmProvider(a, 0); return ok;
}
inline bool Parts(const std::string& v, int p[3]) {
    char extra; return v.size() < 20 && v.find_first_not_of("0123456789.") == std::string::npos && sscanf(v.c_str(), "%5d.%5d.%5d%c", p, p + 1, p + 2, &extra) == 3;
}
inline bool Newer(const std::string& a, const std::string& b) {
    int x[3], y[3]; if (!Parts(a, x) || !Parts(b, y)) return false;
    for (int i = 0; i < 3; i++) if (x[i] != y[i]) return x[i] > y[i];
    return false;
}
// Plain file names only: nothing in a manifest may write outside this folder.
inline bool NameOk(const std::string& n) {
    return !n.empty() && n.size() < 64 && n[0] != '.' && n.back() != '.' && n.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._-") == std::string::npos;
}
inline const char* Parse(const std::string& t, Manifest& m) {                 // nullptr: valid
    size_t e = t.find('\n'); if (t.compare(0, 4, "sig=") || e == std::string::npos) return "not an update file";
    std::string body = t.substr(e + 1); if (!SignatureOk(body, t.substr(4, e - 4))) return "bad signature";
    for (size_t p = 0; p < body.size();) {
        size_t q = body.find('\n', p); if (q == std::string::npos) q = body.size();
        std::string l = body.substr(p, q - p); p = q + 1;
        if (!l.compare(0, 8, "version=")) m.version = l.substr(8);
        else if (!l.compare(0, 5, "file=") && l.size() > 70 && l[69] == ' ') m.files.push_back({l.substr(5, 64), l.substr(70), ""});
    }
    int v[3]; if (!Parts(m.version, v) || m.files.empty()) return "incomplete update file";
    for (auto& f : m.files) if (!NameOk(f.name)) return "file name not allowed";
    return nullptr;
}
inline std::wstring W(const std::string& s) { return std::wstring(s.begin(), s.end()); }     // ASCII only
inline bool Exists(const std::wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }
inline bool Same(const std::string& a, const char* b) { return !_stricmp(a.c_str(), b); }

struct Check { std::string text; bool ok = false; };
// The latest release's update.txt, or nothing after `wait` ms: a slow connection must not hold back the game.
inline bool FetchManifest(std::string& out, DWORD wait) {
    auto* c = new Check;
    HANDLE t = CreateThread(nullptr, 0, [](void* p) -> DWORD { auto* c = (Check*)p; c->ok = Fetch(std::wstring(UPDATE_BASE) + L"latest/download/update.txt", c->text, 65536, 4000); return 0; }, c, 0, nullptr);
    if (!t) { delete c; return false; }
    DWORD w = WaitForSingleObject(t, wait); CloseHandle(t);
    if (w != WAIT_OBJECT_0) return false;                                     // the thread still owns c
    bool ok = c->ok; out = c->text; delete c; return ok;
}
inline bool Download(Manifest& m) {
    for (auto& f : m.files) {
        unsigned char h[32];
        if (!Fetch(std::wstring(UPDATE_BASE) + L"download/v" + W(m.version) + L"/" + W(f.name), f.data, 64 << 20, 15000)) return false;
        if (!Sha256(f.data, h) || Hex(h, 32) != f.sha) return false;
    }
    return true;
}
// Writes everything as .new first, then swaps by renaming (this also works for the running loader.exe). Undone on any failure.
// `me` is the running loader: loader.exe is written there even if the player renamed it.
inline bool Install(const std::wstring& dir, const std::wstring& me, Manifest& m) {
    std::vector<std::wstring> todo; std::wstring self;
    bool ok = true;
    for (auto& f : m.files) {
        std::wstring p = Same(f.name, "loader.exe") ? me : dir + W(f.name);
        if (Same(f.name, "dk2pvp.ini") && Exists(p)) continue;                // the player's settings stay
        FILE* o = _wfopen((p + L".new").c_str(), L"wb"); if (!o) { ok = false; break; }
        bool w = fwrite(f.data.data(), 1, f.data.size(), o) == f.data.size(); w = !fclose(o) && w;
        if (Same(f.name, "loader.exe")) self = p; else todo.push_back(p);
        if (!w) { ok = false; break; }
    }
    if (!self.empty()) todo.push_back(self);                                  // last: it carries the version number
    std::vector<std::pair<std::wstring, bool>> done;
    for (auto& p : todo) {
        if (!ok) break;
        bool had = Exists(p);
        if (had && !MoveFileExW(p.c_str(), (p + L".old").c_str(), MOVEFILE_REPLACE_EXISTING)) { ok = false; break; }
        done.push_back({p, had});
        if (!MoveFileExW((p + L".new").c_str(), p.c_str(), 0)) ok = false;
    }
    if (ok) return true;
    while (!done.empty()) {
        auto d = done.back(); done.pop_back();
        if (d.second) MoveFileExW((d.first + L".old").c_str(), d.first.c_str(), MOVEFILE_REPLACE_EXISTING); else DeleteFileW(d.first.c_str());
    }
    for (auto& f : m.files) DeleteFileW(((Same(f.name, "loader.exe") ? me : dir + W(f.name)) + L".new").c_str());
    return false;
}
// Removes what an update left behind, or puts the old DLL back if the PC was switched off in the middle of one.
inline void CleanUp(const std::wstring& dir, const std::wstring& me) {
    std::wstring dll = dir + L"dk2pvp.dll", old = dll + L".old", self = me + L".old";
    if (!Exists(dll) && Exists(old)) MoveFileExW(old.c_str(), dll.c_str(), 0);
    for (const wchar_t* n : {L"dk2pvp.dll", L"dk2pvp.ini", L"README.txt"}) { DeleteFileW((dir + n + L".new").c_str()); DeleteFileW((dir + n + L".old").c_str()); }
    if (Exists(dir + L"README.txt")) DeleteFileW((dir + L"CITESTE.txt").c_str());   // its name up to v0.1.1
    DeleteFileW((me + L".new").c_str());
    for (int i = 0; i < 20 && Exists(self) && !DeleteFileW(self.c_str()); i++) Sleep(100);   // the previous loader may still be closing
}
}
