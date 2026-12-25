// One click: starts Door Kickers 2 through Steam (if it is not running) and loads dk2pvp.dll (from this folder) into it.
// Started without dk2pvp.dll next to it (the single-file download, DK2-PvP-Setup.exe), it installs the mod for this Windows user instead.
#include "update.h"
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <tlhelp32.h>
#include <cstdio>
#include <cstring>
#include <cwchar>
static const wchar_t STEAM_URL[] = L"steam://rungameid/1239080";
static const wchar_t TITLE[] = L"Door Kickers 2 PvP";
static DWORD Find(bool dll, DWORD pid) {
    HANDLE s = CreateToolhelp32Snapshot(dll ? TH32CS_SNAPMODULE : TH32CS_SNAPPROCESS, pid); DWORD r = 0;
    if (s == INVALID_HANDLE_VALUE) return 0;
    if (dll) { MODULEENTRY32W m; m.dwSize = sizeof m; for (BOOL b = Module32FirstW(s, &m); b; b = Module32NextW(s, &m)) if (!_wcsicmp(m.szModule, L"dk2pvp.dll")) r = 1; }
    else { PROCESSENTRY32W e; e.dwSize = sizeof e; for (BOOL b = Process32FirstW(s, &e); b; b = Process32NextW(s, &e)) if (!_wcsicmp(e.szExeFile, L"DoorKickers2.exe")) r = e.th32ProcessID; }
    CloseHandle(s); return r;
}
// Small status window instead of a console. It never takes the focus, so it cannot minimize a full screen game.
static HANDLE g_mutex; static HWND g_wnd; static HICON g_icon; static int g_dpi = 96; static bool g_ok;
static int Px(int v) { return MulDiv(v, g_dpi, 96); }
static LRESULT CALLBACK WndProc(HWND w, UINT m, WPARAM a, LPARAM b) {
    if (m == WM_DESTROY) { PostQuitMessage(0); return 0; }
    if (m == WM_SETTEXT) { LRESULT r = DefWindowProcW(w, m, a, b); InvalidateRect(w, nullptr, TRUE); return r; }
    if (m != WM_PAINT) return DefWindowProcW(w, m, a, b);
    PAINTSTRUCT ps; HDC d = BeginPaint(w, &ps); wchar_t t[128]; GetWindowTextW(w, t, 128);
    DrawIconEx(d, Px(20), Px(20), g_icon, Px(72), Px(72), 0, nullptr, DI_NORMAL);
    SetBkMode(d, TRANSPARENT);
    auto text = [&](const wchar_t* s, int y, int size, int weight, COLORREF c) {
        HFONT f = CreateFontW(-Px(size), 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
        HGDIOBJ old = SelectObject(d, f); SetTextColor(d, c); TextOutW(d, Px(112), Px(y), s, (int)wcslen(s)); SelectObject(d, old); DeleteObject(f);
    };
    text(TITLE, 20, 20, FW_SEMIBOLD, RGB(240, 243, 247));
    text(t, 54, 15, FW_NORMAL, g_ok ? RGB(110, 220, 130) : RGB(170, 180, 192));
    text(L"v" DK2PVP_VERSION, 86, 11, FW_NORMAL, RGB(100, 110, 122));
    EndPaint(w, &ps); return 0;
}
static void Say(const wchar_t* m) { SetWindowTextW(g_wnd, m); }
static int Fail(const wchar_t* m, bool code = true) {
    DWORD e = GetLastError(); wchar_t t[700];
    if (code) swprintf(t, 700, L"%ls (code %lu)", m, e); else swprintf(t, 700, L"%ls", m);
    ShowWindow(g_wnd, SW_HIDE);
#ifndef LOADER_TEST
    MessageBoxW(nullptr, t, TITLE, MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
#endif
    return 1;
}
struct Search { DWORD pid; bool found; };
static BOOL CALLBACK OnWindow(HWND w, LPARAM l) {
    auto* s = (Search*)l; DWORD pid = 0; GetWindowThreadProcessId(w, &pid);
    if (pid == s->pid && IsWindowVisible(w)) { s->found = true; return FALSE; }
    return TRUE;
}
static bool HasWindow(DWORD pid) { Search s{pid, false}; EnumWindows(OnWindow, (LPARAM)&s); return s.found; }
// Waits until the game has had a visible window for 5 s in a row. A restarted game (new pid) starts the wait again.
static DWORD WaitForGame() {
    DWORD pid = 0; ULONGLONG start = GetTickCount64(), shown = 0;
    while (GetTickCount64() - start < 5 * 60 * 1000) {
        DWORD now = Find(false, 0);
        if (now != pid) { pid = now; shown = 0; if (pid) Say(L"Starting the game..."); }
        if (!pid || !HasWindow(pid)) shown = 0;
        else if (!shown) shown = GetTickCount64();
        else if (GetTickCount64() - shown >= 5000) return pid;
        Sleep(250);
    }
    return 0;
}
static std::wstring g_dir, g_me;
static void Note(const char* m) {                                         // loader.log: what the update did
    if (FILE* f = _wfopen((g_dir + L"loader.log").c_str(), L"a")) { SYSTEMTIME t; GetLocalTime(&t); fprintf(f, "%02d:%02d:%02d v%s %s\n", t.wHour, t.wMinute, t.wSecond, DK2PVP_VERSION, m); fclose(f); }
}
// True: a newer version was installed and started, this one must close.
static bool Update() {
    wchar_t me[MAX_PATH]; GetModuleFileNameW(nullptr, me, MAX_PATH); g_me = me; g_dir = g_me.substr(0, g_me.find_last_of(L'\\') + 1);
    update::CleanUp(g_dir, g_me);
    if (wcsstr(GetCommandLineW(), L"--updated")) { Note("started after an update"); return false; }   // never twice in a row
    DeleteFileW((g_dir + L"loader.log").c_str());
    if (!UPDATE_BASE[0]) { Note("updates are off in this build"); return false; }
    DWORD pid = Find(false, 0); if (pid && Find(true, pid)) return false;     // the DLL is in use
    Say(L"Checking for updates..."); std::string text; update::Manifest m;
    if (!update::FetchManifest(text, 5000)) { Note("update check failed, starting the installed version"); return false; }
    if (const char* e = update::Parse(text, m)) { Note(e); return false; }
    if (!update::Newer(m.version, DK2PVP_VERSION)) { Note("up to date"); return false; }
    wchar_t s[64]; swprintf(s, 64, L"Updating to v%hs...", m.version.c_str()); Say(s);
    if (!update::Download(m)) { Note("download failed or damaged, nothing changed"); return false; }
    if (!update::Install(g_dir, g_me, m)) { Note("cannot replace the files, nothing changed"); return false; }
    Note(("updated to v" + m.version).c_str());
    CloseHandle(g_mutex); g_mutex = nullptr;                              // the new loader takes it over
    std::wstring cmd = L"\"" + g_me + L"\" --updated"; STARTUPINFOW si = {}; si.cb = sizeof si; PROCESS_INFORMATION pi;
    if (!CreateProcessW(g_me.c_str(), &cmd[0], nullptr, nullptr, FALSE, 0, nullptr, g_dir.c_str(), &si, &pi)) { Note("cannot start the new loader"); return false; }
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess); return true;
}
static bool Ask(const wchar_t* m) {
#ifdef LOADER_TEST
    return true;
#else
    ShowWindow(g_wnd, SW_HIDE); bool yes = MessageBoxW(nullptr, m, TITLE, MB_YESNO | MB_ICONQUESTION | MB_SETFOREGROUND) == IDYES;
    ShowWindow(g_wnd, SW_SHOWNOACTIVATE); return yes;
#endif
}
static std::wstring UserFolder(REFKNOWNFOLDERID id, const wchar_t* testVar) {
#ifdef LOADER_TEST
    (void)id; wchar_t t[MAX_PATH] = L""; GetEnvironmentVariableW(testVar, t, MAX_PATH); return t;
#else
    (void)testVar; PWSTR p = nullptr; std::wstring r; if (SHGetKnownFolderPath(id, 0, nullptr, &p) >= 0) r = p;
    CoTaskMemFree(p); return r;
#endif
}
static bool Shortcut(const std::wstring& target, const std::wstring& dir) {
    std::wstring desk = UserFolder(FOLDERID_Desktop, L"DK2PVP_TEST_DESKTOP"); if (desk.empty() || CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED) < 0) return false;
    IShellLinkW* l = nullptr; IPersistFile* f = nullptr;
    bool ok = CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, (void**)&l) >= 0 && l->SetPath(target.c_str()) >= 0 && l->SetWorkingDirectory(dir.c_str()) >= 0
        && l->SetDescription(L"Starts Door Kickers 2 with the PvP mod") >= 0 && l->QueryInterface(IID_IPersistFile, (void**)&f) >= 0 && f->Save((desk + L"\\" + TITLE + L".lnk").c_str(), TRUE) >= 0;
    if (f) f->Release();
    if (l) l->Release();
    CoUninitialize(); return ok;
}
// Installs the latest signed release into %LOCALAPPDATA%\DK2-PvP, with a shortcut on the desktop. Also repairs an existing installation.
static int Setup() {
    if (!UPDATE_BASE[0]) return Fail(L"dk2pvp.dll is not next to loader.exe. Extract the whole folder.", false);
    if (!Ask(L"Install the Door Kickers 2 PvP mod and put a shortcut on the desktop?\n\nThe mod is downloaded from its GitHub page. No game file is changed.")) return 0;
    DWORD pid = Find(false, 0); if (pid && Find(true, pid)) return Fail(L"The PvP mod is in use. Close the game, then try again.", false);
    std::wstring base = UserFolder(FOLDERID_LocalAppData, L"DK2PVP_TEST_APPDATA"); if (base.empty()) return Fail(L"Cannot find the folder to install into.", false);
    std::wstring dir = base + L"\\DK2-PvP\\", exe = dir + L"loader.exe";
    if (!CreateDirectoryW(dir.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) return Fail(L"Cannot create the folder to install into.");
    g_dir = dir; update::CleanUp(dir, exe);
    Say(L"Downloading the mod..."); std::string text; update::Manifest m;
    if (!update::FetchManifest(text, 15000)) { Note("setup: cannot reach the download page"); return Fail(L"Cannot download the mod. Check the internet connection and try again.", false); }
    if (const char* e = update::Parse(text, m)) { Note(e); return Fail(L"The downloaded release is not valid. Nothing was installed.", false); }
    if (!update::Download(m)) { Note("setup: download failed or damaged"); return Fail(L"The download failed or is damaged. Nothing was installed.", false); }
    if (!update::Install(dir, exe, m) || !update::Exists(exe) || !update::Exists(dir + L"dk2pvp.dll")) { Note("setup: cannot write the files"); return Fail(L"Cannot write the files. Close the game and check whether your antivirus blocked them.", false); }
    bool link = Shortcut(exe, dir); Note(("installed v" + m.version + (link ? "" : ", no shortcut")).c_str());
    if (!Ask(link ? L"Installed. From now on, use the \"Door Kickers 2 PvP\" shortcut on the desktop.\n\nStart the game now?"
                  : L"Installed, but the desktop shortcut could not be made.\nThe loader is in %LOCALAPPDATA%\\DK2-PvP.\n\nStart the game now?")) return 0;
    CloseHandle(g_mutex); g_mutex = nullptr;                              // the installed loader takes it over
    std::wstring cmd = L"\"" + exe + L"\" --updated"; STARTUPINFOW si = {}; si.cb = sizeof si; PROCESS_INFORMATION pi;
    if (!CreateProcessW(exe.c_str(), &cmd[0], nullptr, nullptr, FALSE, 0, nullptr, dir.c_str(), &si, &pi)) return Fail(L"Cannot start the installed loader.");
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess); return 0;
}
static int Run() {
    wchar_t own[MAX_PATH]; GetModuleFileNameW(nullptr, own, MAX_PATH); std::wstring here(own); here.resize(here.find_last_of(L'\\') + 1);
    if (!update::Exists(here + L"dk2pvp.dll") && !update::Exists(here + L"dk2pvp.dll.old")) return Setup();   // .old: an update was cut short, CleanUp repairs it
    if (Update()) return 0;
#ifdef LOADER_TEST
    Note("TEST: the game would start now"); return 0;
#endif
    wchar_t dll[MAX_PATH], log[MAX_PATH]; GetModuleFileNameW(nullptr, dll, MAX_PATH - 16); wcscpy(wcsrchr(dll, L'\\') + 1, L"dk2pvp.dll");
    wcscpy(log, dll); wcscpy(wcsrchr(log, L'\\') + 1, L"dk2pvp.log");
    if (GetFileAttributesW(dll) == INVALID_FILE_ATTRIBUTES) return Fail(L"dk2pvp.dll is not next to loader.exe. Extract the whole folder.", false);
    if (!Find(false, 0)) {
        Say(L"Starting the game through Steam...");
        if ((INT_PTR)ShellExecuteW(nullptr, L"open", STEAM_URL, nullptr, nullptr, SW_SHOWNORMAL) <= 32) return Fail(L"Cannot start the game through Steam. Check that Steam is installed.");
    }
    DWORD pid = WaitForGame();
    if (!pid) return Fail(L"The game did not start within 5 minutes. Start it from Steam, then run loader.exe again.", false);
    if (Find(true, pid)) { g_ok = true; Say(L"The PvP mod is already active."); Sleep(3000); return 0; }
    HANDLE p = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ, FALSE, pid);
    if (!p) return Fail(L"Cannot access the game. If Steam runs as administrator, run loader.exe as administrator too.");
    DeleteFileW(log);                                                     // so that an old READY line is not mistaken for this one
    size_t n = (wcslen(dll) + 1) * 2; void* m = VirtualAllocEx(p, nullptr, n, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!m || !WriteProcessMemory(p, m, dll, n, nullptr)) return Fail(L"Cannot write to the game's memory.");
    HANDLE t = CreateRemoteThread(p, nullptr, 0, (LPTHREAD_START_ROUTINE)(void*)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW"), m, 0, nullptr);
    if (!t) return Fail(L"Cannot start loading the mod.");
    if (WaitForSingleObject(t, 30000) != WAIT_OBJECT_0) return Fail(L"The mod did not finish loading.", false);
    VirtualFreeEx(p, m, 0, MEM_RELEASE);
    if (!Find(true, pid)) return Fail(L"The mod was not loaded. Check whether your antivirus blocked dk2pvp.dll.", false);
    // Loaded is not enough: the DLL refuses other game versions, and says so in the log.
    for (int i = 0; i < 40; i++, Sleep(250)) {
        FILE* f = _wfopen(log, L"r"); if (!f) continue;
        char line[512]; bool ready = false, solo = false; wchar_t err[600] = L"";
        while (fgets(line, sizeof line, f)) {
            if (strstr(line, " READY ")) { ready = true; solo = strstr(line, "solotest=1"); }
            else if (strstr(line, "ERROR") && !err[0]) swprintf(err, 600, L"The PvP mod is NOT active. Message from dk2pvp.log:\n%hs", line);
        }
        fclose(f);
        if (err[0]) return Fail(err, false);
        if (ready) { g_ok = true; Say(solo ? L"Solo test on: half of your troops are player 2." : L"Mod active. PvP starts when 2 players deploy."); Sleep(3000); return 0; }
    }
    return Fail(L"The mod was loaded but did not confirm that it is active. See dk2pvp.log.", false);
}
static DWORD WINAPI Worker(void*) { int r = Run(); PostMessageW(g_wnd, WM_CLOSE, 0, 0); return r; }
int WINAPI WinMain(HINSTANCE inst, HINSTANCE, LPSTR, int) {
    // A second click while the first one is still working must not load the DLL twice.
    g_mutex = CreateMutexW(nullptr, FALSE, L"DK2PvPLoader"); if (GetLastError() == ERROR_ALREADY_EXISTS) return 0;
    SetProcessDPIAware(); HDC s = GetDC(nullptr); g_dpi = GetDeviceCaps(s, LOGPIXELSX); ReleaseDC(nullptr, s);
    g_icon = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, Px(72), Px(72), 0);
    WNDCLASSW c = {}; c.lpfnWndProc = WndProc; c.hInstance = inst; c.lpszClassName = L"DK2PvPLoader"; c.hCursor = LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW);
    c.hbrBackground = CreateSolidBrush(RGB(18, 22, 28)); RegisterClassW(&c);
    int w = Px(440), h = Px(112);
    g_wnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, c.lpszClassName, L"", WS_POPUP,
                            (GetSystemMetrics(SM_CXSCREEN) - w) / 2, (GetSystemMetrics(SM_CYSCREEN) - h) / 2, w, h, nullptr, nullptr, inst, nullptr);
    if (!g_wnd) return 1;
    SetWindowRgn(g_wnd, CreateRoundRectRgn(0, 0, w + 1, h + 1, Px(16), Px(16)), TRUE);
#ifndef LOADER_TEST
    ShowWindow(g_wnd, SW_SHOWNOACTIVATE);
#endif
    HANDLE t = CreateThread(nullptr, 0, Worker, nullptr, 0, nullptr); if (!t) return 1;
    MSG m; while (GetMessageW(&m, nullptr, 0, 0) > 0) { TranslateMessage(&m); DispatchMessageW(&m); }
    DWORD r = 1; WaitForSingleObject(t, 5000); GetExitCodeThread(t, &r); return (int)r;
}
