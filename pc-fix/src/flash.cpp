// Smooth menus. The menus, title screen and HUD are Flash movies that the game's Flash player advances 24
// times a second, so at 120 fps the same picture is drawn five times and everything moves in 42 ms steps.
// Ported from the Xbox 360 recompilation (runtime gpu/video.cpp, FlashLerp):
// the Flash player stays as it is; each Flash shape's draw is blended from what was on screen to its new
// state over one Flash frame time (positions, vertex colours and the shape's colour transform), so every
// rendered frame shows a new in-between picture. The menu picture is one Flash frame (42 ms) late in exchange.
//
// On PC a Flash shape is: Lock the Flash vertex buffer at the write cursor, write 24-byte vertices
// (float3 position, colour, float2 uv), Unlock, DrawPrimitive(TRIANGLELIST, cursor, n). We read the vertices
// back from the locked memory, and draw blended shapes with DrawPrimitiveUP instead.
#include "common.h"
#include <d3d9.h>
#include <vector>
#include <algorithm>
#include <math.h>

typedef HRESULT(STDMETHODCALLTYPE* DP_t)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT);
typedef HRESULT(STDMETHODCALLTYPE* VbLock_t)(IDirect3DVertexBuffer9*, UINT, UINT, void**, DWORD);
static DP_t oDP;
static VbLock_t oVbLock;
static IDirect3DVertexBuffer9* g_vb;      // the Flash player's vertex buffer
static uint8_t* g_lockBase;               // start of its memory at the last Lock
static UINT g_lockOffset;
static LARGE_INTEGER g_qpf;
static uint64_t g_frameNo;                // presented frames
static int g_logFrames;                   // FSFIX_FLASHLOG: frames left to log
static float g_unit = 1.0f;               // size of one 720p pixel in vertex units

static const int CX = 16;                 // pixel shader c0..c3 (the shape's colour transform lives there)
struct Shape {
    void* tex = nullptr; uint32_t count = 0;
    std::vector<uint32_t> words; float cx[CX] = {};
    bool hasPrev = false; std::vector<uint32_t> prevWords; float prevCx[CX] = {}; double changeAt = -1.0;
    double dur = 0.0, lastT = 1.0;          // even pacing (see Pace): this blend's length; blend position when last drawn
    std::vector<uint32_t> shownWords; float shownCx[CX] = {};
};
static std::vector<Shape> g_B, g_cur;     // previous render frame's shapes, this frame's so far
static uint64_t g_flashFrame = UINT64_MAX;
static uint32_t g_index;
static size_t g_curJ;
static int64_t g_drift;
static bool g_curDiffers;
static double g_now, g_period = 1.0 / 24.0, g_renderDt = 1.0 / 120.0, g_prevFrameAt = -1.0;
static uint32_t g_nChanged, g_nBlended, g_nUnpaired;
static bool g_spriteFix = true;
static bool g_orderFirst = true;    // FSFIX_ORDERFIRST=0 (tests): nearest position decides, as before
static bool g_zoomFix = true;       // FSFIX_ZOOMFIX=0 (tests): the old 10% size rule everywhere     // FSFIX_SPRITEFIX=0 (tests): the pairing as it was before animated sprites were followed
// How the last paired shape got from its previous place to its new one (box to box). A shape without a partner
// (a new piece of an animated sprite, such as a lamp flame whose pieces change every Flash frame) is assumed to
// have moved the same way, so it glides with the scenery instead of jumping one Flash frame ahead of it.
static struct { bool valid; uint32_t at; float cx, cy, px, py, sx, sy; } g_lastMove;
static void Box(const uint32_t* w, uint32_t count, float& minX, float& minY, float& maxX, float& maxY) {
    minX = minY = 1e30f; maxX = maxY = -1e30f;
    for (uint32_t v = 0; v < count; v++) { float x, y; memcpy(&x, w + v * 6, 4); memcpy(&y, w + v * 6 + 1, 4); minX = std::min(minX, x); maxX = std::max(maxX, x); minY = std::min(minY, y); maxY = std::max(maxY, y); }
}

static inline float F(const uint32_t* w, int k) { float f; memcpy(&f, &w[k], 4); return f; }
static bool SmallSprite(const uint32_t* w, uint32_t count) {      // a sprite under about a sixth of the screen's width
    float minX = 1e30f, maxX = -1e30f, minY = 1e30f, maxY = -1e30f;
    for (uint32_t v = 0; v < count && v < 6; v++) { minX = std::min(minX, F(w + v * 6, 0)); maxX = std::max(maxX, F(w + v * 6, 0)); minY = std::min(minY, F(w + v * 6, 1)); maxY = std::max(maxY, F(w + v * 6, 1)); }
    return std::max(maxX - minX, maxY - minY) < 200.0f * g_unit;
}
static double Now() { LARGE_INTEGER t; QueryPerformanceCounter(&t); return double(t.QuadPart) / double(g_qpf.QuadPart); }

static bool SafeCopy(void* dst, const void* src, size_t n) {
    __try { memcpy(dst, src, n); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

// Is b the same object as a one Flash frame later: same uv, same size (10%), moved less than its own size.
static bool SameObject(const uint32_t* a, const uint32_t* b, uint32_t count, float moveFactor, float sizeTol = 0.1f) {
    float aMinX = 1e30f, aMaxX = -1e30f, aMinY = 1e30f, aMaxY = -1e30f, bMinX = 1e30f, bMaxX = -1e30f, bMinY = 1e30f, bMaxY = -1e30f;
    for (uint32_t v = 0; v < count; v++) {
        const uint32_t* p = a + v * 6; const uint32_t* q = b + v * 6;
        if (!(fabsf(F(p, 4) - F(q, 4)) < 0.004f && fabsf(F(p, 5) - F(q, 5)) < 0.004f)) return false;
        aMinX = std::min(aMinX, F(p, 0)); aMaxX = std::max(aMaxX, F(p, 0)); aMinY = std::min(aMinY, F(p, 1)); aMaxY = std::max(aMaxY, F(p, 1));
        bMinX = std::min(bMinX, F(q, 0)); bMaxX = std::max(bMaxX, F(q, 0)); bMinY = std::min(bMinY, F(q, 1)); bMaxY = std::max(bMaxY, F(q, 1));
    }
    const float aw = aMaxX - aMinX, ah = aMaxY - aMinY, bw = bMaxX - bMinX, bh = bMaxY - bMinY;
    if (!(fabsf(aw - bw) <= sizeTol * std::max(aw, bw) + g_unit && fabsf(ah - bh) <= sizeTol * std::max(ah, bh) + g_unit)) return false;
    // small quads inside multi-quad draws (text glyphs, icons, highlight pieces) look alike and swap places
    if (std::min(bw, bh) < 40.0f * g_unit && count > 6) return false;
    return fabsf(aMinX - bMinX) <= std::max(aw * moveFactor, 8.0f * g_unit) && fabsf(aMinY - bMinY) <= std::max(ah * moveFactor, 8.0f * g_unit);
}

static void ColourDiff(const Shape& a, const uint32_t* words, uint32_t count, const float* cx, int& vertexDiff, float& cxDiff) {
    vertexDiff = 0;
    for (uint32_t v = 0; v < count; v++)
        for (int sh = 0; sh < 32; sh += 8)
            vertexDiff = std::max(vertexDiff, abs(int((a.words[v * 6 + 3] >> sh) & 0xFF) - int((words[v * 6 + 3] >> sh) & 0xFF)));
    cxDiff = 0.0f;
    for (int q = 0; q < CX; q++) cxDiff = std::max(cxDiff, fabsf(a.cx[q] - cx[q]));
}

// The shape of `list` that is the same object: the expected place first, then the nearest strict match within
// 12 draws; never before `from` (pairs stay in order); about the same colour (twin glow layers must not pair).
static int32_t Find(const std::vector<Shape>& list, size_t from, int64_t expect, void* tex, uint32_t count, const uint32_t* words, const float* cx) {
    int32_t best = -1; float bestD = 1e30f;
    const size_t lo = size_t(std::max<int64_t>(int64_t(from), expect - 12)), hi = size_t(std::max<int64_t>(0, std::min<int64_t>(int64_t(list.size()), expect + 13)));
    // A tiny single sprite (under 40 units: a flame piece) may move 4x its size at its expected place. Not more
    // widely: the menus have several identical glows, which pair with each other when one restarts its loop
    // (seen in the Xbox 360 version's tests: a glow crossed the picture for three frames).
    bool tiny = false;
    if (g_spriteFix && count == 6) { float x0, y0, x1, y1; Box(words, 6, x0, y0, x1, y1); tiny = std::max(x1 - x0, y1 - y0) < 40.0f * g_unit; }
    for (size_t k = lo; k < hi; k++) {
        const Shape& a = list[k];
        if (a.count != count) continue;
        const bool otherTex = a.tex != tex;
        if (otherTex) continue;
        const bool sameVertices = memcmp(a.words.data(), words, size_t(count) * 24) == 0;
        const bool atExpected = int64_t(k) == expect;
        // at its expected place in the draw order a single quad may also change size a lot between two Flash frames:
        // fast camera zooms (switching the options tabs) scale the scenery by more than 10% per step
        if (!sameVertices && !SameObject(a.words.data(), words, count, atExpected && count <= 6 ? (tiny ? 4.0f : 2.0f) : 1.0f, g_zoomFix && atExpected && count <= 6 ? 0.5f : 0.1f)) continue;
        int vertexDiff; float cxDiff;
        ColourDiff(a, words, count, cx, vertexDiff, cxDiff);
        if (vertexDiff > 128 || cxDiff > 0.6f) continue;
        const float dx = (F(a.words.data(), 0) - F(words, 0)) / g_unit, dy = (F(a.words.data(), 1) - F(words, 1)) / g_unit;
        const float colour = float(vertexDiff) + cxDiff * 255.0f;
        const float d = dx * dx + dy * dy + colour * colour * 4.0f + float(llabs(int64_t(k) - expect)) * 0.01f;
        // The shape at the expected place in the draw order wins outright. (The options rows are identical widgets one
        // row apart and the panel slides about a row per Flash frame: by position alone a widget matched its neighbour
        // of the next row, the order ran ahead and every later shape of the frame lost its partner.)
        if (g_orderFirst && atExpected) return int32_t(k);
        if (d < bestD) { bestD = d; best = int32_t(k); }
    }
    return best;
}

static bool Equal(const Shape& r, void* tex, uint32_t count, const uint32_t* words) {
    return r.tex == tex && r.count == count && memcmp(r.words.data(), words, size_t(count) * 24) == 0;
}

// Flash frame time: the 80th percentile of the last 15 per-shape change gaps (20-100 ms).
static double g_meanGap = 1.0 / 24.0;     // average time between a shape's changes: the movie's real frame time
static void NotePeriod(double gap) {
    if (gap < 0.02 || gap > 0.1) return;
    g_meanGap += (gap - g_meanGap) * 0.02;
    static double s_gaps[15]; static int s_n;
    s_gaps[s_n++ % 15] = gap;
    const int k = std::min(s_n, 15);
    double sorted[15]; std::copy(s_gaps, s_gaps + k, sorted);
    const int at = std::min(k - 1, k * 4 / 5);
    std::nth_element(sorted, sorted + at, sorted + k);
    g_period = sorted[at];
}

static void EndFrame() {
    if (g_cur.empty()) return;
    if (g_logFrames > 0) { g_logFrames--; Log("flash: frame %llu draws %zu (previous %zu) changed %u blended %u unpaired %u period %.1f ms", g_flashFrame, g_cur.size(), g_B.size(), g_nChanged, g_nBlended, g_nUnpaired, g_period * 1000); }
    g_B.swap(g_cur);
    g_cur.clear();
    g_curDiffers = false;
    g_nChanged = g_nBlended = g_nUnpaired = 0;
}

// ---- an even pace when the render rate is not a whole multiple of the movie's rate ----
// A 24 fps menu at 60 rendered frames per second gets 3, 2, 3, 2 ... rendered frames per Flash step. A blend of fixed
// length then moves in slow and fast spurts: each step starts from wherever the last one got to and is given the same
// time, whether the next Flash frame arrives after 2 rendered frames or after 3. Here a step's blend is as long as
// the way it has to go: the rest of the previous step (lag) plus one Flash frame, at the movie's average frame time.
// The shape then moves the same distance every rendered frame. A little steering keeps the lag near a third of a
// Flash frame, so the blend neither runs into its target early (a repeated picture) nor falls behind.
// Only for low render rates (fewer than 3.6 rendered frames per Flash frame); at 120 or 240 nothing changes.
static double Pace(double lag) {
    const double Pm = std::clamp(g_meanGap, 0.02, 0.1);
    static int off = -1; if (off < 0) { char v[8]; off = GetEnvironmentVariableA("FSFIX_OLDPACE", v, sizeof v) && v[0] == '1'; }   // for before/after tests
    if (off || Pm >= g_renderDt * 3.6) return 0.0;
    const double steer = std::clamp(1.0 + 0.25 * (lag / Pm - 0.3), 0.8, 1.3);
    return (lag + Pm) / steer;
}
static double g_lastMoveDur;

// Blends `words` (count vertices) in place; returns true if they or the colour transform (mix) changed.
static bool Lerp(void* tex, uint32_t count, std::vector<uint32_t>& words, const float* cx, float* mix, bool& mixSet) {
    const size_t n = size_t(count) * 6;
    if (g_frameNo != g_flashFrame) {
        const double now = Now();
        if (g_prevFrameAt >= 0.0 && g_frameNo == g_flashFrame + 1)
            g_renderDt = g_renderDt * 0.9 + std::clamp(now - g_prevFrameAt, 0.001, 0.1) * 0.1;
        EndFrame();
        if (g_frameNo != g_flashFrame + 1) g_B.clear();   // a gap without Flash draws: start over
        g_prevFrameAt = now; g_flashFrame = g_frameNo; g_index = 0; g_curJ = 0; g_now = now; g_lastMove.valid = false;
    }
    const uint32_t i = g_index++;
    Shape cur;
    cur.tex = tex; cur.count = count;
    cur.words.assign(words.begin(), words.begin() + n);
    memcpy(cur.cx, cx, sizeof cur.cx);

    // the same shape in the previous render frame
    int32_t k = -1; bool identical = false;
    if (!g_curDiffers && i < g_B.size() && Equal(g_B[i], tex, count, words.data())) { k = int32_t(i); identical = true; }
    else {
        if (!g_curDiffers) { g_curDiffers = true; g_curJ = i; g_drift = 0; }
        k = Find(g_B, g_curJ, int64_t(i) + g_drift, tex, count, words.data(), cx);
        if (k >= 0) { g_curJ = size_t(k) + 1; g_drift = int64_t(k) - int64_t(i); identical = Equal(g_B[k], tex, count, words.data()); }
    }
    const double P = std::clamp(g_period, 0.008, 0.1);
    if (k >= 0) {
        const Shape& b = g_B[size_t(k)];
        if (identical && memcmp(b.cx, cx, sizeof cur.cx) == 0) {
            cur.changeAt = b.changeAt; cur.dur = b.dur;   // unchanged: its blend goes on until complete
            if (b.hasPrev && (b.dur > 0.0 ? g_now - b.changeAt + g_renderDt < b.dur : g_now - b.changeAt < P)) { cur.hasPrev = true; cur.prevWords = b.prevWords; memcpy(cur.prevCx, b.prevCx, sizeof cur.prevCx); }
        } else {
            if (b.changeAt >= 0.0) NotePeriod(g_now - b.changeAt);
            // a shape the game itself animates on every rendered frame is drawn as it is
            const bool live = b.changeAt >= 0.0 && g_now - b.changeAt < 0.5 * P;
            cur.hasPrev = !live;
            if (!live) {
                if (b.shownWords.size() == b.words.size()) { cur.prevWords = b.shownWords; memcpy(cur.prevCx, b.shownCx, sizeof cur.prevCx); }
                else { cur.prevWords = b.words; memcpy(cur.prevCx, b.cx, sizeof cur.prevCx); }
            }
            cur.changeAt = g_now;
            if (!live) cur.dur = Pace(b.hasPrev && b.dur > 0.0 && b.lastT < 1.0 ? (1.0 - b.lastT) * b.dur : 0.0);
            g_nChanged++;
            if (!live && cur.prevWords.size() >= n) {
                float a0, b0, a1, b1, c0, d0, c1, d1; Box(cur.words.data(), count, a0, b0, a1, b1); Box(cur.prevWords.data(), count, c0, d0, c1, d1);
                // only a piece of scenery passes its move on (200 units or more, moved less than a quarter of its size,
                // hardly scaled): a looping glow or debris piece would send its neighbours across the screen
                const float w = a1 - a0, h = b1 - b0, sx = w > 1.0f ? (c1 - c0) / w : 0.0f, sy = h > 1.0f ? (d1 - d0) / h : 0.0f;
                if (std::max(w, h) >= 200.0f * g_unit && fabsf(a0 - c0) < 0.25f * w && fabsf(b0 - d0) < 0.25f * h && sx > 0.8f && sx < 1.25f && sy > 0.8f && sy < 1.25f)
                    { g_lastMove = {true, i, a0, b0, c0, d0, sx, sy}; g_lastMoveDur = cur.dur; }
            }
        }
    } else {
        g_nUnpaired++;
        if (g_spriteFix && SmallSprite(cur.words.data(), count) && g_lastMove.valid && i - g_lastMove.at <= 16) {   // 16 draws: two flames of six pieces each follow one post
            cur.prevWords = cur.words;
            for (uint32_t v = 0; v < count; v++) {
                const float x = (F(&cur.words[v * 6], 0) - g_lastMove.cx) * g_lastMove.sx + g_lastMove.px, y = (F(&cur.words[v * 6], 1) - g_lastMove.cy) * g_lastMove.sy + g_lastMove.py;
                memcpy(&cur.prevWords[v * 6], &x, 4); memcpy(&cur.prevWords[v * 6 + 1], &y, 4);
            }
            memcpy(cur.prevCx, cur.cx, sizeof cur.prevCx);
            cur.hasPrev = true; cur.changeAt = g_now; cur.dur = g_lastMoveDur;
        }
    }

    bool changed = false; mixSet = false;
    if (cur.hasPrev && g_period >= g_renderDt * 1.6 && cur.prevWords.size() >= n) {
        const double t = std::clamp((g_now - cur.changeAt + g_renderDt) / (cur.dur > 0.0 ? cur.dur : P + g_renderDt), 0.0, 1.0);
        cur.lastT = t;
        if (t < 1.0) {
            const float tf = float(t);
            g_nBlended++;
            for (size_t v = 0; v < count; v++) {
                uint32_t* o = &words[v * 6]; const uint32_t* pa = &cur.prevWords[v * 6]; const uint32_t* pb = &cur.words[v * 6];
                for (int c : {0, 1, 2, 4, 5}) { const float fa = F(pa, c), fb = F(pb, c); const float r = fa + (fb - fa) * tf; memcpy(&o[c], &r, 4); }
                uint32_t col = 0;
                for (int sh = 0; sh < 32; sh += 8) {
                    const float ca = float((pa[3] >> sh) & 0xFF), cb = float((pb[3] >> sh) & 0xFF);
                    col |= uint32_t(std::clamp(int(ca + (cb - ca) * tf + 0.5f), 0, 255)) << sh;
                }
                o[3] = col;
            }
            changed = true;
            if (memcmp(cur.prevCx, cur.cx, sizeof cur.cx) != 0) {
                for (int c = 0; c < CX; c++) mix[c] = cur.prevCx[c] + (cur.cx[c] - cur.prevCx[c]) * tf;
                memcpy(cur.shownCx, mix, sizeof cur.shownCx);
                mixSet = true;
            }
        }
    }
    if (g_logFrames > 0 && g_curDiffers) {
        float minX = 1e30f, maxX = -1e30f, minY = 1e30f, maxY = -1e30f;
        for (uint32_t v = 0; v < count; v++) { minX = std::min(minX, F(&cur.words[v * 6], 0)); maxX = std::max(maxX, F(&cur.words[v * 6], 0)); minY = std::min(minY, F(&cur.words[v * 6], 1)); maxY = std::max(maxY, F(&cur.words[v * 6], 1)); }
        Log("flash:  draw %u tex %p verts %u box (%.3f,%.3f)-(%.3f,%.3f) z %.3f uv0 (%.3f,%.3f) col %08X c0 %.2f %.2f %.2f %.2f c1 %.2f %.2f %.2f %.2f c2 %.2f %.2f %.2f %.2f c3 %.2f %.2f %.2f %.2f from B[%d] %s%s",
            i, tex, count, minX, minY, maxX, maxY, F(cur.words.data(), 2), F(cur.words.data(), 4), F(cur.words.data(), 5), cur.words[3],
            cx[0], cx[1], cx[2], cx[3], cx[4], cx[5], cx[6], cx[7], cx[8], cx[9], cx[10], cx[11], cx[12], cx[13], cx[14], cx[15], k,
            k < 0 ? "NOT PAIRED" : identical ? "same" : "moved", changed ? " blended" : "");
    }
    cur.shownWords.assign(words.begin(), words.begin() + n);
    if (!mixSet) memcpy(cur.shownCx, cur.cx, sizeof cur.cx);
    g_cur.push_back(std::move(cur));
    return changed || mixSet;
}

static HRESULT STDMETHODCALLTYPE hVbLock(IDirect3DVertexBuffer9* vb, UINT off, UINT size, void** pp, DWORD fl) {
    HRESULT hr = oVbLock(vb, off, size, pp, fl);
    if (vb == g_vb) { if (SUCCEEDED(hr) && pp && *pp) { g_lockBase = (uint8_t*)*pp - off; g_lockOffset = off; } else g_lockBase = nullptr; }
    return hr;
}

// position float3 @0, colour @12, uv float2 @16 on stream 0: the Flash player's vertex declaration
static bool IsFlashDecl(IDirect3DDevice9* d) {
    static IDirect3DVertexDeclaration9* s_last; static bool s_lastIs;
    IDirect3DVertexDeclaration9* decl = nullptr;
    if (FAILED(d->GetVertexDeclaration(&decl)) || !decl) return false;
    bool is;
    if (decl == s_last) is = s_lastIs;
    else {
        D3DVERTEXELEMENT9 el[MAXD3DDECLLENGTH + 1]; UINT ne = 0; int matched = 0;
        if (SUCCEEDED(decl->GetDeclaration(el, &ne)))
            for (UINT i = 0; i < ne; i++) {
                if (el[i].Stream == 0xFF) break;
                if (el[i].Stream != 0) continue;
                if (el[i].Offset == 0 && el[i].Type == D3DDECLTYPE_FLOAT3 && el[i].Usage == D3DDECLUSAGE_POSITION) matched |= 1;
                else if (el[i].Offset == 12 && el[i].Type == D3DDECLTYPE_D3DCOLOR) matched |= 2;
                else if (el[i].Offset == 16 && el[i].Type == D3DDECLTYPE_FLOAT2) matched |= 4;
                else matched |= 8;
            }
        is = matched == 7; s_last = decl; s_lastIs = is;
    }
    decl->Release();
    return is;
}

// ---- sharp menu pictures ----
// The menus' scenery, sprites and letters are small bitmaps made for 720p (the pavilion of the main menu is 512
// pixels wide), stretched to the screen. Each bitmap is recognised by a hash of its pixels; if
// <game>\textures\<hash>.dds exists (the same picture, AI-upscaled 4x, made by tools\make_hd_textures.py) it is
// bound instead for the Flash draw. The game's own files and textures are untouched.
#include <unordered_map>
#include <unordered_set>
#include <string>
struct HdEntry { UINT w, h; D3DFORMAT f; uint64_t hash; IDirect3DTexture9* hd; bool tried; uint64_t lastUse, checkAt; bool waiting; };
static std::unordered_map<IDirect3DBaseTexture9*, HdEntry> g_hd;
static std::unordered_set<uint64_t> g_hdFiles;
static std::string g_hdDir; static bool g_hdOn; static int g_hdLoads;   // loads done this frame
static std::string g_dumpDir;          // test tool (FSFIX_TEXDUMP=folder): save every menu bitmap seen as <hash>.dds
int g_texDump;                         // test tool (script op texdump N): the same for N frames into the shot folder

static bool TexBytes(D3DFORMAT f, UINT w, UINT h, UINT& rows, UINT& rowBytes) {
    if (f == D3DFMT_DXT1 || f == D3DFMT_DXT3 || f == D3DFMT_DXT5) { rows = (h + 3) / 4; rowBytes = ((w + 3) / 4) * (f == D3DFMT_DXT1 ? 8 : 16); return true; }
    if (f == D3DFMT_A8R8G8B8 || f == D3DFMT_X8R8G8B8) { rows = h; rowBytes = w * 4; return true; }
    return false;
}
static bool HashRows(const D3DLOCKED_RECT& lr, UINT rows, UINT rowBytes, uint64_t& out) {
    uint64_t hsh = 1469598103934665603ull;
    __try { for (UINT y = 0; y < rows; y++) { const uint8_t* p = (const uint8_t*)lr.pBits + y * lr.Pitch; for (UINT x = 0; x < rowBytes; x++) { hsh ^= p[x]; hsh *= 1099511628211ull; } } } __except (1) { return false; }
    out = hsh; return true;
}
static bool HashTexture(IDirect3DTexture9* t, const D3DSURFACE_DESC& sd, uint64_t& hash, const char* dumpTo) {
    UINT rows, rowBytes; if (!TexBytes(sd.Format, sd.Width, sd.Height, rows, rowBytes)) return false;
    D3DLOCKED_RECT lr; if (FAILED(t->LockRect(0, &lr, nullptr, D3DLOCK_READONLY))) return false;
    uint64_t hsh = 0; bool ok = HashRows(lr, rows, rowBytes, hsh);
    if (ok && dumpTo) {
        const bool dxt = sd.Format != D3DFMT_A8R8G8B8 && sd.Format != D3DFMT_X8R8G8B8;
        uint32_t h[32] = {}; h[0] = 0x20534444; h[1] = 124; h[2] = 0x1007 | (dxt ? 0x80000 : 0x8); h[3] = sd.Height; h[4] = sd.Width; h[5] = dxt ? rows * rowBytes : rowBytes; h[19] = 32; h[27] = 0x1000;
        if (dxt) { h[20] = 4; h[21] = sd.Format; } else { h[20] = 0x41; h[22] = 32; h[23] = 0xFF0000; h[24] = 0xFF00; h[25] = 0xFF; h[26] = 0xFF000000; }
        char path[MAX_PATH]; sprintf_s(path, "%s/%016llx.dds", dumpTo, hsh);
        if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES) { FILE* f; fopen_s(&f, path, "wb"); if (f) { fwrite(h, 4, 32, f); for (UINT y = 0; y < rows; y++) fwrite((const BYTE*)lr.pBits + y * lr.Pitch, 1, rowBytes, f); fclose(f); } }
    }
    t->UnlockRect(0);
    hash = hsh; return ok;
}
// Files are read by a helper thread (a sharp copy is several MB); the render thread only uploads a finished
// one, at most one per frame, so the menus never wait for the disk.
#include <thread>
#include <mutex>
#include <condition_variable>
#include <deque>
static std::mutex g_hdMx; static std::condition_variable g_hdCv; static std::deque<uint64_t> g_hdWant;
static std::unordered_map<uint64_t, std::vector<uint8_t>> g_hdBytes;   // read, waiting for upload (empty vector = failed)
static std::unordered_set<uint64_t> g_hdAsked;
// ---- Odin button pictures (OdinButtons=1 in fsfix.ini, set by the Android app) ----
// The AYN Odin has A on the right and B at the bottom (Xbox: A bottom, B right), X at the top and Y on the left.
// With Xbox button pictures the game's A/B and X/Y icons are swapped: when one of these icons is first drawn, its
// picture is saved as Textures\odin\<the other icon's hash>.dds, and from then on the other icon is drawn with it.
// Made at run time from the player's own game files, so no game pictures are shipped.
static bool g_odin; static std::string g_odinDir;
static const uint64_t kOdinPairs[][2] = { {0x42a5dcddb26888aaull, 0xb528790c3ece8b37ull}, {0x0b395b0502b54d6full, 0x0dd9bf425cb43c1eull} };
static uint64_t OdinPartner(uint64_t h) { for (auto& p : kOdinPairs) { if (p[0] == h) return p[1]; if (p[1] == h) return p[0]; } return 0; }
static std::mutex g_odinMx; static std::vector<uint64_t> g_odinNew; static volatile bool g_odinHaveNew;   // saved on another thread, added to g_hdFiles by the render thread
static bool OdinWriteRows(FILE* f, const D3DLOCKED_RECT& lr, UINT rows, UINT rowBytes) {
    __try { for (UINT y = 0; y < rows; y++) fwrite((const BYTE*)lr.pBits + y * lr.Pitch, 1, rowBytes, f); } __except (1) { return false; }
    return true;
}
static void OdinAdded(uint64_t partner) { std::lock_guard<std::mutex> l(g_odinMx); g_odinNew.push_back(partner); g_odinHaveNew = true; }
static void OdinCapture(IDirect3DTexture9* t, const D3DSURFACE_DESC& sd, uint64_t hash) {
    const uint64_t partner = OdinPartner(hash);
    if (!partner) return;
    { char p[MAX_PATH]; sprintf_s(p, "%s\\%016llx.dds", g_odinDir.c_str(), partner); if (GetFileAttributesA(p) != INVALID_FILE_ATTRIBUTES) return; }
    { char p[MAX_PATH]; sprintf_s(p, "%s\\%016llx.dds", g_hdDir.c_str(), partner); if (GetFileAttributesA(p) != INVALID_FILE_ATTRIBUTES) return; }
    UINT rows, rowBytes; if (!TexBytes(sd.Format, sd.Width, sd.Height, rows, rowBytes)) return;
    const bool dxt = sd.Format == D3DFMT_DXT1 || sd.Format == D3DFMT_DXT5;
    D3DLOCKED_RECT lr; if (FAILED(t->LockRect(0, &lr, nullptr, D3DLOCK_READONLY))) return;
    uint32_t h[32] = {}; h[0] = 0x20534444; h[1] = 124; h[3] = sd.Height; h[4] = sd.Width; h[19] = 32; h[27] = 0x1000;
    if (dxt) { h[2] = 0x81007; h[5] = rows * rowBytes; h[20] = 4; h[21] = sd.Format; }
    else { h[2] = 0x100F; h[5] = rowBytes; h[20] = 0x41; h[22] = 32; h[23] = 0xFF0000; h[24] = 0xFF00; h[25] = 0xFF; h[26] = 0xFF000000; }   // A8R8G8B8
    char path[MAX_PATH]; sprintf_s(path, "%s\\%016llx.dds", g_odinDir.c_str(), partner);
    FILE* f; fopen_s(&f, path, "wb"); bool ok = false;
    if (f) { fwrite(h, 4, 32, f); ok = OdinWriteRows(f, lr, rows, rowBytes); fclose(f); }
    t->UnlockRect(0);
    if (ok) { OdinAdded(partner); Log("odin: icon %016llx saved as the picture for %016llx", hash, partner); } else DeleteFileA(path);
}
// called from the texture watch (d3d.cpp) after the game filled level 0 of a moved managed texture (Android/Wine)
void Odin_TextureFilled(IDirect3DTexture9* t) {
    static thread_local bool busy; if (!g_odin || busy) return;
    D3DSURFACE_DESC sd; if (FAILED(t->GetLevelDesc(0, &sd)) || sd.Width > 64 || sd.Height > 64) return;
    busy = true; uint64_t hash = 0;
    if (HashTexture(t, sd, hash, nullptr) && OdinPartner(hash)) OdinCapture(t, sd, hash);
    busy = false;
}
static void HdWorker() {
    for (;;) {
        uint64_t hash;
        { std::unique_lock<std::mutex> l(g_hdMx); g_hdCv.wait(l, [] { return !g_hdWant.empty(); }); hash = g_hdWant.front(); g_hdWant.pop_front(); }
        char path[MAX_PATH]; sprintf_s(path, "%s\\%016llx.dds", g_hdDir.c_str(), hash);
        if (g_odin && OdinPartner(hash) && GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES) sprintf_s(path, "%s\\%016llx.dds", g_odinDir.c_str(), hash);
        std::vector<uint8_t> data; FILE* f; fopen_s(&f, path, "rb");
        if (f) { fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET); if (n > 128 && n < (64 << 20)) { data.resize(n); if (fread(data.data(), 1, n, f) != (size_t)n) data.clear(); } fclose(f); }
        { std::lock_guard<std::mutex> l(g_hdMx); g_hdBytes[hash] = std::move(data); }
    }
}
static void HdAsk(uint64_t hash) {
    std::lock_guard<std::mutex> l(g_hdMx);
    if (!g_hdAsked.insert(hash).second) return;
    static bool started; if (!started) { started = true; std::thread(HdWorker).detach(); }
    g_hdWant.push_back(hash); g_hdCv.notify_one();
}
// 0 = not read yet, 1 = texture made (out), -1 = failed
static int HdTake(IDirect3DDevice9* d, uint64_t hash, IDirect3DTexture9** outTex) {
    std::vector<uint8_t> data;
    { std::lock_guard<std::mutex> l(g_hdMx); auto it = g_hdBytes.find(hash); if (it == g_hdBytes.end()) return 0; data = std::move(it->second); g_hdBytes.erase(it); g_hdAsked.erase(hash); }
    if (data.size() < 128) return -1;
    const uint32_t* h = (const uint32_t*)data.data(); IDirect3DTexture9* sys = nullptr; IDirect3DTexture9* out = nullptr;
    if (h[0] == 0x20534444 && (h[21] == D3DFMT_DXT5 || h[21] == D3DFMT_DXT1)) {
        const UINT w = h[4], ht = h[3], levels = h[7] ? h[7] : 1; const D3DFORMAT fmt = (D3DFORMAT)h[21]; const UINT bs = fmt == D3DFMT_DXT1 ? 8 : 16;
        if (w && ht && w <= 8192 && ht <= 8192 && SUCCEEDED(d->CreateTexture(w, ht, levels, 0, fmt, D3DPOOL_SYSTEMMEM, &sys, nullptr))) {
            bool ok = true; size_t at = 128;
            for (UINT i = 0; i < levels && ok; i++) {
                const UINT lw = (w >> i) ? (w >> i) : 1, lh = (ht >> i) ? (ht >> i) : 1, rows = (lh + 3) / 4, rb = ((lw + 3) / 4) * bs;
                if (at + size_t(rows) * rb > data.size()) { ok = false; break; }
                D3DLOCKED_RECT lr; if (FAILED(sys->LockRect(i, &lr, nullptr, 0))) { ok = false; break; }
                for (UINT y = 0; y < rows; y++) memcpy((uint8_t*)lr.pBits + y * lr.Pitch, data.data() + at + size_t(y) * rb, rb);
                at += size_t(rows) * rb; sys->UnlockRect(i);
            }
            if (ok && SUCCEEDED(d->CreateTexture(w, ht, levels, 0, fmt, D3DPOOL_DEFAULT, &out, nullptr))) { if (FAILED(d->UpdateTexture(sys, out))) { out->Release(); out = nullptr; } }
            sys->Release();
        }
    } else if (h[0] == 0x20534444 && (h[20] & 0x40) && h[22] == 32) {     // A8R8G8B8, one level (the Odin button icons saved by OdinCapture)
        const UINT w = h[4], ht = h[3]; const size_t need = 128 + size_t(w) * ht * 4;
        if (w && ht && w <= 4096 && ht <= 4096 && data.size() >= need && SUCCEEDED(d->CreateTexture(w, ht, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &sys, nullptr))) {
            D3DLOCKED_RECT lr;
            if (SUCCEEDED(sys->LockRect(0, &lr, nullptr, 0))) {
                for (UINT y = 0; y < ht; y++) memcpy((uint8_t*)lr.pBits + y * lr.Pitch, data.data() + 128 + size_t(y) * w * 4, w * 4);
                sys->UnlockRect(0);
                if (SUCCEEDED(d->CreateTexture(w, ht, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &out, nullptr)) && FAILED(d->UpdateTexture(sys, out))) { out->Release(); out = nullptr; }
            }
            sys->Release();
        }
    }
    *outTex = out; return out ? 1 : -1;
}
// the texture to draw a Flash shape with: the sharp copy if there is one, else the game's own
static IDirect3DBaseTexture9* HdFor(IDirect3DDevice9* d, IDirect3DBaseTexture9* bt) {
    if (!bt) return bt;
    if (g_odinHaveNew) { std::lock_guard<std::mutex> l(g_odinMx); for (uint64_t v : g_odinNew) { g_hdFiles.insert(v); for (auto& kv : g_hd) if (kv.second.hash == v) { kv.second.checkAt = 0; kv.second.tried = false; } } g_odinNew.clear(); g_odinHaveNew = false; }
    auto it = g_hd.find(bt);
    if (it != g_hd.end() && it->second.waiting) {                          // its sharp copy is being read
        HdEntry& w = it->second; w.lastUse = g_frameNo;
        if (g_hdLoads < 1) { IDirect3DTexture9* t = nullptr; int r = HdTake(d, w.hash, &t); if (r) { g_hdLoads++; w.waiting = false; w.tried = true; w.hd = t; w.checkAt = g_frameNo + 240 + (w.hash & 63);
            static int logged; if (logged < 600) { logged++; Log("hd: %016llx %ux%u -> %s", w.hash, w.w, w.h, t ? "sharp copy loaded" : "LOAD FAILED"); } } }
        return w.hd ? w.hd : bt;
    }
    if (it != g_hd.end() && it->second.checkAt > g_frameNo && g_texDump <= 0) { it->second.lastUse = g_frameNo; return it->second.hd ? it->second.hd : bt; }
    if (bt->GetType() != D3DRTYPE_TEXTURE) return bt;
    IDirect3DTexture9* t = (IDirect3DTexture9*)bt; D3DSURFACE_DESC sd; if (FAILED(t->GetLevelDesc(0, &sd))) return bt;
    uint64_t hash = 0; char shots[MAX_PATH] = ""; if (g_texDump > 0) GetEnvironmentVariableA("FSFIX_SHOTS", shots, MAX_PATH);
    extern bool Tex_WasManaged(void*);
    const bool known = (sd.Pool == D3DPOOL_MANAGED || (sd.Pool == D3DPOOL_DEFAULT && Tex_WasManaged(bt))) && HashTexture(t, sd, hash, g_texDump > 0 && shots[0] ? shots : g_dumpDir.empty() ? nullptr : g_dumpDir.c_str());
    if (known && g_odin) OdinCapture(t, sd, hash);
    const bool had = it != g_hd.end();
    HdEntry& e = g_hd[bt];
    if (had && known && e.hash == hash && e.w == sd.Width && e.h == sd.Height && (e.tried || e.hd)) { e.checkAt = g_frameNo + 240 + (hash & 63); e.lastUse = g_frameNo; return e.hd ? e.hd : bt; }
    if (had && e.hd) e.hd->Release();                                      // the game reused this texture for another picture
    e = HdEntry{sd.Width, sd.Height, sd.Format, hash, nullptr, false, g_frameNo, g_frameNo + 240 + (hash & 63), false};
    if (!known || !g_hdOn || !g_hdFiles.count(hash)) { e.tried = true; return bt; }
    e.waiting = true; HdAsk(hash);
    return e.hd ? e.hd : bt;
}
static void HdReleaseAll() { for (auto& kv : g_hd) if (kv.second.hd) kv.second.hd->Release(); g_hd.clear(); }
static void HdTrim() {     // once a second: forget pictures that were not drawn for a minute
    if (g_frameNo % 120) return;
    for (auto it = g_hd.begin(); it != g_hd.end();) { if (g_frameNo - it->second.lastUse > 7200) { if (it->second.hd) it->second.hd->Release(); it = g_hd.erase(it); } else ++it; }
}
static void HdInit() {
    extern std::string Files_VideosDir();
    char e[MAX_PATH];
    if (GetEnvironmentVariableA("FSFIX_TEXDUMP", e, sizeof e) && e[0]) { g_dumpDir = e; CreateDirectoryA(e, nullptr); }
    g_hdOn = g_cfg.hdMenus != 0; if (GetEnvironmentVariableA("FSFIX_HDMENUS", e, sizeof e)) g_hdOn = e[0] == '1';
    std::string vd = Files_VideosDir(); size_t cut = vd.find_last_of("\\/"); g_hdDir = (cut == std::string::npos ? vd : vd.substr(0, cut)) + "\\Textures";
    WIN32_FIND_DATAA fd; HANDLE h = FindFirstFileA((g_hdDir + "\\*.dds").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) { do { uint64_t v = _strtoui64(fd.cFileName, nullptr, 16); if (v) g_hdFiles.insert(v); } while (FindNextFileA(h, &fd)); FindClose(h); }
    { char ini[MAX_PATH]; sprintf_s(ini, "%s\\fsfix.ini", g_gameDir); g_odin = GetPrivateProfileIntA("FSFix", "OdinButtons", 0, ini) != 0; }
    if (g_odin) {
        g_odinDir = g_hdDir + "\\odin"; CreateDirectoryA(g_hdDir.c_str(), nullptr); CreateDirectoryA(g_odinDir.c_str(), nullptr);
        h = FindFirstFileA((g_odinDir + "\\*.dds").c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE) { do { uint64_t v = _strtoui64(fd.cFileName, nullptr, 16); if (OdinPartner(v)) g_hdFiles.insert(v); } while (FindNextFileA(h, &fd)); FindClose(h); }
        if (!g_hdOn) {                       // sharp pictures off: keep the swap on for the Odin icons only
            for (auto it = g_hdFiles.begin(); it != g_hdFiles.end();) it = OdinPartner(*it) ? std::next(it) : g_hdFiles.erase(it);
            g_hdOn = true;
        }
    } else for (auto& p : kOdinPairs) { g_hdFiles.erase(p[0]); g_hdFiles.erase(p[1]); }   // older Odin pictures left in Textures
    Log("odin: Odin button pictures %s", g_odin ? "on" : "off");
    Log("hd: sharp menu pictures %s, %u available in %s", g_hdOn ? "on" : "off", (unsigned)g_hdFiles.size(), g_hdDir.c_str());
}

static HRESULT STDMETHODCALLTYPE hDPInner(IDirect3DDevice9* d, D3DPRIMITIVETYPE type, UINT start, UINT prim);
static bool IsFlashDecl(IDirect3DDevice9* d);
static HRESULT STDMETHODCALLTYPE hDP(IDirect3DDevice9* d, D3DPRIMITIVETYPE type, UINT start, UINT prim) {
    if (type != D3DPT_TRIANGLELIST || prim == 0 || prim > 1365 || (!g_hdOn && g_dumpDir.empty() && g_texDump <= 0)) return hDPInner(d, type, start, prim);
    IDirect3DVertexBuffer9* vb = nullptr; UINT off = 0, stride = 0;
    if (FAILED(d->GetStreamSource(0, &vb, &off, &stride)) || !vb) return hDPInner(d, type, start, prim);
    vb->Release();
    if (stride != 24 || !IsFlashDecl(d)) return hDPInner(d, type, start, prim);
    IDirect3DBaseTexture9* tex = nullptr; d->GetTexture(0, &tex); if (tex) tex->Release();
    IDirect3DBaseTexture9* use = HdFor(d, tex);
    if (use == tex) return hDPInner(d, type, start, prim);
    d->SetTexture(0, use);
    HRESULT hr = hDPInner(d, type, start, prim);
    d->SetTexture(0, tex);
    return hr;
}

static HRESULT STDMETHODCALLTYPE hDPInner(IDirect3DDevice9* d, D3DPRIMITIVETYPE type, UINT start, UINT prim) {
    if (!g_cfg.smoothMenus || type != D3DPT_TRIANGLELIST || prim == 0 || prim > 1365) return oDP(d, type, start, prim);
    IDirect3DVertexBuffer9* vb = nullptr; UINT off = 0, stride = 0;
    if (FAILED(d->GetStreamSource(0, &vb, &off, &stride)) || !vb) return oDP(d, type, start, prim);
    vb->Release();
    if (stride != 24 || !IsFlashDecl(d)) return oDP(d, type, start, prim);
    if (vb != g_vb) {   // first use of this buffer: follow its locks from now on
        g_vb = vb; g_lockBase = nullptr;
        void* o = HookVtbl(vb, 11, (void*)&hVbLock); if (o) oVbLock = (VbLock_t)o;
        return oDP(d, type, start, prim);
    }
    const uint32_t count = prim * 3;
    const UINT at = off + start * 24;
    if (!g_lockBase || at < g_lockOffset) return oDP(d, type, start, prim);
    static std::vector<uint32_t> words;
    words.resize(size_t(count) * 6);
    if (!SafeCopy(words.data(), g_lockBase + at, size_t(count) * 24)) { g_lockBase = nullptr; return oDP(d, type, start, prim); }
    IDirect3DBaseTexture9* tex = nullptr; d->GetTexture(0, &tex); if (tex) tex->Release();
    for (auto& kv : g_hd) if (kv.second.hd == tex) { tex = kv.first; break; }   // identity = the game's own texture
    float cx[CX]; d->GetPixelShaderConstantF(0, cx, CX / 4);
    float mix[CX]; bool mixSet = false;
    if (g_spriteFix && count > 6 && count <= 24 && count % 6 == 0 && SmallSprite(words.data(), count)) {
        // A draw of 2-4 quads is a few sprites that happened to share a texture this Flash frame (the lamp flames
        // and curtains of the main menu are animated: their texture changes every Flash frame, so the batches
        // change too). Each quad is tracked on its own; otherwise such sprites never pair, are drawn unblended,
        // and jump against the blended scenery whenever the camera moves.
        HRESULT hr = D3D_OK; static std::vector<uint32_t> quad;
        for (uint32_t q = 0; q < count / 6; q++) {
            quad.assign(words.begin() + q * 36, words.begin() + (q + 1) * 36);
            mixSet = false;
            if (!Lerp(tex, 6, quad, cx, mix, mixSet)) { hr = oDP(d, type, start + q * 6, 2); continue; }
            if (mixSet) d->SetPixelShaderConstantF(0, mix, CX / 4);
            hr = d->DrawPrimitiveUP(type, 2, quad.data(), 24);
            d->SetStreamSource(0, vb, off, stride);
            if (mixSet) d->SetPixelShaderConstantF(0, cx, CX / 4);
        }
        return hr;
    }
    if (!Lerp(tex, count, words, cx, mix, mixSet)) return oDP(d, type, start, prim);
    if (mixSet) d->SetPixelShaderConstantF(0, mix, CX / 4);
    HRESULT hr = d->DrawPrimitiveUP(type, prim, words.data(), 24);
    d->SetStreamSource(0, vb, off, stride);            // DrawPrimitiveUP unsets stream 0
    if (mixSet) d->SetPixelShaderConstantF(0, cx, CX / 4);
    return hr;
}

void Flash_OnPresent() { g_frameNo++; g_hdLoads = 0; HdTrim(); if (g_texDump > 0) g_texDump--; }
void Flash_OnReset() { HdReleaseAll(); g_vb = nullptr; g_lockBase = nullptr; g_B.clear(); g_cur.clear(); g_flashFrame = UINT64_MAX; }
void Flash_Log(int frames) { g_logFrames = frames; }
void Flash_SetUnit(float unit) { g_unit = unit; }

void Flash_Install(IDirect3DDevice9* dev) {
    QueryPerformanceFrequency(&g_qpf);
    char v[16]; if (GetEnvironmentVariableA("FSFIX_FLASHLOG", v, sizeof v)) g_logFrames = atoi(v);
    void* o = HookVtbl(dev, 81, (void*)&hDP); if (o) oDP = (DP_t)o;
    Log("flash: smooth menus %s", g_cfg.smoothMenus ? "on" : "off");
    HdInit();
    { char e[8]; if (GetEnvironmentVariableA("FSFIX_ZOOMFIX", e, sizeof e)) g_zoomFix = e[0] != '0'; }
    { char e[8]; if (GetEnvironmentVariableA("FSFIX_ORDERFIRST", e, sizeof e)) g_orderFirst = e[0] != '0'; }
    { char e[8]; if (GetEnvironmentVariableA("FSFIX_SPRITEFIX", e, sizeof e)) g_spriteFix = e[0] != '0'; }
}
