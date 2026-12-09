#include "common.h"
#include <stdarg.h>

char g_gameDir[MAX_PATH];
bool g_test = false;
HMODULE g_self;
Config g_cfg;

static CRITICAL_SECTION g_logCs;
static FILE* g_log;
static LARGE_INTEGER g_t0, g_freq;

void Log(const char* fmt, ...) {
    if (!g_log) return;
    LARGE_INTEGER t; QueryPerformanceCounter(&t);
    double s = double(t.QuadPart - g_t0.QuadPart) / double(g_freq.QuadPart);
    EnterCriticalSection(&g_logCs);
    fprintf(g_log, "[%8.3f] ", s);
    va_list ap; va_start(ap, fmt); vfprintf(g_log, fmt, ap); va_end(ap);
    fputc('\n', g_log);
    fflush(g_log);
    LeaveCriticalSection(&g_logCs);
}

bool WriteMem(void* addr, const void* data, size_t n) {
    DWORD old;
    if (!VirtualProtect(addr, n, PAGE_EXECUTE_READWRITE, &old)) return false;
    memcpy(addr, data, n);
    VirtualProtect(addr, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), addr, n);
    return true;
}

void* HookVtbl(void* obj, int index, void* fn) {
    void** vt = *(void***)obj;
    void* orig = vt[index];
    if (orig == fn) return nullptr;
    WriteMem(&vt[index], &fn, sizeof(fn));
    return orig;
}

static int IniInt(const char* path, const char* key, int def, const char* comment) {
    char buf[64];
    if (GetPrivateProfileStringA("FSFix", key, "", buf, sizeof buf, path) == 0) {
        char v[32]; sprintf_s(v, "%d", def);
        WritePrivateProfileStringA("FSFix", key, v, path);
        (void)comment;
        return def;
    }
    return atoi(buf);
}

// Diagnosis (FSFIX_STACK=<seconds>): after that many seconds, and again 5 s later, log where the game's main
// thread is: its instruction pointer and the return addresses into the game's code found on its stack.
static DWORD g_mainThreadId;
#include <tlhelp32.h>
static void StackOf(DWORD tid) {
    HANDLE t = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, tid);
    if (!t) { Log("stack: cannot open thread %lu", tid); return; }
    SuspendThread(t);
    CONTEXT c = {}; c.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
    if (GetThreadContext(t, &c)) {
        char line[1500]; int at = sprintf_s(line, "stack: thread %lu%s eip %08lX esp %08lX; game return addresses:", tid, tid == g_mainThreadId ? " (main)" : "", c.Eip, c.Esp);
        MEMORY_BASIC_INFORMATION mbi;
        const DWORD* sp = (const DWORD*)c.Esp; int found = 0;
        for (int i = 0; i < 4000 && found < 40; i++) {
            if ((i & 1023) == 0 && (!VirtualQuery(sp + i, &mbi, sizeof mbi) || mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)))) break;
            if (((UINT_PTR)(sp + i) & 0xFFF) == 0 && (!VirtualQuery(sp + i, &mbi, sizeof mbi) || mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)))) break;
            const DWORD v = sp[i];
            if (v < 0x401010 || v >= 0xF09000) continue;
            const BYTE* r = (const BYTE*)v;
            if (r[-5] == 0xE8 || (r[-6] == 0xFF && r[-5] == 0x15) || (r[-2] == 0xFF && (r[-1] & 0xF8) == 0xD0) || (r[-3] == 0xFF && (r[-2] & 0xC0) == 0x40) || (r[-6] == 0xFF && (r[-5] & 0xC0) == 0x80))
                { at += sprintf_s(line + at, sizeof line - at, " %08lX", v); found++; }
        }
        Log("%s", line);
    } else Log("stack: GetThreadContext failed %lu", GetLastError());
    ResumeThread(t); CloseHandle(t);
}
static DWORD WINAPI StackThread(LPVOID secs) {
    for (int round = 0; round < 2; round++) {
        Sleep(round == 0 ? (DWORD)(UINT_PTR)secs * 1000 : 5000);
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0); THREADENTRY32 te = {sizeof te};
        if (snap != INVALID_HANDLE_VALUE) {
            for (BOOL ok = Thread32First(snap, &te); ok; ok = Thread32Next(snap, &te))
                if (te.th32OwnerProcessID == GetCurrentProcessId() && te.th32ThreadID != GetCurrentThreadId()) StackOf(te.th32ThreadID);
            CloseHandle(snap);
        } else StackOf(g_mainThreadId);
    }
    return 0;
}

// Wine (Winlator on Android, Proton): the game reads its data files with overlapped, unbuffered reads and its
// file thread waits for the read's event. Wine finishes such a read before ReadFile returns "pending", and the
// file thread can look at the result in between (still incomplete) and then never hears about it again, so
// the game hangs on a black screen at start. Signalling the event once more after the read has finished is
// harmless on Windows and lets the game go on under Wine. Installed through the game's import table.
bool g_wine;
static BOOL WINAPI WineReadFile(HANDLE h, LPVOID buf, DWORD n, LPDWORD got, LPOVERLAPPED ov) {
    BOOL r = ReadFile(h, buf, n, got, ov); DWORD e = GetLastError();
    if (g_wine && !r && e == ERROR_IO_PENDING && ov && ov->hEvent && ov->Internal != 0x103) SetEvent(ov->hEvent);
    SetLastError(e); return r;
}
static void WineInstall() {
    HMODULE nt = GetModuleHandleA("ntdll.dll");
    g_wine = nt && GetProcAddress(nt, "wine_get_version");
    if (!g_wine) return;
    DWORD old; VirtualProtect((void*)0xF09208, 4, PAGE_READWRITE, &old); *(void**)0xF09208 = (void*)WineReadFile; VirtualProtect((void*)0xF09208, 4, old, &old);
    Log("wine: running under Wine, file read workaround on");
}

// Diagnosis (FSFIX_IOLOG): the game's file calls, through its import table.
static int g_ioN;
static HANDLE WINAPI IoCreateFileA(LPCSTR n, DWORD acc, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disp, DWORD flags, HANDLE tpl) {
    HANDLE h = CreateFileA(n, acc, share, sa, disp, flags, tpl); DWORD e = GetLastError();
    if (g_ioN++ < 600) Log("io: [%lu] CreateFileA(%s acc %08lX disp %lu flags %08lX) -> %p err %lu", GetCurrentThreadId(), n, acc, disp, flags, h, e);
    SetLastError(e); return h;
}
static HANDLE WINAPI IoCreateFileW(LPCWSTR n, DWORD acc, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disp, DWORD flags, HANDLE tpl) {
    HANDLE h = CreateFileW(n, acc, share, sa, disp, flags, tpl); DWORD e = GetLastError();
    if (g_ioN++ < 600) Log("io: [%lu] CreateFileW(%ls acc %08lX disp %lu flags %08lX) -> %p err %lu", GetCurrentThreadId(), n, acc, disp, flags, h, e);
    SetLastError(e); return h;
}
static BOOL WINAPI IoReadFile(HANDLE h, LPVOID buf, DWORD n, LPDWORD got, LPOVERLAPPED ov) {
    if (ov && g_ioN < 600) Log("io: [%lu] ReadFile(%p, %lu bytes at %08lX%08lX, event %p) ...", GetCurrentThreadId(), h, n, ov->OffsetHigh, ov->Offset, ov->hEvent);
    BOOL r = WineReadFile(h, buf, n, got, ov); DWORD e = GetLastError();
    if (g_ioN++ < 600) Log("io: [%lu] ReadFile(%p, %lu%s) -> %d err %lu got %ld internal %08lX/%lu", GetCurrentThreadId(), h, n, ov ? " overlapped" : "", r, e, got ? (long)*got : -1, ov ? (DWORD)ov->Internal : 0, ov ? (DWORD)ov->InternalHigh : 0);
    SetLastError(e); return r;
}
static BOOL WINAPI IoGetOverlappedResult(HANDLE h, LPOVERLAPPED ov, LPDWORD got, BOOL wait) {
    BOOL r = GetOverlappedResult(h, ov, got, wait); DWORD e = GetLastError();
    static int n; if (n++ < 300) Log("io: [%lu] GetOverlappedResult(%p wait %d) -> %d err %lu got %lu internal %08lX", GetCurrentThreadId(), h, wait, r, e, got ? *got : 0, (DWORD)ov->Internal);
    SetLastError(e); return r;
}
static void IoLogInstall() {
    struct { DWORD at; void* fn; } p[] = { {0xF0905C, IoCreateFileA}, {0xF09264, IoCreateFileW}, {0xF09208, IoReadFile}, {0xF0922C, IoGetOverlappedResult} };
    for (auto& e : p) { DWORD old; VirtualProtect((void*)e.at, 4, PAGE_READWRITE, &old); *(void**)e.at = e.fn; VirtualProtect((void*)e.at, 4, old, &old); }
    Log("io: logging file calls");
}

void LoadConfig() {
    char path[MAX_PATH];
    sprintf_s(path, "%s\\fsfix.ini", g_gameDir);
    g_cfg.icons = IniInt(path, "ButtonIcons", 0, "0 auto, 1 PlayStation, 2 Xbox");
    g_cfg.fpsCap = IniInt(path, "FrameRateCap", 120, "");
    g_cfg.menuCap = IniInt(path, "MenuFrameRateCap", 0, "");
    g_cfg.fastQuit = IniInt(path, "FastQuit", 1, "");
    g_cfg.hideDInputPads = IniInt(path, "HideDirectInputPads", 1, "");
    g_cfg.rumble = IniInt(path, "Vibration", 1, "");
    g_cfg.renderHeight = IniInt(path, "RenderHeight", 0, "");
    g_cfg.hdMovies = IniInt(path, "HDMovies", 1, "");
    g_cfg.hideUplay = IniInt(path, "HideUplay", 1, "");
    g_cfg.offline = IniInt(path, "Offline", 1, "");
    g_cfg.skipLogos = IniInt(path, "SkipLogos", 1, "");
    g_cfg.smoothMenus = IniInt(path, "SmoothMenus", 1, "");
    g_cfg.closeUpFps = 0;    // (experiment only, FSFIX_CLOSEUPFPS: a frame rate limit during kill close-ups; it did not fix the camera)
    g_cfg.closeUpFix = IniInt(path, "CloseUpCameraFix", 1, "");
    g_cfg.vaultFix = IniInt(path, "VaultSoundFix", 1, "");
    { char e[16]; if (GetEnvironmentVariableA("FSFIX_CAMFIX", e, sizeof e)) g_cfg.closeUpFix = atoi(e); }
    { char e[16]; if (GetEnvironmentVariableA("FSFIX_CLOSEUPFPS", e, sizeof e)) g_cfg.closeUpFps = atoi(e); }
    g_cfg.hdMenus = IniInt(path, "SharpMenus", 1, "");
    g_cfg.vsyncLock = IniInt(path, "ScreenLockedPacing", 0, "");   // off unless asked for: not yet seen on a real full screen
    // MusicLevel: 100 = the fix's normal music level, which is twice the original game's (music stood far below the
    // effects). g_cfg.musicBoost is the gain in percent of the original level.
    g_cfg.musicBoost = IniInt(path, "MusicLevel", 100, "") * 2;
    { char e[16]; if (GetEnvironmentVariableA("FSFIX_MUSIC", e, sizeof e)) g_cfg.musicBoost = atoi(e); }
    if (g_cfg.musicBoost < 25) g_cfg.musicBoost = 25; if (g_cfg.musicBoost > 400) g_cfg.musicBoost = 400;
    if (g_test) g_cfg.rumble = 0;
    Log("config: icons=%d fpsCap=%d fastQuit=%d hideDInputPads=%d rumble=%d renderHeight=%d", g_cfg.icons,
        g_cfg.fpsCap, g_cfg.fastQuit, g_cfg.hideDInputPads, g_cfg.rumble, g_cfg.renderHeight);
}

// test runs: the hidden window always counts as focused, and the real mouse cursor is never moved
static HWND WINAPI T_GetForegroundWindow() { return *(HWND*)0x119CE00; }
static BOOL WINAPI T_SetForegroundWindow(HWND) { return TRUE; }
static BOOL WINAPI T_SetCursorPos(int, int) { return TRUE; }
static BOOL WINAPI T_ClipCursor(const RECT*) { return TRUE; }
static void PatchIat(uintptr_t a, void* fn) { WriteMem((void*)a, &fn, 4); }
// offscreen test mode (FSFIX_OFFSCREEN=1): normal desktop and normal D3D9, but the window sits far off-screen,
// has no taskbar button and can never be activated
bool g_offscreen;
static HWND WINAPI T_CreateWindowExW(DWORD ex, LPCWSTR cls, LPCWSTR name, DWORD st, int x, int y, int w, int h, HWND p, HMENU m, HINSTANCE i, LPVOID lp) {
    HWND r = CreateWindowExW(ex | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, cls, name, (st & ~WS_VISIBLE), -20000, -20000, w, h, p, m, i, lp);
    Log("test: offscreen window %p (%dx%d)", r, w, h);
    return r;
}
static BOOL WINAPI T_ShowWindow(HWND w, int) { return ShowWindow(w, SW_SHOWNOACTIVATE); }
static BOOL WINAPI T_SetWindowPos(HWND w, HWND, int, int, int cx, int cy, UINT f) {
    return SetWindowPos(w, HWND_BOTTOM, -20000, -20000, cx, cy, (f & ~SWP_SHOWWINDOW) | SWP_NOACTIVATE | SWP_NOZORDER);
}
static BOOL WINAPI T_True(HWND) { return TRUE; }
static BOOL WINAPI T_Flash(void*) { return TRUE; }

static bool IsKnownExe() {
    auto base = (uint8_t*)GetModuleHandleA(nullptr);
    auto dos = (IMAGE_DOS_HEADER*)base;
    auto nt = (IMAGE_NT_HEADERS*)(base + dos->e_lfanew);
    return nt->FileHeader.TimeDateStamp == 1273966371u && nt->OptionalHeader.ImageBase == 0x400000;
}

static void Init() {
    QueryPerformanceFrequency(&g_freq);
    QueryPerformanceCounter(&g_t0);
    InitializeCriticalSection(&g_logCs);
    GetModuleFileNameA(nullptr, g_gameDir, MAX_PATH);
    if (char* p = strrchr(g_gameDir, '\\')) *p = 0;
    char v[16] = {};
    g_test = GetEnvironmentVariableA("FSFIX_TEST", v, sizeof v) && v[0] == '1';
    char logPath[MAX_PATH];
    if (!GetEnvironmentVariableA("FSFIX_LOG", logPath, MAX_PATH)) sprintf_s(logPath, "%s\\fsfix.log", g_gameDir);
    fopen_s(&g_log, logPath, "w");
    Log("FSFix loaded (test=%d) dir=%s", g_test, g_gameDir);
    SetProcessDPIAware();   // what the "high DPI" compatibility setting did for the old exe path
    LoadConfig();
    if (!IsKnownExe()) {
        Log("unknown game exe: only the controller support is active");
        return;
    }
    extern void Audio_UndoTestMute();
    if (!g_test) Audio_UndoTestMute();
    if (g_test) {
        Test_Init();
        PatchIat(0xF09378, (void*)&T_GetForegroundWindow);
        PatchIat(0xF09360, (void*)&T_GetForegroundWindow);
        PatchIat(0xF093B8, (void*)&T_SetForegroundWindow);
        PatchIat(0xF09374, (void*)&T_SetCursorPos);
        PatchIat(0xF0936C, (void*)&T_ClipCursor);
        char v[8];
        g_offscreen = GetEnvironmentVariableA("FSFIX_OFFSCREEN", v, sizeof v) && v[0] == '1';
        if (g_offscreen) {
            PatchIat(0xF09340, (void*)&T_CreateWindowExW);
            PatchIat(0xF093DC, (void*)&T_ShowWindow);
            PatchIat(0xF09358, (void*)&T_SetWindowPos);
            PatchIat(0xF093B0, (void*)&T_True);
            PatchIat(0xF093BC, (void*)&T_Flash);
        }
    }
    // IAT hooks
    void* p = (void*)&Hook_Direct3DCreate9;
    WriteMem((void*)0xF094F8, &p, 4);
    p = (void*)&Hook_DirectInput8Create;
    WriteMem((void*)0xF0902C, &p, 4);
    extern void Files_Install(); Files_Install();
    WineInstall();
    { char e[16]; if (GetEnvironmentVariableA("FSFIX_IOLOG", e, sizeof e) && atoi(e) > 0) IoLogInstall(); }
    { char e[16]; if (GetEnvironmentVariableA("FSFIX_STACK", e, sizeof e) && atoi(e) > 0) { g_mainThreadId = GetCurrentThreadId(); CreateThread(nullptr, 0, StackThread, (LPVOID)(UINT_PTR)atoi(e), 0, nullptr); } }
    Game_Install(); { extern void Camera_Install(); Camera_Install(); }
    extern void Audio_Install(); Audio_Install();
    Bink_Install();
    extern void Ach_Install(); Ach_Install();
}

BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = h;
        DisableThreadLibraryCalls(h);
        Init();
    }
    return TRUE;
}










