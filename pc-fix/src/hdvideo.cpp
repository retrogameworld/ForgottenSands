#include "hdvideo.h"
#include <d3d11.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <vector>
#include <string>
#include <limits.h>
#include <math.h>

static const int RING = 6;

struct Slot { int idx = -1; std::vector<uint8_t> nv12; };   // Y rows then interleaved CbCr rows, pitch = width
struct Target { int idx = -1; uint8_t *y = nullptr, *cb = nullptr, *cr = nullptr; int yp = 0, cbp = 0, crp = 0; };

struct HdVideo {
    std::wstring path;
    int w = 0, h = 0, frames = 0;
    double fps = 119.88;
    Slot ring[RING];
    CRITICAL_SECTION cs;
    CONDITION_VARIABLE cvData, cvSpace, cvFill;
    int want = 0;
    int seekTo = -1;
    bool quit = false, ready = false, failed = false, eof = false;
    HANDLE thread = nullptr, initDone = nullptr;
    int lastDecoded = -1;
    // prefill: the decoder thread converts the next frame straight into the game's spare buffer
    Target fill;               // requested
    bool fillBusy = false;     // being written right now
    int fillDone = -1;         // frame index that is complete in fill's buffer
};

static void Fail(HdVideo* v, const char* what, HRESULT hr) {
    Log("movie: %s failed (0x%08X)", what, hr);
    v->failed = true;
}

static void Convert(const HdVideo* v, const Slot& s, const Target& t) {
    for (int r = 0; r < v->h; r++) memcpy(t.y + r * t.yp, &s.nv12[(size_t)r * v->w], v->w);
    const uint8_t* uv = &s.nv12[(size_t)v->w * v->h];
    int cw = v->w / 2;
    for (int r = 0; r < v->h / 2; r++) {
        const uint8_t* row = uv + (size_t)r * v->w;
        uint8_t* du = t.cb + r * t.cbp; uint8_t* dv = t.cr + r * t.crp;
        for (int c = 0; c < cw; c++) { du[c] = row[2 * c]; dv[c] = row[2 * c + 1]; }
    }
}

// do a pending prefill if its frame is decoded; returns true if work was done
static bool TryFill(HdVideo* v) {
    EnterCriticalSection(&v->cs);
    Target t = v->fill;
    const Slot* s = nullptr;
    if (t.idx >= 0 && v->fillDone != t.idx)
        for (auto& r : v->ring) if (r.idx == t.idx) s = &r;
    if (!s) { LeaveCriticalSection(&v->cs); return false; }
    v->fillBusy = true;
    LeaveCriticalSection(&v->cs);
    Convert(v, *s, t);   // the slot can't be reused meanwhile: only this thread replaces slots
    EnterCriticalSection(&v->cs);
    v->fillBusy = false;
    if (v->fill.idx == t.idx && v->fill.y == t.y) v->fillDone = t.idx;
    LeaveCriticalSection(&v->cs);
    WakeAllConditionVariable(&v->cvFill);
    return true;
}

static DWORD WINAPI DecodeThread(LPVOID p) {
    auto v = (HdVideo*)p;
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    MFStartup(MF_VERSION, MFSTARTUP_LITE);
    ID3D11Device* dev = nullptr; ID3D11DeviceContext* ctx = nullptr;
    IMFDXGIDeviceManager* mgr = nullptr; UINT token = 0;
    IMFAttributes* attr = nullptr; IMFSourceReader* rd = nullptr;
    ID3D11Texture2D* staging = nullptr;
    D3D_FEATURE_LEVEL fl[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0};
    do {
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_VIDEO_SUPPORT, fl, 3, D3D11_SDK_VERSION, &dev, nullptr, &ctx);
        if (FAILED(hr)) { Fail(v, "D3D11 device", hr); break; }
        ID3D10Multithread* mt = nullptr;
        if (SUCCEEDED(dev->QueryInterface(__uuidof(ID3D10Multithread), (void**)&mt))) { mt->SetMultithreadProtected(TRUE); mt->Release(); }
        if (FAILED(hr = MFCreateDXGIDeviceManager(&token, &mgr)) || FAILED(hr = mgr->ResetDevice(dev, token))) { Fail(v, "DXGI manager", hr); break; }
        MFCreateAttributes(&attr, 3);
        attr->SetUnknown(MF_SOURCE_READER_D3D_MANAGER, mgr);
        attr->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);
        if (FAILED(hr = MFCreateSourceReaderFromURL(v->path.c_str(), attr, &rd))) { Fail(v, "open file", hr); break; }
        IMFMediaType* mt2 = nullptr;
        MFCreateMediaType(&mt2);
        mt2->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        mt2->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
        hr = rd->SetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, mt2);
        mt2->Release();
        if (FAILED(hr)) { Fail(v, "NV12 output (HEVC decoder missing?)", hr); break; }
        IMFMediaType* cur = nullptr;
        rd->GetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, &cur);
        UINT32 W = 0, H = 0, num = 0, den = 1;
        MFGetAttributeSize(cur, MF_MT_FRAME_SIZE, &W, &H);
        MFGetAttributeRatio(cur, MF_MT_FRAME_RATE, &num, &den);
        MFVideoArea area; UINT32 cbArea = 0;   // coded size is padded (2176): use the visible area (2160)
        if (SUCCEEDED(cur->GetBlob(MF_MT_MINIMUM_DISPLAY_APERTURE, (UINT8*)&area, sizeof area, &cbArea)) && cbArea == sizeof area &&
            area.Area.cx > 0 && area.Area.cy > 0 && (UINT32)area.Area.cx <= W && (UINT32)area.Area.cy <= H) {
            W = (UINT32)area.Area.cx; H = (UINT32)area.Area.cy;
        } else if (SUCCEEDED(cur->GetBlob(MF_MT_GEOMETRIC_APERTURE, (UINT8*)&area, sizeof area, &cbArea)) && cbArea == sizeof area &&
                   area.Area.cx > 0 && area.Area.cy > 0 && (UINT32)area.Area.cy <= H) {
            W = (UINT32)area.Area.cx; H = (UINT32)area.Area.cy;
        } else if (H > W * 9 / 16 && H - W * 9 / 16 < 64) {
            H = W * 9 / 16;   // 16:9 movie stored with encoder padding
        }
        cur->Release();
        v->w = (int)W; v->h = (int)H;
        if (num && den) v->fps = double(num) / double(den);
        PROPVARIANT dur; PropVariantInit(&dur);
        if (SUCCEEDED(rd->GetPresentationAttribute(MF_SOURCE_READER_MEDIASOURCE, MF_PD_DURATION, &dur)))
            v->frames = (int)llround(double(dur.uhVal.QuadPart) / 1e7 * v->fps);
        D3D11_TEXTURE2D_DESC sd = {};
        sd.Width = W; sd.Height = H; sd.MipLevels = 1; sd.ArraySize = 1; sd.Format = DXGI_FORMAT_NV12;
        sd.SampleDesc.Count = 1; sd.Usage = D3D11_USAGE_STAGING; sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(hr = dev->CreateTexture2D(&sd, nullptr, &staging))) { Fail(v, "staging texture", hr); break; }
        for (auto& s : v->ring) s.nv12.resize((size_t)W * H * 3 / 2);
        v->ready = true;
    } while (0);
    SetEvent(v->initDone);

    int discardBelow = 0;
    while (v->ready) {
        if (TryFill(v)) continue;
        EnterCriticalSection(&v->cs);
        for (;;) {
            if (v->quit || v->seekTo >= 0) break;
            if (v->fill.idx >= 0 && v->fillDone != v->fill.idx) {
                bool have = false;
                for (auto& r : v->ring) if (r.idx == v->fill.idx) have = true;
                if (have) break;   // a prefill can be done now
            }
            if (!v->eof && v->lastDecoded < v->want + RING - 2) break;
            SleepConditionVariableCS(&v->cvSpace, &v->cs, 100);
        }
        bool quit = v->quit;
        int seek = v->seekTo;
        if (seek >= 0) {
            v->seekTo = -1;
            for (auto& s : v->ring) s.idx = -1;
            v->lastDecoded = seek - 1;
            v->eof = false;
        }
        bool decode = !v->eof && v->lastDecoded < v->want + RING - 2;
        LeaveCriticalSection(&v->cs);
        if (quit) break;
        if (seek >= 0) {
            PROPVARIANT pv; PropVariantInit(&pv);
            pv.vt = VT_I8; pv.hVal.QuadPart = (LONGLONG)(double(seek) / v->fps * 1e7);
            rd->SetCurrentPosition(GUID_NULL, pv);
            discardBelow = seek;
            decode = true;
            Log("movie: seek to frame %d", seek);
        }
        if (!decode) continue;
        DWORD flags = 0; LONGLONG ts = 0; IMFSample* smp = nullptr;
        hr = rd->ReadSample(MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, nullptr, &flags, &ts, &smp);
        if (FAILED(hr) || (flags & MF_SOURCE_READERF_ENDOFSTREAM) || !smp) {
            if (smp) smp->Release();
            if (FAILED(hr) || (flags & MF_SOURCE_READERF_ENDOFSTREAM)) {
                EnterCriticalSection(&v->cs); v->eof = true; LeaveCriticalSection(&v->cs);
                WakeAllConditionVariable(&v->cvData);
            }
            continue;
        }
        int idx = (int)llround(double(ts) / 1e7 * v->fps);
        if (idx < discardBelow) { smp->Release(); continue; }
        EnterCriticalSection(&v->cs);
        bool stale = idx < v->want - 1 && idx != v->fill.idx;   // the game is already past it: don't read it back
        if (stale && idx > v->lastDecoded) v->lastDecoded = idx;
        LeaveCriticalSection(&v->cs);
        if (stale) { smp->Release(); continue; }
        IMFMediaBuffer* buf = nullptr; IMFDXGIBuffer* dx = nullptr; ID3D11Texture2D* tex = nullptr; UINT sub = 0;
        bool ok = false;
        if (SUCCEEDED(smp->GetBufferByIndex(0, &buf)) && SUCCEEDED(buf->QueryInterface(__uuidof(IMFDXGIBuffer), (void**)&dx)) &&
            SUCCEEDED(dx->GetResource(__uuidof(ID3D11Texture2D), (void**)&tex)) && SUCCEEDED(dx->GetSubresourceIndex(&sub))) {
            D3D11_BOX box = {0, 0, 0, (UINT)v->w, (UINT)v->h, 1};
            ctx->CopySubresourceRegion(staging, 0, 0, 0, 0, tex, sub, &box);
            D3D11_MAPPED_SUBRESOURCE m;
            if (SUCCEEDED(ctx->Map(staging, 0, D3D11_MAP_READ, 0, &m))) {
                EnterCriticalSection(&v->cs);
                int si = -1;   // oldest slot that isn't the one being prefilled
                for (int i = 0; i < RING; i++)
                    if (!(v->fillBusy && v->ring[i].idx == v->fill.idx) && (si < 0 || v->ring[i].idx < v->ring[si].idx)) si = i;
                v->ring[si].idx = -1;
                LeaveCriticalSection(&v->cs);
                Slot& s = v->ring[si];
                const uint8_t* src = (const uint8_t*)m.pData;
                for (int r = 0; r < v->h; r++) memcpy(&s.nv12[(size_t)r * v->w], src + (size_t)r * m.RowPitch, v->w);
                const uint8_t* uv = src + (size_t)m.RowPitch * v->h;
                uint8_t* duv = &s.nv12[(size_t)v->w * v->h];
                for (int r = 0; r < v->h / 2; r++) memcpy(duv + (size_t)r * v->w, uv + (size_t)r * m.RowPitch, v->w);
                ctx->Unmap(staging, 0);
                EnterCriticalSection(&v->cs);
                s.idx = idx;
                if (idx > v->lastDecoded) v->lastDecoded = idx;
                LeaveCriticalSection(&v->cs);
                WakeAllConditionVariable(&v->cvData);
                ok = true;
            }
        }
        if (!ok) { static int n; if (n++ < 5) Log("movie: could not read a decoded frame"); }
        if (tex) tex->Release(); if (dx) dx->Release(); if (buf) buf->Release();
        smp->Release();
    }
    if (staging) staging->Release();
    if (rd) rd->Release();
    if (attr) attr->Release();
    if (mgr) mgr->Release();
    if (ctx) ctx->Release();
    if (dev) dev->Release();
    MFShutdown();
    CoUninitialize();
    return 0;
}

HdVideo* Hd_Open(const wchar_t* path, int* w, int* h, int* frames) {
    if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) return nullptr;
    auto v = new HdVideo();
    v->path = path;
    InitializeCriticalSection(&v->cs);
    InitializeConditionVariable(&v->cvData);
    InitializeConditionVariable(&v->cvSpace);
    InitializeConditionVariable(&v->cvFill);
    v->initDone = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    v->thread = CreateThread(nullptr, 0, DecodeThread, v, 0, nullptr);
    WaitForSingleObject(v->initDone, 3000);
    if (!v->ready) { Hd_Close(v); return nullptr; }
    *w = v->w; *h = v->h; *frames = v->frames;
    return v;
}

// caller holds cs
static void NoteWant(HdVideo* v, int idx) {
    int oldest = INT_MAX;
    bool have = false;
    for (auto& s : v->ring) { if (s.idx >= 0 && s.idx < oldest) oldest = s.idx; if (s.idx == idx) have = true; }
    bool behind = oldest != INT_MAX && idx < oldest;
    bool farAhead = idx > v->lastDecoded + 90;
    if (!have && v->seekTo < 0 && (behind || farAhead) && !(v->eof && idx > v->lastDecoded)) v->seekTo = idx;
    v->want = idx;
}

void Hd_RequestFill(HdVideo* v, int idx, uint8_t* y, int yp, uint8_t* cb, int cbp, uint8_t* cr, int crp) {
    EnterCriticalSection(&v->cs);
    while (v->fillBusy) SleepConditionVariableCS(&v->cvFill, &v->cs, 50);
    Target t; t.idx = idx; t.y = y; t.cb = cb; t.cr = cr; t.yp = yp; t.cbp = cbp; t.crp = crp;
    v->fill = t;
    v->fillDone = -1;
    LeaveCriticalSection(&v->cs);
    WakeAllConditionVariable(&v->cvSpace);
}

bool Hd_TakeFill(HdVideo* v, int idx, uint8_t* y, int waitMs) {
    EnterCriticalSection(&v->cs);
    bool ok = false;
    if (v->fill.idx == idx && v->fill.y == y) {
        DWORD t0 = GetTickCount();
        while (v->fillDone != idx && (int)(GetTickCount() - t0) < waitMs) SleepConditionVariableCS(&v->cvFill, &v->cs, 5);
        ok = v->fillDone == idx;
    }
    while (v->fillBusy) SleepConditionVariableCS(&v->cvFill, &v->cs, 50);   // never leave it writing into a buffer
    v->fill.idx = -1;
    NoteWant(v, idx + 1);
    LeaveCriticalSection(&v->cs);
    WakeAllConditionVariable(&v->cvSpace);
    return ok;
}

bool Hd_CopyFrame(HdVideo* v, int idx, uint8_t* y, int yp, uint8_t* cb, int cbp, uint8_t* cr, int crp, int waitMs) {
    EnterCriticalSection(&v->cs);
    NoteWant(v, idx);
    WakeAllConditionVariable(&v->cvSpace);
    DWORD t0 = GetTickCount();
    Slot* s = nullptr;
    for (;;) {
        for (auto& r : v->ring) if (r.idx == idx) s = &r;
        if (s || v->failed) break;
        if ((int)(GetTickCount() - t0) >= waitMs) {   // not decoded yet: show the newest earlier frame instead
            for (auto& r : v->ring) if (r.idx >= 0 && r.idx < idx && r.idx > idx - 12 && (!s || r.idx > s->idx)) s = &r;
            break;
        }
        if (v->eof && v->seekTo < 0 && idx > v->lastDecoded) {  // past the end: show the last frame
            for (auto& r : v->ring) if (r.idx == v->lastDecoded) s = &r;
            break;
        }
        DWORD el = GetTickCount() - t0;
        if ((int)el >= waitMs) break;
        SleepConditionVariableCS(&v->cvData, &v->cs, waitMs - el);
    }
    if (s) { Target t; t.idx = idx; t.y = y; t.cb = cb; t.cr = cr; t.yp = yp; t.cbp = cbp; t.crp = crp; Convert(v, *s, t); }
    LeaveCriticalSection(&v->cs);
    WakeAllConditionVariable(&v->cvSpace);
    return s != nullptr;
}

void Hd_Close(HdVideo* v) {
    if (!v) return;
    EnterCriticalSection(&v->cs); v->quit = true; LeaveCriticalSection(&v->cs);
    WakeAllConditionVariable(&v->cvSpace);
    if (v->thread) { WaitForSingleObject(v->thread, 3000); CloseHandle(v->thread); }
    if (v->initDone) CloseHandle(v->initDone);
    DeleteCriticalSection(&v->cs);
    delete v;
}

