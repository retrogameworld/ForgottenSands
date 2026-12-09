// Patches inside the game's own code (in memory only; the exe on disk is never changed).
#include "common.h"
#include <winsock2.h>
#include <ws2tcpip.h>
#include <limits.h>

// ---- button icons ----
// 0x8906FC: mov eax, [esi*4 + 0x1186900]  (XBOX360_* icon names, index = pad binding)
// The PS3_* table (0x1186988) has the same order for entries 0-19, then 4 extra SENSOR_* entries.
static const uintptr_t kIconInsnDisp = 0x8906FC + 3;
static const uintptr_t kXboxTable = 0x1186900, kPs3Table = 0x1186988;
static uintptr_t g_psTable[33];
static uintptr_t g_curTable;

void Game_UpdateIcons() {
    if (!g_psTable[0]) return;
    int want = g_cfg.icons;               // 1 PlayStation, 2 Xbox
    if (want == 0) want = Pad_ActiveType() == 1 ? 2 : 1;   // auto: Xbox pad -> Xbox icons, otherwise PlayStation
    if (g_test) { char v[8]; if (GetEnvironmentVariableA("FSFIX_ICONS", v, sizeof v)) want = atoi(v); }
    uintptr_t t = want == 2 ? kXboxTable : (uintptr_t)g_psTable;
    if (t == g_curTable) return;
    g_curTable = t;
    WriteVal<uintptr_t>(kIconInsnDisp, t);
    Log("icons: %s", want == 2 ? "Xbox" : "PlayStation");
}

static LONG CALLBACK Veh(EXCEPTION_POINTERS* e);
extern volatile bool g_quitting;

// Quitting: the game's window gets WM_CLOSE (Alt+F4, the X button, or the menu's quit), then the engine shuts
// down in the main thread while worker threads keep running. Two things go wrong: a worker crashes on a lock
// that was already deleted (Windows Error Reporting then holds the dying process for 5-10 s), or the main
// thread waits for the sound system for 25 s and more. Once shutdown has started, a crash ends the process at
// once and a watchdog ends it after 2 s. Saves are written at checkpoints, never at quit.
static WNDPROC oWndProc;
static DWORD WINAPI QuitWatch(LPVOID) {
    Sleep(2000);
    Log("quit: shutdown still running after 2 s, ending the process");
    TerminateProcess(GetCurrentProcess(), 0);
    return 0;
}
// Under Wine on an Android handheld (Winlator) a small starter app listens on this port (fsfix.ini
// EndSessionOnQuit=1): "up.." takes its loading picture away, "quit" makes it close the screen under the game.
static bool OnHandheld() {
    static int v = -1;
    if (v < 0) {
        char ini[MAX_PATH]; sprintf_s(ini, "%s\\fsfix.ini", g_gameDir);
        HMODULE nt = GetModuleHandleA("ntdll.dll");
        v = nt && GetProcAddress(nt, "wine_get_version") && GetPrivateProfileIntA("FSFix", "EndSessionOnQuit", 0, ini);
    }
    return v == 1;
}
static bool StarterTell(const char* msg4) {
    WSADATA wd; bool told = false;
    if (WSAStartup(MAKEWORD(2, 2), &wd) != 0) return false;
    SOCKET so = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (so != INVALID_SOCKET) {
        sockaddr_in a = {}; a.sin_family = AF_INET; a.sin_port = htons(47611); a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (::connect(so, (sockaddr*)&a, sizeof a) == 0) told = ::send(so, msg4, 4, 0) == 4;
        closesocket(so);
    }
    return told;
}
// Messages for the starter app that must not hold up the game (movie start / position / end): queued and sent
// in order by a small thread of their own.
#include <deque>
#include <string>
static CRITICAL_SECTION g_postCs; static HANDLE g_postEvent; static std::deque<std::string> g_postQueue; static bool g_postInit;
static bool StarterSend(const std::string& msg) {
    WSADATA wd; bool told = false;
    if (WSAStartup(MAKEWORD(2, 2), &wd) != 0) return false;
    SOCKET so = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (so != INVALID_SOCKET) {
        sockaddr_in a = {}; a.sin_family = AF_INET; a.sin_port = htons(47611); a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (::connect(so, (sockaddr*)&a, sizeof a) == 0) told = ::send(so, msg.data(), (int)msg.size(), 0) == (int)msg.size();
        closesocket(so);
    }
    return told;
}
static DWORD WINAPI PostThread(LPVOID) {
    for (;;) {
        WaitForSingleObject(g_postEvent, INFINITE);
        for (;;) {
            std::string m;
            EnterCriticalSection(&g_postCs);
            if (!g_postQueue.empty()) { m = g_postQueue.front(); g_postQueue.pop_front(); }
            LeaveCriticalSection(&g_postCs);
            if (m.empty()) break;
            StarterSend(m);
        }
    }
}
bool Starter_Active() { return OnHandheld(); }
void Starter_Post(const std::string& msg) {
    if (!OnHandheld()) return;
    if (!g_postInit) { g_postInit = true; InitializeCriticalSection(&g_postCs); g_postEvent = CreateEventA(nullptr, FALSE, FALSE, nullptr); CloseHandle(CreateThread(nullptr, 0, PostThread, nullptr, 0, nullptr)); }
    EnterCriticalSection(&g_postCs); g_postQueue.push_back(msg); LeaveCriticalSection(&g_postCs);
    SetEvent(g_postEvent);
}
static DWORD WINAPI TellUp(LPVOID) { bool t = StarterTell("up.."); Log("starter app: loading picture %s", t ? "taken away" : "not reached"); return 0; }
static void StartQuit(const char* why) {
    if (g_quitting) return;
    g_quitting = true;
    Log("quit: %s, game is shutting down", why);
    if (g_cfg.fastQuit) CloseHandle(CreateThread(nullptr, 0, QuitWatch, nullptr, 0, nullptr));
    // Under Wine on a handheld (Winlator), the Windows session stays open on an empty desktop after the game
    // has gone: close the whole session with the game, so quitting lands on the home screen.
    if (OnHandheld()) {
        bool told = StarterTell("quit");
        Log("quit: starter app %s", told ? "told" : "not reached");
        STARTUPINFOA si = {sizeof si}; PROCESS_INFORMATION pi; char cmd[] = "wineboot.exe --kill";
        BOOL ok = CreateProcessA(nullptr, cmd, nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
        Log("quit: closing the Windows session too (%s)", ok ? "started" : "FAILED");
    }
}
// ---- mouse cursor ----
// The Windows cursor is hidden from the moment the game's window exists. Really moving the mouse brings it
// back; with a controller connected the next button press hides it again. Hiding uses the window thread's
// cursor display count (ShowCursor), which holds while the game is busy loading and whatever cursor the game
// or Windows sets; it is changed through a private message because it only works in the window's own thread.
extern volatile DWORD g_lastPadInput;
bool Pad_Connected();
static const UINT WM_FS_CURSOR = WM_APP + 0x3F5;
static volatile bool g_cursorHidden = true;
static bool g_cursorLive;               // the cursor code is active (always, except in test runs)
static HWND g_classWnd;                 // the game's window (first one our window procedure saw)
static POINT g_anchor; static bool g_haveAnchor;
static volatile LONG g_setX = LONG_MIN, g_setY;   // last position the game itself put the cursor at
static DWORD g_mouseMovedAt;            // GetTickCount of the last real mouse movement (0 = none yet)
static DWORD g_cursorWatchFrom;         // mouse movement counts from this time on (mode switches move the cursor)
static bool g_countHidden;              // window thread: our ShowCursor(FALSE) is in effect

static void ApplyCursor(bool hide) {    // window thread only
    if (!g_cursorLive) return;          // test runs never touch the cursor
    if (hide && !g_countHidden) { while (ShowCursor(FALSE) >= 0) {} g_countHidden = true; }
    else if (!hide && g_countHidden) { while (ShowCursor(TRUE) < 0) {} g_countHidden = false; }
    if (hide) SetCursor(nullptr);
}

typedef BOOL(WINAPI* SetCursorPos_t)(int, int);
static SetCursorPos_t oSetCursorPos;
static BOOL WINAPI hSetCursorPos(int x, int y) { g_setX = x; g_setY = y; return oSetCursorPos(x, y); }
typedef HCURSOR(WINAPI* SetCursor_t)(HCURSOR);
static SetCursor_t oSetCursor;
static HCURSOR WINAPI hSetCursor(HCURSOR c) { return oSetCursor(g_cursorHidden ? nullptr : c); }   // the game's own SetCursor calls
typedef HWND(WINAPI* CreateWindowExW_t)(DWORD, LPCWSTR, LPCWSTR, DWORD, int, int, int, int, HWND, HMENU, HINSTANCE, LPVOID);
static CreateWindowExW_t oCreateWindowExW;
static HWND WINAPI hCreateWindowExW(DWORD ex, LPCWSTR cls, LPCWSTR name, DWORD st, int x, int y, int w, int h, HWND p, HMENU m, HINSTANCE i, LPVOID lp) {
    HWND r = oCreateWindowExW(ex, cls, name, st, x, y, w, h, p, m, i, lp);
    ApplyCursor(true);                  // hidden before the first picture
    Log("cursor: hidden from the start (window %p)", r);
    return r;
}

bool Cursor_WantHidden(POINT p, bool padConnected, DWORD now) {
    if (OnHandheld()) return true;                                  // no mouse there; touching the screen moves the pointer
    if (!g_haveAnchor) { g_anchor = p; g_haveAnchor = true; g_cursorWatchFrom = now + 2500; }
    if (g_setX != LONG_MIN && p.x == g_setX && p.y == g_setY) g_anchor = p;   // moved by the game, not by the mouse
    if ((int)(now - g_cursorWatchFrom) < 0) g_anchor = p;                      // start-up: the mode switch moves it
    int dx = p.x - g_anchor.x, dy = p.y - g_anchor.y;
    if (dx * dx + dy * dy >= 36) { g_mouseMovedAt = now ? now : 1; g_anchor = p; }
    if (!g_mouseMovedAt) return true;                               // mouse never touched
    if (!padConnected) return false;                                // mouse and keyboard player
    return g_lastPadInput && (int)(g_lastPadInput - g_mouseMovedAt) > 0;   // pad used after the mouse
}
void Cursor_OnFrame() {   // render thread, once per frame
    static DWORD lastAssert;
    { static int frames; if (frames < 3 && ++frames == 3 && OnHandheld()) CloseHandle(CreateThread(nullptr, 0, TellUp, nullptr, 0, nullptr)); }
    POINT p; if (!GetCursorPos(&p)) { p.x = p.y = 0; }
    DWORD now = GetTickCount();
    bool want = Cursor_WantHidden(p, Pad_Connected(), now);
    HWND w = g_classWnd ? g_classWnd : g_gameWnd;
    if (!w) return;
    if (want != g_cursorHidden || (want && now - lastAssert > 500)) {
        if (want != g_cursorHidden) Log("cursor: %s", want ? "hidden" : "shown (mouse moved)");
        g_cursorHidden = want; lastAssert = now;
        PostMessageW(w, WM_FS_CURSOR, want, 0);
    }
}
static LRESULT CALLBACK hWndProc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    if (!g_classWnd) g_classWnd = w;
    if (m == WM_CLOSE || m == WM_DESTROY) StartQuit(m == WM_CLOSE ? "WM_CLOSE" : "WM_DESTROY");
    if (m == WM_FS_CURSOR) {
        ApplyCursor(wp != 0);
        if (wp) { static bool once; if (!once) { once = true; Log("cursor: hide applied in the window thread (window %p)", w); } }
        else if (g_cursorLive && GetForegroundWindow() == w) SetCursor(LoadCursorW(nullptr, MAKEINTRESOURCEW(32512)));
        return 0;
    }
    if (m == WM_SETCURSOR && g_cursorHidden) { if (g_cursorLive) SetCursor(nullptr); return TRUE; }
    LRESULT r = CallWindowProcW(oWndProc, w, m, wp, lp);
    if (m == WM_SETFOCUS && g_cursorHidden && g_cursorLive) SetCursor(nullptr);   // the game sets the arrow when it gets focus
    return r;
}
typedef ATOM(WINAPI* RegisterClassW_t)(const WNDCLASSW*);
static RegisterClassW_t oRegisterClassW;
static ATOM WINAPI hRegisterClassW(const WNDCLASSW* wc) {
    WNDCLASSW c = *wc;
    if (!oWndProc) { oWndProc = c.lpfnWndProc; c.lpfnWndProc = hWndProc; }
    return oRegisterClassW(&c);
}
// The menu's "Quit Game" ends the main loop (0x967FA0, called once from WinMain at 0x401EC4) without any
// window message: the call is redirected through this thunk so the quit is seen the moment the loop returns.
static void __stdcall OnMainLoopEnd() { StartQuit("main loop ended"); }
static __declspec(naked) void MainLoopThunk() {
    __asm {
        push dword ptr [esp + 4]
        mov eax, 0x967FA0
        call eax
        pushad
        call OnMainLoopEnd
        popad
        ret 4
    }
}

typedef BOOL(WINAPI* PeekMessageA_t)(LPMSG, HWND, UINT, UINT, UINT);
static PeekMessageA_t oPeek;
static BOOL WINAPI hPeekMessageA(LPMSG m, HWND w, UINT a, UINT b, UINT r) {
    BOOL ok = oPeek(m, w, a, b, r);
    if (ok && m->message == WM_QUIT && (r & PM_REMOVE)) StartQuit("WM_QUIT");
    return ok;
}
// ---- render scale: the game reads its resolution from the registry; it gets the chosen render size ----
extern UINT g_renderW, g_renderH;
typedef LONG(WINAPI* RegQueryValueExA_t)(HKEY, LPCSTR, LPDWORD, LPDWORD, LPBYTE, LPDWORD);
static RegQueryValueExA_t oRegQuery;
static LONG WINAPI hRegQueryValueExA(HKEY k, LPCSTR name, LPDWORD res, LPDWORD type, LPBYTE data, LPDWORD cb) {
    LONG r = oRegQuery(k, name, res, type, data, cb);
    if (r == ERROR_SUCCESS && name && data && cb && *cb == 4 && g_cfg.renderHeight > 0) {
        bool w = !_stricmp(name, "ScreenResolutionWidth"), h = !_stricmp(name, "ScreenResolutionHeight");
        if (w || h) {
            DEVMODEA dm = {}; dm.dmSize = sizeof dm;
            EnumDisplaySettingsA(nullptr, ENUM_CURRENT_SETTINGS, &dm);
            UINT sh = dm.dmPelsHeight ? dm.dmPelsHeight : 2160, sw = dm.dmPelsWidth ? dm.dmPelsWidth : 3840;
            if ((UINT)g_cfg.renderHeight != sh) {   // lower: upscaled; higher: downsampled
                g_renderH = g_cfg.renderHeight;
                g_renderW = ((g_renderH * sw / sh) + 1) & ~1u;
                DWORD v = w ? g_renderW : g_renderH;
                Log("scale: game reads %s = %lu (screen %ux%u)", name, v, sw, sh);
                memcpy(data, &v, 4);
            } else g_renderW = g_renderH = 0;
        }
    }
    return r;
}
// the mouse works in the render size's coordinates
typedef BOOL(WINAPI* GetCursorPos_t)(LPPOINT);
static GetCursorPos_t oGetCursorPos;
static BOOL WINAPI hGetCursorPos(LPPOINT p) {
    BOOL ok = oGetCursorPos(p);
    if (ok && g_renderW) {
        DEVMODEA dm = {}; dm.dmSize = sizeof dm;
        if (EnumDisplaySettingsA(nullptr, ENUM_CURRENT_SETTINGS, &dm) && dm.dmPelsWidth) {
            p->x = MulDiv(p->x, g_renderW, dm.dmPelsWidth); p->y = MulDiv(p->y, g_renderH, dm.dmPelsHeight);
        }
    }
    return ok;
}

// ---- offline: the game never talks to the internet and never opens a port for it ----
// (an open port is what makes Windows Firewall ask "allow public and private networks?")
// ws2_32 functions start with the 2-byte "mov edi,edi" hot-patch slot after 5 padding bytes.
void* HotPatch(const char* dll, const char* name, void* hook) {
    uint8_t* p = (uint8_t*)GetProcAddress(LoadLibraryA(dll), name);
    bool hot = p && p[0] == 0x8B && p[1] == 0xFF;
    for (int i = 1; hot && i <= 5; i++) if (p[-i] != 0xCC && p[-i] != 0x90) hot = false;
    if (!hot) {
        // No hot-patch entry (Wine's own DLLs have none): replace the function in the game's import table instead.
        // That covers every call the game itself makes, which is all these hooks are for.
        if (!p) return nullptr;
        void* k32 = (void*)GetProcAddress(GetModuleHandleA("kernel32.dll"), name);
        uint8_t* base = (uint8_t*)GetModuleHandleA(nullptr);
        auto* nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
        const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
        void* orig = nullptr;
        for (auto* d = (IMAGE_IMPORT_DESCRIPTOR*)(base + dir.VirtualAddress); dir.VirtualAddress && d->Name; d++) {
            auto* iat = (IMAGE_THUNK_DATA*)(base + d->FirstThunk);
            auto* names = d->OriginalFirstThunk ? (IMAGE_THUNK_DATA*)(base + d->OriginalFirstThunk) : nullptr;
            for (int i = 0; iat[i].u1.Function; i++) {
                void* cur = (void*)iat[i].u1.Function;
                bool match = cur == (void*)p || (k32 && cur == k32);
                if (!match && names && !(names[i].u1.Ordinal & IMAGE_ORDINAL_FLAG32)) match = strcmp(((IMAGE_IMPORT_BY_NAME*)(base + names[i].u1.AddressOfData))->Name, name) == 0;
                if (!match) continue;
                if (!orig) orig = cur;
                WriteMem(&iat[i].u1.Function, &hook, 4);
            }
        }
        return orig;
    }
    uint8_t far_[5] = {0xE9}; int32_t rel = (int32_t)((uintptr_t)hook - (uintptr_t)p);
    memcpy(far_ + 1, &rel, 4);
    WriteMem(p - 5, far_, 5);
    const uint8_t near_[2] = {0xEB, 0xF9};
    WriteMem(p, near_, 2);
    return p + 2;
}
static bool IsLocal(const sockaddr* a) {
    if (!a) return true;
    if (a->sa_family == AF_INET) return (((const sockaddr_in*)a)->sin_addr.s_net) == 127;
    if (a->sa_family == AF_INET6) { static const IN6_ADDR lb = IN6ADDR_LOOPBACK_INIT; return !memcmp(&((const sockaddr_in6*)a)->sin6_addr, &lb, sizeof lb); }
    return true;
}
typedef int(WSAAPI* bind_t)(SOCKET, const sockaddr*, int);
typedef int(WSAAPI* connect_t)(SOCKET, const sockaddr*, int);
typedef int(WSAAPI* sendto_t)(SOCKET, const char*, int, int, const sockaddr*, int);
typedef int(WSAAPI* WSAConnect_t)(SOCKET, const sockaddr*, int, LPWSABUF, LPWSABUF, LPQOS, LPQOS);
typedef int(WSAAPI* WSASendTo_t)(SOCKET, LPWSABUF, DWORD, LPDWORD, DWORD, const sockaddr*, int, LPWSAOVERLAPPED, LPWSAOVERLAPPED_COMPLETION_ROUTINE);
static WSASendTo_t oWSASendTo;
static bind_t oBind; static connect_t oConnect; static sendto_t oSendTo; static WSAConnect_t oWSAConnect;
static void Blocked(const char* what) { static int n; if (n++ < 10) Log("offline: blocked %s", what); }
static int WSAAPI hBind(SOCKET s, const sockaddr* a, int len) {
    if (a && !IsLocal(a)) {   // listen on this PC only
        if (a->sa_family == AF_INET && len >= (int)sizeof(sockaddr_in)) {
            sockaddr_in l = *(const sockaddr_in*)a; l.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            Blocked("a network port (moved to this PC only)"); return oBind(s, (sockaddr*)&l, sizeof l);
        }
        if (a->sa_family == AF_INET6 && len >= (int)sizeof(sockaddr_in6)) {
            sockaddr_in6 l = *(const sockaddr_in6*)a; l.sin6_addr = in6addr_loopback;
            Blocked("a network port (moved to this PC only)"); return oBind(s, (sockaddr*)&l, sizeof l);
        }
    }
    return oBind(s, a, len);
}
static int WSAAPI hConnect(SOCKET s, const sockaddr* a, int len) {
    if (!IsLocal(a)) { Blocked("an internet connection"); WSASetLastError(WSAENETUNREACH); return SOCKET_ERROR; }
    return oConnect(s, a, len);
}
static int WSAAPI hWSAConnect(SOCKET s, const sockaddr* a, int len, LPWSABUF c, LPWSABUF cc, LPQOS q, LPQOS g) {
    if (!IsLocal(a)) { Blocked("an internet connection"); WSASetLastError(WSAENETUNREACH); return SOCKET_ERROR; }
    return oWSAConnect(s, a, len, c, cc, q, g);
}
static int WSAAPI hSendTo(SOCKET s, const char* b, int n, int f, const sockaddr* a, int len) {
    if (a && !IsLocal(a)) { Blocked("a network packet"); WSASetLastError(WSAENETUNREACH); return SOCKET_ERROR; }
    return oSendTo(s, b, n, f, a, len);
}
static int WSAAPI hWSASendTo(SOCKET s, LPWSABUF b, DWORD n, LPDWORD sent, DWORD f, const sockaddr* a, int len, LPWSAOVERLAPPED o, LPWSAOVERLAPPED_COMPLETION_ROUTINE cr) {
    if (a && !IsLocal(a)) { Blocked("a network packet"); WSASetLastError(WSAENETUNREACH); return SOCKET_ERROR; }
    return oWSASendTo(s, b, n, sent, f, a, len, o, cr);
}
static void Offline_Install() {
    oWSASendTo = (WSASendTo_t)HotPatch("ws2_32.dll", "WSASendTo", (void*)&hWSASendTo);
    oBind = (bind_t)HotPatch("ws2_32.dll", "bind", (void*)&hBind);
    oConnect = (connect_t)HotPatch("ws2_32.dll", "connect", (void*)&hConnect);
    oWSAConnect = (WSAConnect_t)HotPatch("ws2_32.dll", "WSAConnect", (void*)&hWSAConnect);
    oSendTo = (sendto_t)HotPatch("ws2_32.dll", "sendto", (void*)&hSendTo);
    Log("offline: %s", oBind && oConnect && oSendTo ? "network blocked (this PC only)" : "could not install all network hooks");
}

void Game_Install() {
    // verify the instruction bytes first
    const uint8_t expect[] = {0x8B, 0x04, 0xB5, 0x00, 0x69, 0x18, 0x01};
    if (memcmp((void*)0x8906FC, expect, sizeof expect) == 0) {
        auto ps = (uintptr_t*)kPs3Table;
        for (int i = 0; i < 33; i++) g_psTable[i] = ps[i < 20 ? i : i + 4];
        Game_UpdateIcons();
    } else Log("icons: code not as expected, not patched");
    AddVectoredExceptionHandler(1, Veh);
    if (g_cfg.offline) Offline_Install();
    // Main menu: the Uplay row is only added when 0x955AF0 says Uplay is available (0x58FC3D: je skip).
    // Making that jump unconditional hides the row, the same path the game takes when Uplay is missing.
    if (g_cfg.hideUplay) {
        const uint8_t je[] = {0x84, 0xC0, 0x74, 0x5A};
        if (memcmp((void*)0x58FC3B, je, 4) == 0) { uint8_t jmp = 0xEB; WriteMem((void*)0x58FC3D, &jmp, 1); Log("menu: Uplay row hidden"); }
        else Log("menu: Uplay row code not as expected, left alone");
    }
    oRegisterClassW = *(RegisterClassW_t*)0xF0937C;
    void* p = (void*)&hRegisterClassW; WriteMem((void*)0xF0937C, &p, 4);
    oPeek = *(PeekMessageA_t*)0xF09398;
    p = (void*)&hPeekMessageA; WriteMem((void*)0xF09398, &p, 4);
    { char e[8]; g_cursorLive = !g_test || (GetEnvironmentVariableA("FSFIX_CURSORTEST", e, sizeof e) && e[0] == '1' && !GetEnvironmentVariableA("FSFIX_OFFSCREEN", e, sizeof e)); }
    if (!g_test) { oSetCursorPos = *(SetCursorPos_t*)0xF09374; p = (void*)&hSetCursorPos; WriteMem((void*)0xF09374, &p, 4); }
    if (g_cursorLive) {
        oSetCursor = *(SetCursor_t*)0xF093D8; p = (void*)&hSetCursor; WriteMem((void*)0xF093D8, &p, 4);
        oCreateWindowExW = *(CreateWindowExW_t*)0xF09340; p = (void*)&hCreateWindowExW; WriteMem((void*)0xF09340, &p, 4);
        DisableProcessWindowsGhosting();   // no "not responding" window and busy cursor while a level loads
    }
    oRegQuery = *(RegQueryValueExA_t*)0xF09018;
    p = (void*)&hRegQueryValueExA; WriteMem((void*)0xF09018, &p, 4);
    oGetCursorPos = *(GetCursorPos_t*)0xF09388;
    p = (void*)&hGetCursorPos; WriteMem((void*)0xF09388, &p, 4);
    const uint8_t call[] = {0xE8, 0xD7, 0x60, 0x56, 0x00};  // call 0x967FA0 at 0x401EC4
    if (memcmp((void*)0x401EC4, call, 5) == 0) {
        int32_t rel = (int32_t)((uintptr_t)&MainLoopThunk - (0x401EC4 + 5));
        uint8_t patch[5] = {0xE8}; memcpy(patch + 1, &rel, 4);
        WriteMem((void*)0x401EC4, patch, 5);
    } else Log("quit: main loop call not as expected, menu quit not hooked");
}

// ---- quit ----
volatile bool g_quitting;
static LONG CALLBACK Veh(EXCEPTION_POINTERS* e) {
    DWORD c = e->ExceptionRecord->ExceptionCode;
    if (c == EXCEPTION_ACCESS_VIOLATION || c == EXCEPTION_ILLEGAL_INSTRUCTION || c == EXCEPTION_PRIV_INSTRUCTION) {
        Log("exception 0x%08X at %p (quitting=%d) thread %lu", c, e->ExceptionRecord->ExceptionAddress, g_quitting, GetCurrentThreadId());
        if (g_quitting && g_cfg.fastQuit) {
            Log("quit: crash during shutdown, ending the process now");
            TerminateProcess(GetCurrentProcess(), 0);
        }
    }
    return EXCEPTION_CONTINUE_SEARCH;
}















