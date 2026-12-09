// Achievements: the console achievement system is still in the PC exe. When the game unlocks one it calls the
// platform service's UnlockAchievement(player, id) (vtable 0xF93770 slot 0x3C), which the PC version left as an
// empty stub. We take that call, save the achievement (Game\achievements.ini) and show an Xbox-style pop-up.
#include "common.h"
#include "ach_table.h"
#include <d3d9.h>
#include <objidl.h>
#include <gdiplus.h>
#include <shlwapi.h>
#include <deque>
#include <time.h>

static char g_iniPath[MAX_PATH];
static CRITICAL_SECTION g_acs;
static std::deque<int> g_queue;      // achievements waiting to be shown
static int g_showing = 0;            // id on screen (0 = none)
static double g_showStart;
static IDirect3DTexture9* g_tex;
static UINT g_texW, g_texH, g_forH;  // texture size and the screen height it was made for
static ULONG_PTR g_gdiToken;
static LARGE_INTEGER g_qpf;

static double NowS() { LARGE_INTEGER t; QueryPerformanceCounter(&t); return double(t.QuadPart) / double(g_qpf.QuadPart); }
static const AchDef* Find(int id) { for (auto& a : kAch) if (a.id == id) return &a; return nullptr; }

bool Ach_IsUnlocked(int id) {
    char k[16]; sprintf_s(k, "%d", id);
    char v[64]; return GetPrivateProfileStringA("Unlocked", k, "", v, sizeof v, g_iniPath) > 0;
}

void Ach_Unlock(int id, const char* how) {
    const AchDef* a = Find(id);
    if (!a) { Log("achievement: unknown id %d", id); return; }
    if (Ach_IsUnlocked(id)) { Log("achievement: %d already unlocked", id); return; }
    char k[16], v[64]; sprintf_s(k, "%d", id);
    time_t t = time(nullptr); tm lt; localtime_s(&lt, &t); strftime(v, sizeof v, "%Y-%m-%d %H:%M", &lt);
    WritePrivateProfileStringA("Unlocked", k, v, g_iniPath);
    Log("achievement: unlocked %d (%ls, %dG) %s", id, a->name, a->gs, how);
    EnterCriticalSection(&g_acs); g_queue.push_back(id); LeaveCriticalSection(&g_acs);
}

// platform service slot 0x3C: bool UnlockAchievement(int player, int id) (thiscall, 2 stack args)
static bool __fastcall hUnlock(void* self, void*, int player, int id) {
    (void)self; (void)player;
    Ach_Unlock(id, "by the game");
    return true;
}

void Ach_Install() {
    QueryPerformanceFrequency(&g_qpf);
    InitializeCriticalSection(&g_acs);
    sprintf_s(g_iniPath, "%s\\achievements.ini", g_gameDir);
    uintptr_t slot = 0xF93770 + 0x3C;
    if (*(uintptr_t*)slot == 0x46FB00) {
        void* p = (void*)&hUnlock;
        WriteMem((void*)slot, &p, 4);
        int n = 0; for (auto& a : kAch) n += Ach_IsUnlocked(a.id);
        Log("achievements: hooked, %d of %d unlocked so far", n, kAchCount);
    } else Log("achievements: unlock slot not as expected, not hooked");
}

// ---------------------------------------------------------------- pop-up
extern const unsigned char kAchIconPng[]; extern const unsigned kAchIconPngSize;

static void MakeTexture(IDirect3DDevice9* d, const AchDef* a, UINT screenW, UINT screenH) {
    using namespace Gdiplus;
    if (!g_gdiToken) { GdiplusStartupInput in; GdiplusStartup(&g_gdiToken, &in, nullptr); }
    float s = screenH / 1080.0f;
    UINT W = (UINT)(560 * s), H = (UINT)(96 * s);
    Bitmap bmp(W, H, PixelFormat32bppPARGB);
    {
        Graphics g(&bmp);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
        g.Clear(Color(0, 0, 0, 0));
        // pill-shaped background
        float r = H / 2.0f;
        GraphicsPath path;
        path.AddArc(0.0f, 0.0f, 2 * r, (float)H - 1, 90, 180);
        path.AddArc((float)W - 2 * r - 1, 0.0f, 2 * r, (float)H - 1, 270, 180);
        path.CloseFigure();
        SolidBrush bg(Color(235, 28, 28, 30));
        g.FillPath(&bg, &path);
        Pen edge(Color(255, 90, 90, 95), 1.5f * s);
        g.DrawPath(&edge, &path);
        // icon in a circle on the left
        float pad = 10 * s, icon = H - 2 * pad;
        IStream* st = SHCreateMemStream(kAchIconPng, kAchIconPngSize);
        if (st) {
            Bitmap ic(st);
            GraphicsPath circle; circle.AddEllipse(pad, pad, icon, icon);
            g.SetClip(&circle);
            g.DrawImage(&ic, pad, pad, icon, icon);
            g.ResetClip();
            st->Release();
        }
        // text
        FontFamily ff(L"Segoe UI");
        Font fSmall(&ff, 19 * s, FontStyleRegular, UnitPixel), fBig(&ff, 26 * s, FontStyleBold, UnitPixel);
        SolidBrush grey(Color(255, 190, 190, 195)), white(Color(255, 255, 255, 255));
        float tx = pad + icon + 16 * s;
        g.DrawString(L"Achievement unlocked", -1, &fSmall, PointF(tx, 14 * s), &grey);
        wchar_t line[256]; swprintf_s(line, L"%dG %c %s", a->gs, (wchar_t)0x2013, a->name);
        RectF box(tx, 40 * s, W - tx - r, 40 * s);
        StringFormat fmt; fmt.SetTrimming(StringTrimmingEllipsisCharacter); fmt.SetFormatFlags(StringFormatFlagsNoWrap);
        g.DrawString(line, -1, &fBig, box, &fmt, &white);
    }
    if (g_tex) { g_tex->Release(); g_tex = nullptr; }
    if (FAILED(d->CreateTexture(W, H, 1, D3DUSAGE_DYNAMIC, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &g_tex, nullptr))) return;
    BitmapData bd; Rect rc(0, 0, W, H);
    if (bmp.LockBits(&rc, ImageLockModeRead, PixelFormat32bppPARGB, &bd) == Ok) {
        D3DLOCKED_RECT lr;
        if (SUCCEEDED(g_tex->LockRect(0, &lr, nullptr, D3DLOCK_DISCARD))) {
            for (UINT y = 0; y < H; y++) memcpy((uint8_t*)lr.pBits + y * lr.Pitch, (uint8_t*)bd.Scan0 + y * bd.Stride, W * 4);
            g_tex->UnlockRect(0);
        }
        bmp.UnlockBits(&bd);
    }
    g_texW = W; g_texH = H; g_forH = screenH; (void)screenW;
}

void Ach_OnLostDevice() { if (g_tex) { g_tex->Release(); g_tex = nullptr; } }

// draws the pop-up onto the given (real) back buffer
void Ach_Draw(IDirect3DDevice9* d, IDirect3DSurface9* target) {
    if (!g_showing) {
        EnterCriticalSection(&g_acs);
        if (!g_queue.empty()) { g_showing = g_queue.front(); g_queue.pop_front(); g_showStart = NowS(); }
        LeaveCriticalSection(&g_acs);
        if (!g_showing) return;
        if (g_tex) { g_tex->Release(); g_tex = nullptr; }
    }
    double t = NowS() - g_showStart;
    const double total = 6.0, fade = 0.35;
    if (t > total) { g_showing = 0; Ach_OnLostDevice(); return; }
    float alpha = (float)(t < fade ? t / fade : t > total - fade ? (total - t) / fade : 1.0);
    D3DSURFACE_DESC sd; target->GetDesc(&sd);
    if (!g_tex || g_forH != sd.Height) MakeTexture(d, Find(g_showing), sd.Width, sd.Height);
    if (!g_tex) return;
    IDirect3DStateBlock9* sb = nullptr;
    if (FAILED(d->CreateStateBlock(D3DSBT_ALL, &sb))) return;
    IDirect3DSurface9* oldRt = nullptr; d->GetRenderTarget(0, &oldRt);
    d->SetRenderTarget(0, target);
    D3DVIEWPORT9 vp = {0, 0, sd.Width, sd.Height, 0, 1}; d->SetViewport(&vp);
    d->SetVertexShader(nullptr); d->SetPixelShader(nullptr);
    d->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);
    d->SetTexture(0, g_tex);
    for (DWORD i = 1; i < 8; i++) d->SetTexture(i, nullptr);
    d->SetRenderState(D3DRS_ZENABLE, FALSE); d->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE); d->SetRenderState(D3DRS_LIGHTING, FALSE);
    d->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE); d->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    d->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE); d->SetRenderState(D3DRS_FOGENABLE, FALSE);
    d->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE); d->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
    d->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE); d->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
    d->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
    d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE); d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    BYTE a8 = (BYTE)(alpha * 255);
    d->SetRenderState(D3DRS_TEXTUREFACTOR, D3DCOLOR_ARGB(a8, a8, a8, a8));
    d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE); d->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    d->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_TFACTOR);
    d->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE); d->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
    d->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_TFACTOR);
    d->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0); d->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, 0);
    d->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE); d->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    d->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT); d->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
    d->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP); d->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    d->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE);
    // slide up a little while fading in
    float x = (sd.Width - g_texW) / 2.0f - 0.5f;
    float y = sd.Height * 0.82f + (1.0f - alpha) * g_texH * 0.3f - 0.5f;
    struct V { float x, y, z, w, u, v; } q[4] = {
        {x, y, 0, 1, 0, 0}, {x + g_texW, y, 0, 1, 1, 0}, {x, y + g_texH, 0, 1, 0, 1}, {x + g_texW, y + g_texH, 0, 1, 1, 1}};
    d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(V));
    if (oldRt) { d->SetRenderTarget(0, oldRt); oldRt->Release(); }
    sb->Apply();   // after the render target, so the game's own viewport comes back too
    sb->Release();
}



