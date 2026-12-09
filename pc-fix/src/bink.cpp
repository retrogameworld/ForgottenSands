// HD movies: when Videos\HD\<name>.mp4 exists, the game gets 4K 120fps pictures from it while the original
// Bink file keeps running underneath for the sound and the game's timing (frame numbers stay in the original
// 29.97fps units, so subtitles and movie events are unchanged). Each original frame is shown as 4 HD frames.
// If the HD file is missing or can't be decoded, the original Bink movie plays exactly as before.
#include "common.h"
#include "hdvideo.h"
#include <map>
#include <string>
#include <math.h>

struct BINKPLANE { int Allocate; void* Buffer; unsigned BufferPitch; };
struct BINKFRAMEPLANESET { BINKPLANE YPlane, cRPlane, cBPlane, APlane; };
struct BINKFRAMEBUFFERS {
    int TotalFrames; unsigned YABufferWidth, YABufferHeight, cRcBBufferWidth, cRcBBufferHeight, FrameNum;
    BINKFRAMEPLANESET Frames[2];
};
// BINK struct (1.9): +0 Width, +4 Height, +8 Frames, +0xC FrameNum, +0x10 LastFrameNum, +0x14 FrameRate, +0x18 FrameRateDiv
static const int kMirror = 0x200;   // bytes of the real BINK struct mirrored into the fake one

typedef void*(__stdcall* Open_t)(const char*, unsigned);
typedef void(__stdcall* H_t)(void*);
typedef int(__stdcall* Hi_t)(void*);
typedef void(__stdcall* Goto_t)(void*, unsigned, int);
typedef int(__stdcall* Pause_t)(void*, int);
typedef void(__stdcall* Fb_t)(void*, BINKFRAMEBUFFERS*);
typedef void(__stdcall* Vol_t)(void*, unsigned, int);
typedef void(__stdcall* Mix_t)(void*, unsigned, unsigned*, int*, unsigned);
typedef unsigned(__stdcall* Track_t)(void*, unsigned);

static Open_t rOpen; static H_t rClose, rNextFrame; static Hi_t rWait, rDoFrame, rShouldSkip;
static Goto_t rGoto; static Pause_t rPause; static Fb_t rGetFb, rRegFb; static Vol_t rSetVolume; static Mix_t rSetMix;
static Track_t rGetTrack;

struct Movie {
    uint8_t* fake;           // what the game holds (mirror of the real struct, HD size)
    void* real;
    HdVideo* hd;
    int hdW, hdH, hdFrames;
    int sub = 0;             // HD sub-frame 0..3 within the current original frame
    double t0 = 0;           // clock start (HD frame 0 is due at t0)
    double pausedAt = 0;
    bool started = false, realDone = false;
    BINKFRAMEBUFFERS realFb = {};
    void* realMem[2][3] = {};
    BINKFRAMEBUFFERS* gameFb = nullptr;
    int nextBuf = 0;
    std::string name;
    int shown = 0, missed = 0;
    double copyTime = 0, firstDo = 0, lastDo = 0;
    int prefilled = 0;
    int stShown = 0, stRepeat = 0, stSkipEvents = 0, stSkipped = 0; double stAt = 0;   // pacing statistics (5 s windows)
    bool skipped = false;    // skipped by the player: show black instead of the movie's last frames
    double tReal = 0, tNext = 0; int realFrames = 0, calls = 0;
};
static std::map<void*, Movie*> g_movies;
static CRITICAL_SECTION g_bcs;
static double g_qpf;
static double Now() { LARGE_INTEGER t; QueryPerformanceCounter(&t); return double(t.QuadPart) / g_qpf; }
static const double kHdFps = 11988.0 / 100.0;

static Movie* Find(void* h) {
    EnterCriticalSection(&g_bcs);
    auto it = g_movies.find(h);
    Movie* m = it == g_movies.end() ? nullptr : it->second;
    LeaveCriticalSection(&g_bcs);
    return m;
}
static void Sync(Movie* m) {
    __try { memcpy(m->fake, m->real, kMirror); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    ((unsigned*)m->fake)[0] = m->hdW;
    ((unsigned*)m->fake)[1] = m->hdH;
}
static unsigned RealFrameNum(Movie* m) { return ((unsigned*)m->real)[3]; }
static int HdIndex(Movie* m) { return (int)(RealFrameNum(m) - 1) * 4 + m->sub; }
static bool g_exactPacing;   // FSFIX_PACE=0: the old exact-due-time pacing (for comparison)
static double Due(Movie* m, int hdIdx) { return m->t0 + hdIdx / kHdFps; }

// ---- skipping the logo movies: Cross / Square / Options on the pad, or Enter / Space / Esc ----
bool Pad_SkipPressed();
static std::map<void*, std::string> g_logos;   // handle the game holds -> logo name
static bool g_skipAll;                         // one press skips every logo of the startup sequence
static void __stdcall hGoto(void* b, unsigned frame, int flags);
static void RemoteEnd(void* h);
// A logo skipped by the player jumps to its last frame, which the decoder cannot build without the frames in
// between: the picture flashed green for a moment. From the skip on, such a movie's picture is plain black
// until the game closes it. (Movies played without the HD wrapper; the wrapper does the same on its own.)
#include <set>
static std::map<void*, BINKFRAMEBUFFERS*> g_plainFb;     // movie -> the frame buffers the game registered for it
static std::set<void*> g_plainSkipped;
static void BlackOut(BINKFRAMEBUFFERS* fb) {
    if (!fb) return;
    __try {
        for (int i = 0; i < fb->TotalFrames && i < 2; i++) {
            BINKFRAMEPLANESET& f = fb->Frames[i];
            if (f.YPlane.Buffer) memset(f.YPlane.Buffer, 16, (size_t)f.YPlane.BufferPitch * fb->YABufferHeight);
            if (f.cRPlane.Buffer) memset(f.cRPlane.Buffer, 128, (size_t)f.cRPlane.BufferPitch * fb->cRcBBufferHeight);
            if (f.cBPlane.Buffer) memset(f.cBPlane.Buffer, 128, (size_t)f.cBPlane.BufferPitch * fb->cRcBBufferHeight);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
static void PlainSkipped(void* b) {
    BINKFRAMEBUFFERS* fb = nullptr;
    EnterCriticalSection(&g_bcs);
    g_plainSkipped.insert(b);
    auto it = g_plainFb.find(b); if (it != g_plainFb.end()) fb = it->second;
    LeaveCriticalSection(&g_bcs);
    BlackOut(fb);
}
static bool PlainIsSkipped(void* b, BINKFRAMEBUFFERS** fb) {
    EnterCriticalSection(&g_bcs);
    bool sk = g_plainSkipped.count(b) != 0;
    auto it = g_plainFb.find(b); *fb = it != g_plainFb.end() ? it->second : nullptr;
    LeaveCriticalSection(&g_bcs);
    return sk;
}
struct Movie; static Movie* Find(void* h);
static bool SkipPressed() {
    if (Pad_SkipPressed()) return true;
    if (g_test) return false;                  // test runs never read the real keyboard
    DWORD pid = 0; GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    if (pid != GetCurrentProcessId()) return false;
    return (GetAsyncKeyState(VK_RETURN) | GetAsyncKeyState(VK_SPACE) | GetAsyncKeyState(VK_ESCAPE)) & 0x8000;
}
static void MaybeSkip(void* b, void* real) {
    if (!g_cfg.skipLogos) return;
    EnterCriticalSection(&g_bcs);
    auto it = g_logos.find(b);
    bool logo = it != g_logos.end();
    std::string name = logo ? it->second : "";
    LeaveCriticalSection(&g_bcs);
    if (!logo) return;
    if (!g_skipAll && g_cfg.skipLogos == 2) { g_skipAll = true; Log("movie: logos skipped by themselves (SkipLogos=2)"); }   // slower phones: the start loads while the logos play
    if (!g_skipAll && SkipPressed()) { g_skipAll = true; Log("movie: skip pressed"); }
    if (!g_skipAll) return;
    unsigned frames = ((unsigned*)real)[2], cur = ((unsigned*)real)[3];
    if (frames > 2 && cur < frames - 1) {
        Log("movie: skipping %s (frame %u of %u)", name.c_str(), cur, frames);
        Movie* wrapped = Find(b);
        if (wrapped) wrapped->skipped = true;
        RemoteEnd(b);
        hGoto(b, frames - 1, 1);
        if (!wrapped) PlainSkipped(b);
    }
}
static void NoteLogo(void* handle, const std::string& stem) {
    std::string s = stem; for (auto& ch : s) ch = (char)tolower((unsigned char)ch);
    if (s == "ubi_new_logo" || s == "taglogo") { EnterCriticalSection(&g_bcs); g_logos[handle] = stem; LeaveCriticalSection(&g_bcs); }
}

// ---- handheld (Android app): the app shows the HD version of a movie with the device's own video decoder over
// the game's picture. The game's original movie keeps running underneath for sound and timing; the app is told
// when a movie starts, where it is (so it can stay in step), when it is paused, and when it ends or is skipped.
bool Starter_Active(); void Starter_Post(const std::string& msg);
struct Remote { std::string name; bool started; unsigned lastSent; };
static std::map<void*, Remote> g_remote;
static unsigned RemoteMs(void* h) { const unsigned* r = (const unsigned*)h; unsigned cur = r[3] ? r[3] - 1 : 0; return r[5] ? (unsigned)((unsigned long long)cur * 1000 * r[6] / r[5]) : 0; }
static void RemoteOpen(void* h, const std::string& stem) {
    if (!Starter_Active()) return;
    EnterCriticalSection(&g_bcs); g_remote[h] = Remote{stem, false, 0}; LeaveCriticalSection(&g_bcs);
}
static void RemoteFrame(void* h) {           // at every frame the game shows of such a movie
    if (!Starter_Active()) return;
    std::string msg;
    EnterCriticalSection(&g_bcs);
    auto it = g_remote.find(h);
    if (it != g_remote.end()) {
        Remote& r = it->second; const unsigned cur = ((const unsigned*)h)[3];
        char t[96];
        if (!r.started) { r.started = true; r.lastSent = cur; sprintf_s(t, "m|start|%s|%u|", r.name.c_str(), RemoteMs(h)); msg = t; }
        else if (cur >= r.lastSent + 8 || cur < r.lastSent) { r.lastSent = cur; sprintf_s(t, "m|pos|%s|%u|", r.name.c_str(), RemoteMs(h)); msg = t; }
    }
    LeaveCriticalSection(&g_bcs);
    if (!msg.empty()) Starter_Post(msg);
}
static void RemoteEnd(void* h) {
    if (!Starter_Active()) return;
    std::string msg;
    EnterCriticalSection(&g_bcs);
    auto it = g_remote.find(h);
    if (it != g_remote.end()) { if (it->second.started) msg = "m|end|" + it->second.name + "|0|"; g_remote.erase(it); }
    LeaveCriticalSection(&g_bcs);
    if (!msg.empty()) Starter_Post(msg);
}
static void RemotePause(void* h, int paused) {
    if (!Starter_Active()) return;
    std::string msg;
    EnterCriticalSection(&g_bcs);
    auto it = g_remote.find(h);
    if (it != g_remote.end() && it->second.started) msg = std::string(paused ? "m|pause|" : "m|resume|") + it->second.name + "|" + std::to_string(RemoteMs(h)) + "|";
    LeaveCriticalSection(&g_bcs);
    if (!msg.empty()) Starter_Post(msg);
}

static void* __stdcall hOpen(const char* name, unsigned flags) {
    void* real = rOpen(name, flags);
    if (!real || (flags & 0x00800000) || !name) return real;   // opened from a file handle: leave it alone
    const char* base = strrchr(name, '\\'); base = base ? base + 1 : name;
    const char* fs = strrchr(base, '/'); if (fs) base = fs + 1;
    std::string stem(base);
    size_t dot = stem.rfind('.'); if (dot != std::string::npos) stem.resize(dot);
    wchar_t path[MAX_PATH];
    extern std::string Files_VideosDir();
    swprintf_s(path, L"%hs\\HD\\%hs.mp4", Files_VideosDir().c_str(), stem.c_str());
    unsigned* r = (unsigned*)real;
    Log("movie: open %s (%ux%u, %u frames, %u/%u fps, flags 0x%X)", name, r[0], r[1], r[2], r[5], r[6], flags);
    if (g_cfg.hdMovies == 0) { NoteLogo(real, stem); RemoteOpen(real, stem); return real; }
    int w = 0, h = 0, n = 0;
    HdVideo* hd = Hd_Open(path, &w, &h, &n);
    if (!hd) { Log("movie: no HD version used for %s", stem.c_str()); NoteLogo(real, stem); return real; }
    if (w % 32 || h % 2) { Hd_Close(hd); NoteLogo(real, stem); return real; }
    auto m = new Movie();
    m->real = real; m->hd = hd; m->hdW = w; m->hdH = h; m->hdFrames = n; m->name = stem;
    m->fake = (uint8_t*)calloc(1, 0x1000);
    Sync(m);
    EnterCriticalSection(&g_bcs); g_movies[m->fake] = m; LeaveCriticalSection(&g_bcs);
    Log("movie: %s plays in HD %dx%d, %d frames (original %u)", stem.c_str(), w, h, n, r[2]);
    NoteLogo(m->fake, stem);
    return m->fake;
}

static void __stdcall hClose(void* b) {
    EnterCriticalSection(&g_bcs); g_logos.erase(b); LeaveCriticalSection(&g_bcs);
    Movie* m = Find(b);
    if (!m) { RemoteEnd(b); EnterCriticalSection(&g_bcs); g_plainFb.erase(b); g_plainSkipped.erase(b); LeaveCriticalSection(&g_bcs); rClose(b); return; }
    Log("movie: %s timing: %d DoFrame calls, %d original frames decoded (%.1f ms total), NextFrame %.1f ms total", m->name.c_str(), m->calls, m->realFrames, m->tReal * 1000, m->tNext * 1000);
    Log("movie: close %s (%d HD frames shown in %.2f s, %d late, %d prefilled, %.2f ms per frame on the game thread)", m->name.c_str(), m->shown, m->lastDo - m->firstDo, m->missed, m->prefilled, m->shown ? m->copyTime * 1000 / (m->shown + m->missed) : 0.0);
    EnterCriticalSection(&g_bcs); g_movies.erase(b); LeaveCriticalSection(&g_bcs);
    rClose(m->real);
    Hd_Close(m->hd);
    for (auto& f : m->realMem) for (auto p : f) if (p) _aligned_free(p);
    free(m->fake);
    delete m;
}

static void __stdcall hGetFb(void* b, BINKFRAMEBUFFERS* fb) {
    Movie* m = Find(b);
    if (!m) { rGetFb(b, fb); return; }
    rGetFb(m->real, &m->realFb);
    *fb = m->realFb;
    fb->YABufferWidth = m->hdW; fb->YABufferHeight = m->hdH;
    fb->cRcBBufferWidth = m->hdW / 2; fb->cRcBBufferHeight = m->hdH / 2;
    fb->FrameNum = 0;
    for (auto& f : fb->Frames) { f.APlane.Allocate = 0; f.YPlane.Buffer = f.cRPlane.Buffer = f.cBPlane.Buffer = f.APlane.Buffer = nullptr; }
}

static void __stdcall hRegFb(void* b, BINKFRAMEBUFFERS* fb) {
    Movie* m = Find(b);
    if (!m) { EnterCriticalSection(&g_bcs); g_plainFb[b] = fb; LeaveCriticalSection(&g_bcs); rRegFb(b, fb); return; }
    m->gameFb = fb;
    Log("movie: %s frame buffers: %d set(s), Y pitch %u", m->name.c_str(), fb->TotalFrames, fb->Frames[0].YPlane.BufferPitch);
    // the original Bink decodes into our own small buffers (its picture is not shown)
    BINKFRAMEBUFFERS& r = m->realFb;
    for (int i = 0; i < r.TotalFrames && i < 2; i++) {
        BINKPLANE* p[4] = {&r.Frames[i].YPlane, &r.Frames[i].cRPlane, &r.Frames[i].cBPlane, &r.Frames[i].APlane};
        unsigned ww[4] = {r.YABufferWidth, r.cRcBBufferWidth, r.cRcBBufferWidth, r.YABufferWidth};
        unsigned hh[4] = {r.YABufferHeight, r.cRcBBufferHeight, r.cRcBBufferHeight, r.YABufferHeight};
        for (int k = 0; k < 4; k++) {
            if (!p[k]->Allocate) continue;
            void* mem = _aligned_malloc(ww[k] * hh[k], 64);
            if (k < 3) m->realMem[i][k] = mem;
            p[k]->Buffer = mem; p[k]->BufferPitch = ww[k];
        }
    }
    rRegFb(m->real, &r);
    Sync(m);
}

static int __stdcall hWait(void* b) {
    Movie* m = Find(b);
    MaybeSkip(b, m ? m->real : b);
    if (!m) return rWait(b);
    if (!m->started || m->pausedAt) return m->pausedAt ? 1 : 0;
    // Clock position relative to the frame about to be shown, in HD frames. With the game at the movie's own
    // rate this stays constant, so the picture advances exactly one frame per rendered frame. Only when it
    // leaves the band (-0.75 .. +1.25) is a frame repeated or skipped. (Waiting for the exact due time made
    // frames repeat and skip in turns whenever the two clocks were nearly in step.)
    const double err = (Now() - m->t0) * kHdFps - HdIndex(m);
    const bool wait = g_exactPacing ? err < 0.0 : err < -0.75;
    if (wait) m->stRepeat++;
    return wait ? 1 : 0;
}

static int __stdcall hDoFrame(void* b) {
    Movie* m = Find(b);
    if (!m) { RemoteFrame(b); int r = rDoFrame(b); BINKFRAMEBUFFERS* fb; if (PlainIsSkipped(b, &fb)) BlackOut(fb); return r; }
    int ret = 0;
    if (!m->realDone) { double a = Now(); ret = rDoFrame(m->real); m->tReal += Now() - a; m->realFrames++; m->realDone = true; }   // sound + original timing
    m->calls++;
    if (!m->started) { m->started = true; m->t0 = Now() - (HdIndex(m) + 0.25) / kHdFps; }
    if (m->gameFb && m->gameFb->TotalFrames > 0) {
        int T = m->gameFb->TotalFrames > 2 ? 2 : m->gameFb->TotalFrames;
        int k = m->nextBuf % T;
        BINKFRAMEPLANESET& f = m->gameFb->Frames[k];
        if (f.YPlane.Buffer && f.cRPlane.Buffer && f.cBPlane.Buffer) {
            int idx = HdIndex(m);
            if (idx >= m->hdFrames) idx = m->hdFrames - 1;
            double c0 = Now();
            if (!m->firstDo) m->firstDo = c0;
            m->lastDo = c0;
            if (m->skipped) {   // black picture (Y 16, Cb/Cr 128) until the game closes the movie
                Hd_TakeFill(m->hd, idx, nullptr, 0);   // cancels any frame the decoder thread was asked to write
                for (int i = 0; i < T; i++) {
                    BINKFRAMEPLANESET& s = m->gameFb->Frames[i];
                    if (!s.YPlane.Buffer || !s.cBPlane.Buffer || !s.cRPlane.Buffer) continue;
                    for (int r = 0; r < m->hdH; r++) memset((uint8_t*)s.YPlane.Buffer + r * s.YPlane.BufferPitch, 16, m->hdW);
                    for (int r = 0; r < m->hdH / 2; r++) { memset((uint8_t*)s.cBPlane.Buffer + r * s.cBPlane.BufferPitch, 128, m->hdW / 2); memset((uint8_t*)s.cRPlane.Buffer + r * s.cRPlane.BufferPitch, 128, m->hdW / 2); }
                }
                m->gameFb->FrameNum = k; m->nextBuf++;
                Sync(m);
                return ret;
            }
            // normally the decoder thread has already written this frame into the spare buffer
            bool got = Hd_TakeFill(m->hd, idx, (uint8_t*)f.YPlane.Buffer, 6);
            if (got) m->prefilled++;
            else got = Hd_CopyFrame(m->hd, idx, (uint8_t*)f.YPlane.Buffer, f.YPlane.BufferPitch, (uint8_t*)f.cBPlane.Buffer,
                                    f.cBPlane.BufferPitch, (uint8_t*)f.cRPlane.Buffer, f.cRPlane.BufferPitch, m->shown ? 6 : 1000);
            m->copyTime += Now() - c0;
            if (got) {
                m->gameFb->FrameNum = k;
                m->nextBuf++;
                m->shown++;
            } else m->missed++;
            if (T == 2 && idx + 1 < m->hdFrames) {
                BINKFRAMEPLANESET& n = m->gameFb->Frames[m->nextBuf % T];
                if (n.YPlane.Buffer != f.YPlane.Buffer || !got)
                    if (n.YPlane.Buffer != f.YPlane.Buffer)
                        Hd_RequestFill(m->hd, idx + 1, (uint8_t*)n.YPlane.Buffer, n.YPlane.BufferPitch, (uint8_t*)n.cBPlane.Buffer,
                                       n.cBPlane.BufferPitch, (uint8_t*)n.cRPlane.Buffer, n.cRPlane.BufferPitch);
            }
        }
    }    Sync(m);
    return ret;
}

// next HD sub-frame; the original movie moves on every 4th one (and catches up if the game fell behind)
static void __stdcall hNextFrame(void* b) {
    Movie* m = Find(b);
    if (!m) { rNextFrame(b); return; }
    double a0 = Now();
    int target = HdIndex(m) + 1;
    if (m->started && !m->pausedAt) {
        const double clock = (Now() - m->t0) * kHdFps;
        if (g_exactPacing) { if ((int)floor(clock) > target) target = (int)floor(clock); }
        else if (clock - HdIndex(m) > 1.25) target = HdIndex(m) + 1 + (int)floor(clock - HdIndex(m) - 0.25 + 0.5);   // behind: skip ahead
        m->stShown++;
        if (target > HdIndex(m) + 1) { m->stSkipEvents++; m->stSkipped += target - HdIndex(m) - 1; }
        if (a0 - m->stAt > 5.0) {
            if (m->stAt > 0 && m->hdFrames > 1000) Log("movie: %s pacing, last 5 s: %d frames shown, %d repeated, %d skips (%d frames skipped)", m->name.c_str(), m->stShown, m->stRepeat, m->stSkipEvents, m->stSkipped);
            m->stAt = a0; m->stShown = m->stRepeat = m->stSkipEvents = m->stSkipped = 0;
        }
    }
    unsigned frames = ((unsigned*)m->real)[2];
    int maxIdx = (int)frames * 4 - 1;
    if (target > maxIdx) target = maxIdx;
    while ((int)(RealFrameNum(m) - 1) * 4 + 3 < target && RealFrameNum(m) < frames) {
        if (!m->realDone) rDoFrame(m->real);   // keep the sound fed for every original frame
        rNextFrame(m->real);
        m->realDone = false;
    }
    m->sub = target - (int)(RealFrameNum(m) - 1) * 4;
    if (m->sub < 0) m->sub = 0;
    if (m->sub > 3) m->sub = 3;   // last original frame: the game ends the movie itself
    m->tNext += Now() - a0;
    Sync(m);
}

static int __stdcall hShouldSkip(void* b) {
    Movie* m = Find(b);
    return m ? 0 : rShouldSkip(b);
}

static void __stdcall hGoto(void* b, unsigned frame, int flags) {
    Movie* m = Find(b);
    if (!m) { rGoto(b, frame, flags); return; }
    rGoto(m->real, frame, flags);
    m->realDone = false; m->sub = 0;
    if (m->started) m->t0 = Now() - HdIndex(m) / kHdFps;
    Log("movie: %s goto %u", m->name.c_str(), frame);
    Sync(m);
}

static int __stdcall hPause(void* b, int p) {
    Movie* m = Find(b);
    if (!m) { RemotePause(b, p); return rPause(b, p); }
    int r = rPause(m->real, p);
    double t = Now();
    if (p && !m->pausedAt) m->pausedAt = t;
    else if (!p && m->pausedAt) { if (m->started) m->t0 += t - m->pausedAt; m->pausedAt = 0; }
    Sync(m);
    return r;
}

static void __stdcall hSetVolume(void* b, unsigned t, int v) { Movie* m = Find(b); rSetVolume(m ? m->real : b, t, v); }
static void __stdcall hSetMix(void* b, unsigned t, unsigned* bins, int* v, unsigned n) { Movie* m = Find(b); rSetMix(m ? m->real : b, t, bins, v, n); }
static unsigned __stdcall hGetTrack(void* b, unsigned i) { Movie* m = Find(b); return rGetTrack(m ? m->real : b, i); }

template <class T> static void Hook(uintptr_t iat, T& orig, void* fn) {
    orig = *(T*)iat;
    WriteMem((void*)iat, &fn, 4);
}

void Bink_Install() {
    LARGE_INTEGER f; QueryPerformanceFrequency(&f); g_qpf = double(f.QuadPart);
    { char v[8]; g_exactPacing = GetEnvironmentVariableA("FSFIX_PACE", v, sizeof v) && v[0] == '0'; }
    InitializeCriticalSection(&g_bcs);
    Hook(0xF094E4, rOpen, (void*)&hOpen);
    Hook(0xF094E0, rClose, (void*)&hClose);
    Hook(0xF094D4, rWait, (void*)&hWait);
    Hook(0xF094D0, rDoFrame, (void*)&hDoFrame);
    Hook(0xF094C8, rNextFrame, (void*)&hNextFrame);
    Hook(0xF094CC, rShouldSkip, (void*)&hShouldSkip);
    Hook(0xF094C4, rGoto, (void*)&hGoto);
    Hook(0xF094C0, rPause, (void*)&hPause);
    Hook(0xF094BC, rGetFb, (void*)&hGetFb);
    Hook(0xF094B8, rRegFb, (void*)&hRegFb);
    Hook(0xF094EC, rSetVolume, (void*)&hSetVolume);
    Hook(0xF094B4, rSetMix, (void*)&hSetMix);
    Hook(0xF094F0, rGetTrack, (void*)&hGetTrack);
}











