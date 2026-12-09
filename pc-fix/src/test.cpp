// Automated, silent test runs (FSFIX_TEST=1): scripted virtual pad, screenshots, muted audio.
#include "common.h"
#include <d3d9.h>
#include <mmdeviceapi.h>
#include <audiopolicy.h>
#include <endpointvolume.h>
#include <vector>
#include <math.h>
#include <intrin.h>
#include <string>

struct Cmd { double t; std::string op; std::string a; double dur; double x, y; };
static std::vector<Cmd> g_cmds;
static size_t g_next;
static double g_start;
static LARGE_INTEGER g_freq;
static CRITICAL_SECTION g_cs;
static TestPad g_pad;
struct Hold { double until; WORD btn; int stick; int16_t x, y; uint8_t trig; };
static std::vector<Hold> g_holds;
static char g_shotDir[MAX_PATH];
static std::string g_pendingShot;
static bool g_padConnected = true;
static double g_shotEvery, g_nextShot; static int g_shotsLeft, g_shotN;
static double g_smallEvery, g_nextSmall; static int g_smallsLeft, g_smallN;
static long g_frame;

// ---- trace calls into the platform service (achievement candidates) ----
typedef bool(__fastcall* Svc2_t)(void*, void*, int, int);
static Svc2_t g_svcOrig[64];
template <int SLOT> static bool __fastcall SvcHook(void* self, void* edx, int a, int b) {
    static int n; if (n++ < 40) {
        int deref = 0; __try { if (b > 0x10000) deref = *(int*)b; } __except (1) {}
        Log("svc: slot 0x%X(a=%d b=0x%X [*b=%d]) from %p", SLOT * 4, a, b, deref, _ReturnAddress());
    }
    return g_svcOrig[SLOT](self, edx, a, b);
}
template <int SLOT> static void HookSvc(void* obj) { void* o = HookVtbl(obj, SLOT, (void*)&SvcHook<SLOT>); if (o) g_svcOrig[SLOT] = (Svc2_t)o; }

// ---- memory scan for the game's clock / frame time (.data section) ----
static std::vector<uint8_t> g_snap; static double g_snapT;
static const uintptr_t kDataLo = 0x102F000, kDataHi = 0x11B6000;   // .data (RVA 0xC2F000) + image base
static void MemSnap() { g_snap.assign((uint8_t*)kDataLo, (uint8_t*)kDataHi); LARGE_INTEGER t; QueryPerformanceCounter(&t); g_snapT = double(t.QuadPart); }
static void MemDiff(double fps) {
    LARGE_INTEGER t, f; QueryPerformanceCounter(&t); QueryPerformanceFrequency(&f);
    double el = (double(t.QuadPart) - g_snapT) / double(f.QuadPart);
    int n = 0;
    for (uintptr_t a = kDataLo; a + 8 <= kDataHi && n < 200; a += 4) {
        size_t o = a - kDataLo;
        float f0, f1; memcpy(&f0, &g_snap[o], 4); memcpy(&f1, (void*)a, 4);
        if (f0 == f0 && f1 == f1 && fabsf(f0) < 1e7f) {
            double d = double(f1) - double(f0);
            if (d > el * 0.1 && d < el * 10.0) { Log("scan: float  %08X %.4f -> %.4f  rate %.3f", (unsigned)a, f0, f1, d / el); n++; }
            if (fps > 0 && f0 > 0 && f1 > 0 && fabsf(f1 - 1.0f / (float)fps) < 0.03f / (float)fps && fabsf(f0 - 1.0f / (float)fps) < 0.03f / (float)fps)
                { Log("scan: dt?    %08X %.6f (1/fps=%.6f)", (unsigned)a, f1, 1.0 / fps); n++; }
        }
        if ((a & 7) == 0) {
            double d0, d1; memcpy(&d0, &g_snap[o], 8); memcpy(&d1, (void*)a, 8);
            if (d0 == d0 && d1 == d1 && fabs(d0) < 1e9) { double d = d1 - d0; if (d > el * 0.25 && d < el * 4.0) { Log("scan: double %08X %.4f -> %.4f  rate %.3f", (unsigned)a, d0, d1, d / el); n++; } }
        }
    }
    Log("scan: elapsed %.3f s, %d candidates", el, n);
}

static double Now() { LARGE_INTEGER t; QueryPerformanceCounter(&t); return double(t.QuadPart) / double(g_freq.QuadPart); }

// ---- fixed time step (FSFIX_FIXEDSTEP=fps) ----
// The game's clocks (QueryPerformanceCounter, timeGetTime, GetTickCount) advance by exactly 1/fps per presented
// frame, and the test script runs on the same clock. A scripted run then plays out the same way however busy the
// PC is, and the same script can be played at 30, 60 or 120 game frames per second.
static int g_fixedStep;                    // game frames per second of game time (0 = real time)
static volatile LONGLONG g_vCounts;        // game time so far, in performance counter units
static volatile LONGLONG g_vLastPresent;   // real counter at the last present
static volatile LONG g_vTick;              // calls since the last present (keeps the clock strictly rising)
static LONGLONG g_vBase; static DWORD g_vBaseMs;
typedef BOOL(WINAPI* QPC_t)(LARGE_INTEGER*); typedef DWORD(WINAPI* Ms_t)();
static QPC_t oQPC; static Ms_t oTimeGetTime, oGetTickCount;
static LONGLONG VCounts() {
    LONGLONG v = InterlockedCompareExchange64(&g_vCounts, 0, 0);
    LARGE_INTEGER r; QueryPerformanceCounter(&r);      // nothing presented for half a second (a blocking load): follow the real clock
    const LONGLONG idle = r.QuadPart - InterlockedCompareExchange64(&g_vLastPresent, 0, 0) - g_freq.QuadPart / 2;
    return idle > 0 ? v + idle : v;
}
static double VSeconds() { return double(VCounts()) / double(g_freq.QuadPart); }
static BOOL WINAPI hQPC(LARGE_INTEGER* p) {
    if (!p) return FALSE;
    const LONG tick = InterlockedIncrement(&g_vTick), lim = LONG(g_freq.QuadPart / (g_fixedStep > 0 ? g_fixedStep : 120) / 2);
    p->QuadPart = g_vBase + VCounts() + (tick < lim ? tick : lim);
    return TRUE;
}
static DWORD WINAPI hTimeGetTime() { return g_vBaseMs + DWORD(VCounts() * 1000 / g_freq.QuadPart); }
static void VAdvance() {                   // once per presented frame
    LARGE_INTEGER r; QueryPerformanceCounter(&r);
    const LONGLONG idle = r.QuadPart - InterlockedCompareExchange64(&g_vLastPresent, 0, 0) - g_freq.QuadPart / 2;
    // FSFIX_CLOCKDIV=N (experiment): the game clock moves only on every Nth frame, by N frame times
    static int div = -1, phase; if (div < 0) { char e[8]; div = GetEnvironmentVariableA("FSFIX_CLOCKDIV", e, sizeof e) ? atoi(e) : 1; if (div < 1) div = 1; }
    extern int D3D_EffectiveCap(); const int fps = D3D_EffectiveCap() > 0 ? D3D_EffectiveCap() : g_fixedStep;
    const LONGLONG step = (++phase % div == 0) ? g_freq.QuadPart * div / fps : 0;
    InterlockedExchangeAdd64(&g_vCounts, step + (idle > 0 ? idle : 0));
    InterlockedExchange64(&g_vLastPresent, r.QuadPart); InterlockedExchange(&g_vTick, 0);
}
static void VInstall() {
    LARGE_INTEGER r; QueryPerformanceCounter(&r); g_vBase = r.QuadPart; g_vLastPresent = r.QuadPart; g_vBaseMs = GetTickCount();
    void* p = (void*)&hQPC; oQPC = *(QPC_t*)0xF09228; WriteMem((void*)0xF09228, &p, 4);
    p = (void*)&hTimeGetTime; oTimeGetTime = *(Ms_t*)0xF093F4; WriteMem((void*)0xF093F4, &p, 4);
    oGetTickCount = *(Ms_t*)0xF09250; WriteMem((void*)0xF09250, &p, 4);
    Log("test: fixed time step, %d game frames per second of game time", g_fixedStep);
}

static WORD BtnMask(const std::string& s) {
    WORD m = 0;
    size_t p = 0;
    while (p <= s.size()) {
        size_t q = s.find('+', p); if (q == std::string::npos) q = s.size();
        std::string b = s.substr(p, q - p);
        static const struct { const char* n; WORD m; } T[] = {{"UP", 1}, {"DOWN", 2}, {"LEFT", 4}, {"RIGHT", 8}, {"START", 0x10},
            {"BACK", 0x20}, {"LS", 0x40}, {"RS", 0x80}, {"LB", 0x100}, {"RB", 0x200}, {"A", 0x1000}, {"B", 0x2000}, {"X", 0x4000}, {"Y", 0x8000}};
        for (auto& e : T) if (b == e.n) m |= e.m;
        p = q + 1;
    }
    return m;
}

// test runs keep their saves away from the player's: the Ubisoft-replacement DLL saves under LOCALAPPDATA\storage
void* HotPatch(const char* dll, const char* name, void* hook);
typedef HRESULT(WINAPI* SHGetFolderPathA_t)(HWND, int, HANDLE, DWORD, LPSTR);
static SHGetFolderPathA_t oSHGetFolderPathA;
static char g_testLocal[MAX_PATH];
static HRESULT WINAPI hSHGetFolderPathA(HWND w, int csidl, HANDLE t, DWORD f, LPSTR out) {
    if ((csidl & 0xFF) == 0x1C /*CSIDL_LOCAL_APPDATA*/ && out) { strcpy_s(out, MAX_PATH, g_testLocal); return S_OK; }
    return oSHGetFolderPathA(w, csidl, t, f, out);
}

void Test_Init() {
    char testDir[MAX_PATH]; sprintf_s(testDir, "%s\\fsfix_test", g_gameDir);     // test files next to the game unless FSFIX_TESTLOCAL / FSFIX_SHOTS say otherwise
    if (!GetEnvironmentVariableA("FSFIX_TESTLOCAL", g_testLocal, MAX_PATH)) sprintf_s(g_testLocal, "%s\\LocalAppData", testDir);
    CreateDirectoryA(testDir, nullptr); CreateDirectoryA(g_testLocal, nullptr);
    oSHGetFolderPathA = (SHGetFolderPathA_t)HotPatch("shell32.dll", "SHGetFolderPathA", (void*)&hSHGetFolderPathA);
    Log("test: saves go to %s (%s)", g_testLocal, oSHGetFolderPathA ? "redirected" : "REDIRECT FAILED");
    if (!oSHGetFolderPathA && !getenv("FSFIX_TESTNOREDIR")) { Log("test: refusing to run without save redirection"); TerminateProcess(GetCurrentProcess(), 3); }
    QueryPerformanceFrequency(&g_freq);
    InitializeCriticalSection(&g_cs);
    { char e[16]; if (GetEnvironmentVariableA("FSFIX_FIXEDSTEP", e, sizeof e) && atoi(e) > 0) { g_fixedStep = atoi(e); g_cfg.fpsCap = g_fixedStep; VInstall(); } }
    if (!GetEnvironmentVariableA("FSFIX_SHOTS", g_shotDir, MAX_PATH)) sprintf_s(g_shotDir, "%s\\shots", testDir);
    char v[16];
    if (GetEnvironmentVariableA("FSFIX_PAD", v, sizeof v) && v[0] == '0') g_padConnected = false;
    if (GetEnvironmentVariableA("FSFIX_FPSCAP", v, sizeof v)) g_cfg.fpsCap = atoi(v);
    if (GetEnvironmentVariableA("FSFIX_RENDER", v, sizeof v)) g_cfg.renderHeight = atoi(v);
    if (GetEnvironmentVariableA("FSFIX_HD", v, sizeof v)) g_cfg.hdMovies = atoi(v);
    if (GetEnvironmentVariableA("FSFIX_SMOOTH", v, sizeof v)) g_cfg.smoothMenus = atoi(v);
    char path[MAX_PATH];
    if (GetEnvironmentVariableA("FSFIX_SCRIPT", path, MAX_PATH)) {
        FILE* f; fopen_s(&f, path, "r");
        char line[512];
        while (f && fgets(line, sizeof line, f)) {
            Cmd c{}; char op[64] = {}, a[256] = {};
            if (line[0] == '#' || sscanf_s(line, "%lf %63s", &c.t, op, (unsigned)sizeof op) < 2) continue;
            c.op = op;
            if (c.op == "press") { sscanf_s(line, "%*lf %*s %255s %lf", a, (unsigned)sizeof a, &c.dur); }
            else if (c.op == "lstick" || c.op == "rstick") { sscanf_s(line, "%*lf %*s %lf %lf %lf", &c.x, &c.y, &c.dur); }
            else if (c.op == "lt" || c.op == "rt") { sscanf_s(line, "%*lf %*s %lf", &c.dur); }
            else if (c.op == "shots" || c.op == "smalls") { sscanf_s(line, "%*lf %*s %lf %lf", &c.x, &c.y); }
            else { sscanf_s(line, "%*lf %*s %255[^\n]", a, (unsigned)sizeof a); }
            c.a = a;
            g_cmds.push_back(c);
        }
        if (f) fclose(f);
        Log("test: %zu script commands from %s", g_cmds.size(), path);
    }
    CloseHandle(CreateThread(nullptr, 0, [](LPVOID) -> DWORD { Test_MuteThread(); return 0; }, nullptr, 0, nullptr));
}

bool Test_GetPad(TestPad* p) {
    if (!g_padConnected) return false;
    EnterCriticalSection(&g_cs);
    *p = g_pad;
    LeaveCriticalSection(&g_cs);
    return true;
}

static int g_burst, g_burstN, g_burstBase;
static void SaveSmall(IDirect3DDevice9* d, const char* name) {
    IDirect3DSurface9* bb = nullptr;
    extern void* D3D_ShotSource();
    if (auto real = (IDirect3DSurface9*)D3D_ShotSource()) { bb = real; bb->AddRef(); }
    else if (FAILED(d->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb))) return;
    const UINT w = 480, h = 270;
    IDirect3DSurface9 *rt = nullptr, *sys = nullptr;
    if (SUCCEEDED(d->CreateRenderTarget(w, h, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &rt, nullptr)) &&
        SUCCEEDED(d->StretchRect(bb, []() -> const RECT* { static RECT r; static int have = -1; if (have < 0) { char e[64]; have = GetEnvironmentVariableA("FSFIX_BURSTRECT", e, sizeof e) && sscanf_s(e, "%ld,%ld,%ld,%ld", &r.left, &r.top, &r.right, &r.bottom) == 4; if (have) { r.right += r.left; r.bottom += r.top; } } return have ? &r : nullptr; }(), rt, nullptr, D3DTEXF_LINEAR)) &&
        SUCCEEDED(d->CreateOffscreenPlainSurface(w, h, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &sys, nullptr)) &&
        SUCCEEDED(d->GetRenderTargetData(rt, sys))) {
        D3DLOCKED_RECT lr;
        if (SUCCEEDED(sys->LockRect(&lr, nullptr, D3DLOCK_READONLY))) {
            char path[MAX_PATH]; sprintf_s(path, "%s\\%s.raw", g_shotDir, name);
            FILE* f; fopen_s(&f, path, "wb");
            if (f) { for (UINT y = 0; y < h; y++) fwrite((uint8_t*)lr.pBits + y * lr.Pitch, w * 4, 1, f); fclose(f); }
            sys->UnlockRect();
        }
    }
    if (sys) sys->Release(); if (rt) rt->Release(); bb->Release();
}

static void SaveShot(IDirect3DDevice9* d, const std::string& name) {
    IDirect3DSurface9* bb = nullptr;
    extern void* D3D_ShotSource();
    if (auto real = (IDirect3DSurface9*)D3D_ShotSource()) { bb = real; bb->AddRef(); }
    else if (FAILED(d->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb))) return;
    D3DSURFACE_DESC desc; bb->GetDesc(&desc);
    IDirect3DSurface9 *rt = nullptr, *sys = nullptr;
    UINT w = desc.Width, h = desc.Height;
    if (SUCCEEDED(d->CreateRenderTarget(w, h, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &rt, nullptr)) &&
        SUCCEEDED(d->StretchRect(bb, nullptr, rt, nullptr, D3DTEXF_NONE)) &&
        SUCCEEDED(d->CreateOffscreenPlainSurface(w, h, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &sys, nullptr)) &&
        SUCCEEDED(d->GetRenderTargetData(rt, sys))) {
        D3DLOCKED_RECT lr;
        if (SUCCEEDED(sys->LockRect(&lr, nullptr, D3DLOCK_READONLY))) {
            char path[MAX_PATH]; sprintf_s(path, "%s\\%s.bmp", g_shotDir, name.c_str());
            FILE* f; fopen_s(&f, path, "wb");
            if (f) {
                int stride = (w * 3 + 3) & ~3;
                BITMAPFILEHEADER fh = {0x4D42, (DWORD)(54 + stride * h), 0, 0, 54};
                BITMAPINFOHEADER ih = {sizeof ih, (LONG)w, (LONG)h, 1, 24, 0, (DWORD)(stride * h)};
                fwrite(&fh, sizeof fh, 1, f); fwrite(&ih, sizeof ih, 1, f);
                std::vector<uint8_t> row(stride);
                for (int y = (int)h - 1; y >= 0; y--) {
                    auto src = (uint8_t*)lr.pBits + y * lr.Pitch;
                    for (UINT x = 0; x < w; x++) { row[x * 3] = src[x * 4]; row[x * 3 + 1] = src[x * 4 + 1]; row[x * 3 + 2] = src[x * 4 + 2]; }
                    fwrite(row.data(), stride, 1, f);
                }
                fclose(f);
                Log("test: screenshot %s (%ux%u, frame %ld)", path, w, h, g_frame);
            }
            sys->UnlockRect();
        }
    } else Log("test: screenshot %s failed", name.c_str());
    if (sys) sys->Release();
    if (rt) rt->Release();
    bb->Release();
}

static volatile double g_scriptMsNow;
double Test_ScriptMs() { return g_scriptMsNow; }   // the script clock at the last presented frame
// starts a series of small frames from the next frame on (used by the sound hook when the vault sound starts)
static volatile LONG g_burstAsk; static double g_burstAskEvery; static int g_burstAskCount;
void Test_SmallsNow(double everyMs, int count) { g_burstAskEvery = everyMs; g_burstAskCount = count; InterlockedExchange(&g_burstAsk, 1); }
void Test_OnFrame(void* dev) {
    auto d = (IDirect3DDevice9*)dev;
    g_frame++;
    if (g_fixedStep) VAdvance();
    {   // FSFIX_HITCH_MS=N: a stall of N ms about once a second (uneven frame times, as on a busy PC)
        static int hitch = -1; if (hitch < 0) { char e[16]; hitch = GetEnvironmentVariableA("FSFIX_HITCH_MS", e, sizeof e) ? atoi(e) : 0; }
        if (hitch > 0 && g_frame % 113 == 0) Sleep(hitch);
    }
    double t = g_fixedStep ? VSeconds() : Now();
    if (g_start == 0) { g_start = t; Log("test: first frame"); }
    // "sync N": the script clock stops at this command's time until the 3D world has been drawn (more than N
    // indexed draws per frame) for one second, so the commands after a level load do not depend on how long it took
    extern volatile LONG g_lastDrawCount;
    static double s_hold = -1.0; static int s_good; static double s_skew;
    double ms = (t - g_start) * 1000.0 - s_skew;
    if (g_next < g_cmds.size() && g_cmds[g_next].op == "sync" && g_cmds[g_next].t <= ms) {
        Cmd& c = g_cmds[g_next];
        if (s_hold < 0) { s_hold = ms; s_good = 0; Log("test: sync: waiting for the level (more than %s draws)", c.a.c_str()); }
        s_good = g_lastDrawCount > atoi(c.a.c_str()) ? s_good + 1 : 0;
        if (s_good >= 120 || ms - c.t > 90000) { s_skew += ms - c.t; Log("test: sync done after %.0f ms (last frame %ld draws)", ms - c.t, g_lastDrawCount); s_hold = -1; g_next++; ms = c.t; }
        else ms = c.t - 0.001;
    }
    g_scriptMsNow = ms;
    { extern void CamRecFrame(double); CamRecFrame(ms); }
    while (g_next < g_cmds.size() && g_cmds[g_next].op != "sync" && g_cmds[g_next].t <= ms) {
        Cmd& c = g_cmds[g_next++];
        Log("test: @%.0f ms %s %s", ms, c.op.c_str(), c.a.c_str());
        if (c.op == "press") g_holds.push_back({t + c.dur / 1000.0, BtnMask(c.a), 0, 0, 0, 0});
        else if (c.op == "lstick") g_holds.push_back({t + c.dur / 1000.0, 0, 1, (int16_t)(c.x * 32767), (int16_t)(c.y * 32767), 0});
        else if (c.op == "rstick") g_holds.push_back({t + c.dur / 1000.0, 0, 2, (int16_t)(c.x * 32767), (int16_t)(c.y * 32767), 0});
        else if (c.op == "lt") g_holds.push_back({t + c.dur / 1000.0, 0, 3, 0, 0, 255});
        else if (c.op == "rt") g_holds.push_back({t + c.dur / 1000.0, 0, 4, 0, 0, 255});
        else if (c.op == "shot") SaveShot(d, c.a);
        else if (c.op == "shots") { g_shotEvery = c.x / 1000.0; g_shotsLeft = (int)c.y; g_nextShot = t; }
        else if (c.op == "smalls") { g_smallEvery = c.x / 1000.0; g_smallsLeft = (int)c.y; g_nextSmall = t; }   // like shots, but 480x270 raw files (small_NNNN.raw)
        else if (c.op == "close") { Log("test: WM_CLOSE"); PostMessageA(g_gameWnd, WM_CLOSE, 0, 0); }
        else if (c.op == "fpscap") { g_cfg.fpsCap = atoi(c.a.c_str()); if (g_fixedStep && g_cfg.fpsCap > 0) g_fixedStep = g_cfg.fpsCap; }
        else if (c.op == "pad") { g_padConnected = c.a == "1"; }
        else if (c.op == "memsnap") MemSnap();
        else if (c.op == "memdump") { char p[MAX_PATH]; sprintf_s(p, "%s\\%s.data", g_shotDir, c.a.c_str()); FILE* f; fopen_s(&f, p, "wb"); if (f) { fwrite((void*)0x102F000, 1, 0x11B6000 - 0x102F000, f); fclose(f); } Log("test: dumped .data to %s", p); }
        else if (c.op == "flashlog") { extern void Flash_Log(int); Flash_Log(atoi(c.a.c_str())); }
        else if (c.op == "texdump") { extern int g_texDump; g_texDump = atoi(c.a.c_str()); }
        else if (c.op == "rtlog") { extern int g_rtLog; g_rtLog = atoi(c.a.c_str()); Log("rtlog: start"); }
        else if (c.op == "vsclog") { extern int g_vscLog; g_vscLog = atoi(c.a.c_str()); }
        else if (c.op == "camlog") { extern int g_camLog; g_camLog = atoi(c.a.c_str()); }
        else if (c.op == "camrec") { extern int g_camRec; g_camRec = atoi(c.a.c_str()); }
        else if (c.op == "uplog") { extern int g_logUp; g_logUp = atoi(c.a.c_str()); }
        else if (c.op == "draws") { extern int g_logDraws; g_logDraws = atoi(c.a.c_str()); }
        else if (c.op == "burst") { g_burstBase += 1000; g_burst = atoi(c.a.c_str()); g_burstN = 0; }
        else if (c.op == "ach") { extern void Ach_Unlock(int, const char*); Ach_Unlock(atoi(c.a.c_str()), "(test)"); }
        else if (c.op == "svc") { void* o = *(void**)0x11A5034; Log("test: service object %p vtable %p", o, o ? *(void**)o : nullptr); if (o) { HookSvc<14>(o); HookSvc<15>(o); HookSvc<17>(o); HookSvc<18>(o); HookSvc<20>(o); } }
        else if (c.op == "memdiff") MemDiff(g_cfg.fpsCap);
    }
    if (InterlockedExchange(&g_burstAsk, 0)) { g_smallEvery = g_burstAskEvery / 1000.0; g_smallsLeft = g_burstAskCount; g_nextSmall = t; Log("test: small frames from script time %.0f ms, number %d onwards", ms, g_smallN); }
    if (g_smallsLeft > 0 && t >= g_nextSmall) { char n[32]; sprintf_s(n, "small_%04d", g_smallN++); SaveSmall(d, n); g_smallsLeft--; g_nextSmall += g_smallEvery; if (g_nextSmall < t) g_nextSmall = t; }
    if (g_shotsLeft > 0 && t >= g_nextShot) {
        char n[64]; sprintf_s(n, "auto_%03d", g_shotN++);
        SaveShot(d, n);
        g_shotsLeft--; g_nextShot = t + g_shotEvery;
    }
    if (g_burst > 0) { char n[32]; sprintf_s(n, "burst_%04d", g_burstN++ + g_burstBase); SaveSmall(d, n); g_burst--; }
    TestPad p = {};
    for (size_t i = 0; i < g_holds.size();) {
        Hold& h = g_holds[i];
        if (t >= h.until) { g_holds.erase(g_holds.begin() + i); continue; }
        p.buttons |= h.btn;
        if (h.stick == 1) { p.lx = h.x; p.ly = h.y; }
        if (h.stick == 2) { p.rx = h.x; p.ry = h.y; }
        if (h.stick == 3) p.lt = 255;
        if (h.stick == 4) p.rt = 255;
        i++;
    }
    EnterCriticalSection(&g_cs);
    g_pad = p;
    LeaveCriticalSection(&g_cs);
}

// Normal runs: earlier test runs muted this exe's audio session, and Windows remembers that per program.
// Muted + volume 0 is the test signature: turn the sound back on.
void Audio_UndoTestMute() {
    CloseHandle(CreateThread(nullptr, 0, [](LPVOID) -> DWORD {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        IMMDeviceEnumerator* en = nullptr; IMMDevice* dev = nullptr; IAudioSessionManager* mgr = nullptr; ISimpleAudioVolume* vol = nullptr;
        if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&en)) &&
            SUCCEEDED(en->GetDefaultAudioEndpoint(eRender, eConsole, &dev)) &&
            SUCCEEDED(dev->Activate(__uuidof(IAudioSessionManager), CLSCTX_ALL, nullptr, (void**)&mgr)) &&
            SUCCEEDED(mgr->GetSimpleAudioVolume(nullptr, FALSE, &vol))) {
            BOOL mute = FALSE; float v = 1.0f;
            vol->GetMute(&mute); vol->GetMasterVolume(&v);
            if (mute && v < 0.01f) { vol->SetMute(FALSE, nullptr); vol->SetMasterVolume(1.0f, nullptr); Log("audio: sound was muted by a test run, turned back on"); }
            else Log("audio: session volume %.2f%s", v, mute ? " (muted by you)" : "");
        }
        if (vol) vol->Release(); if (mgr) mgr->Release(); if (dev) dev->Release(); if (en) en->Release();
        CoUninitialize();
        return 0;
    }, nullptr, 0, nullptr));
}

// Mutes this process's audio session (XAudio2 and DirectSound both use it) and logs the peak level.
void Test_MuteThread() {
    { char e[8]; if (GetEnvironmentVariableA("FSFIX_NOMUTE", e, sizeof e)) { Log("test: sound left on (FSFIX_NOMUTE)"); return; } }
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IMMDeviceEnumerator* en = nullptr;
    IMMDevice* dev = nullptr;
    IAudioSessionManager* mgr = nullptr;
    ISimpleAudioVolume* vol = nullptr;
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&en)) &&
        SUCCEEDED(en->GetDefaultAudioEndpoint(eRender, eConsole, &dev)) &&
        SUCCEEDED(dev->Activate(__uuidof(IAudioSessionManager), CLSCTX_ALL, nullptr, (void**)&mgr)) &&
        SUCCEEDED(mgr->GetSimpleAudioVolume(nullptr, FALSE, &vol))) {
        for (int i = 0; i < 600; i++) {  // keep it muted (re-applied every 100 ms for the first minute)
            vol->SetMute(TRUE, nullptr);
            vol->SetMasterVolume(0.0f, nullptr);
            if (i == 0) Log("test: audio session muted");
            Sleep(100);
        }
    } else Log("test: could not mute the audio session");
    for (;;) Sleep(100000);
}


















