// Direct3D 9 layer: highest refresh rate in fullscreen, frame cap, render scale, test-run support.
#include "common.h"
#include <mutex>
#include <unordered_set>
#include <d3d9.h>
#include <math.h>
#include <intrin.h>
#include <psapi.h>

typedef IDirect3D9*(WINAPI* Create9_t)(UINT);
typedef HRESULT(STDMETHODCALLTYPE* CreateDevice_t)(IDirect3D9*, UINT, D3DDEVTYPE, HWND, DWORD, D3DPRESENT_PARAMETERS*, IDirect3DDevice9**);
typedef HRESULT(STDMETHODCALLTYPE* GetCaps_t)(IDirect3D9*, UINT, D3DDEVTYPE, D3DCAPS9*);
typedef HRESULT(STDMETHODCALLTYPE* Present_t)(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);
typedef HRESULT(STDMETHODCALLTYPE* Reset_t)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
typedef HRESULT(STDMETHODCALLTYPE* GetBackBuffer_t)(IDirect3DDevice9*, UINT, UINT, D3DBACKBUFFER_TYPE, IDirect3DSurface9**);
typedef HRESULT(STDMETHODCALLTYPE* GetRenderTarget_t)(IDirect3DDevice9*, DWORD, IDirect3DSurface9**);

static CreateDevice_t oCreateDevice;
static GetCaps_t oGetCaps;
static Present_t oPresent;
static Reset_t oReset;
static GetBackBuffer_t oGetBackBuffer;
static GetRenderTarget_t oGetRenderTarget;
HWND g_gameWnd;
static LARGE_INTEGER g_freq;
static IDirect3D9* g_d3d;
static int g_vsyncLock;            // >0: the screen paces the frames (n refreshes each), the timer limiter is off
static bool g_lockFailed;          // the driver refused that interval once: timer from then on
static UINT g_gameInterval;        // what the game asked for
static UINT g_adapter;

// ---------------------------------------------------------------- render scale
// The game renders into our own render target at the chosen resolution (e.g. 2560x1440); at Present it is
// scaled to the real back buffer, which stays at the screen's own resolution and refresh rate. The game is told
// the render size through its registry read (game.cpp), so its menus and HUD are laid out for that size.
UINT g_renderW, g_renderH;           // what the game believes (0 = no scaling)
static UINT g_outW, g_outH;          // real back buffer
static IDirect3DSurface9 *g_rt, *g_rtResolve, *g_realBB;
static D3DMULTISAMPLE_TYPE g_ms;
static DWORD g_msQ;
static D3DFORMAT g_fmt;

void* D3D_ShotSource() { return g_realBB; }
static bool Scaling() { return g_renderW && g_outW && (g_renderW != g_outW || g_renderH != g_outH); }

static void ScaleRelease() {
    if (g_rt) { g_rt->Release(); g_rt = nullptr; }
    if (g_rtResolve) { g_rtResolve->Release(); g_rtResolve = nullptr; }
    if (g_realBB) { g_realBB->Release(); g_realBB = nullptr; }
}

static void ScaleCreate(IDirect3DDevice9* d) {
    if (!Scaling()) return;
    HRESULT hr = d->CreateRenderTarget(g_renderW, g_renderH, g_fmt, g_ms, g_msQ, FALSE, &g_rt, nullptr);
    if (SUCCEEDED(hr) && g_ms != D3DMULTISAMPLE_NONE)
        hr = d->CreateRenderTarget(g_renderW, g_renderH, g_fmt, D3DMULTISAMPLE_NONE, 0, FALSE, &g_rtResolve, nullptr);
    if (SUCCEEDED(hr)) hr = oGetBackBuffer(d, 0, 0, D3DBACKBUFFER_TYPE_MONO, &g_realBB);
    if (FAILED(hr)) { Log("scale: could not create the %ux%u target (0x%08X), scaling off", g_renderW, g_renderH, hr); ScaleRelease(); g_renderW = g_renderH = 0; return; }
    d->SetRenderTarget(0, g_rt);
    D3DVIEWPORT9 vp = {0, 0, g_renderW, g_renderH, 0.0f, 1.0f};
    d->SetViewport(&vp);
    Log("scale: game renders %ux%u, shown at %ux%u", g_renderW, g_renderH, g_outW, g_outH);
}

static HRESULT STDMETHODCALLTYPE hGetBackBuffer(IDirect3DDevice9* d, UINT sc, UINT i, D3DBACKBUFFER_TYPE t, IDirect3DSurface9** out) {
    if (g_rt && sc == 0 && i == 0 && out) { g_rt->AddRef(); *out = g_rt; return D3D_OK; }
    return oGetBackBuffer(d, sc, i, t, out);
}
static HRESULT STDMETHODCALLTYPE hGetRenderTarget(IDirect3DDevice9* d, DWORD i, IDirect3DSurface9** out) {
    HRESULT hr = oGetRenderTarget(d, i, out);
    if (SUCCEEDED(hr) && g_rt && *out == g_realBB) { (*out)->Release(); g_rt->AddRef(); *out = g_rt; }
    return hr;
}

static void ScaleToScreen(IDirect3DDevice9* d) {
    if (!g_rt) return;
    IDirect3DSurface9* src = g_rt;
    if (g_rtResolve) { d->StretchRect(g_rt, nullptr, g_rtResolve, nullptr, D3DTEXF_NONE); src = g_rtResolve; }
    d->StretchRect(src, nullptr, g_realBB, nullptr, D3DTEXF_LINEAR);
}

// ---------------------------------------------------------------- refresh rate
// The game asks for a 60 Hz fullscreen mode, which caps it at 60fps with vsync. Use the highest refresh rate the
// screen offers for that resolution instead (on a 240 Hz screen a 120fps cap shows every frame for 2 refreshes).
static UINT BestRefresh(UINT w, UINT h, D3DFORMAT fmt) {
    UINT best = 0;
    if (!g_d3d) return 0;
    UINT n = g_d3d->GetAdapterModeCount(g_adapter, fmt);
    for (UINT i = 0; i < n; i++) {
        D3DDISPLAYMODE m;
        if (SUCCEEDED(g_d3d->EnumAdapterModes(g_adapter, fmt, i, &m)) && m.Width == w && m.Height == h && m.RefreshRate > best) best = m.RefreshRate;
    }
    return best;
}

// game's parameters -> real ones (pp is changed in place; the caller restores the game's view afterwards)
static void FixPP(D3DPRESENT_PARAMETERS* pp, const char* what) {
    Log("%s: %ux%u fmt=%d ms=%d windowed=%d refresh=%u interval=0x%X swap=%d flags=0x%X", what, pp->BackBufferWidth,
        pp->BackBufferHeight, pp->BackBufferFormat, pp->MultiSampleType, pp->Windowed, pp->FullScreen_RefreshRateInHz,
        pp->PresentationInterval, pp->SwapEffect, pp->Flags);
    g_ms = pp->MultiSampleType; g_msQ = pp->MultiSampleQuality;
    g_fmt = pp->BackBufferFormat == D3DFMT_UNKNOWN ? D3DFMT_X8R8G8B8 : pp->BackBufferFormat;
    g_outW = pp->BackBufferWidth; g_outH = pp->BackBufferHeight;
    if (g_renderW) {  // render scale: the real buffer uses the screen's own size
        D3DDISPLAYMODE dm;
        if (g_d3d && SUCCEEDED(g_d3d->GetAdapterDisplayMode(g_adapter, &dm))) { g_outW = dm.Width; g_outH = dm.Height; }
        if (g_test) { char v[32]; if (GetEnvironmentVariableA("FSFIX_OUTSIZE", v, sizeof v)) sscanf_s(v, "%ux%u", &g_outW, &g_outH); }
        pp->BackBufferWidth = g_outW; pp->BackBufferHeight = g_outH;
    }
    if (!g_test && !pp->Windowed) {
        D3DFORMAT f = g_fmt == D3DFMT_A8R8G8B8 ? D3DFMT_X8R8G8B8 : g_fmt;
        UINT r = BestRefresh(pp->BackBufferWidth, pp->BackBufferHeight, f);
        if (r > pp->FullScreen_RefreshRateInHz) { Log("refresh: %u Hz -> %u Hz", pp->FullScreen_RefreshRateInHz, r); pp->FullScreen_RefreshRateInHz = r; }        // Frame pacing locked to the screen: with vsync on and a refresh rate that is a whole multiple of the
        // frame rate limit (240 Hz and 120 fps), every frame is shown for exactly that many refreshes by the
        // graphics card itself. (A timer-based limiter drifts against the screen's refresh and frames then stay
        // for 1 or 3 refreshes instead of 2 for a while: camera pans judder.)
        g_vsyncLock = 0;
        g_gameInterval = pp->PresentationInterval;
        const UINT hz = pp->FullScreen_RefreshRateInHz; const int cap = g_cfg.fpsCap;
        if (g_cfg.vsyncLock && !g_lockFailed && pp->PresentationInterval != D3DPRESENT_INTERVAL_IMMEDIATE && cap > 0 && hz >= (UINT)cap && hz % cap == 0 && hz / cap <= 4) {
            const UINT n = hz / cap; const UINT flag = n == 1 ? D3DPRESENT_INTERVAL_ONE : n == 2 ? D3DPRESENT_INTERVAL_TWO : n == 3 ? D3DPRESENT_INTERVAL_THREE : D3DPRESENT_INTERVAL_FOUR;
            D3DCAPS9 caps;
            if (g_d3d && SUCCEEDED(g_d3d->GetDeviceCaps(g_adapter, D3DDEVTYPE_HAL, &caps)) && (caps.PresentationIntervals & flag)) {
                pp->PresentationInterval = flag; g_vsyncLock = (int)n;
                Log("pacing: locked to the screen, one frame every %u refreshes of %u Hz", n, hz);
            } else Log("pacing: the graphics driver does not offer a %u-refresh interval, using the timer", n);
        }
    }
    if (g_test) {
        Log("test: fullscreen would use %u Hz", BestRefresh(pp->BackBufferWidth, pp->BackBufferHeight, D3DFMT_X8R8G8B8));
        pp->Windowed = TRUE;
        pp->FullScreen_RefreshRateInHz = 0;
        pp->PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
        if (pp->BackBufferFormat == D3DFMT_UNKNOWN) pp->BackBufferFormat = D3DFMT_X8R8G8B8;
    }
}
static void GameView(D3DPRESENT_PARAMETERS* pp) {
    if (Scaling()) { pp->BackBufferWidth = g_renderW; pp->BackBufferHeight = g_renderH; }
}

// ---------------------------------------------------------------- frame pacing
extern double g_texLockTime, g_texUnlockTime; extern int g_texLocks;
static double Now() { LARGE_INTEGER t; QueryPerformanceCounter(&t); return double(t.QuadPart) / double(g_freq.QuadPart); }

// the frame rate limit in force now: the configured one, or the close-up limit while a kill close-up plays
static int g_closeUpCap;
// Menus without a 3D scene (title and main menu: Flash only, no indexed draws) can run at MenuFrameRateCap: on the
// Odin the 60 fps mode keeps them at 120, where their animations are even (at 60 on the 120 Hz screen they repeat a
// picture now and then). Gameplay stays at FrameRateCap.
int g_menuFrames;          // frames in a row without any indexed draw
int D3D_EffectiveCap() { int cap = g_cfg.fpsCap; if (g_cfg.menuCap > cap && cap > 0 && g_menuFrames >= 3) cap = g_cfg.menuCap; if (g_closeUpCap > 0 && (cap <= 0 || cap > g_closeUpCap)) cap = g_closeUpCap; return cap; }
static void Limit() {
    static double next = 0;
    int cap = D3D_EffectiveCap();
    if (cap <= 0 || (g_vsyncLock && !g_closeUpCap)) return;
    { static int turbo = -1; if (turbo < 0) { char e[8]; turbo = g_test && GetEnvironmentVariableA("FSFIX_TURBO", e, sizeof e) && e[0] == '1'; } if (turbo) return; }   // tests with a fixed game clock: as fast as the PC can
    double period = 1.0 / cap;
    double t = Now();
    if (next == 0 || t - next > 0.1) next = t;  // first frame or long stall: resync
    if (t < next) {
        static HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, 0x2 /*HIGH_RESOLUTION*/, TIMER_ALL_ACCESS);
        double wait = next - t;
        if (wait > 0.0015 && timer) {
            LARGE_INTEGER due; due.QuadPart = -(LONGLONG)((wait - 0.001) * 1e7);
            SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE);
            WaitForSingleObject(timer, 50);
        }
        // The last bit is waited out spinning, for exact frame times. Under Wine (handhelds: heat, battery) the
        // game sleeps instead and takes whatever precision that gives.
        static int wine = -1; if (wine < 0) { HMODULE nt = GetModuleHandleA("ntdll.dll"); wine = nt && GetProcAddress(nt, "wine_get_version") ? 1 : 0; }
        // (PreciseLimiter=1 in fsfix.ini, or FSFIX_SPIN=1: spin there as well. Sleeping lets frames come up to a
        // millisecond or two late, which a 60 fps animation on a 120 Hz screen shows as repeated pictures.)
        static int spin = -1;
        if (spin < 0) { char e[8]; char ini[MAX_PATH]; sprintf_s(ini, "%s/fsfix.ini", g_gameDir); spin = (GetEnvironmentVariableA("FSFIX_SPIN", e, sizeof e) && e[0] == '1') ? 2 : GetPrivateProfileIntA("FSFix", "PreciseLimiter", 0, ini) ? 1 : 0; }
        // From the ini it applies up to 60 fps only: there a late frame costs a whole repeated picture, and the
        // spinning is about a millisecond per frame. At 120 the sleeping timer already gives an even picture.
        const bool spinNow = spin == 2 || (spin == 1 && cap <= 60);
        if (wine && !spinNow) { double left = next - Now(); if (left > 0.0002) Sleep((DWORD)(left * 1000.0 + 0.5)); }
        else while (Now() < next) YieldProcessor();
    }
    next += period;
}

static void Stats() {
    static double t0 = 0, last = 0, worst = 0;
    static int frames = 0, slow = 0;
    double t = Now();
    if (t0 == 0) { t0 = last = t; return; }
    double dt = t - last;
    last = t;
    if (dt > worst) worst = dt;
    if (g_cfg.fpsCap > 0 && dt > 1.5 / g_cfg.fpsCap) slow++;
    frames++;
    if (t - t0 >= 5.0) {
        if (g_texLocks) { Log("test: movie textures: %d locks, lock %.1f ms, unlock %.1f ms (total over 5 s)", g_texLocks, g_texLockTime * 1000, g_texUnlockTime * 1000); g_texLocks = 0; g_texLockTime = g_texUnlockTime = 0; }
        PROCESS_MEMORY_COUNTERS_EX pm = {sizeof pm}; GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&pm, sizeof pm);
        Log("fps: %.1f avg, worst frame %.1f ms, %d of %d frames slower than 1.5x the target, memory %u MB", frames / (t - t0), worst * 1000.0, slow, frames, (unsigned)(pm.PrivateUsage >> 20));
        t0 = t; frames = 0; worst = 0; slow = 0;
    }
}

// ---------------------------------------------------------------- device hooks
void Ach_Draw(IDirect3DDevice9* d, IDirect3DSurface9* target);
void Ach_OnLostDevice();
void Cursor_OnFrame();
void Flash_Install(IDirect3DDevice9* dev); void Flash_OnPresent(); void Flash_OnReset();
// D3D cursor calls (logged: does the game use a Direct3D cursor?)
typedef HRESULT(STDMETHODCALLTYPE* SetCurProp_t)(IDirect3DDevice9*, UINT, UINT, IDirect3DSurface9*);
typedef BOOL(STDMETHODCALLTYPE* ShowCur_t)(IDirect3DDevice9*, BOOL);
static SetCurProp_t oSetCurProp; static ShowCur_t oShowCur;
static HRESULT STDMETHODCALLTYPE hSetCurProp(IDirect3DDevice9* d, UINT x, UINT y, IDirect3DSurface9* s) { static int n; if (n++ < 5) Log("d3d: SetCursorProperties"); return oSetCurProp(d, x, y, s); }
static BOOL STDMETHODCALLTYPE hShowCur(IDirect3DDevice9* d, BOOL b) { static int n; if (n++ < 10) Log("d3d: ShowCursor(%d)", b); return oShowCur(d, b); }
typedef HRESULT(STDMETHODCALLTYPE* DIP_t)(IDirect3DDevice9*, D3DPRIMITIVETYPE, INT, UINT, UINT, UINT, UINT);
static DIP_t oDIP; volatile LONG g_drawCount; volatile LONG g_lastDrawCount;
// Test tool (FSFIX_SKIPCYCLE=1): once the orb sprites appear, one kind of additive sprite draw at a time is left
// out, half a second each, and the kind left out is shown as a row of white squares at the top left.
static int g_scOn = -1; static DWORD g_scT0; static int g_scCat;
static int SkipCat(IDirect3DDevice9* d) {
    DWORD ab = 0, sb = 0, db = 0; d->GetRenderState(D3DRS_ALPHABLENDENABLE, &ab); if (!ab) return 0;
    d->GetRenderState(D3DRS_SRCBLEND, &sb); d->GetRenderState(D3DRS_DESTBLEND, &db); if (db != 2) return 0;
    if (sb == 5) return 6;
    if (sb != 2) return 0;
    IDirect3DBaseTexture9* bt = nullptr; d->GetTexture(0, &bt); if (!bt) return 0;
    int cat = 5;
    if (bt->GetType() == D3DRTYPE_TEXTURE) { D3DSURFACE_DESC x; ((IDirect3DTexture9*)bt)->GetLevelDesc(0, &x); const bool d1 = x.Format == D3DFMT_DXT1;
        if (x.Width == 32 && d1) cat = 1; else if (x.Width == 128 && d1) cat = 2; else if (x.Width == 512) cat = 3; else if (x.Width == 128) cat = 4; }
    bt->Release();
    return cat;
}
// Test tool (FSFIX_DRAWLOG=<ms>): every indexed draw of the first frame after that time, with the buffers and the
// texture it uses.
static int g_dlState; static DWORD g_dlStart = GetTickCount(); static int g_dlN;
static IDirect3DTexture9* g_dlShow[6];   // the orb draw's picture (stage 0) and its stage 3 picture, shown on screen afterwards
static void DrawLogOne(IDirect3DDevice9* d, D3DPRIMITIVETYPE t, INT b, UINT mi, UINT n, UINT s, UINT pc) {
    char line[600]; int at = sprintf_s(line, "draw %d: type %d base %d min %u verts %u start %u prims %u", ++g_dlN, (int)t, b, mi, n, s, pc);
    IDirect3DIndexBuffer9* ib = nullptr; d->GetIndices(&ib);
    if (ib) { D3DINDEXBUFFER_DESC x; ib->GetDesc(&x); at += sprintf_s(line + at, sizeof line - at, " | ib %p %u bytes usage 0x%lX pool %d", ib, x.Size, x.Usage, (int)x.Pool); ib->Release(); }
    IDirect3DVertexBuffer9* vb = nullptr; UINT off = 0, stride = 0; d->GetStreamSource(0, &vb, &off, &stride);
    if (vb) { D3DVERTEXBUFFER_DESC x; vb->GetDesc(&x); at += sprintf_s(line + at, sizeof line - at, " | vb %p %u bytes usage 0x%lX pool %d off %u stride %u", vb, x.Size, x.Usage, (int)x.Pool, off, stride); vb->Release(); }
    IDirect3DBaseTexture9* bt = nullptr; d->GetTexture(0, &bt);
    if (bt) {
        if (bt->GetType() == D3DRTYPE_TEXTURE) { D3DSURFACE_DESC x; ((IDirect3DTexture9*)bt)->GetLevelDesc(0, &x); at += sprintf_s(line + at, sizeof line - at, " | tex %p %ux%u fmt %d usage 0x%lX pool %d levels %lu", bt, x.Width, x.Height, (int)x.Format, x.Usage, (int)x.Pool, bt->GetLevelCount()); }
        else at += sprintf_s(line + at, sizeof line - at, " | tex %p type %d", bt, (int)bt->GetType());
        bt->Release();
    }
    DWORD ab = 0, sb = 0, db = 0, zw = 0; d->GetRenderState(D3DRS_ALPHABLENDENABLE, &ab); d->GetRenderState(D3DRS_SRCBLEND, &sb); d->GetRenderState(D3DRS_DESTBLEND, &db); d->GetRenderState(D3DRS_ZWRITEENABLE, &zw);
    IDirect3DSurface9* rt = nullptr; d->GetRenderTarget(0, &rt); UINT rw = 0, rh = 0; if (rt) { D3DSURFACE_DESC x; rt->GetDesc(&x); rw = x.Width; rh = x.Height; rt->Release(); }
    at += sprintf_s(line + at, sizeof line - at, " | blend %lu src %lu dst %lu zwrite %lu | target %ux%u", ab, sb, db, zw, rw, rh);
    { DWORD cu = 0, zf = 0, zb = 0, sl = 0, cw = 0, ze = 0, st = 0; d->GetRenderState(D3DRS_CULLMODE, &cu); d->GetRenderState(D3DRS_ZFUNC, &zf); d->GetRenderState(D3DRS_DEPTHBIAS, &zb); d->GetRenderState(D3DRS_SLOPESCALEDEPTHBIAS, &sl); d->GetRenderState(D3DRS_COLORWRITEENABLE, &cw); d->GetRenderState(D3DRS_ZENABLE, &ze); d->GetRenderState(D3DRS_STENCILENABLE, &st);
      D3DVIEWPORT9 vp; d->GetViewport(&vp); IDirect3DPixelShader9* ps = nullptr; d->GetPixelShader(&ps); IDirect3DVertexShader9* vs = nullptr; d->GetVertexShader(&vs);
      IDirect3DSurface9* ds = nullptr; d->GetDepthStencilSurface(&ds); D3DSURFACE_DESC dd = {}; if (ds) { ds->GetDesc(&dd); ds->Release(); }
      DWORD f2 = 0, f2m = 0; d->GetSamplerState(2, D3DSAMP_MINFILTER, &f2); d->GetSamplerState(2, D3DSAMP_MAGFILTER, &f2m);
      at += sprintf_s(line + at, sizeof line - at, " | cull %lu zen %lu zfunc %lu bias %g slope %g cw 0x%lX sten %lu vp %lu,%lu %lux%lu z%.2f-%.2f vs %p ps %p ds %ux%u fmt %d s2filt %lu/%lu", cu, ze, zf, *(float*)&zb, *(float*)&sl, cw, st, vp.X, vp.Y, vp.Width, vp.Height, vp.MinZ, vp.MaxZ, vs, ps, dd.Width, dd.Height, (int)dd.Format, f2, f2m);
      if (ps) ps->Release(); if (vs) vs->Release(); }
    if (ab) {
        DWORD mn = 0, mg = 0, mp = 0, bias = 0, mx = 0, au = 0, an = 0, srgb = 0;
        d->GetSamplerState(0, D3DSAMP_MINFILTER, &mn); d->GetSamplerState(0, D3DSAMP_MAGFILTER, &mg); d->GetSamplerState(0, D3DSAMP_MIPFILTER, &mp);
        d->GetSamplerState(0, D3DSAMP_MIPMAPLODBIAS, &bias); d->GetSamplerState(0, D3DSAMP_MAXMIPLEVEL, &mx); d->GetSamplerState(0, D3DSAMP_ADDRESSU, &au); d->GetSamplerState(0, D3DSAMP_MAXANISOTROPY, &an); d->GetSamplerState(0, D3DSAMP_SRGBTEXTURE, &srgb);
        DWORD at_ = 0, ar = 0, af = 0; d->GetRenderState(D3DRS_ALPHATESTENABLE, &at_); d->GetRenderState(D3DRS_ALPHAREF, &ar); d->GetRenderState(D3DRS_ALPHAFUNC, &af);
        at += sprintf_s(line + at, sizeof line - at, " | filt %lu/%lu/%lu bias %g maxmip %lu addr %lu aniso %lu srgb %lu atest %lu/%lu/%lu", mn, mg, mp, *(float*)&bias, mx, au, an, srgb, at_, ar, af);
    }
    Log("%s", line);
    {   // shaders of draws that read the shadow map (stage 2 = 4096 wide): saved once each for disassembly
        IDirect3DBaseTexture9* s2 = nullptr; d->GetTexture(2, &s2);
        if (s2) { if (s2->GetType() == D3DRTYPE_TEXTURE) { D3DSURFACE_DESC x; ((IDirect3DTexture9*)s2)->GetLevelDesc(0, &x);
            if (x.Width == 4096) { static void* seen[40]; static int ns;
                IDirect3DPixelShader9* ps = nullptr; IDirect3DVertexShader9* vs = nullptr; d->GetPixelShader(&ps); d->GetVertexShader(&vs);
                for (int k = 0; k < 2; k++) { IUnknown* sh = k ? (IUnknown*)vs : (IUnknown*)ps; if (!sh) continue; bool have = false; for (int i = 0; i < ns; i++) if (seen[i] == sh) have = true;
                    if (!have && ns < 40) { seen[ns++] = sh; UINT sz = 0; if (k) vs->GetFunction(nullptr, &sz); else ps->GetFunction(nullptr, &sz); BYTE* bb = (BYTE*)malloc(sz ? sz : 4); if (k) vs->GetFunction(bb, &sz); else ps->GetFunction(bb, &sz);
                        char dir[MAX_PATH] = "", fn[MAX_PATH]; GetEnvironmentVariableA("FSFIX_SHOTS", dir, sizeof dir); sprintf_s(fn, "%s/%s_%p.bin", dir, k ? "vs" : "ps", sh);
                        FILE* f = nullptr; fopen_s(&f, fn, "wb"); if (f) { fwrite(bb, 1, sz, f); fclose(f); } free(bb); Log("draw:   shader saved %s (%u bytes) for draw %d", fn, sz, g_dlN); } }
                if (ps) ps->Release(); if (vs) vs->Release(); } }
          s2->Release(); }
    }
    if (ab && db == 2 && !g_dlShow[0] && bt && bt->GetType() == D3DRTYPE_TEXTURE) {
        D3DSURFACE_DESC x; ((IDirect3DTexture9*)bt)->GetLevelDesc(0, &x);
        if (x.Width == 512 && x.Height == 512) {
            g_dlShow[0] = (IDirect3DTexture9*)bt; bt->AddRef();
            for (DWORD st = 1; st <= 2; st++) {       // the render-target pictures this draw reads (stage 1, 2): saved as raw files next to the screenshots
                IDirect3DBaseTexture9* rb = nullptr; d->GetTexture(st, &rb);
                if (rb && rb->GetType() == D3DRTYPE_TEXTURE) {
                    IDirect3DTexture9* rtx = (IDirect3DTexture9*)rb; D3DSURFACE_DESC rd; rtx->GetLevelDesc(0, &rd);
                    IDirect3DSurface9* src = nullptr, *dst = nullptr; rtx->GetSurfaceLevel(0, &src);
                    if (src && SUCCEEDED(d->CreateOffscreenPlainSurface(rd.Width, rd.Height, rd.Format, D3DPOOL_SYSTEMMEM, &dst, nullptr)) && dst) {
                        const HRESULT hr = d->GetRenderTargetData(src, dst); D3DLOCKED_RECT lr;
                        if (SUCCEEDED(hr) && SUCCEEDED(dst->LockRect(&lr, nullptr, D3DLOCK_READONLY))) {
                            char dir[MAX_PATH] = "", fn[MAX_PATH]; GetEnvironmentVariableA("FSFIX_SHOTS", dir, sizeof dir); sprintf_s(fn, "%s/stage%lu_%ux%u_fmt%d.raw", dir, st, rd.Width, rd.Height, (int)rd.Format);
                            FILE* f = nullptr; fopen_s(&f, fn, "wb");
                            if (f) { for (UINT y = 0; y < rd.Height; y++) fwrite((const BYTE*)lr.pBits + y * lr.Pitch, 1, rd.Width * 4, f); fclose(f); }
                            dst->UnlockRect(); Log("draw:   stage %lu target saved to %s", st, fn);
                        } else Log("draw:   stage %lu target could not be read (0x%08lX)", st, hr);
                    }
                    if (dst) dst->Release(); if (src) src->Release();
                }
                if (rb) rb->Release();
            }
            IDirect3DBaseTexture9* b3 = nullptr; d->GetTexture(3, &b3); if (b3 && b3->GetType() == D3DRTYPE_TEXTURE) g_dlShow[1] = (IDirect3DTexture9*)b3; else if (b3) b3->Release();
        }
    }
    if (ab && sb == 2 && db == 2 && bt && bt->GetType() == D3DRTYPE_TEXTURE && SkipCat(d) == 5) {      // additive sprites of the remaining kind: up to four different pictures kept for the on-screen view
        bool have = false; int slot = -1; for (int i = 2; i < 6; i++) { if (g_dlShow[i] == (IDirect3DTexture9*)bt) have = true; else if (!g_dlShow[i] && slot < 0) slot = i; }
        if (!have && slot >= 0) { g_dlShow[slot] = (IDirect3DTexture9*)bt; bt->AddRef(); }
    }
    { static int dumps; if (ab && sb == 2 && db == 2 && dumps < 4) {                 // additive sprites: what the draw is given (layout, first vertices, first indices)
        dumps++;
        IDirect3DVertexDeclaration9* decl = nullptr; d->GetVertexDeclaration(&decl); char ds[400] = ""; int da = 0;
        if (decl) { D3DVERTEXELEMENT9 el[32]; UINT ne = 0; decl->GetDeclaration(el, &ne); for (UINT i = 0; i + 1 < ne && i < 12; i++) da += sprintf_s(ds + da, sizeof ds - da, " s%u@%u:t%u/u%u.%u", el[i].Stream, el[i].Offset, el[i].Type, el[i].Usage, el[i].UsageIndex); decl->Release(); }
        Log("dump: layout%s", ds);
        IDirect3DVertexBuffer9* v0 = nullptr; UINT vo = 0, vs = 0; d->GetStreamSource(0, &v0, &vo, &vs);
        if (v0 && vs && vs <= 64) {
            void* pv = nullptr;
            if (SUCCEEDED(v0->Lock(0, 0, &pv, D3DLOCK_READONLY | D3DLOCK_NOOVERWRITE)) && pv) {
                for (UINT i = 0; i < 8 && i < n; i++) { char hx[300]; int ha = 0; const BYTE* q = (const BYTE*)pv + vo + (b + mi + i) * vs; for (UINT k = 0; k < vs; k += 4) ha += sprintf_s(hx + ha, sizeof hx - ha, " %08X", *(const UINT*)(q + k)); Log("dump: v%u%s", i, hx); }
                v0->Unlock();
            } else Log("dump: vertex buffer could not be read");
        }
        if (v0) v0->Release();
        IDirect3DIndexBuffer9* i0 = nullptr; d->GetIndices(&i0);
        if (i0) { void* pi = nullptr; if (SUCCEEDED(i0->Lock(0, 0, &pi, D3DLOCK_READONLY | D3DLOCK_NOOVERWRITE)) && pi) { char hx[300]; int ha = 0; const WORD* w = (const WORD*)pi + s; for (UINT k = 0; k < 18 && k < pc * 3; k++) ha += sprintf_s(hx + ha, sizeof hx - ha, " %u", w[k]); Log("dump: indices%s", hx); i0->Unlock(); } i0->Release(); }
    } }
    if (ab) for (DWORD st = 1; st < 6; st++) {
        IDirect3DBaseTexture9* b2 = nullptr; d->GetTexture(st, &b2); if (!b2) continue;
        DWORD mn = 0, mg = 0, mp = 0, au = 0; d->GetSamplerState(st, D3DSAMP_MINFILTER, &mn); d->GetSamplerState(st, D3DSAMP_MAGFILTER, &mg); d->GetSamplerState(st, D3DSAMP_MIPFILTER, &mp); d->GetSamplerState(st, D3DSAMP_ADDRESSU, &au);
        if (b2->GetType() == D3DRTYPE_TEXTURE) { D3DSURFACE_DESC x; ((IDirect3DTexture9*)b2)->GetLevelDesc(0, &x); Log("draw:   stage %lu: %ux%u fmt %d usage 0x%lX pool %d levels %lu filt %lu/%lu/%lu addr %lu", st, x.Width, x.Height, (int)x.Format, x.Usage, (int)x.Pool, b2->GetLevelCount(), mn, mg, mp, au); }
        else Log("draw:   stage %lu: type %d filt %lu/%lu/%lu", st, (int)b2->GetType(), mn, mg, mp);
        b2->Release();
    }
    if (ab && bt && bt->GetType() == D3DRTYPE_TEXTURE) {
        static void* seen[64]; static int nseen; bool known = false; for (int i = 0; i < nseen; i++) if (seen[i] == bt) known = true;
        if (!known && nseen < 64) {
            seen[nseen++] = bt; IDirect3DTexture9* tx = (IDirect3DTexture9*)bt; char hs[400]; int ha = sprintf_s(hs, "draw:   tex %p levels:", bt);
            for (DWORD lv = 0; lv < tx->GetLevelCount() && lv < 10; lv++) {
                D3DSURFACE_DESC x; tx->GetLevelDesc(lv, &x); D3DLOCKED_RECT lr;
                const bool dxt = x.Format == D3DFMT_DXT1 || x.Format == D3DFMT_DXT3 || x.Format == D3DFMT_DXT5;
                if (SUCCEEDED(tx->LockRect(lv, &lr, nullptr, D3DLOCK_READONLY))) {
                    const UINT bytes = (dxt ? (x.Height + 3) / 4 : x.Height) * (UINT)lr.Pitch; UINT h = 2166136261u, zeros = 0;
                    for (UINT i = 0; i < bytes; i++) { const BYTE v = ((const BYTE*)lr.pBits)[i]; h = (h ^ v) * 16777619u; if (!v) zeros++; }
                    tx->UnlockRect(lv);
                    ha += sprintf_s(hs + ha, sizeof hs - ha, " %lu:%08X(%u%%zero)", lv, h, bytes ? zeros * 100 / bytes : 0);
                } else ha += sprintf_s(hs + ha, sizeof hs - ha, " %lu:nolock", lv);
            }
            Log("%s", hs);
        }
    }
}
// after the logged frame: the kept pictures drawn onto the screen, every detail level on its own (colour, and the
// transparency as grey beside it), so a screenshot shows what the graphics card really holds
static void DrawLog_Show(IDirect3DDevice9* d) {
    if (g_dlState != 2) return;
    IDirect3DStateBlock9* sb = nullptr; if (FAILED(d->CreateStateBlock(D3DSBT_ALL, &sb)) || !sb) return;
    d->SetVertexShader(nullptr); d->SetPixelShader(nullptr); d->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);
    d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE); d->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE); d->SetRenderState(D3DRS_ZENABLE, FALSE); d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    d->SetRenderState(D3DRS_LIGHTING, FALSE); d->SetRenderState(D3DRS_FOGENABLE, FALSE); d->SetRenderState(D3DRS_STENCILENABLE, FALSE); d->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE); d->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE); d->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
    d->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT); d->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT); d->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_POINT);
    d->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP); d->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP); d->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE); d->SetSamplerState(0, D3DSAMP_MIPMAPLODBIAS, 0);
    d->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE); d->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1); d->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
    d->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE); d->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    for (int k = 0; k < 6; k++) {
        IDirect3DTexture9* t = g_dlShow[k]; if (!t) continue;
        D3DSURFACE_DESC x; t->GetLevelDesc(0, &x);
        d->SetTexture(0, t);
        float px = 8.0f; const float py = k == 0 ? 8.0f : k == 1 ? 560.0f : 8.0f + (k - 2) * 268.0f; if (k >= 2) px = 1100.0f; if (k == 0 && g_dlShow[2]) continue;
        for (DWORD lv = 0; lv < t->GetLevelCount() && lv < 7; lv++) {
            const float w = (float)(x.Width >> lv ? x.Width >> lv : 1), h = (float)(x.Height >> lv ? x.Height >> lv : 1);
            const float mag = k >= 2 ? 96.0f / w : (lv == 0 ? 0.5f : w >= 128 ? 1.0f : 128.0f / w);       // level 0 at half size, small levels blown up to 128
            d->SetSamplerState(0, D3DSAMP_MAXMIPLEVEL, lv);
            d->SetSamplerState(0, D3DSAMP_MIPMAPLODBIAS, *(DWORD*)&(const float&)(float)lv);
            for (int pass = 0; pass < 2; pass++) {
                d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
                d->SetTextureStageState(0, D3DTSS_COLORARG1, pass ? (D3DTA_TEXTURE | D3DTA_ALPHAREPLICATE) : D3DTA_TEXTURE);
                const float x0 = px - 0.5f, y0 = py + (pass ? h * mag + 6 : 0) - 0.5f, x1 = x0 + w * mag, y1 = y0 + h * mag;
                const float v[4][6] = {{x0, y0, 0, 1, 0, 0}, {x1, y0, 0, 1, 1, 0}, {x0, y1, 0, 1, 0, 1}, {x1, y1, 0, 1, 1, 1}};
                d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof v[0]);
            }
            px += w * mag + 8;
        }
    }
    sb->Apply(); sb->Release();
}
// Test tool (FSFIX_CLEARLOG=<ms>): for 8 frames from then, every Clear and, per frame, the shadow-atlas draws per viewport
static int g_clFrames = -1; static int g_clVp[4];
typedef HRESULT(STDMETHODCALLTYPE* Clear_t)(IDirect3DDevice9*, DWORD, const D3DRECT*, DWORD, D3DCOLOR, float, DWORD);
static Clear_t oClear;
static void ClLogTarget(IDirect3DDevice9* d, UINT& w, UINT& h) { w = h = 0; IDirect3DSurface9* rt = nullptr; d->GetRenderTarget(0, &rt); if (rt) { D3DSURFACE_DESC x; rt->GetDesc(&x); w = x.Width; h = x.Height; rt->Release(); } }
// ---- the shadow map cleared in one piece ----
// The game keeps its shadow cascades side by side in one 4096x1024 target and clears them each frame one 1024x1024
// rectangle at a time. On the Odin (DXVK + Turnip) that path now and then leaves a wall triangle drawn as if in deep
// shadow for a frame. Here the first rectangle clear of such a target in a frame clears the whole target (same
// values), and the following rectangle clears of it with the same values are skipped: the picture is the same.
// FSFIX_ATLASCLEAR=0/1; on by default under Wine.
int g_acFrameNo;
static int AtlasClearOn() { static int v = -1; if (v < 0) { char e[8]; extern bool g_wine; v = GetEnvironmentVariableA("FSFIX_ATLASCLEAR", e, sizeof e) ? atoi(e) : 0; (void)g_wine; } return v; }   // experiment, off: did not remove the shadow flickers
static void* g_acTarget; static int g_acFrame = -1; static DWORD g_acFlags, g_acSt; static D3DCOLOR g_acColor; static float g_acZ; static int g_acDone, g_acSkipped;
static bool AtlasClear(IDirect3DDevice9* d, DWORD n, const D3DRECT* r, DWORD fl, D3DCOLOR c, float z, DWORD st, HRESULT& hr, HRESULT(STDMETHODCALLTYPE* real)(IDirect3DDevice9*, DWORD, const D3DRECT*, DWORD, D3DCOLOR, float, DWORD)) {
    if (n != 1 || !r || !AtlasClearOn()) return false;
    IDirect3DSurface9* rt = nullptr; d->GetRenderTarget(0, &rt); if (!rt) return false;
    D3DSURFACE_DESC rd; rt->GetDesc(&rd); rt->Release();
    const LONG rw = r->x2 - r->x1, rh = r->y2 - r->y1;
    if (rw <= 0 || rh <= 0 || (rw == (LONG)rd.Width && rh == (LONG)rd.Height) || rd.Width < 2048) return false;      // only part of a large target
    if (fl & D3DCLEAR_ZBUFFER || fl & D3DCLEAR_STENCIL) {
        IDirect3DSurface9* ds = nullptr; d->GetDepthStencilSurface(&ds); if (!ds) return false;
        D3DSURFACE_DESC dd; ds->GetDesc(&dd); ds->Release(); if (dd.Width != rd.Width || dd.Height != rd.Height) return false;
    }
    for (DWORD i = 1; i < 4; i++) { IDirect3DSurface9* o = nullptr; d->GetRenderTarget(i, &o); if (o) { o->Release(); return false; } }
    if (g_acTarget == (void*)rt && g_acFrame == g_acFrameNo && g_acFlags == fl && g_acColor == c && g_acZ == z && g_acSt == st) { g_acSkipped++; hr = D3D_OK; return true; }
    D3DVIEWPORT9 vp, full = {0, 0, rd.Width, rd.Height, 0.0f, 1.0f}; d->GetViewport(&vp); full.MinZ = vp.MinZ; full.MaxZ = vp.MaxZ;
    DWORD sc = 0; d->GetRenderState(D3DRS_SCISSORTESTENABLE, &sc); if (sc) d->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    d->SetViewport(&full); hr = real(d, 0, nullptr, fl, c, z, st); d->SetViewport(&vp);
    if (sc) d->SetRenderState(D3DRS_SCISSORTESTENABLE, sc);
    g_acTarget = rt; g_acFrame = g_acFrameNo; g_acFlags = fl; g_acColor = c; g_acZ = z; g_acSt = st;
    if (++g_acDone <= 2 || g_acDone % 3000 == 0) Log("d3d: shadow map %ux%u cleared in one piece (%d times, %d part clears skipped)", rd.Width, rd.Height, g_acDone, g_acSkipped);
    return true;
}
static HRESULT STDMETHODCALLTYPE hClear(IDirect3DDevice9* d, DWORD n, const D3DRECT* r, DWORD fl, D3DCOLOR c, float z, DWORD st) {
    { HRESULT hr; if (AtlasClear(d, n, r, fl, c, z, st, hr, oClear)) { if (g_clFrames > 0) Log("clear: (replaced by a whole-target clear or skipped)"); return hr; } }
    if (g_clFrames > 0) { UINT w, h; ClLogTarget(d, w, h); D3DVIEWPORT9 vp; d->GetViewport(&vp);
        Log("clear: target %ux%u flags 0x%lX rects %lu%s color %08lX z %g vp %lu,%lu %lux%lu", w, h, fl, n, n && r ? "" : " (whole viewport)", c, z, vp.X, vp.Y, vp.Width, vp.Height);
        if (n && r) Log("clear:   rect0 %ld,%ld-%ld,%ld", r[0].x1, r[0].y1, r[0].x2, r[0].y2); }
    return oClear(d, n, r, fl, c, z, st);
}
static void ClLogDraw(IDirect3DDevice9* d) {
    UINT w, h; ClLogTarget(d, w, h); if (w != 4096) return;
    D3DVIEWPORT9 vp; d->GetViewport(&vp); g_clVp[(vp.X / 1024) & 3]++;
}
void DrawLog_Frame() {
    { static int want = -2; if (want == -2) { char e[16]; want = GetEnvironmentVariableA("FSFIX_CLEARLOG", e, sizeof e) ? atoi(e) : -1; }
      if (want >= 0) {
        if (g_clFrames > 0) { Log("clear: ---- frame end, atlas draws per cascade %d %d %d %d", g_clVp[0], g_clVp[1], g_clVp[2], g_clVp[3]); memset(g_clVp, 0, sizeof g_clVp); if (--g_clFrames == 0) Log("clear: ---- log done"); }
        else if (g_clFrames < 0 && GetTickCount() - g_dlStart >= (DWORD)want) { g_clFrames = 8; Log("clear: ---- start"); } } }
    static int want = -2; if (want == -2) { char e[16]; want = GetEnvironmentVariableA("FSFIX_DRAWLOG", e, sizeof e) ? atoi(e) : -1; }
    if (want < 0) return;
    if (g_dlState == 1) { g_dlState = 2; Log("draw: ---- end of the logged frame (%d draws)", g_dlN); }
    else if (g_dlState == 0 && GetTickCount() - g_dlStart >= (DWORD)want) { g_dlState = 1; Log("draw: ---- frame start"); }
}
static void SkipCycle_Frame(IDirect3DDevice9* d) {
    if (g_scOn < 0) { char e[8]; g_scOn = GetEnvironmentVariableA("FSFIX_SKIPCYCLE", e, sizeof e) && e[0] == '1'; }
    if (!g_scOn || !g_scT0) return;
    g_scCat = (int)((GetTickCount() - g_scT0) / 500) % 7;
    IDirect3DStateBlock9* sb = nullptr; if (FAILED(d->CreateStateBlock(D3DSBT_ALL, &sb)) || !sb) return;
    d->SetVertexShader(nullptr); d->SetPixelShader(nullptr); d->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE); d->SetTexture(0, nullptr);
    d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE); d->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE); d->SetRenderState(D3DRS_ZENABLE, FALSE); d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE); d->SetRenderState(D3DRS_LIGHTING, FALSE); d->SetRenderState(D3DRS_FOGENABLE, FALSE); d->SetRenderState(D3DRS_STENCILENABLE, FALSE); d->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1); d->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    for (int i = 0; i <= g_scCat; i++) {
        struct V { float x, y, z, w; DWORD c; }; const float x0 = 20.0f + i * 40, y0 = 20.0f; const DWORD c = i == 0 ? 0xFF00FF00 : 0xFFFFFFFF;
        const V v[4] = {{x0, y0, 0, 1, c}, {x0 + 30, y0, 0, 1, c}, {x0, y0 + 30, 0, 1, c}, {x0 + 30, y0 + 30, 0, 1, c}};
        d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof(V));
    }
    sb->Apply(); sb->Release();
}
// experiment (FSFIX_PREPASSZ=<D3DCMPFUNC>): draws into a screen-sized R32F target (the depth pre-pass that the
// ambient occlusion works from) with another depth test
static int PrepassZ() { static int v = -2; if (v == -2) { char e[8]; v = GetEnvironmentVariableA("FSFIX_PREPASSZ", e, sizeof e) ? atoi(e) : 0; } return v; }
static bool IsPrepassTarget(IDirect3DDevice9* d) {
    IDirect3DSurface9* rt = nullptr; d->GetRenderTarget(0, &rt); if (!rt) return false;
    D3DSURFACE_DESC x; rt->GetDesc(&x); rt->Release();
    { static int seen[8], ns; bool k = false; for (int i = 0; i < ns; i++) if (seen[i] == (int)x.Format * 10000 + (int)x.Width) k = true;
      if (!k && ns < 8) { seen[ns++] = (int)x.Format * 10000 + (int)x.Width; Log("d3d: draws into %ux%u format %d", x.Width, x.Height, (int)x.Format); } }
    static int want = -2; if (want == -2) { char e[8]; want = GetEnvironmentVariableA("FSFIX_PREPASSFMT", e, sizeof e) ? atoi(e) : (int)D3DFMT_R32F; }
    return (int)x.Format == want && x.Width >= 640 && x.Width < 4096;
}
static HRESULT STDMETHODCALLTYPE hDIP(IDirect3DDevice9* d, D3DPRIMITIVETYPE t, INT b, UINT mi, UINT n, UINT s, UINT pc) { g_drawCount++; { static int sk = -1; if (sk < 0) { char e[8]; sk = GetEnvironmentVariableA("FSFIX_SKIPATLAS", e, sizeof e) && e[0] == '1'; } if (sk) { UINT w, h; ClLogTarget(d, w, h); if (w == 4096) return D3D_OK; } } if (g_clFrames > 0) ClLogDraw(d); if (g_scOn == 1) { const int c = SkipCat(d); if (c == 1 && !g_scT0 && GetTickCount() - g_dlStart > 20000) g_scT0 = GetTickCount(); if (c && c == g_scCat && g_scT0) return D3D_OK; } if (g_dlState == 1) DrawLogOne(d, t, b, mi, n, s, pc); extern int g_rtLog; if (g_rtLog > 0) { extern void RtLogDraw(); RtLogDraw(); } if (PrepassZ() && IsPrepassTarget(d)) { DWORD z = 0; d->GetRenderState(D3DRS_ZFUNC, &z); d->SetRenderState(D3DRS_ZFUNC, PrepassZ()); const HRESULT hr = oDIP(d, t, b, mi, n, s, pc); d->SetRenderState(D3DRS_ZFUNC, z); static int k; if (!k++) Log("d3d: experiment, pre-pass depth test %d", PrepassZ()); return hr; } return oDIP(d, t, b, mi, n, s, pc); }
int g_logDraws;
typedef HRESULT(STDMETHODCALLTYPE* DP_t)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT);
typedef HRESULT(STDMETHODCALLTYPE* DPUP_t)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, const void*, UINT);
typedef HRESULT(STDMETHODCALLTYPE* DIPUP_t)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT, UINT, const void*, D3DFORMAT, const void*, UINT);
static DP_t oDP; static DPUP_t oDPUP; static DIPUP_t oDIPUP; volatile LONG g_drawOther;
static void LogDraw(IDirect3DDevice9* d, const char* kind, D3DPRIMITIVETYPE t, UINT n, const void* p, UINT st); extern int g_logUp;
typedef HRESULT(STDMETHODCALLTYPE* VbLock_t)(IDirect3DVertexBuffer9*, UINT, UINT, void**, DWORD);
static VbLock_t oVbLockDbg; static IDirect3DVertexBuffer9* g_dbgVb; static int g_dbgLocks;
static HRESULT STDMETHODCALLTYPE hVbLockDbg(IDirect3DVertexBuffer9* vb, UINT off, UINT size, void** pp, DWORD fl) {
    HRESULT hr = oVbLockDbg(vb, off, size, pp, fl);
    if (vb == g_dbgVb && g_dbgLocks < 40) { g_dbgLocks++; Log("up: VB lock offset %u size %u flags 0x%X -> %p", off, size, fl, pp ? *pp : nullptr); }
    return hr;
}
static void LogDraw(IDirect3DDevice9* d, const char* kind, D3DPRIMITIVETYPE t, UINT n, const void* p, UINT st);
static HRESULT STDMETHODCALLTYPE hDP(IDirect3DDevice9* d, D3DPRIMITIVETYPE t, UINT s, UINT n) { g_drawOther++; { extern int g_rtLog; if (g_rtLog > 0) { extern void RtLogDraw(); RtLogDraw(); } } if (g_logUp > 0) { g_logUp--; LogDraw(d, "DP", t, n, nullptr, s); } return oDP(d, t, s, n); }
int g_logUp;
static void LogDraw(IDirect3DDevice9* d, const char* kind, D3DPRIMITIVETYPE t, UINT n, const void* p, UINT st) {
    DWORD fvf = 0; d->GetFVF(&fvf);
    IDirect3DVertexDeclaration9* decl = nullptr; d->GetVertexDeclaration(&decl);
    char ds[256] = ""; 
    if (decl) { D3DVERTEXELEMENT9 el[32]; UINT ne = 0; decl->GetDeclaration(el, &ne); for (UINT i = 0; i + 1 < ne && i < 8; i++) { char b[32]; sprintf_s(b, " s%u@%u:t%u/u%u.%u", el[i].Stream, el[i].Offset, el[i].Type, el[i].Usage, el[i].UsageIndex); strcat_s(ds, b); } decl->Release(); }
    IDirect3DBaseTexture9* tex = nullptr; d->GetTexture(0, &tex); if (tex) tex->Release();
    IDirect3DPixelShader9* ps = nullptr; d->GetPixelShader(&ps); if (ps) ps->Release();
    IDirect3DVertexShader9* vs = nullptr; d->GetVertexShader(&vs); if (vs) vs->Release();
    float c[8] = {}; d->GetPixelShaderConstantF(0, c, 2);
    char vsx[256] = "";
    if (p) { const float* f = (const float*)p; UINT w = st / 4; for (UINT v = 0; v < 2; v++) { strcat_s(vsx, " |"); for (UINT k = 0; k < w && k < 7; k++) { char b[24]; if (k == 3 && st == 24) sprintf_s(b, " %08X", ((const DWORD*)p)[v * w + k]); else sprintf_s(b, " %.2f", f[v * w + k]); strcat_s(vsx, b); } } }
    if (!p) {
        IDirect3DVertexBuffer9* vb = nullptr; UINT off = 0, str = 0; d->GetStreamSource(0, &vb, &off, &str);
        if (vb) {
            D3DVERTEXBUFFER_DESC vd; vb->GetDesc(&vd);
            float c8[32]; d->GetPixelShaderConstantF(0, c8, 8); float v8[16]; d->GetVertexShaderConstantF(0, v8, 4);
            Log("up:   stream vb %p offset %u stride %u (size %u usage 0x%X pool %d) psc2-7: %.2f %.2f %.2f %.2f | %.2f %.2f %.2f %.2f | %.2f %.2f %.2f %.2f | %.2f %.2f %.2f %.2f", vb, off, str, vd.Size, vd.Usage, vd.Pool,
                c8[8], c8[9], c8[10], c8[11], c8[12], c8[13], c8[14], c8[15], c8[16], c8[17], c8[18], c8[19], c8[20], c8[21], c8[22], c8[23]);
            if (!g_dbgVb && str == 24) { g_dbgVb = vb; void* o = HookVtbl(vb, 11, (void*)&hVbLockDbg); if (o) oVbLockDbg = (VbLock_t)o; }
            vb->Release();
        }
    }
    Log("up: %s prim %d count %u stride %u fvf 0x%X decl[%s] tex %p ps %p vs %p c0 %.2f %.2f %.2f %.2f c1 %.2f %.2f %.2f %.2f%s", kind, t, n, st, fvf, ds, tex, ps, vs, c[0], c[1], c[2], c[3], c[4], c[5], c[6], c[7], vsx);
}
static HRESULT STDMETHODCALLTYPE hDPUP(IDirect3DDevice9* d, D3DPRIMITIVETYPE t, UINT n, const void* p, UINT st) { g_drawOther++; if (g_logUp > 0) { g_logUp--; LogDraw(d, "DPUP", t, n, p, st); } return oDPUP(d, t, n, p, st); }
static HRESULT STDMETHODCALLTYPE hDIPUP(IDirect3DDevice9* d, D3DPRIMITIVETYPE t, UINT a, UINT b, UINT c, const void* i, D3DFORMAT f, const void* v, UINT s) { g_drawOther++; if (g_logUp > 0) { g_logUp--; Log("up: DIPUP minIdx %u numVerts %u primCount %u idxFmt %d", a, b, c, f); LogDraw(d, "DIPUP", t, b, v, s); } return oDIPUP(d, t, a, b, c, i, f, v, s); }
static HRESULT STDMETHODCALLTYPE hPresent(IDirect3DDevice9* d, const RECT* a, const RECT* b, HWND w, const RGNDATA* r) {
    { extern int g_rtLog; if (g_rtLog > 0) { Log("rtlog: ---- present"); g_rtLog--; } }
    { extern int g_acFrameNo; g_acFrameNo++; extern void Ib_Frame(); Ib_Frame(); extern void TexLog_Frame(); TexLog_Frame(); SkipCycle_Frame(d); DrawLog_Show(d); extern void DrawLog_Frame(); DrawLog_Frame(); extern void TexWatch_Frame(); TexWatch_Frame(); }
    ScaleToScreen(d);
    Cursor_OnFrame();
    if (g_logDraws > 0) { g_logDraws--; Log("frame: %ld indexed + %ld other draws, present from %p", g_drawCount, g_drawOther, _ReturnAddress()); }
    { extern volatile LONG g_lastDrawCount; g_lastDrawCount = g_drawCount; extern int g_menuFrames; if (g_drawCount == 0) { if (++g_menuFrames == 3) Log("pacing: menu only, %d fps", D3D_EffectiveCap()); } else { if (g_menuFrames >= 3) Log("pacing: 3D scene, %d fps", g_cfg.fpsCap); g_menuFrames = 0; } }
    g_drawCount = 0; g_drawOther = 0;
    {
        IDirect3DSurface9* bb = g_realBB;
        if (bb) bb->AddRef(); else if (FAILED(oGetBackBuffer(d, 0, 0, D3DBACKBUFFER_TYPE_MONO, &bb))) bb = nullptr;
        if (bb) { Ach_Draw(d, bb); bb->Release(); }
    }
    if (g_test) { extern void CamLogFrame(); CamLogFrame(); Test_OnFrame(d); }
    { extern int Camera_OnFrame(); g_closeUpCap = Camera_OnFrame(); }
    Limit();
    HRESULT hr = oPresent(d, a, b, w, r);
    Flash_OnPresent();
    { extern void Audio_LogTick(); Audio_LogTick(); extern void Audio_TestTick(); Audio_TestTick(); }
    Stats();
    return hr;
}

static HRESULT STDMETHODCALLTYPE hReset(IDirect3DDevice9* d, D3DPRESENT_PARAMETERS* pp) {
    ScaleRelease();
    Ach_OnLostDevice();
    Flash_OnReset();
    FixPP(pp, "Reset");
    HRESULT hr = oReset(d, pp);
    if (FAILED(hr) && g_vsyncLock) {
        Log("pacing: screen lock refused (0x%08X), using the timer", hr);
        g_lockFailed = true; g_vsyncLock = 0; pp->PresentationInterval = g_gameInterval;
        hr = oReset(d, pp);
    }
    if (g_vsyncLock) pp->PresentationInterval = g_gameInterval;
    Log("Reset -> 0x%08X", hr);
    if (SUCCEEDED(hr)) ScaleCreate(d);
    GameView(pp);
    { extern void Flash_SetUnit(float); Flash_SetUnit(pp->BackBufferHeight / 720.0f); }
    return hr;
}

static HRESULT STDMETHODCALLTYPE hGetCaps(IDirect3D9* s, UINT a, D3DDEVTYPE t, D3DCAPS9* c) {
    HRESULT hr = oGetCaps(s, a, t, c);
    static int n;
    if (n++ < 2) Log("GetDeviceCaps(%u,%d) -> 0x%08X", a, t, hr);
    return hr;
}

// ---- test only: time spent locking/unlocking the movie textures ----
typedef HRESULT(STDMETHODCALLTYPE* TexLock_t)(IDirect3DTexture9*, UINT, D3DLOCKED_RECT*, const RECT*, DWORD);
typedef HRESULT(STDMETHODCALLTYPE* TexUnlock_t)(IDirect3DTexture9*, UINT);
static TexLock_t oTexLock; static TexUnlock_t oTexUnlock;
static IDirect3DTexture9* g_movTex[16]; static int g_movTexN;
double g_texLockTime, g_texUnlockTime; int g_texLocks;
static bool IsMovTex(IDirect3DTexture9* t) { for (int i = 0; i < g_movTexN; i++) if (g_movTex[i] == t) return true; return false; }
static HRESULT STDMETHODCALLTYPE hTexLock(IDirect3DTexture9* t, UINT l, D3DLOCKED_RECT* r, const RECT* rc, DWORD f) {
    if (!IsMovTex(t)) return oTexLock(t, l, r, rc, f);
    double a = Now(); HRESULT hr = oTexLock(t, l, r, rc, f); g_texLockTime += Now() - a; g_texLocks++; return hr;
}
static HRESULT STDMETHODCALLTYPE hTexUnlock(IDirect3DTexture9* t, UINT l) {
    if (!IsMovTex(t)) return oTexUnlock(t, l);
    double a = Now(); HRESULT hr = oTexUnlock(t, l); g_texUnlockTime += Now() - a; return hr;
}

// ---- test only: D3D9Ex has no managed pool, so managed resources become dynamic default-pool ones ----
typedef HRESULT(STDMETHODCALLTYPE* CreateTex_t)(IDirect3DDevice9*, UINT, UINT, UINT, DWORD, D3DFORMAT, D3DPOOL, IDirect3DTexture9**, HANDLE*);
typedef HRESULT(STDMETHODCALLTYPE* CreateVol_t)(IDirect3DDevice9*, UINT, UINT, UINT, UINT, DWORD, D3DFORMAT, D3DPOOL, IDirect3DVolumeTexture9**, HANDLE*);
typedef HRESULT(STDMETHODCALLTYPE* CreateCube_t)(IDirect3DDevice9*, UINT, UINT, DWORD, D3DFORMAT, D3DPOOL, IDirect3DCubeTexture9**, HANDLE*);
typedef HRESULT(STDMETHODCALLTYPE* CreateVB_t)(IDirect3DDevice9*, UINT, DWORD, DWORD, D3DPOOL, IDirect3DVertexBuffer9**, HANDLE*);
typedef HRESULT(STDMETHODCALLTYPE* CreateIB_t)(IDirect3DDevice9*, UINT, DWORD, D3DFORMAT, D3DPOOL, IDirect3DIndexBuffer9**, HANDLE*);
// Textures the game asked for as managed and that FixPool moved to the default pool (the 9Ex path on Android):
// the sharp menu pictures / Odin button swap (flash.cpp) only looks at managed textures, so it asks here too.
static std::mutex g_movedMx; static std::unordered_set<void*> g_moved;
static void Tex_MarkMoved(void* t) { std::lock_guard<std::mutex> l(g_movedMx); g_moved.insert(t); }
bool Tex_WasManaged(void* t) { std::lock_guard<std::mutex> l(g_movedMx); return g_moved.count(t) != 0; }
static CreateTex_t oCreateTex; static CreateVol_t oCreateVol; static CreateCube_t oCreateCube; static CreateVB_t oCreateVB; static CreateIB_t oCreateIB;
// Which kinds of resources are moved out of the managed pool: 1 textures, 2 volume textures, 4 cube textures,
// 8 vertex buffers, 16 index buffers; 32 = textures are not marked dynamic, 64 = buffers are not marked dynamic. (FSFIX_POOLMASK, for experiments.)
static int PoolMask() { static int v = -1; if (v < 0) { char e[16]; v = GetEnvironmentVariableA("FSFIX_POOLMASK", e, sizeof e) ? atoi(e) : 31; Log("d3d: pool mask %d", v); } return v; }   // (63, textures not dynamic, breaks the health orbs on the Odin)
static void FixPool(D3DPOOL& p, DWORD& u, int kind = 0) {
    if (kind && !(PoolMask() & kind)) return;
    if ((kind == 8 || kind == 16) && (PoolMask() & 128) && !(u & D3DUSAGE_WRITEONLY)) return;   // 128: buffers the game may read back stay managed
    if (p == D3DPOOL_MANAGED) { p = D3DPOOL_DEFAULT; if (!(u & D3DUSAGE_RENDERTARGET) && !(u & D3DUSAGE_DEPTHSTENCIL) && !(kind == 1 && (PoolMask() & 32)) && !((kind == 8 || kind == 16) && (PoolMask() & 64))) u |= D3DUSAGE_DYNAMIC; }
}
// test tool: the vertex shader constants the game sets (script op "vsclog N" = log the next N calls), and a
// per-frame camera record (script op "camlog N": for N frames, the 4x4 blocks set most often per frame)
int g_vscLog, g_camLog;
typedef HRESULT(STDMETHODCALLTYPE* SetVSC_t)(IDirect3DDevice9*, UINT, const float*, UINT);
static SetVSC_t oSetVSC;
struct VscStat { UINT reg, n; int sets; float first[16]; float last[16]; };
static VscStat g_vscStat[64]; static int g_vscStatN;
static void CamFeed(UINT reg, const float* v, UINT n);
static HRESULT STDMETHODCALLTYPE hSetVSC(IDirect3DDevice9* d, UINT reg, const float* v, UINT n) {
    if (g_vscLog > 0 && v) {
        g_vscLog--;
        char line[700]; int at = sprintf_s(line, "vsc: c%u x%u (from %p):", reg, n, _ReturnAddress());
        for (UINT i = 0; i < n * 4 && i < 16 && at < 640; i++) at += sprintf_s(line + at, sizeof line - at, " %.4g", v[i]);
        Log("%s", line);
    }
    if (v) CamFeed(reg, v, n);
    if (g_camLog > 0 && v && n >= 3) {
        VscStat* st = nullptr;
        for (int i = 0; i < g_vscStatN; i++) if (g_vscStat[i].reg == reg && g_vscStat[i].n == n) { st = &g_vscStat[i]; break; }
        if (!st && g_vscStatN < 64) { st = &g_vscStat[g_vscStatN++]; st->reg = reg; st->n = n; st->sets = 0; memcpy(st->first, v, sizeof(float) * (n > 4 ? 16 : n * 4)); }
        if (st) { st->sets++; memcpy(st->last, v, sizeof(float) * (n > 4 ? 16 : n * 4)); }
    }
    return oSetVSC(d, reg, v, n);
}
// camera record (script op "camrec N"): one line per frame with the camera's position, view direction and zoom,
// worked out from the first world matrix (c8, a pure translation) and world-view-projection matrix (c0) of the frame
int g_camRec; static bool g_camHave; static float g_camWorld[12]; static bool g_camWorldOk; static float g_camPos[3], g_camFwd[3], g_camZoom;
bool Cam_Get(float* pos, float* fwd, float* zoom) { if (!g_camHave) return false; memcpy(pos, g_camPos, 12); memcpy(fwd, g_camFwd, 12); *zoom = g_camZoom; return true; }
// moving rigid objects near the camera (the fighters' weapons and gear): how many have their origin inside the
// picture and how many outside it, as a measure of "are the fighters in the shot"
#include <unordered_set>
static std::unordered_set<uint64_t> g_objHist[8]; static int g_objHistAt; static int g_objOn, g_objOff; static float g_objWorld[12]; static bool g_objWorldSet;
static uint64_t ObjKey(const float* w) { return (uint64_t(uint32_t(int(w[3] * 500.0f))) << 42) ^ (uint64_t(uint32_t(int(w[7] * 500.0f))) << 21) ^ uint64_t(uint32_t(int(w[11] * 500.0f))); }
static void ObjFeed(UINT reg, const float* v, UINT n) {
    if (reg == 8 && n == 3) { memcpy(g_objWorld, v, 48); g_objWorldSet = true; return; }
    if (reg != 0 || n != 4 || !g_objWorldSet) return;
    g_objWorldSet = false;
    const uint64_t key = ObjKey(g_objWorld);
    const bool seen = !g_objHist[g_objHistAt].insert(key).second;
    if (seen) return;                                              // one count per object and frame
    const float w = v[15];
    if (!(w > 0.3f && w < 12.0f)) return;                          // within 12 units in front of the camera
    if (g_objHist[(g_objHistAt + 2) & 7].count(key)) return;       // was at the same place 6 frames ago: not moving
    const float x = v[3] / w, y = v[7] / w;
    if (fabsf(x) < 1.0f && fabsf(y) < 1.0f) g_objOn++; else if (fabsf(x) < 4.0f && fabsf(y) < 4.0f) g_objOff++;
}
static void ObjFrame() { g_objHistAt = (g_objHistAt + 1) & 7; g_objHist[g_objHistAt].clear(); g_objOn = g_objOff = 0; }
static void CamFeed(UINT reg, const float* v, UINT n) {
    if (g_camRec > 0) ObjFeed(reg, v, n);
    if (g_camHave) return;
    if (reg == 8 && n == 3) { memcpy(g_camWorld, v, 48); g_camWorldOk = v[0] == 1.0f && v[1] == 0.0f && v[2] == 0.0f && v[5] == 1.0f && v[10] == 1.0f && v[4] == 0.0f && v[6] == 0.0f && v[8] == 0.0f && v[9] == 0.0f; return; }
    if (reg != 0 || n != 4 || !g_camWorldOk) return;
    const double T[3] = {g_camWorld[3], g_camWorld[7], g_camWorld[11]};
    double R[3][3], t[3]; const int rows[3] = {0, 1, 3};
    for (int i = 0; i < 3; i++) { const float* r = v + rows[i] * 4; for (int j = 0; j < 3; j++) R[i][j] = r[j]; t[i] = r[3] - (r[0] * T[0] + r[1] * T[1] + r[2] * T[2]); }
    const double det = R[0][0] * (R[1][1] * R[2][2] - R[1][2] * R[2][1]) - R[0][1] * (R[1][0] * R[2][2] - R[1][2] * R[2][0]) + R[0][2] * (R[1][0] * R[2][1] - R[1][1] * R[2][0]);
    if (fabs(det) < 1e-9) return;
    double b[3] = {-t[0], -t[1], -t[2]}, c[3];
    c[0] = (b[0] * (R[1][1] * R[2][2] - R[1][2] * R[2][1]) - R[0][1] * (b[1] * R[2][2] - R[1][2] * b[2]) + R[0][2] * (b[1] * R[2][1] - R[1][1] * b[2])) / det;
    c[1] = (R[0][0] * (b[1] * R[2][2] - R[1][2] * b[2]) - b[0] * (R[1][0] * R[2][2] - R[1][2] * R[2][0]) + R[0][2] * (R[1][0] * b[2] - b[1] * R[2][0])) / det;
    c[2] = (R[0][0] * (R[1][1] * b[2] - b[1] * R[2][1]) - R[0][1] * (R[1][0] * b[2] - b[1] * R[2][0]) + b[0] * (R[1][0] * R[2][1] - R[1][1] * R[2][0])) / det;
    const double fl = sqrt(R[2][0] * R[2][0] + R[2][1] * R[2][1] + R[2][2] * R[2][2]);
    if (fl < 1e-6) return;
    for (int j = 0; j < 3; j++) { g_camPos[j] = (float)c[j]; g_camFwd[j] = (float)(R[2][j] / fl); }
    g_camZoom = (float)(sqrt(R[1][0] * R[1][0] + R[1][1] * R[1][1] + R[1][2] * R[1][2]) / fl);   // 1 / tan(half the vertical angle of view)
    g_camHave = true;
}
void CamRecFrame(double scriptMs) {
    if (g_camRec > 0) { g_camRec--; if (g_camHave) { extern bool Camera_InCloseUp(); Log("camrec: t %.1f pos %.3f %.3f %.3f dir %.4f %.4f %.4f zoom %.3f objs %d %d cu %d", scriptMs, g_camPos[0], g_camPos[1], g_camPos[2], g_camFwd[0], g_camFwd[1], g_camFwd[2], g_camZoom, g_objOn, g_objOff, Camera_InCloseUp() ? 1 : 0); } else Log("camrec: t %.1f none", scriptMs); }
    g_camHave = false; g_camWorldOk = false; ObjFrame();
}
void CamLogFrame() {
    if (g_camLog <= 0) return;
    g_camLog--;
    for (int i = 0; i < g_vscStatN; i++) {
        VscStat& st = g_vscStat[i]; const UINT k = st.n > 4 ? 16 : st.n * 4;
        char line[600]; int at = sprintf_s(line, "cam: c%u x%u sets %d first", st.reg, st.n, st.sets);
        for (UINT j = 0; j < k && at < 560; j++) at += sprintf_s(line + at, sizeof line - at, " %.5g", st.first[j]);
        Log("%s", line);
    }
    g_vscStatN = 0;
}
// test tool: which surfaces a frame is drawn into (script op "rtlog N")
int g_rtLog; static int g_rtDraws; static UINT g_rtW, g_rtH; static D3DFORMAT g_rtF;
typedef HRESULT(STDMETHODCALLTYPE* SetRT_t)(IDirect3DDevice9*, DWORD, IDirect3DSurface9*);
static SetRT_t oSetRT;
void RtLogDraw() { if (g_rtLog > 0) g_rtDraws++; }
static HRESULT STDMETHODCALLTYPE hSetRT(IDirect3DDevice9* d, DWORD i, IDirect3DSurface9* sf) {
    if (g_rtLog > 0 && i == 0) {
        if (g_rtW) Log("rtlog:   %d draws into %ux%u format %d", g_rtDraws, g_rtW, g_rtH, g_rtF);
        D3DSURFACE_DESC sd = {}; if (sf) sf->GetDesc(&sd); g_rtW = sd.Width; g_rtH = sd.Height; g_rtF = sd.Format; g_rtDraws = 0;
        Log("rtlog: target %p %ux%u format %d ms %d usage 0x%X (from %p)", sf, sd.Width, sd.Height, sd.Format, sd.MultiSampleType, sd.Usage, _ReturnAddress());
    }
    return oSetRT(d, i, sf);
}
// Test runs normally go through Direct3D 9Ex with default-pool textures (needed on a hidden desktop). FSFIX_PLAIN9=1
// keeps a test run on the same path as normal play (plain Direct3D 9, managed textures), for problems that only
// show there.
// The "Ex path": Direct3D 9Ex with the game's managed textures and buffers created in the default pool as dynamic
// ones. Test runs use it (a hidden desktop needs 9Ex). With DynamicTextures=1 in fsfix.ini normal play uses it
// too: under the Android Windows layer the managed-texture path now and then shows textures with black blocks
// (data read before it is completely written), and this path does not.
static bool Plain9();
extern bool g_offscreen;
static bool ExPath() {
    static int v = -1;
    if (v < 0) {
        if (g_test) v = !(g_offscreen || Plain9());
        else { char ini[MAX_PATH]; sprintf_s(ini, "%s/fsfix.ini", g_gameDir); v = GetPrivateProfileIntA("FSFix", "DynamicTextures", 0, ini) ? 1 : 0; if (v) Log("d3d: dynamic textures (Direct3D 9Ex path)"); }
    }
    return v == 1;
}
static bool Plain9() { static int v = -1; if (v < 0) { char e[8]; v = GetEnvironmentVariableA("FSFIX_PLAIN9", e, sizeof e) && e[0] == '1'; } return v == 1; }
#include <map>
#include <vector>
// ---- textures the game goes on filling after it has unlocked them ----
// The game locks a texture level, unlocks it, and has its loader write the picture into that memory afterwards.
// With Direct3D's own managed textures that works: the memory is Direct3D's lasting copy and is only sent to the
// graphics card when the texture is first drawn. On the path we use under Wine (textures moved out of the managed
// pool, see ExPath) the level is sent at the unlock, so what arrives later never reaches the card: black blocks
// in walls, checkered effect sprites. Here every unlocked level is watched for a while (a sampled checksum of its
// memory, a few at a time); when it has changed without a new lock, the level is locked and unlocked once more,
// which sends it again. Only where the memory stays valid after the unlock, i.e. under Wine/DXVK.
static int TexCheckMode();
struct TcEnt { bool pending; IDirect3DTexture9* repl; };
static std::map<IDirect3DTexture9*, TcEnt> g_tc;       // guarded by g_twCs
struct TwEnt { IDirect3DTexture9* tex; UINT level; const BYTE* ptr; UINT bytes; UINT sum; DWORD since, next; bool again; };
static std::vector<TwEnt> g_tw; static CRITICAL_SECTION g_twCs; static bool g_twInit; static int g_twSent; static size_t g_twAt;
struct TwOpen { const BYTE* ptr; int pitch; bool whole; };
static std::map<std::pair<void*, UINT>, TwOpen> g_twOpen;
typedef HRESULT(STDMETHODCALLTYPE* TwLock_t)(IDirect3DTexture9*, UINT, D3DLOCKED_RECT*, const RECT*, DWORD);
typedef HRESULT(STDMETHODCALLTYPE* TwUnlock_t)(IDirect3DTexture9*, UINT);
typedef ULONG(STDMETHODCALLTYPE* TwRelease_t)(IDirect3DTexture9*);
static TwLock_t oTwLock; static TwUnlock_t oTwUnlock; static TwRelease_t oTwRelease;
static bool TexWatchOn() {
    static int v = -1;
    if (v < 0) { char e[8]; extern bool g_wine; v = GetEnvironmentVariableA("FSFIX_TEXWATCH", e, sizeof e) ? e[0] == '1' : (g_wine ? 1 : 0); }
    return v == 1;
}
static UINT TwSum(const BYTE* p, UINT n) {             // every word counts (a late pass may touch only some blocks); plain sums, which the compiler turns into SSE
    const UINT* w = (const UINT*)p; const UINT words = n / 4; UINT a = 0, b = 0;
    for (UINT i = 0; i < words; i++) { a += w[i]; b ^= w[i]; }
    return a * 2654435761u ^ b;
}
static void TwForget(IDirect3DTexture9* t, UINT level, bool all) {
    for (size_t i = 0; i < g_tw.size();) { if (g_tw[i].tex == t && (all || g_tw[i].level == level)) { g_tw[i] = g_tw.back(); g_tw.pop_back(); } else i++; }
}
static HRESULT STDMETHODCALLTYPE hTwLock(IDirect3DTexture9* t, UINT level, D3DLOCKED_RECT* lr, const RECT* rc, DWORD fl) {
    HRESULT hr = oTwLock(t, level, lr, rc, fl);
    if (SUCCEEDED(hr) && lr) {
        EnterCriticalSection(&g_twCs);
        TwForget(t, level, false);
        g_twOpen[std::make_pair((void*)t, level)] = TwOpen{(const BYTE*)lr->pBits, lr->Pitch, !rc && !(fl & D3DLOCK_READONLY)};
        LeaveCriticalSection(&g_twCs);
    }
    return hr;
}
static HRESULT STDMETHODCALLTYPE hTwUnlock(IDirect3DTexture9* t, UINT level) {
    EnterCriticalSection(&g_twCs);
    auto op = g_twOpen.find(std::make_pair((void*)t, level));
    if (op != g_twOpen.end()) {
        const TwOpen L = op->second; g_twOpen.erase(op);
        D3DSURFACE_DESC d;
        if (L.whole && L.ptr && L.pitch > 0 && SUCCEEDED(t->GetLevelDesc(level, &d)) && d.Pool == D3DPOOL_DEFAULT && !(d.Usage & (D3DUSAGE_RENDERTARGET | D3DUSAGE_DEPTHSTENCIL))) {
            const bool dxt = d.Format == D3DFMT_DXT1 || d.Format == D3DFMT_DXT2 || d.Format == D3DFMT_DXT3 || d.Format == D3DFMT_DXT4 || d.Format == D3DFMT_DXT5 || d.Format == (D3DFORMAT)MAKEFOURCC('A','T','I','1') || d.Format == (D3DFORMAT)MAKEFOURCC('A','T','I','2');
            const UINT bytes = (dxt ? (d.Height + 3) / 4 : d.Height) * (UINT)L.pitch;
            const DWORD now = GetTickCount();
            if (TexCheckMode()) g_tc[t].pending = true;
            if (bytes >= 16 && g_tw.size() < 20000 && !IsBadReadPtr(L.ptr, bytes)) g_tw.push_back(TwEnt{t, level, L.ptr, bytes, TwSum(L.ptr, bytes), now, now + 40, false});
        }
    }
    LeaveCriticalSection(&g_twCs);
    const HRESULT hr = oTwUnlock(t, level);
    if (level == 0 && SUCCEEDED(hr)) { extern void Odin_TextureFilled(IDirect3DTexture9*); Odin_TextureFilled(t); }   // Odin button icons are saved as soon as the game fills them
    static int sync = -1; if (sync < 0) { char v[8]; sync = GetEnvironmentVariableA("FSFIX_TEXSYNC", v, sizeof v) ? atoi(v) : 0; }
    if (sync) {                                      // experiment: the graphics card finishes each upload before the next one is queued
        IDirect3DDevice9* dev = nullptr;
        if (SUCCEEDED(t->GetDevice(&dev)) && dev) {
            IDirect3DQuery9* q = nullptr;
            if (SUCCEEDED(dev->CreateQuery(D3DQUERYTYPE_EVENT, &q)) && q) {
                q->Issue(D3DISSUE_END);
                if (sync == 2) q->GetData(nullptr, 0, D3DGETDATA_FLUSH);                     // 2: only flush, do not wait
                else for (int i = 0; i < 2000 && q->GetData(nullptr, 0, D3DGETDATA_FLUSH) == S_FALSE; i++) SwitchToThread();
                q->Release();
                static int n; if (++n <= 2 || n % 1000 == 0) Log("d3d: experiment, uploads finished one at a time: %d", n);
            }
            dev->Release();
        }
    }
    return hr;
}
static ULONG STDMETHODCALLTYPE hTwRelease(IDirect3DTexture9* t) {
    EnterCriticalSection(&g_twCs);
    const ULONG r = oTwRelease(t);
    if (r == 0) {
        TwForget(t, 0, true); for (auto it = g_twOpen.begin(); it != g_twOpen.end();) { if (it->first.first == (void*)t) it = g_twOpen.erase(it); else ++it; }
        auto c = g_tc.find(t); if (c != g_tc.end()) { IDirect3DTexture9* rp = c->second.repl; g_tc.erase(c); if (rp) oTwRelease(rp); }
    }
    LeaveCriticalSection(&g_twCs);
    return r;
}
static void TexWatch_Add(IDirect3DTexture9* t) {
    if (g_twInit || !TexWatchOn()) return;
    InitializeCriticalSection(&g_twCs);
    void* x = HookVtbl(t, 19, (void*)&hTwLock); if (x) oTwLock = (TwLock_t)x;
    x = HookVtbl(t, 20, (void*)&hTwUnlock); if (x) oTwUnlock = (TwUnlock_t)x;
    x = HookVtbl(t, 2, (void*)&hTwRelease); if (x) oTwRelease = (TwRelease_t)x;
    g_twInit = true;
    Log("d3d: textures are watched for pictures that arrive after the unlock");
}
void TexWatch_Frame() {
    if (!g_twInit) return;
    EnterCriticalSection(&g_twCs);
    const DWORD now = GetTickCount();
    UINT budget = 3u << 20;                           // bytes looked at per frame (an eighth of them actually read)
    size_t todo = g_tw.size();
    while (todo-- && budget && !g_tw.empty()) {
        if (g_twAt >= g_tw.size()) g_twAt = 0;
        TwEnt& e = g_tw[g_twAt];
        if ((int)(now - e.next) < 0) { g_twAt++; continue; }
        const DWORD age = now - e.since;
        if (age > 30000 || IsBadReadPtr(e.ptr, e.bytes)) { g_tw[g_twAt] = g_tw.back(); g_tw.pop_back(); continue; }
        budget = budget > e.bytes ? budget - e.bytes : 0;
        const UINT sum = TwSum(e.ptr, e.bytes);
        if (sum != e.sum) {
            e.sum = sum; e.since = now; e.next = now + 40;
            D3DLOCKED_RECT lr;
            if (SUCCEEDED(oTwLock(e.tex, e.level, &lr, nullptr, 0))) oTwUnlock(e.tex, e.level);
            if (++g_twSent <= 8 || g_twSent % 200 == 0) Log("d3d: a texture level (%u bytes) was filled %lu ms after its unlock, sent again (%d so far)", e.bytes, age, g_twSent);
        } else {
            static int resend = -1; if (resend < 0) { char v[8]; resend = GetEnvironmentVariableA("FSFIX_TEXRESEND", v, sizeof v) ? atoi(v) : 0; }
            if (resend && !e.again && age > 1500) {      // experiment: levels are sent a second time (1: all, N > 1: only levels at least N pixels wide and high)
                e.again = true; D3DLOCKED_RECT lr; D3DSURFACE_DESC sd; bool want = true;
                if (resend > 1) want = SUCCEEDED(e.tex->GetLevelDesc(e.level, &sd)) && sd.Width >= (UINT)resend && sd.Height >= (UINT)resend;
                if (want && SUCCEEDED(oTwLock(e.tex, e.level, &lr, nullptr, 0))) oTwUnlock(e.tex, e.level);
                if (!want) { e.next = now + 60; g_twAt++; continue; }
                static int n; if (++n <= 3 || n % 1000 == 0) Log("d3d: experiment, texture levels sent a second time: %d", n);
            }
            e.next = now + (age < 2000 ? 60 : age < 8000 ? 250 : 1000);
        }
        g_twAt++;
    }
    LeaveCriticalSection(&g_twCs);
}
// ---- pictures that arrive damaged on the graphics card ----
// On the Odin (Wine, DXVK, the Turnip driver for the Adreno 8xx) a texture level now and then ends up on the
// graphics card with blocks missing or scrambled, although the memory the game filled is right; which textures are
// hit depends on where in graphics memory they happen to be placed, and sending the level again does not help.
// So the first time a texture is used after it was filled, its two largest levels are drawn into a small target,
// read back and compared with what the game wrote (decoded here). A texture that arrived damaged gets a copy made
// from the game's data - a new texture, in another place - which is checked the same way and then used in its stead.
// FSFIX_TEXCHECK: 0 off, 1 check and log only, 2 check and replace (the default under Wine).
static int TexCheckMode() { static int v = -1; if (v < 0) { char e[8]; extern bool g_wine; v = GetEnvironmentVariableA("FSFIX_TEXCHECK", e, sizeof e) ? atoi(e) : (g_wine ? 2 : 0); Log("d3d: texture check mode %d", v); } return v; }   // on by default under Wine
typedef HRESULT(STDMETHODCALLTYPE* SetTex_t)(IDirect3DDevice9*, DWORD, IDirect3DBaseTexture9*);
static SetTex_t oSetTex; static bool g_tcBusy; static int g_tcChecked, g_tcBad, g_tcFixed, g_tcGiveUp, g_tcLines;
struct TcRt { IDirect3DTexture9* rt; IDirect3DSurface9* surf; IDirect3DSurface9* sys; };
static std::map<DWORD, TcRt> g_tcRt;
static bool TcIsDxt(D3DFORMAT f) { return f == D3DFMT_DXT1 || f == D3DFMT_DXT2 || f == D3DFMT_DXT3 || f == D3DFMT_DXT4 || f == D3DFMT_DXT5; }
static void TcDecode(const BYTE* src, int pitch, UINT w, UINT h, D3DFORMAT f, std::vector<BYTE>& out) {      // to B,G,R,A
    out.assign((size_t)w * h * 4, 0);
    const bool d1 = f == D3DFMT_DXT1, d3 = f == D3DFMT_DXT2 || f == D3DFMT_DXT3;
    for (UINT by = 0; by < (h + 3) / 4; by++) for (UINT bx = 0; bx < (w + 3) / 4; bx++) {
        const BYTE* b = src + (size_t)by * pitch + (size_t)bx * (d1 ? 8 : 16); const BYTE* c = d1 ? b : b + 8;
        const UINT c0 = c[0] | c[1] << 8, c1 = c[2] | c[3] << 8; const DWORD idx = c[4] | c[5] << 8 | c[6] << 16 | (DWORD)c[7] << 24;
        int col[4][4];
        for (int k = 0; k < 2; k++) { const UINT v = k ? c1 : c0; const int r5 = v >> 11, g6 = (v >> 5) & 63, b5 = v & 31; col[k][0] = b5 << 3 | b5 >> 2; col[k][1] = g6 << 2 | g6 >> 4; col[k][2] = r5 << 3 | r5 >> 2; col[k][3] = 255; }
        if (!d1 || c0 > c1) { for (int ch = 0; ch < 3; ch++) { col[2][ch] = (2 * col[0][ch] + col[1][ch]) / 3; col[3][ch] = (col[0][ch] + 2 * col[1][ch]) / 3; } col[2][3] = col[3][3] = 255; }
        else { for (int ch = 0; ch < 3; ch++) { col[2][ch] = (col[0][ch] + col[1][ch]) / 2; col[3][ch] = 0; } col[2][3] = 255; col[3][3] = 0; }
        int al[8] = {}; unsigned long long ai = 0;
        if (!d1 && !d3) {
            al[0] = b[0]; al[1] = b[1];
            if (al[0] > al[1]) for (int k = 1; k < 7; k++) al[k + 1] = ((7 - k) * al[0] + k * al[1]) / 7;
            else { for (int k = 1; k < 5; k++) al[k + 1] = ((5 - k) * al[0] + k * al[1]) / 5; al[6] = 0; al[7] = 255; }
            for (int k = 0; k < 6; k++) ai |= (unsigned long long)b[2 + k] << (8 * k);
        }
        for (UINT py = 0; py < 4 && by * 4 + py < h; py++) for (UINT px = 0; px < 4 && bx * 4 + px < w; px++) {
            const int i = py * 4 + px; const int* cc = col[(idx >> (2 * i)) & 3]; BYTE* o = &out[((size_t)(by * 4 + py) * w + bx * 4 + px) * 4];
            o[0] = (BYTE)cc[0]; o[1] = (BYTE)cc[1]; o[2] = (BYTE)cc[2];
            o[3] = d1 ? (BYTE)cc[3] : d3 ? (BYTE)(((b[i / 2] >> ((i & 1) * 4)) & 15) * 17) : (BYTE)al[(ai >> (3 * i)) & 7];
        }
    }
}
// share of 4x4 blocks of this level that differ on the graphics card from the game's data; below 0: not checked
static float TcLevelBad(IDirect3DDevice9* d, IDirect3DTexture9* t, UINT level) {
    D3DSURFACE_DESC sd; if (level >= t->GetLevelCount() || FAILED(t->GetLevelDesc(level, &sd)) || !TcIsDxt(sd.Format) || sd.Width < 4 || sd.Height < 4 || sd.Width > 2048 || sd.Height > 2048) return -1.0f;
    const UINT w = sd.Width, h = sd.Height;
    static std::vector<BYTE> want; D3DLOCKED_RECT lr;
    if (FAILED(oTwLock(t, level, &lr, nullptr, D3DLOCK_READONLY)) || !lr.pBits) return -1.0f;
    TcDecode((const BYTE*)lr.pBits, lr.Pitch, w, h, sd.Format, want); oTwUnlock(t, level);
    TcRt& r = g_tcRt[w << 16 | h];
    if (!r.rt) {
        if (FAILED(oCreateTex(d, w, h, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &r.rt, nullptr)) || !r.rt) return -1.0f;
        r.rt->GetSurfaceLevel(0, &r.surf); d->CreateOffscreenPlainSurface(w, h, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &r.sys, nullptr);
    }
    if (!r.surf || !r.sys) return -1.0f;
    IDirect3DStateBlock9* sb = nullptr; if (FAILED(d->CreateStateBlock(D3DSBT_ALL, &sb)) || !sb) return -1.0f;
    IDirect3DSurface9* oldRt[4] = {}; IDirect3DSurface9* oldDs = nullptr; for (DWORD i = 0; i < 4; i++) d->GetRenderTarget(i, &oldRt[i]); d->GetDepthStencilSurface(&oldDs);
    for (DWORD i = 1; i < 4; i++) if (oldRt[i]) d->SetRenderTarget(i, nullptr);
    d->SetRenderTarget(0, r.surf); d->SetDepthStencilSurface(nullptr);
    d->SetVertexShader(nullptr); d->SetPixelShader(nullptr); d->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);
    d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE); d->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE); d->SetRenderState(D3DRS_ZENABLE, FALSE); d->SetRenderState(D3DRS_ZWRITEENABLE, FALSE); d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    d->SetRenderState(D3DRS_LIGHTING, FALSE); d->SetRenderState(D3DRS_FOGENABLE, FALSE); d->SetRenderState(D3DRS_STENCILENABLE, FALSE); d->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE); d->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE); d->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF); d->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID); d->SetRenderState(D3DRS_CLIPPLANEENABLE, 0);
    d->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT); d->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT); d->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_POINT);
    d->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP); d->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP); d->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE); d->SetSamplerState(0, D3DSAMP_MIPMAPLODBIAS, 0); d->SetSamplerState(0, D3DSAMP_MAXMIPLEVEL, level);
    d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1); d->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE); d->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1); d->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
    d->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE); d->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
    d->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE); d->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    oSetTex(d, 0, t);
    const float x1 = (float)w - 0.5f, y1 = (float)h - 0.5f;
    const float v[4][6] = {{-0.5f, -0.5f, 0, 1, 0, 0}, {x1, -0.5f, 0, 1, 1, 0}, {-0.5f, y1, 0, 1, 0, 1}, {x1, y1, 0, 1, 1, 1}};
    d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof v[0]);
    d->SetRenderTarget(0, oldRt[0]); for (DWORD i = 1; i < 4; i++) if (oldRt[i]) d->SetRenderTarget(i, oldRt[i]); d->SetDepthStencilSurface(oldDs);
    for (DWORD i = 0; i < 4; i++) if (oldRt[i]) oldRt[i]->Release(); if (oldDs) oldDs->Release();
    sb->Apply(); sb->Release();
    float share = -1.0f;
    if (SUCCEEDED(d->GetRenderTargetData(r.surf, r.sys)) && SUCCEEDED(r.sys->LockRect(&lr, nullptr, D3DLOCK_READONLY))) {
        UINT bad = 0, total = 0;
        for (UINT by = 0; by + 4 <= h; by += 4) for (UINT bx = 0; bx + 4 <= w; bx += 4) {
            int diff = 0;
            for (UINT py = 0; py < 4; py++) { const BYTE* g = (const BYTE*)lr.pBits + (size_t)(by + py) * lr.Pitch + bx * 4; const BYTE* c = &want[((size_t)(by + py) * w + bx) * 4]; for (int k = 0; k < 16; k++) diff += abs((int)g[k] - (int)c[k]); }
            total++; if (diff > 64 * 20) bad++;
        }
        r.sys->UnlockRect(); share = total ? (float)bad / total : 0.0f;
    }
    return share;
}
static IDirect3DTexture9* TcCopy(IDirect3DDevice9* d, IDirect3DTexture9* t) {
    D3DSURFACE_DESC sd; t->GetLevelDesc(0, &sd); const DWORD levels = t->GetLevelCount(); IDirect3DTexture9* n = nullptr;
    if (FAILED(oCreateTex(d, sd.Width, sd.Height, levels, (PoolMask() & 32) ? 0 : D3DUSAGE_DYNAMIC, sd.Format, D3DPOOL_DEFAULT, &n, nullptr)) || !n) return nullptr;
    for (DWORD lv = 0; lv < levels; lv++) {
        D3DSURFACE_DESC ld; t->GetLevelDesc(lv, &ld); D3DLOCKED_RECT a, b;
        if (FAILED(oTwLock(t, lv, &a, nullptr, D3DLOCK_READONLY))) continue;
        if (SUCCEEDED(oTwLock(n, lv, &b, nullptr, 0))) {
            const UINT rows = TcIsDxt(ld.Format) ? (ld.Height + 3) / 4 : ld.Height; const UINT len = (UINT)(a.Pitch < b.Pitch ? a.Pitch : b.Pitch);
            for (UINT y = 0; y < rows; y++) memcpy((BYTE*)b.pBits + (size_t)y * b.Pitch, (const BYTE*)a.pBits + (size_t)y * a.Pitch, len);
            oTwUnlock(n, lv);
        }
        oTwUnlock(t, lv);
    }
    return n;
}
// worst share over all levels (down to 4x4); *firstBad = the first damaged level
static float TcAllBad(IDirect3DDevice9* d, IDirect3DTexture9* t, int* firstBad, float* b0, float* b1) {
    float worst = -1.0f; if (firstBad) *firstBad = -1;
    for (DWORD lv = 0; lv < t->GetLevelCount(); lv++) {
        const float b = TcLevelBad(d, t, lv);
        if (lv == 0 && b0) *b0 = b; if (lv == 1 && b1) *b1 = b;
        if (b > worst) worst = b;
        if (b > 0.004f && firstBad && *firstBad < 0) *firstBad = (int)lv;
    }
    return worst;
}
static int g_tcDeepOnly;
static void TcVerify(IDirect3DDevice9* d, IDirect3DTexture9* t) {
    float b0 = -1, b1 = -1; int firstBad = -1;
    const float worst = TcAllBad(d, t, &firstBad, &b0, &b1);
    if (worst < 0) return;
    g_tcChecked++;
    IDirect3DTexture9* old = nullptr;
    EnterCriticalSection(&g_twCs); { auto it = g_tc.find(t); if (it != g_tc.end()) { old = it->second.repl; it->second.repl = nullptr; } } LeaveCriticalSection(&g_twCs);
    if (old) oTwRelease(old);
    if (firstBad < 0) return;
    g_tcBad++; if (firstBad >= 2) g_tcDeepOnly++;
    D3DSURFACE_DESC sd; t->GetLevelDesc(0, &sd);
    IDirect3DTexture9* good = nullptr; int tries = 0; float n0 = 1, n1 = 1; bool cured = false;
    if (TexCheckMode() >= 2) {
        std::vector<IDirect3DTexture9*> junk;
        for (; tries < 8 && !good; tries++) {
            IDirect3DTexture9* n = TcCopy(d, t); if (!n) break;
            int nb = -1; TcAllBad(d, n, &nb, &n0, &n1);
            if (nb < 0) good = n; else junk.push_back(n);       // a bad copy is kept until the end, so the next one lands elsewhere
        }
        for (auto j : junk) oTwRelease(j);
        if (good) { cured = true; g_tcFixed++; EnterCriticalSection(&g_twCs); auto it = g_tc.find(t); if (it != g_tc.end()) { it->second.repl = good; good = nullptr; } LeaveCriticalSection(&g_twCs); if (good) oTwRelease(good); }
        else g_tcGiveUp++;
    }
    if (g_tcLines < 300) { g_tcLines++; Log("d3d: texture %ux%u format %d (%lu levels) arrived damaged from level %d: %.1f%% of level 0, %.1f%% of level 1, worst level %.1f%%%s (checked %d, damaged %d, only in small levels %d, replaced %d, not cured %d)", sd.Width, sd.Height, (int)sd.Format, t->GetLevelCount(), firstBad, b0 * 100, b1 * 100, worst * 100, TexCheckMode() < 2 ? "" : cured ? ", replaced by a good copy" : ", NO good copy", g_tcChecked, g_tcBad, g_tcDeepOnly, g_tcFixed, g_tcGiveUp); if (cured && tries > 1) Log("d3d:   (good copy at attempt %d)", tries); }
}
// experiment (FSFIX_NOATLAS=1): the shadow map read by the scene (stage 2, 4096 wide) replaced by a small all-far
// picture, so every shadow lookup says "lit" while the shaders themselves stay exactly the same
static IDirect3DTexture9* g_farTex;
static IDirect3DBaseTexture9* NoAtlas(IDirect3DDevice9* d, DWORD stage, IDirect3DBaseTexture9* bt) {
    static int on = -1; if (on < 0) { char e[8]; on = GetEnvironmentVariableA("FSFIX_NOATLAS", e, sizeof e) && e[0] == '1'; }
    if (!on || stage != 2 || !bt || bt->GetType() != D3DRTYPE_TEXTURE) return bt;
    D3DSURFACE_DESC x; ((IDirect3DTexture9*)bt)->GetLevelDesc(0, &x); if (x.Width != 4096 || x.Format != D3DFMT_R32F) return bt;
    if (!g_farTex) {
        if (FAILED(oCreateTex(d, 16, 16, 1, D3DUSAGE_RENDERTARGET, D3DFMT_R32F, D3DPOOL_DEFAULT, &g_farTex, nullptr)) || !g_farTex) return bt;
        IDirect3DSurface9* s = nullptr; g_farTex->GetSurfaceLevel(0, &s); if (s) { d->ColorFill(s, nullptr, 0xFFFFFFFF); s->Release(); }
        Log("d3d: experiment, shadow map reads replaced by an all-far picture");
    }
    return g_farTex;
}
static HRESULT STDMETHODCALLTYPE hSetTex(IDirect3DDevice9* d, DWORD stage, IDirect3DBaseTexture9* bt) {
    bt = NoAtlas(d, stage, bt);
    if (bt && g_twInit && !g_tcBusy) {
        IDirect3DTexture9* t = (IDirect3DTexture9*)bt; IDirect3DTexture9* use = nullptr; bool verify = false;
        EnterCriticalSection(&g_twCs);
        auto it = g_tc.find(t);
        if (it != g_tc.end()) {
            if (it->second.pending) { bool open = false; for (auto& o : g_twOpen) if (o.first.first == (void*)t) open = true; if (!open) { it->second.pending = false; verify = true; } }
            use = it->second.repl;
        }
        LeaveCriticalSection(&g_twCs);
        if (verify) {
            g_tcBusy = true; TcVerify(d, t); g_tcBusy = false;
            EnterCriticalSection(&g_twCs); it = g_tc.find(t); use = it != g_tc.end() ? it->second.repl : nullptr; LeaveCriticalSection(&g_twCs);
            static DWORD last; const DWORD now = GetTickCount(); if (now - last > 10000) { last = now; Log("d3d: textures checked on the graphics card %d, damaged %d (only in small levels %d), replaced %d, not cured %d", g_tcChecked, g_tcBad, g_tcDeepOnly, g_tcFixed, g_tcGiveUp); }
        }
        if (use) return oSetTex(d, stage, use);
    }
    return oSetTex(d, stage, bt);
}
// Test tool (FSFIX_TEXLOG=1): how the game fills its textures - lock flags, threads, locks that overlap, and
// whether the memory of a level is still being written after the game has unlocked it.
#include <map>
#include <vector>
static bool TexLogOn() { static int v = -1; if (v < 0) { char e[8]; v = GetEnvironmentVariableA("FSFIX_TEXLOG", e, sizeof e) && e[0] == '1'; } return v == 1; }
struct TlTex { int id; UINT w, h, levels; int fmt; DWORD usage; int pool; };
struct TlLock { void* ptr; int pitch; DWORD thread; DWORD flags; DWORD tick; };
struct TlPend { void* ptr; UINT bytes; UINT sum; int id; UINT level; DWORD tick; int checks; };
static std::map<void*, TlTex> g_tl; static std::map<std::pair<void*, UINT>, TlLock> g_tlOpen; static std::vector<TlPend> g_tlPend;
static CRITICAL_SECTION g_tlCs; static bool g_tlInit; static int g_tlLines, g_tlLocks, g_tlLate, g_tlDirty, g_tlOverlap, g_tlRelock; static DWORD g_tlFlags, g_tlStart;
typedef HRESULT(STDMETHODCALLTYPE* TlLock_t)(IDirect3DTexture9*, UINT, D3DLOCKED_RECT*, const RECT*, DWORD);
typedef HRESULT(STDMETHODCALLTYPE* TlUnlock_t)(IDirect3DTexture9*, UINT);
typedef HRESULT(STDMETHODCALLTYPE* TlDirty_t)(IDirect3DTexture9*, const RECT*);
static TlLock_t oTlLock; static TlUnlock_t oTlUnlock; static TlDirty_t oTlDirty;
static UINT TlSum(const BYTE* p, UINT n) { UINT h = 2166136261u; const UINT* w = (const UINT*)p; for (UINT i = 0; i < n / 4; i++) h = (h ^ w[i]) * 16777619u; return h; }
static UINT TlBytes(const TlTex& t, UINT level, int pitch) {
    UINT h = t.h >> level; if (!h) h = 1;
    const bool dxt = t.fmt == (int)D3DFMT_DXT1 || t.fmt == (int)D3DFMT_DXT3 || t.fmt == (int)D3DFMT_DXT5 || t.fmt == (int)MAKEFOURCC('A','T','I','2') || t.fmt == (int)MAKEFOURCC('A','T','I','1') || t.fmt == (int)D3DFMT_DXT2 || t.fmt == (int)D3DFMT_DXT4;
    return (dxt ? (h + 3) / 4 : h) * (UINT)(pitch > 0 ? pitch : 0);
}
static HRESULT STDMETHODCALLTYPE hTlLock(IDirect3DTexture9* t, UINT level, D3DLOCKED_RECT* lr, const RECT* rc, DWORD fl) {
    HRESULT hr = oTlLock(t, level, lr, rc, fl);
    EnterCriticalSection(&g_tlCs);
    auto it = g_tl.find(t);
    if (it != g_tl.end() && SUCCEEDED(hr) && lr) {
        g_tlLocks++; g_tlFlags |= fl;
        for (size_t i = 0; i < g_tlPend.size();) { if (g_tlPend[i].id == it->second.id && g_tlPend[i].level == level) { g_tlPend[i] = g_tlPend.back(); g_tlPend.pop_back(); } else i++; }   // locked again: writes are legitimate from here
        const DWORD me = GetCurrentThreadId(); const DWORD now = GetTickCount();
        for (auto& o : g_tlOpen) if (o.second.thread != me) { g_tlOverlap++; break; }
        auto key = std::make_pair((void*)t, level);
        if (g_tlOpen.count(key)) { g_tlRelock++; if (g_tlLines < 300) { g_tlLines++; Log("tex: #%d level %u locked again while still locked (first by thread %lu, now %lu)", it->second.id, level, g_tlOpen[key].thread, me); } }
        g_tlOpen[key] = TlLock{rc ? nullptr : lr->pBits, lr->Pitch, me, fl, now};
        if (now - g_tlStart > 20000 && g_tlLines < 300) { g_tlLines++; Log("tex: late lock #%d %ux%u fmt %d usage 0x%lX pool %d level %u flags 0x%lX%s thread %lu", it->second.id, it->second.w, it->second.h, it->second.fmt, it->second.usage, it->second.pool, level, fl, rc ? " (part)" : "", me); }
        if (g_tlLines < 300 && (fl || rc)) { g_tlLines++; Log("tex: #%d %ux%u fmt %d level %u lock flags 0x%lX%s thread %lu at %lu ms", it->second.id, it->second.w, it->second.h, it->second.fmt, level, fl, rc ? " (part)" : "", me, now - g_tlStart); }
    }
    LeaveCriticalSection(&g_tlCs);
    return hr;
}
static HRESULT STDMETHODCALLTYPE hTlUnlock(IDirect3DTexture9* t, UINT level) {
    EnterCriticalSection(&g_tlCs);
    auto it = g_tl.find(t); auto key = std::make_pair((void*)t, level); auto op = g_tlOpen.find(key);
    if (it != g_tl.end() && op != g_tlOpen.end()) {
        const TlLock L = op->second; g_tlOpen.erase(op);
        const UINT bytes = TlBytes(it->second, level, L.pitch);
        if (L.ptr && bytes && !(L.flags & D3DLOCK_READONLY) && g_tlPend.size() < 4000 && !IsBadReadPtr(L.ptr, bytes))
            g_tlPend.push_back(TlPend{L.ptr, bytes, TlSum((const BYTE*)L.ptr, bytes), it->second.id, level, GetTickCount(), 0});
    }
    LeaveCriticalSection(&g_tlCs);
    return oTlUnlock(t, level);
}
static HRESULT STDMETHODCALLTYPE hTlDirty(IDirect3DTexture9* t, const RECT* rc) {
    EnterCriticalSection(&g_tlCs); g_tlDirty++; LeaveCriticalSection(&g_tlCs);
    return oTlDirty(t, rc);
}
typedef DWORD(STDMETHODCALLTYPE* TlSetLod_t)(IDirect3DTexture9*, DWORD);
typedef void(STDMETHODCALLTYPE* TlPreLoad_t)(IDirect3DTexture9*);
static TlSetLod_t oTlSetLod; static TlPreLoad_t oTlPreLoad; static int g_tlLod, g_tlLodNonZero, g_tlLodLines, g_tlPreLoad;
static DWORD STDMETHODCALLTYPE hTlSetLod(IDirect3DTexture9* t, DWORD lod) {
    const DWORD r = oTlSetLod(t, lod);
    EnterCriticalSection(&g_tlCs);
    g_tlLod++; if (lod) g_tlLodNonZero++;
    auto it = g_tl.find(t);
    if (g_tlLodLines < 60) { g_tlLodLines++; Log("tex: SetLOD(%lu) on #%d (%ux%u, %u levels), answer %lu, thread %lu at %lu ms", lod, it != g_tl.end() ? it->second.id : -1, it != g_tl.end() ? it->second.w : 0, it != g_tl.end() ? it->second.h : 0, it != g_tl.end() ? it->second.levels : 0, r, GetCurrentThreadId(), GetTickCount() - g_tlStart); }
    LeaveCriticalSection(&g_tlCs);
    return r;
}
static void STDMETHODCALLTYPE hTlPreLoad(IDirect3DTexture9* t) { EnterCriticalSection(&g_tlCs); g_tlPreLoad++; LeaveCriticalSection(&g_tlCs); oTlPreLoad(t); }
void TexLog_Frame() {
    if (!g_tlInit) return;
    EnterCriticalSection(&g_tlCs);
    const DWORD now = GetTickCount();
    for (size_t i = 0; i < g_tlPend.size();) {
        TlPend& e = g_tlPend[i];
        const DWORD age = now - e.tick;
        if (age < 30) { i++; continue; }
        bool drop = age > 4000;
        if (IsBadReadPtr(e.ptr, e.bytes)) { if (g_tlLines < 300) { g_tlLines++; Log("tex: #%d level %u: its memory is gone %lu ms after unlock", e.id, e.level, age); } drop = true; }
        else if ((e.checks++ & 7) == 0 || drop) {
            const UINT sum = TlSum((const BYTE*)e.ptr, e.bytes);
            if (sum != e.sum) { e.sum = sum; g_tlLate++; if (g_tlLines < 300) { g_tlLines++; { int pool = -1, fmt = 0; UINT w = 0, h = 0, lv = 0; DWORD us = 0; for (auto& t : g_tl) if (t.second.id == e.id) { pool = t.second.pool; fmt = t.second.fmt; w = t.second.w; h = t.second.h; lv = t.second.levels; us = t.second.usage; } Log("tex: #%d level %u (%u bytes) was written %lu ms AFTER the game unlocked it (%ux%u fmt %d, %u levels, usage 0x%lX, pool %d)", e.id, e.level, e.bytes, age, w, h, fmt, lv, us, pool); } } }
        }
        if (drop) { g_tlPend[i] = g_tlPend.back(); g_tlPend.pop_back(); } else i++;
    }
    static DWORD last; if (now - last > 5000) { last = now; Log("tex: so far %d textures, %d locks, flags seen 0x%lX, locks while another thread holds one %d, locked twice %d, written after unlock %d, dirty-rect calls %d, SetLOD calls %d (%d not zero), PreLoad calls %d, waiting %u", (int)g_tl.size(), g_tlLocks, g_tlFlags, g_tlOverlap, g_tlRelock, g_tlLate, g_tlDirty, g_tlLod, g_tlLodNonZero, g_tlPreLoad, (unsigned)g_tlPend.size()); }
    LeaveCriticalSection(&g_tlCs);
}
// ---- spare memory around the shadow map ----
// Experiment (FSFIX_ATLASPAD=N): N unused targets of the same kind are created right before and right after the
// game's 4096x1024 shadow map and its depth buffer, so that anything drawing past the shadow map's memory lands in
// them instead of in the game's other pictures or buffers.
static int AtlasPad() { static int v = -1; if (v < 0) { char e[8]; v = GetEnvironmentVariableA("FSFIX_ATLASPAD", e, sizeof e) ? atoi(e) : 0; } return v; }
static std::vector<IUnknown*> g_pad;
typedef HRESULT(STDMETHODCALLTYPE* CreateDS_t)(IDirect3DDevice9*, UINT, UINT, D3DFORMAT, D3DMULTISAMPLE_TYPE, DWORD, BOOL, IDirect3DSurface9**, HANDLE*);
static CreateDS_t oCreateDS;
static void PadTex(IDirect3DDevice9* d, UINT w, UINT h, D3DFORMAT f, DWORD u, int n) {
    for (int i = 0; i < n; i++) { IDirect3DTexture9* t = nullptr; if (SUCCEEDED(oCreateTex(d, w, h, 1, u, f, D3DPOOL_DEFAULT, &t, nullptr)) && t) g_pad.push_back(t); }
}
static void PadDS(IDirect3DDevice9* d, UINT w, UINT h, D3DFORMAT f, D3DMULTISAMPLE_TYPE ms, DWORD q, BOOL disc, int n) {
    for (int i = 0; i < n; i++) { IDirect3DSurface9* t = nullptr; if (SUCCEEDED(oCreateDS(d, w, h, f, ms, q, disc, &t, nullptr)) && t) g_pad.push_back(t); }
}
static HRESULT STDMETHODCALLTYPE hCreateDS(IDirect3DDevice9* d, UINT w, UINT h, D3DFORMAT f, D3DMULTISAMPLE_TYPE ms, DWORD q, BOOL disc, IDirect3DSurface9** o, HANDLE* sh) {
    const bool pad = AtlasPad() > 0 && w == 4096 && h == 1024;
    if (pad) PadDS(d, w, h, f, ms, q, disc, AtlasPad());
    HRESULT hr = oCreateDS(d, w, h, f, ms, q, disc, o, sh);
    if (pad) { PadDS(d, w, h, f, ms, q, disc, AtlasPad()); Log("d3d: experiment, padding around the %ux%u depth buffer (%d each side)", w, h, AtlasPad()); }
    return hr;
}
// ---- experiment: the world shaders' shadow offset ----
// The game's world pixel shaders move the point they look up in the shadow map 0.005 units along the surface normal
// (def c8, 2, -1, 0.005, -0) so that a wall does not shadow itself. FSFIX_SHADOWBIAS=<value> sets that offset.
typedef HRESULT(STDMETHODCALLTYPE* CreatePS_t)(IDirect3DDevice9*, const DWORD*, IDirect3DPixelShader9**);
static CreatePS_t oCreatePS;
static float ShadowBias() { static float v = -2; if (v == -2) { char e[16]; v = GetEnvironmentVariableA("FSFIX_SHADOWBIAS", e, sizeof e) ? (float)atof(e) : -1.0f; } return v; }
static HRESULT STDMETHODCALLTYPE hCreatePS(IDirect3DDevice9* d, const DWORD* fn, IDirect3DPixelShader9** o) {
    const float b = ShadowBias();
    if (b >= 0 && fn) {
        size_t n = 0; while (fn[n] != 0x0000FFFF && n < 65536) n++;
        for (size_t i = 0; i + 2 < n; i++) if (fn[i] == 0x40000000 && fn[i + 1] == 0xBF800000 && fn[i + 2] == 0x3BA3D70A) {
            DWORD* c = (DWORD*)malloc((n + 1) * 4); memcpy(c, fn, (n + 1) * 4); memcpy(&c[i + 2], &b, 4);
            HRESULT hr = oCreatePS(d, c, o); free(c);
            static int k; if (++k <= 8) Log("d3d: experiment, world shader shadow offset set to %g", b);
            return hr;
        }
    }
    return oCreatePS(d, fn, o);
}
static HRESULT STDMETHODCALLTYPE hCreateTex(IDirect3DDevice9* d, UINT w, UINT h, UINT l, DWORD u, D3DFORMAT f, D3DPOOL p, IDirect3DTexture9** o, HANDLE* s) {
    extern bool g_offscreen;
    if (g_test && (u & (D3DUSAGE_RENDERTARGET | D3DUSAGE_DEPTHSTENCIL))) Log("test: target texture %ux%u format %d usage 0x%X (from %p)", w, h, f, u, _ReturnAddress());
    if (g_test && w >= 1280 && f == D3DFMT_L8) Log("test: CreateTexture %ux%u L8 levels=%u usage=0x%X pool=%d (from %p)", w, h, l, u, p, _ReturnAddress());
    const D3DPOOL askedPool = p;
    const bool atlasPad = AtlasPad() > 0 && (u & (D3DUSAGE_RENDERTARGET | D3DUSAGE_DEPTHSTENCIL)) && w == 4096 && h == 1024;
    if (atlasPad) PadTex(d, w, h, f, u, AtlasPad());
    { static int af = -2, df = -2; if (af == -2) { char e[16]; af = GetEnvironmentVariableA("FSFIX_ATLASFMT", e, sizeof e) ? atoi(e) : 0; df = GetEnvironmentVariableA("FSFIX_DEPTHFMT", e, sizeof e) ? atoi(e) : 0; }
      if ((u & D3DUSAGE_RENDERTARGET) && f == D3DFMT_R32F) {          // experiment: the R32F targets (shadow atlas, scene depth) in another format
          const int nf = (w == 4096 && h == 1024) ? af : df;
          if (nf) { Log("d3d: experiment, %ux%u R32F target created as format %d", w, h, nf); f = (D3DFORMAT)nf; } } }
    if (ExPath()) FixPool(p, u, 1);
    { static int big = -2; if (big == -2) { char e[16]; big = GetEnvironmentVariableA("FSFIX_TEXDYNMAX", e, sizeof e) ? atoi(e) : -1; }      // experiment: larger moved textures not dynamic
      if (big >= 0 && askedPool == D3DPOOL_MANAGED && p == D3DPOOL_DEFAULT && (w > (UINT)big || h > (UINT)big)) u &= ~(DWORD)D3DUSAGE_DYNAMIC; }
    { static int nd = -2; if (nd == -2) { char e[8]; nd = GetEnvironmentVariableA("FSFIX_TEXPLAINRAW", e, sizeof e) ? atoi(e) : 0; }
      // experiment: moved textures that are not block-compressed are not marked dynamic (DXVK keeps dynamic ones in a
      // linear, directly mapped layout, which the Odin's driver samples wrongly now and then)
      const bool bc = f == D3DFMT_DXT1 || f == D3DFMT_DXT2 || f == D3DFMT_DXT3 || f == D3DFMT_DXT4 || f == D3DFMT_DXT5 || f == (D3DFORMAT)MAKEFOURCC('A','T','I','1') || f == (D3DFORMAT)MAKEFOURCC('A','T','I','2');
      if (nd && !bc && askedPool == D3DPOOL_MANAGED && p == D3DPOOL_DEFAULT && (u & D3DUSAGE_DYNAMIC)) { u &= ~(DWORD)D3DUSAGE_DYNAMIC; static int n; if (++n <= 5) Log("d3d: %ux%u texture format %d not marked dynamic", w, h, (int)f); } }
    HRESULT hr = oCreateTex(d, w, h, l, u, f, p, o, s);
    if (atlasPad) { PadTex(d, w, h, f, u, AtlasPad()); Log("d3d: experiment, padding around the %ux%u shadow map (%d each side)", w, h, AtlasPad()); }
    if (SUCCEEDED(hr) && o && *o && ExPath() && askedPool == D3DPOOL_MANAGED && p == D3DPOOL_DEFAULT && !TexLogOn()) TexWatch_Add(*o);
    if (SUCCEEDED(hr) && o && *o && askedPool == D3DPOOL_MANAGED && p == D3DPOOL_DEFAULT) Tex_MarkMoved(*o);   // the sharp/odin picture swap treats these like managed ones
    if (SUCCEEDED(hr) && o && *o && TexLogOn() && !(u & (D3DUSAGE_RENDERTARGET | D3DUSAGE_DEPTHSTENCIL))) {
        if (!g_tlInit) {
            InitializeCriticalSection(&g_tlCs); g_tlStart = GetTickCount();
            void* x = HookVtbl(*o, 19, (void*)&hTlLock); if (x) oTlLock = (TlLock_t)x;
            x = HookVtbl(*o, 20, (void*)&hTlUnlock); if (x) oTlUnlock = (TlUnlock_t)x;
            x = HookVtbl(*o, 21, (void*)&hTlDirty); if (x) oTlDirty = (TlDirty_t)x;
            x = HookVtbl(*o, 11, (void*)&hTlSetLod); if (x) oTlSetLod = (TlSetLod_t)x;
            x = HookVtbl(*o, 9, (void*)&hTlPreLoad); if (x) oTlPreLoad = (TlPreLoad_t)x;
            g_tlInit = true;
        }
        EnterCriticalSection(&g_tlCs);
        static int id; g_tl[*o] = TlTex{++id, w, h, (*o)->GetLevelCount(), (int)f, u, (int)p};
        LeaveCriticalSection(&g_tlCs);
    }
    if (SUCCEEDED(hr) && g_test && f == D3DFMT_L8 && w >= 1280 && g_movTexN < 16) {
        g_movTex[g_movTexN++] = *o;
        void* x = HookVtbl(*o, 19, (void*)&hTexLock); if (x) oTexLock = (TexLock_t)x;
        x = HookVtbl(*o, 20, (void*)&hTexUnlock); if (x) oTexUnlock = (TexUnlock_t)x;
    }
    return hr;
}
static HRESULT STDMETHODCALLTYPE hCreateVol(IDirect3DDevice9* d, UINT w, UINT h, UINT dp, UINT l, DWORD u, D3DFORMAT f, D3DPOOL p, IDirect3DVolumeTexture9** o, HANDLE* s) {
    FixPool(p, u, 2); return oCreateVol(d, w, h, dp, l, u, f, p, o, s);
}
static HRESULT STDMETHODCALLTYPE hCreateCube(IDirect3DDevice9* d, UINT e, UINT l, DWORD u, D3DFORMAT f, D3DPOOL p, IDirect3DCubeTexture9** o, HANDLE* s) {
    FixPool(p, u, 4); return oCreateCube(d, e, l, u, f, p, o, s);
}
static HRESULT STDMETHODCALLTYPE hCreateVB(IDirect3DDevice9* d, UINT n, DWORD u, DWORD fvf, D3DPOOL p, IDirect3DVertexBuffer9** o, HANDLE* s) {
    if (p == D3DPOOL_DEFAULT && (u & D3DUSAGE_DYNAMIC) && (PoolMask() & 2048)) u &= ~(DWORD)(D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY);   // 2048: same for its dynamic vertex buffers
    else FixPool(p, u, 8);
    return oCreateVB(d, n, u, fvf, p, o, s);
}
// Test tool (FSFIX_BUFLOG=1): how the game creates and locks its index buffers.
#include <map>
static bool BufLog() { static int v = -1; if (v < 0) { char e[8]; v = GetEnvironmentVariableA("FSFIX_BUFLOG", e, sizeof e) && e[0] == '1'; } return v == 1; }
struct IbInfo { int id; UINT bytes; DWORD usage; int pool; int locks; DWORD lastTick; };
static std::map<void*, IbInfo> g_ib; static CRITICAL_SECTION g_ibCs; static bool g_ibInit; static DWORD g_ibStart; static int g_ibLines;
typedef HRESULT(STDMETHODCALLTYPE* IbLock_t)(IDirect3DIndexBuffer9*, UINT, UINT, void**, DWORD);
static IbLock_t oIbLock;
static HRESULT STDMETHODCALLTYPE hIbLock(IDirect3DIndexBuffer9* b, UINT off, UINT size, void** pp, DWORD fl) {
    HRESULT hr = oIbLock(b, off, size, pp, fl);
    EnterCriticalSection(&g_ibCs);
    auto it = g_ib.find(b);
    if (it != g_ib.end()) {
        IbInfo& i = it->second; const DWORD now = GetTickCount(); i.locks++;
        if ((i.locks <= 2 || now - g_ibStart > 30000) && g_ibLines < 700) { g_ibLines++; Log("ib: #%d lock %d at %lu ms: offset %u size %u flags 0x%lX (buffer %u bytes, usage 0x%lX, pool %d) thread %lu, %lu ms since its last lock", i.id, i.locks, now - g_ibStart, off, size, fl, i.bytes, i.usage, i.pool, GetCurrentThreadId(), now - i.lastTick); }
        i.lastTick = now;
    }
    LeaveCriticalSection(&g_ibCs);
    return hr;
}
// Experiment, FSFIX_IBDESC=1 (did not change the effects): the game must not notice that a buffer it asked for as "managed" was created differently: asked what a buffer
// is, it gets the pool and usage it originally requested. (It treats buffers differently depending on that.)
struct IbAsked { DWORD usage; D3DPOOL pool; };
static std::map<void*, IbAsked> g_ibAsked; static CRITICAL_SECTION g_ibAskedCs; static bool g_ibAskedInit;
typedef HRESULT(STDMETHODCALLTYPE* IbDesc_t)(IDirect3DIndexBuffer9*, D3DINDEXBUFFER_DESC*);
static IbDesc_t oIbDesc;
static HRESULT STDMETHODCALLTYPE hIbDesc(IDirect3DIndexBuffer9* b, D3DINDEXBUFFER_DESC* desc) {
    HRESULT hr = oIbDesc(b, desc);
    if (SUCCEEDED(hr) && desc) {
        EnterCriticalSection(&g_ibAskedCs);
        auto it = g_ibAsked.find(b);
        if (it != g_ibAsked.end()) { desc->Usage = it->second.usage; desc->Pool = it->second.pool; static int n; if (n < 3) { n++; Log("d3d: index buffer description asked for, answered as the game created it"); } }
        LeaveCriticalSection(&g_ibAskedCs);
    }
    return hr;
}
// ---- index buffers the game asked for as "managed", kept the way Direct3D keeps managed buffers ----
// (PoolMask bit 512.) The game gets a plain block of memory of ours to fill, which stays valid for as long as the
// buffer lives; the real buffer is filled from it when the game unlocks, and again whenever the block's content is
// found changed at the start of a frame. That is what a managed buffer promises on Windows, and the game leans on
// it (it goes on using the memory after unlocking). The real buffer is only ever written by us, in one piece.
struct IbShadow { BYTE* mem; UINT bytes; UINT sum; };
static std::map<void*, IbShadow> g_sh; static CRITICAL_SECTION g_shCs; static bool g_shInit; static int g_shLate;
typedef HRESULT(STDMETHODCALLTYPE* ShLock_t)(IDirect3DIndexBuffer9*, UINT, UINT, void**, DWORD);
typedef HRESULT(STDMETHODCALLTYPE* ShUnlock_t)(IDirect3DIndexBuffer9*);
typedef ULONG(STDMETHODCALLTYPE* ShRelease_t)(IDirect3DIndexBuffer9*);
static ShLock_t oShLock; static ShUnlock_t oShUnlock; static ShRelease_t oShRelease;
static UINT ShSum(const BYTE* p, UINT n) {
    UINT h = 2166136261u; const UINT* w = (const UINT*)p;
    for (UINT i = 0; i < n / 4; i++) h = (h ^ w[i]) * 16777619u;
    for (UINT i = n & ~3u; i < n; i++) h = (h ^ p[i]) * 16777619u;
    return h;
}
static void ShUpload(IDirect3DIndexBuffer9* b, IbShadow& sh) {
    sh.sum = ShSum(sh.mem, sh.bytes);               // first the sum, then the copy: a write in between is seen again next frame
    void* dst = nullptr;
    if (SUCCEEDED(oShLock(b, 0, 0, &dst, D3DLOCK_DISCARD)) && dst) { memcpy(dst, sh.mem, sh.bytes); oShUnlock(b); }
}
static HRESULT STDMETHODCALLTYPE hShLock(IDirect3DIndexBuffer9* b, UINT off, UINT size, void** pp, DWORD fl) {
    EnterCriticalSection(&g_shCs);
    auto it = g_sh.find(b);
    if (it != g_sh.end() && pp && off < it->second.bytes) { *pp = it->second.mem + off; LeaveCriticalSection(&g_shCs); return D3D_OK; }
    LeaveCriticalSection(&g_shCs);
    return oShLock(b, off, size, pp, fl);
}
static HRESULT STDMETHODCALLTYPE hShUnlock(IDirect3DIndexBuffer9* b) {
    EnterCriticalSection(&g_shCs);
    auto it = g_sh.find(b);
    if (it != g_sh.end()) { ShUpload(b, it->second); LeaveCriticalSection(&g_shCs); return D3D_OK; }
    LeaveCriticalSection(&g_shCs);
    return oShUnlock(b);
}
static ULONG STDMETHODCALLTYPE hShRelease(IDirect3DIndexBuffer9* b) {
    EnterCriticalSection(&g_shCs);
    const ULONG r = oShRelease(b);
    if (r == 0) { auto it = g_sh.find(b); if (it != g_sh.end()) { free(it->second.mem); g_sh.erase(it); } }
    LeaveCriticalSection(&g_shCs);
    return r;
}
void Ib_Frame() {
    if (!g_shInit) return;
    EnterCriticalSection(&g_shCs);
    for (auto& e : g_sh) {
        if (ShSum(e.second.mem, e.second.bytes) == e.second.sum) continue;
        ShUpload((IDirect3DIndexBuffer9*)e.first, e.second);
        if (++g_shLate <= 12 || g_shLate % 500 == 0) Log("d3d: index buffer (%u bytes) changed after the game unlocked it, sent again (%d so far)", e.second.bytes, g_shLate);
    }
    LeaveCriticalSection(&g_shCs);
}
static HRESULT STDMETHODCALLTYPE hCreateIB(IDirect3DDevice9* d, UINT n, DWORD u, D3DFORMAT f, D3DPOOL p, IDirect3DIndexBuffer9** o, HANDLE* s) {
    const DWORD u0 = u; const D3DPOOL p0 = p;
    FixPool(p, u, 16);
    if (p0 == D3DPOOL_DEFAULT && (u0 & D3DUSAGE_DYNAMIC) && (PoolMask() & 1024)) u &= ~(DWORD)(D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY);   // 1024: the game's own dynamic index buffers become plain ones
    if (p != p0 && (PoolMask() & 256)) u &= ~(DWORD)(D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY);   // 256: moved index buffers are plain (the driver layer keeps its own copy and uploads it)
    HRESULT hr = oCreateIB(d, n, u, f, p, o, s);
    if (SUCCEEDED(hr) && o && *o && getenv("FSFIX_IBDESC")) {
        if (!g_ibAskedInit) { g_ibAskedInit = true; InitializeCriticalSection(&g_ibAskedCs); void* x = HookVtbl(*o, 13, (void*)&hIbDesc); if (x) oIbDesc = (IbDesc_t)x; }
        EnterCriticalSection(&g_ibAskedCs);
        if (p != p0 || u != u0) g_ibAsked[*o] = IbAsked{u0, p0}; else g_ibAsked.erase(*o);
        LeaveCriticalSection(&g_ibAskedCs);
    }
    if (SUCCEEDED(hr) && o && *o && p != p0 && (PoolMask() & 512) && !BufLog()) {
        if (!g_shInit) {
            InitializeCriticalSection(&g_shCs);
            void* x = HookVtbl(*o, 11, (void*)&hShLock); if (x) oShLock = (ShLock_t)x;
            x = HookVtbl(*o, 12, (void*)&hShUnlock); if (x) oShUnlock = (ShUnlock_t)x;
            x = HookVtbl(*o, 2, (void*)&hShRelease); if (x) oShRelease = (ShRelease_t)x;
            g_shInit = oShLock && oShUnlock && oShRelease;
            Log("d3d: managed index buffers are kept in memory of ours (%s)", g_shInit ? "on" : "hook failed");
        }
        if (g_shInit) {
            EnterCriticalSection(&g_shCs);
            IbShadow sh{(BYTE*)calloc(n ? n : 4, 1), n, 0}; sh.sum = ShSum(sh.mem, n);
            auto old = g_sh.find(*o); if (old != g_sh.end()) free(old->second.mem);
            g_sh[*o] = sh;
            LeaveCriticalSection(&g_shCs);
        }
    }
    if (BufLog() && SUCCEEDED(hr) && o && *o) {
        if (!g_ibInit) { g_ibInit = true; InitializeCriticalSection(&g_ibCs); g_ibStart = GetTickCount(); void* x = HookVtbl(*o, 11, (void*)&hIbLock); if (x) oIbLock = (IbLock_t)x; }
        EnterCriticalSection(&g_ibCs);
        static int id; g_ib[*o] = IbInfo{++id, n, u0, (int)p0, 0, GetTickCount()};
        if (id <= 40 || GetTickCount() - g_ibStart > 30000) Log("ib: #%d created at %lu ms: %u bytes, format %d, usage 0x%lX, pool %d (given to the driver as usage 0x%lX, pool %d)", id, GetTickCount() - g_ibStart, n, (int)f, u0, (int)p0, u, (int)p);
        LeaveCriticalSection(&g_ibCs);
    }
    return hr;
}

static HRESULT STDMETHODCALLTYPE hCreateDevice(IDirect3D9* self, UINT ad, D3DDEVTYPE type, HWND wnd, DWORD flags,
                                               D3DPRESENT_PARAMETERS* pp, IDirect3DDevice9** out) {
    g_gameWnd = wnd;
    g_d3d = self; g_adapter = ad;
    FixPP(pp, "CreateDevice");
    HRESULT hr = oCreateDevice(self, ad, type, wnd, flags, pp, out);
    if (FAILED(hr) && g_vsyncLock) {
        Log("pacing: screen lock refused (0x%08X), using the timer", hr);
        g_lockFailed = true; g_vsyncLock = 0; pp->PresentationInterval = g_gameInterval;
        hr = oCreateDevice(self, ad, type, wnd, flags, pp, out);
    }
    if (g_vsyncLock) pp->PresentationInterval = g_gameInterval;
    Log("CreateDevice(flags=0x%X wnd=%p) -> 0x%08X", flags, wnd, hr);
    if (SUCCEEDED(hr) && *out) {
        void* o = HookVtbl(*out, 17, (void*)&hPresent); if (o) oPresent = (Present_t)o;
        o = HookVtbl(*out, 16, (void*)&hReset); if (o) oReset = (Reset_t)o;
        Flash_Install(*out);
        o = HookVtbl(*out, 10, (void*)&hSetCurProp); if (o) oSetCurProp = (SetCurProp_t)o;
        o = HookVtbl(*out, 12, (void*)&hShowCur); if (o) oShowCur = (ShowCur_t)o;
        o = HookVtbl(*out, 18, (void*)&hGetBackBuffer); if (o) oGetBackBuffer = (GetBackBuffer_t)o;
        o = HookVtbl(*out, 38, (void*)&hGetRenderTarget); if (o) oGetRenderTarget = (GetRenderTarget_t)o;
        extern bool g_offscreen;
        if (g_test || AtlasClearOn()) { o = HookVtbl(*out, 43, (void*)&hClear); if (o) oClear = (Clear_t)o; }
        if (AtlasPad()) { o = HookVtbl(*out, 29, (void*)&hCreateDS); if (o) oCreateDS = (CreateDS_t)o; if (!g_test && !ExPath()) { o = HookVtbl(*out, 23, (void*)&hCreateTex); if (o) oCreateTex = (CreateTex_t)o; } }
        if (ShadowBias() >= 0) { o = HookVtbl(*out, 106, (void*)&hCreatePS); if (o) oCreatePS = (CreatePS_t)o; }
        if (g_test) { o = HookVtbl(*out, 23, (void*)&hCreateTex); if (o) oCreateTex = (CreateTex_t)o; o = HookVtbl(*out, 37, (void*)&hSetRT); if (o) oSetRT = (SetRT_t)o; o = HookVtbl(*out, 94, (void*)&hSetVSC); if (o) oSetVSC = (SetVSC_t)o; o = HookVtbl(*out, 82, (void*)&hDIP); if (o) oDIP = (DIP_t)o; o = HookVtbl(*out, 81, (void*)&hDP); if (o) oDP = (DP_t)o; o = HookVtbl(*out, 83, (void*)&hDPUP); if (o) oDPUP = (DPUP_t)o; o = HookVtbl(*out, 84, (void*)&hDIPUP); if (o) oDIPUP = (DIPUP_t)o; }
        if (!g_test && g_cfg.menuCap > 0) { o = HookVtbl(*out, 82, (void*)&hDIP); if (o) oDIP = (DIP_t)o; }
        if (!g_test && ExPath()) { o = HookVtbl(*out, 23, (void*)&hCreateTex); if (o) oCreateTex = (CreateTex_t)o; }
        if (ExPath() && TexCheckMode()) { o = HookVtbl(*out, 65, (void*)&hSetTex); if (o) oSetTex = (SetTex_t)o; }
        if (ExPath()) {
            o = HookVtbl(*out, 24, (void*)&hCreateVol); if (o) oCreateVol = (CreateVol_t)o;
            o = HookVtbl(*out, 25, (void*)&hCreateCube); if (o) oCreateCube = (CreateCube_t)o;
            o = HookVtbl(*out, 26, (void*)&hCreateVB); if (o) oCreateVB = (CreateVB_t)o;
            o = HookVtbl(*out, 27, (void*)&hCreateIB); if (o) oCreateIB = (CreateIB_t)o;
        }
        ScaleCreate(*out);
    }
    GameView(pp);
    { extern void Flash_SetUnit(float); Flash_SetUnit(pp->BackBufferHeight / 720.0f); }
    return hr;
}

void* WINAPI Hook_Direct3DCreate9(UINT sdk) {
    QueryPerformanceFrequency(&g_freq);
    static Create9_t real = (Create9_t)GetProcAddress(LoadLibraryA("d3d9.dll"), "Direct3DCreate9");
    IDirect3D9* d = nullptr;
    extern bool g_offscreen;
    if (ExPath()) {  // a hidden desktop only allows the WDDM (9Ex) path; DynamicTextures=1 asks for it too
        typedef HRESULT(WINAPI * CreateEx_t)(UINT, IDirect3D9Ex**);
        auto ex = (CreateEx_t)GetProcAddress(LoadLibraryA("d3d9.dll"), "Direct3DCreate9Ex");
        IDirect3D9Ex* dx = nullptr;
        if (ex && SUCCEEDED(ex(sdk, &dx))) d = dx;
        Log("d3d: using Direct3D9Ex (%p)", d);
    }
    if (!d) d = real(sdk);
    Log("Direct3DCreate9(%u) -> %p", sdk, d);
    if (d && getenv("FSFIX_MODES")) {
        for (D3DFORMAT f : {D3DFMT_X8R8G8B8, D3DFMT_A8R8G8B8, D3DFMT_R5G6B5, D3DFMT_A2R10G10B10}) {
            UINT n = d->GetAdapterModeCount(0, f); char line[1200]; int at = sprintf_s(line, "modes fmt %d (%u):", (int)f, n);
            for (UINT i = 0; i < n && at < 1100; i++) { D3DDISPLAYMODE m; if (SUCCEEDED(d->EnumAdapterModes(0, f, i, &m))) at += sprintf_s(line + at, sizeof line - at, " %ux%u@%u", m.Width, m.Height, m.RefreshRate); }
            Log("%s", line);
        }
        D3DDISPLAYMODE cur; if (SUCCEEDED(d->GetAdapterDisplayMode(0, &cur))) Log("modes: current %ux%u@%u fmt %d", cur.Width, cur.Height, cur.RefreshRate, (int)cur.Format);
    }
    if (d) {
        void* o = HookVtbl(d, 16, (void*)&hCreateDevice); if (o) oCreateDevice = (CreateDevice_t)o;
        o = HookVtbl(d, 14, (void*)&hGetCaps); if (o) oGetCaps = (GetCaps_t)o;
    }
    return d;
}

















