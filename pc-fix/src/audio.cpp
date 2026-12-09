// XAudio2 2.5 voice vtable (checked by the bytes each method pops): 0-9 as in the SDK header, 10/11
// Set/GetOutputFilterParameters, 12 SetVolume, 13 GetVolume, 14/15 Set/GetChannelVolumes, 16 SetOutputMatrix,
// 17 GetOutputMatrix, 18 DestroyVoice, 19 Start, 20 Stop, 21 SubmitSourceBuffer.
// XAudio2 (2.5) layer of the game's sound engine ("Dare"): voice bookkeeping for the music volume fix,
// and an optional log of what every voice plays (FSFIX_AUDIOLOG=1).
#include "common.h"
#include <mmreg.h>
#include <math.h>
#include <map>
#include <vector>

#pragma pack(push, 1)
struct XA2_SEND { UINT32 Flags; void* pOutputVoice; };
struct XA2_SENDS { UINT32 SendCount; XA2_SEND* pSends; };
struct XA2_BUFFER { UINT32 Flags, AudioBytes; const BYTE* pAudioData; UINT32 PlayBegin, PlayLength, LoopBegin, LoopLength, LoopCount; void* pContext; };
#pragma pack(pop)

typedef HRESULT(WINAPI* CoCreate_t)(REFCLSID, LPUNKNOWN, DWORD, REFIID, LPVOID*);
typedef HRESULT(STDMETHODCALLTYPE* CreateSource_t)(void*, void**, const WAVEFORMATEX*, UINT32, float, void*, const XA2_SENDS*, const void*);
typedef HRESULT(STDMETHODCALLTYPE* CreateSubmix_t)(void*, void**, UINT32, UINT32, UINT32, UINT32, const XA2_SENDS*, const void*);
typedef HRESULT(STDMETHODCALLTYPE* SetVolume_t)(void*, float, UINT32);
typedef HRESULT(STDMETHODCALLTYPE* SetMatrix_t)(void*, void*, UINT32, UINT32, const float*, UINT32);
typedef HRESULT(STDMETHODCALLTYPE* Submit_t)(void*, const XA2_BUFFER*, const void*);
typedef void(STDMETHODCALLTYPE* Destroy_t)(void*);

static CoCreate_t oCoCreate;
static CreateSource_t oCreateSource; static CreateSubmix_t oCreateSubmix;
static SetVolume_t oSrcSetVolume, oSubSetVolume; static SetMatrix_t oSrcSetMatrix; static Submit_t oSubmit; static Destroy_t oSrcDestroy;
static bool g_alog;
static CRITICAL_SECTION g_acs2;
static LARGE_INTEGER g_aq;

struct Voice {
    int id; WORD tag, ch, bits; DWORD rate; void* send0; int nSends;
    float volume = 1.0f, matrixMax = 1.0f; bool matrixSet = false;
    float ratio = 1.0f;
    double sumSq = 0; uint64_t samples = 0, bytes = 0; int buffers = 0; double firstAt = 0, lastAt = 0;
    uint64_t totalBytes = 0; float loggedMx = -1.0f; const BYTE* ring = nullptr; UINT32 ringBytes = 0; double ringSq = 0; uint64_t ringN = 0; int ringPk = 0; double gainSum = 0; int gainN = 0;
};
static std::map<void*, Voice> g_voices;
static std::map<void*, int> g_submixes;
static int g_nextId;

static double ANow() { LARGE_INTEGER t; QueryPerformanceCounter(&t); return double(t.QuadPart) / double(g_aq.QuadPart); }

typedef HRESULT(STDMETHODCALLTYPE* SetOut_t)(void*, const XA2_SENDS*);
static SetOut_t oSrcSetOut, oSubSetOut;
static HRESULT STDMETHODCALLTYPE hSrcSetOut(void* v, const XA2_SENDS* s) {
    EnterCriticalSection(&g_acs2);
    auto it = g_voices.find(v);
    if (it != g_voices.end()) {
        it->second.nSends = s ? (int)s->SendCount : -1; it->second.send0 = s && s->SendCount ? s->pSends[0].pOutputVoice : nullptr;
        if (g_alog) { auto sm = g_submixes.find(it->second.send0); char more[64] = ""; if (s && s->SendCount > 1) { auto s2 = g_submixes.find(s->pSends[1].pOutputVoice); sprintf_s(more, " and submix %d", s2 != g_submixes.end() ? s2->second : -1); }
            Log("audio: voice %d (%u ch) now sends to submix %d%s", it->second.id, it->second.ch, sm != g_submixes.end() ? sm->second : -1, more); }
    }
    LeaveCriticalSection(&g_acs2);
    return oSrcSetOut(v, s);
}
static HRESULT STDMETHODCALLTYPE hSubSetOut(void* v, const XA2_SENDS* s) {
    if (g_alog) { auto me = g_submixes.find(v); auto sm = g_submixes.find(s && s->SendCount ? s->pSends[0].pOutputVoice : nullptr);
        Log("audio: submix %d now sends to %s %d (%d sends)", me != g_submixes.end() ? me->second : -1, sm != g_submixes.end() ? "submix" : "master/?", sm != g_submixes.end() ? sm->second : 0, s ? (int)s->SendCount : -1); }
    return oSubSetOut(v, s);
}
static HRESULT STDMETHODCALLTYPE hSrcSetVolume(void* v, float vol, UINT32 op) {
    if (g_alog) { EnterCriticalSection(&g_acs2); auto it = g_voices.find(v); if (it != g_voices.end()) it->second.volume = vol; LeaveCriticalSection(&g_acs2); }
    return oSrcSetVolume(v, vol, op);
}
// Music volume. The game's music plays through two of the sound engine's mixing buses (number 8: menu and pause
// music, number 14: music during play; found with the game's own Music slider, which silences exactly these).
// Their volume is raised by the MusicVolume setting, so the music can stand next to the effects.
static bool IsMusicBus(int id) { return id == 8 || id == 14; }
static float MusicGain() { return g_cfg.musicBoost / 100.0f; }
static HRESULT STDMETHODCALLTYPE hSubSetVolume(void* v, float vol, UINT32 op) {
    auto it = g_submixes.find(v); int id = it != g_submixes.end() ? it->second : -1;
    if (IsMusicBus(id)) vol *= MusicGain();
    if (g_alog) Log("audio: submix %d volume %.3f", id, vol);
    return oSubSetVolume(v, vol, op);
}
static SetMatrix_t oSubSetMatrix;
static HRESULT STDMETHODCALLTYPE hSubSetMatrix(void* v, void* dest, UINT32 sc, UINT32 dc, const float* lv, UINT32 op) {
    if (g_alog && lv) {
        static std::map<void*, float> last;
        float mx = 0; double sq = 0; for (UINT32 i = 0; i < sc * dc && i < 64; i++) { mx = fmaxf(mx, fabsf(lv[i])); sq += lv[i] * lv[i]; }
        float& l = last[v];
        if (mx > l * 1.1f || mx < l * 0.9f) {
            l = mx; auto me = g_submixes.find(v); auto sm = g_submixes.find(dest); char line[400] = "";
            for (UINT32 i = 0; i < sc * dc && i < 36; i++) { char b[12]; sprintf_s(b, " %.2f", lv[i]); strcat_s(line, b); }
            Log("audio: submix %d matrix to %s %d (%ux%u), max %.3f:%s", me != g_submixes.end() ? me->second : -1, sm != g_submixes.end() ? "submix" : "master", sm != g_submixes.end() ? sm->second : 0, sc, dc, mx, line);
        }
    }
    return oSubSetMatrix(v, dest, sc, dc, lv, op);
}
typedef HRESULT(STDMETHODCALLTYPE* CreateMaster_t)(void*, void**, UINT32, UINT32, UINT32, UINT32, const void*);
static CreateMaster_t oCreateMaster;
// ---- audio pacing statistics (test tool, FSFIX_AUDIOSTAT=1 or test runs) ----
// The engine calls OnProcessingPassStart once per mixing pass (every 10 ms or so). A pass that comes late means the
// mixer could not keep up, which is heard as a dropout. Every 5 s: passes, longest gap, gaps over 1.5x / 3x the usual.
static LARGE_INTEGER g_apFreq, g_apLast; static double g_apMax, g_apSum; static int g_apN, g_apLate, g_apVeryLate, g_apTotLate, g_apTotVery; static double g_apLog; static void* g_apEngine;
static void STDMETHODCALLTYPE ApPassStart(void*) {
    LARGE_INTEGER t; QueryPerformanceCounter(&t);
    if (g_apLast.QuadPart) {
        const double ms = (t.QuadPart - g_apLast.QuadPart) * 1000.0 / g_apFreq.QuadPart;
        g_apN++; g_apSum += ms; if (ms > g_apMax) g_apMax = ms;
        const double avg = g_apSum / g_apN;
        if (g_apN > 20 && ms > avg * 1.5) { g_apLate++; g_apTotLate++; } if (g_apN > 20 && ms > avg * 3.0) { g_apVeryLate++; g_apTotVery++; }
        const double now = t.QuadPart * 1.0 / g_apFreq.QuadPart;
        if (now - g_apLog >= 5.0) {
            Log("audiostat: %d passes, typical %.1f ms, longest %.1f ms, late (1.5x) %d, very late (3x) %d; totals %d / %d", g_apN, avg, g_apMax, g_apLate, g_apVeryLate, g_apTotLate, g_apTotVery);
            g_apLog = now; g_apN = 0; g_apSum = 0; g_apMax = 0; g_apLate = 0; g_apVeryLate = 0;
        }
    }
    g_apLast = t;
}
static void STDMETHODCALLTYPE ApPassEnd(void*) {}
static void STDMETHODCALLTYPE ApError(void*, HRESULT) {}
static void* g_apVtbl[3] = {(void*)&ApPassStart, (void*)&ApPassEnd, (void*)&ApError};
static void* g_apObj = &g_apVtbl;
static void AudioStat_Register(void* xa) {
    char e[8]; extern bool g_test; if (!g_test && !GetEnvironmentVariableA("FSFIX_AUDIOSTAT", e, sizeof e)) return;
    QueryPerformanceFrequency(&g_apFreq); g_apEngine = xa;
    typedef HRESULT(STDMETHODCALLTYPE* Reg_t)(void*, void*);
    const HRESULT hr = ((Reg_t)(*(void***)xa)[6])(xa, &g_apObj);
    Log("audiostat: pass timing %s (0x%08lX)", SUCCEEDED(hr) ? "on" : "failed", hr);
}
static HRESULT STDMETHODCALLTYPE hCreateMaster(void* xa, void** pp, UINT32 ch, UINT32 rate, UINT32 flags, UINT32 dev, const void* fx) {
    HRESULT hr = oCreateMaster(xa, pp, ch, rate, flags, dev, fx);
    if (SUCCEEDED(hr)) { static bool once; if (!once) { once = true; AudioStat_Register(xa); } }
    if (SUCCEEDED(hr) && pp && *pp) {
        struct { UINT32 flags, ch, rate; } d = {};
        typedef void(STDMETHODCALLTYPE* Details_t)(void*, void*);
        ((Details_t)(*(void***)*pp)[0])(*pp, &d);
        Log("audio: output: asked for %u channels %u Hz, got %u channels %u Hz (device %u, effects %s)", ch, rate, d.ch, d.rate, dev, fx ? "yes" : "no");
        struct Dev { WCHAR id[256]; WCHAR name[256]; UINT32 role; WAVEFORMATEXTENSIBLE fmt; };
        static Dev dd; typedef HRESULT(STDMETHODCALLTYPE* DevDetails_t)(void*, UINT32, void*);
        if (SUCCEEDED(((DevDetails_t)(*(void***)xa)[4])(xa, dev, &dd)))
            Log("audio: output device: %u channels, %lu Hz, speaker mask 0x%lX", dd.fmt.Format.nChannels, dd.fmt.Format.nSamplesPerSec, dd.fmt.dwChannelMask);
    }
    return hr;
}
static HRESULT STDMETHODCALLTYPE hSrcSetMatrix(void* v, void* dest, UINT32 sc, UINT32 dc, const float* lv, UINT32 op) {
    if (g_alog && lv) {
        float mx = 0; for (UINT32 i = 0; i < sc * dc && i < 64; i++) mx = fmaxf(mx, fabsf(lv[i]));
        EnterCriticalSection(&g_acs2); auto it = g_voices.find(v);
        if (it != g_voices.end()) {
            Voice& vo = it->second;
            if (vo.ch == 2 && (mx > vo.loggedMx * 1.25f || mx < vo.loggedMx * 0.8f) ) { vo.loggedMx = mx; auto sm = g_submixes.find(dest);
                Log("audio: stereo voice %d matrix to submix %d (%ux%u): %.3f %.3f %.3f %.3f | %.3f %.3f %.3f %.3f", vo.id, sm != g_submixes.end() ? sm->second : -1, sc, dc, lv[0], sc * dc > 1 ? lv[1] : 0, sc * dc > 2 ? lv[2] : 0, sc * dc > 3 ? lv[3] : 0, sc * dc > 4 ? lv[4] : 0, sc * dc > 5 ? lv[5] : 0, sc * dc > 6 ? lv[6] : 0, sc * dc > 7 ? lv[7] : 0); }
            if (vo.ch == 1 && sc == 1 && (mx > vo.loggedMx * 1.5f || mx < vo.loggedMx * 0.66f)) { vo.loggedMx = mx; auto sm = g_submixes.find(dest);
                Log("audio: mono voice %d (%lu Hz) matrix to submix %d (1x%u): %.3f %.3f %.3f %.3f %.3f %.3f", vo.id, vo.rate, sm != g_submixes.end() ? sm->second : -1, dc, lv[0], dc > 1 ? lv[1] : 0, dc > 2 ? lv[2] : 0, dc > 3 ? lv[3] : 0, dc > 4 ? lv[4] : 0, dc > 5 ? lv[5] : 0); }
            vo.matrixMax = mx; vo.matrixSet = true;
        }
        LeaveCriticalSection(&g_acs2);
    }
    return oSrcSetMatrix(v, dest, sc, dc, lv, op);
}
// test tool (FSFIX_SOUNDDUMP=folder): every one-shot sound the game plays is saved once as raw PCM,
// <hash>_<rate>hz_<channels>ch.pcm, and each play is logged with the time
static char g_soundDump[MAX_PATH];
static uint64_t Fnv(const BYTE* p, size_t n) { uint64_t h = 1469598103934665603ull; for (size_t i = 0; i < n; i++) { h ^= p[i]; h *= 1099511628211ull; } return h; }
static void DumpOneShot(const Voice& vo, const XA2_BUFFER* b) {
    if (!g_soundDump[0] || !b->pAudioData || b->AudioBytes < 2000 || vo.tag != 1 || vo.bits != 16) return;
    uint64_t h = 0; __try { h = Fnv(b->pAudioData, b->AudioBytes); h ^= b->AudioBytes; } __except (1) { return; }   // the whole sound: many start with silence
    Log("sound: one-shot %016llx voice %d, %lu Hz %u ch, %.2f s (play begin %u, length %u)", h, vo.id, vo.rate, vo.ch, b->AudioBytes / 2.0 / vo.ch / vo.rate, b->PlayBegin, b->PlayLength);
    char path[MAX_PATH]; sprintf_s(path, "%s/%016llx_%luhz_%uch.pcm", g_soundDump, h, vo.rate, vo.ch);
    if (GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES) return;
    FILE* f; fopen_s(&f, path, "wb"); if (f) { __try { fwrite(b->pAudioData, 1, b->AudioBytes, f); } __except (1) {} fclose(f); }
}
static void* g_vaultVoice; static double g_vaultAt; static int g_vaultPolls;   // test: the voice playing the vault sound, when it was submitted
static uint64_t Fnv(const BYTE* p, size_t n);
// ---- the high vault's late hit ----
// Jumping next to a soldier and attacking late (the Prince comes down on him) plays one 3.3 s sound from the
// attack press: a whoosh, 0.3 s of near silence, then the heavy hit at 1.15 s. The Prince comes down 0.90-1.05 s
// after the press, so the hit is heard 0.1-0.25 s late (the same recording and the same fault as on the Xbox 360).
// The sound is played from a copy with 0.13 s of the silent stretch taken out (samples 18960..22080 of 79072 at
// 24 kHz, 64-sample fades on both sides): the hit then starts 1.02 s after the press. VaultSoundFix=0 turns it off.
static const UINT32 kVaultSamples = 79072, kVaultCutFrom = 18960, kVaultFade = 64;
static const uint64_t kVaultHash = 0x8d00027466097d32ull;
static std::vector<short> g_vaultCopy; static const BYTE* g_vaultSrcOk; static UINT32 g_vaultCut;
static uint64_t SafeHash(const BYTE* p, UINT32 n) { __try { return Fnv(p, n) ^ n; } __except (1) { return 0; } }
static const XA2_BUFFER* VaultBuffer(const XA2_BUFFER* b, XA2_BUFFER& mine) {
    if (!g_cfg.vaultFix || b->LoopCount != 0 || b->AudioBytes != kVaultSamples * 2 || !b->pAudioData || b->PlayBegin != 0) return b;
    if (b->PlayLength != 0 && b->PlayLength != kVaultSamples) return b;
    if (b->pAudioData != g_vaultSrcOk || g_vaultCopy.empty()) {
        if (SafeHash(b->pAudioData, b->AudioBytes) != kVaultHash) return b;
        const short* src = (const short*)b->pAudioData; const UINT32 cut = g_vaultCut, to = kVaultCutFrom + cut;
        std::vector<short> out; out.reserve(kVaultSamples - cut);
        out.insert(out.end(), src, src + kVaultCutFrom);
        out.insert(out.end(), src + to, src + kVaultSamples);
        for (UINT32 i = 0; i < kVaultFade; i++) {            // fade out into the cut, fade in after it (the stretch is near silent anyway)
            const float f = float(i + 1) / float(kVaultFade + 1);
            out[kVaultCutFrom - 1 - i] = short(out[kVaultCutFrom - 1 - i] * f);
            out[kVaultCutFrom + i] = short(out[kVaultCutFrom + i] * f);
        }
        g_vaultCopy.swap(out); g_vaultSrcOk = b->pAudioData;
        Log("audio: vault hit sound recognised, playing it %.2f s shorter", cut / 24000.0);
    }
    mine = *b; mine.pAudioData = (const BYTE*)g_vaultCopy.data(); mine.AudioBytes = UINT32(g_vaultCopy.size() * 2);
    if (mine.PlayLength) mine.PlayLength = UINT32(g_vaultCopy.size());
    return &mine;
}

typedef HRESULT(STDMETHODCALLTYPE* SetRatio_t)(void*, float, UINT32);
static SetRatio_t oSetRatio;
static HRESULT STDMETHODCALLTYPE hSetRatio(void* v, float ratio, UINT32 op) {
    EnterCriticalSection(&g_acs2); auto it = g_voices.find(v); if (it != g_voices.end()) it->second.ratio = ratio; LeaveCriticalSection(&g_acs2);
    if (g_test && v == g_vaultVoice && g_vaultPolls > 0) Log("vault: frequency ratio set to %.4f, %.0f ms after the submit", ratio, (ANow() - g_vaultAt) * 1000.0);
    return oSetRatio(v, ratio, op);
}
static HRESULT STDMETHODCALLTYPE hSubmit(void* v, const XA2_BUFFER* b, const void* wma) {
    if (b && b->LoopCount == 0 && b->AudioBytes == 79072 * 2 && b->pAudioData) {   // the high vault's one-piece sound (whoosh ... heavy hit)
        EnterCriticalSection(&g_acs2); auto it = g_voices.find(v); const float ratio = it != g_voices.end() ? it->second.ratio : 0; const DWORD rate = it != g_voices.end() ? it->second.rate : 0; LeaveCriticalSection(&g_acs2);
        if (g_test) { extern double Test_ScriptMs(); extern void Test_SmallsNow(double, int); extern long Camera_FrameNo(); Test_SmallsNow(8.0, 190); g_vaultVoice = v; g_vaultAt = ANow(); g_vaultPolls = 900; Log("vault: frame %ld", Camera_FrameNo()); Log("vault: sound submitted at script time %.0f ms (voice rate %lu Hz, frequency ratio %.4f, play begin %u length %u, flags 0x%X)", Test_ScriptMs(), rate, ratio, b->PlayBegin, b->PlayLength, b->Flags); }
    }
    if (g_soundDump[0] && b && b->LoopCount == 0) {
        EnterCriticalSection(&g_acs2); auto it = g_voices.find(v); Voice vo{}; bool have = it != g_voices.end(); if (have) vo = it->second; LeaveCriticalSection(&g_acs2);
        if (have) DumpOneShot(vo, b);
    }
    if (g_alog && b) {
        EnterCriticalSection(&g_acs2);
        auto it = g_voices.find(v);
        if (it != g_voices.end()) {
            Voice& vo = it->second;
            double t = ANow(); if (!vo.firstAt) vo.firstAt = t; vo.lastAt = t;
            vo.buffers++; vo.bytes += b->AudioBytes; vo.totalBytes += b->AudioBytes;
            if (b->LoopCount == 255) { vo.ring = b->pAudioData; vo.ringBytes = b->AudioBytes; vo.ringSq = 0; vo.ringN = 0; vo.ringPk = 0; } else vo.ring = nullptr;
            if (vo.ch == 2) Log("audio: stereo voice %d: buffer %u KB (%.1f s), loop %u, matrix max %.3f", vo.id, b->AudioBytes / 1024, vo.rate ? b->AudioBytes / 4.0 / vo.rate : 0.0, b->LoopCount, vo.matrixMax);
            if (vo.tag == 1 && vo.bits == 16 && b->pAudioData) {
                const short* s = (const short*)b->pAudioData; UINT32 n = b->AudioBytes / 2;
                double ss = 0; UINT32 step = n > 4096 ? n / 4096 : 1; UINT32 cnt = 0;
                __try { for (UINT32 i = 0; i < n; i += step) { ss += double(s[i]) * s[i]; cnt++; } } __except (1) {}
                vo.sumSq += ss; vo.samples += cnt;
            }
        }
        LeaveCriticalSection(&g_acs2);
    }
    XA2_BUFFER mine; if (b) b = VaultBuffer(b, mine);
    return oSubmit(v, b, wma);
}
static void STDMETHODCALLTYPE hSrcDestroy(void* v) {
    EnterCriticalSection(&g_acs2); g_voices.erase(v); LeaveCriticalSection(&g_acs2);
    oSrcDestroy(v);
}

static HRESULT STDMETHODCALLTYPE hCreateSource(void* xa, void** pp, const WAVEFORMATEX* f, UINT32 flags, float maxRatio, void* cb, const XA2_SENDS* sends, const void* fx) {
    HRESULT hr = oCreateSource(xa, pp, f, flags, maxRatio, cb, sends, fx);
    if (SUCCEEDED(hr) && pp && *pp) {
        void* o;
        o = HookVtbl(*pp, 12, (void*)&hSrcSetVolume); if (o) oSrcSetVolume = (SetVolume_t)o;
        o = HookVtbl(*pp, 1, (void*)&hSrcSetOut); if (o) oSrcSetOut = (SetOut_t)o;
        o = HookVtbl(*pp, 16, (void*)&hSrcSetMatrix); if (o) oSrcSetMatrix = (SetMatrix_t)o;
        o = HookVtbl(*pp, 18, (void*)&hSrcDestroy); if (o) oSrcDestroy = (Destroy_t)o;
        o = HookVtbl(*pp, 21, (void*)&hSubmit); if (o) oSubmit = (Submit_t)o;
        o = HookVtbl(*pp, 26, (void*)&hSetRatio); if (o) oSetRatio = (SetRatio_t)o;
        if (g_alog && g_nextId == 0) {   // vtable layout check: stack bytes each method pops
            void** vt = *(void***)*pp; char line[512] = "";
            for (int i = 0; i < 28; i++) {
                const uint8_t* fn = (const uint8_t*)vt[i]; int pop = -1;
                __try { if (fn[0] == 0xE9) fn = fn + 5 + *(int32_t*)(fn + 1); for (int k = 0; k < 600; k++) { if (fn[k] == 0xC2 && fn[k + 2] == 0) { pop = fn[k + 1]; break; } if (fn[k] == 0xC3 && (fn[k + 1] == 0xCC || fn[k + 1] == 0x90)) { pop = 0; break; } } } __except (1) {}
                char b[16]; sprintf_s(b, " %d:%d", i, pop); strcat_s(line, b);
            }
            Log("audio: source voice vtable pops:%s", line);
        }
        Voice v{}; v.id = ++g_nextId; v.tag = f ? f->wFormatTag : 0; v.ch = f ? f->nChannels : 0; v.bits = f ? f->wBitsPerSample : 0; v.rate = f ? f->nSamplesPerSec : 0;
        v.nSends = sends ? (int)sends->SendCount : -1; v.send0 = sends && sends->SendCount ? sends->pSends[0].pOutputVoice : nullptr;
        EnterCriticalSection(&g_acs2); g_voices[*pp] = v; LeaveCriticalSection(&g_acs2);
        if (g_alog) { auto it = g_submixes.find(v.send0); Log("audio: source voice %d: tag %u, %u ch, %lu Hz, %u bit, flags 0x%X, sends %d -> %s %d", v.id, v.tag, v.ch, v.rate, v.bits, flags, v.nSends, it != g_submixes.end() ? "submix" : "?", it != g_submixes.end() ? it->second : 0); }
    }
    return hr;
}
static HRESULT STDMETHODCALLTYPE hCreateSubmix(void* xa, void** pp, UINT32 ch, UINT32 rate, UINT32 flags, UINT32 stage, const XA2_SENDS* sends, const void* fx) {
    HRESULT hr = oCreateSubmix(xa, pp, ch, rate, flags, stage, sends, fx);
    if (SUCCEEDED(hr) && pp && *pp) {
        void* o = HookVtbl(*pp, 12, (void*)&hSubSetVolume); if (o) oSubSetVolume = (SetVolume_t)o;
        o = HookVtbl(*pp, 1, (void*)&hSubSetOut); if (o) oSubSetOut = (SetOut_t)o;
        o = HookVtbl(*pp, 16, (void*)&hSubSetMatrix); if (o) oSubSetMatrix = (SetMatrix_t)o;
        int id = (int)g_submixes.size() + 1; g_submixes[*pp] = id;
        if (IsMusicBus(id) && oSubSetVolume) { oSubSetVolume(*pp, MusicGain(), 0); Log("audio: music bus %d at %d%%", id, g_cfg.musicBoost); }
        void* s0 = sends && sends->SendCount ? sends->pSends[0].pOutputVoice : nullptr; auto it = g_submixes.find(s0);
        if (g_alog) Log("audio: submix %d: %u ch, %u Hz, stage %u, effects %s, sends %d -> %s %d", id, ch, rate, stage, fx ? "yes" : "no", sends ? (int)sends->SendCount : -1, it != g_submixes.end() ? "submix" : "master/?", it != g_submixes.end() ? it->second : 0);
    }
    return hr;
}

// every 5 s: what each voice played
// test: once per frame while the vault sound plays: how many of its samples have been played
void Audio_TestTick() {
    if (!g_test || g_vaultPolls <= 0 || !g_vaultVoice) return;
    g_vaultPolls--;
    if (g_vaultPolls % 6) return;
    #pragma pack(push, 1)
    struct State { void* ctx; UINT32 queued; UINT64 played; } st = {};
    #pragma pack(pop)
    typedef void(STDMETHODCALLTYPE* GetState_t)(void*, State*);
    __try { ((GetState_t)(*(void***)g_vaultVoice)[25])(g_vaultVoice, &st); } __except (1) { g_vaultPolls = 0; return; }
    extern double Test_ScriptMs(); extern long Camera_FrameNo();
    Log("vault: frame %ld, %.0f ms after the submit: %llu samples played, %u buffers queued", Camera_FrameNo(), (ANow() - g_vaultAt) * 1000.0, st.played, st.queued);
}
void Audio_LogTick() {
    if (!g_alog) return;
    static double last; double t = ANow();
    EnterCriticalSection(&g_acs2);
    for (auto& kv : g_voices) {   // every frame: sample the looped buffers (streams are rewritten all the time)
        Voice& v = kv.second;
        if (!v.ring) continue;
        const short* s = (const short*)v.ring; UINT32 n = v.ringBytes / 2; UINT32 step = n > 2048 ? n / 1024 : 2; static UINT32 phase; phase++;
        __try { for (UINT32 i = phase % step; i < n; i += step) { int x = s[i]; v.ringSq += double(x) * x; v.ringN++; if (abs(x) > v.ringPk) v.ringPk = abs(x); } } __except (1) { v.ring = nullptr; }
        v.gainSum += v.matrixMax; v.gainN++;
    }
    LeaveCriticalSection(&g_acs2);
    if (t - last < 5.0) return;
    last = t;
    EnterCriticalSection(&g_acs2);
    for (auto& kv : g_voices) {
        Voice& v = kv.second;
        if (v.ring && v.ringN) {   // a looped / streamed sound: level of what went through its buffer in this window
            double rms = sqrt(v.ringSq / v.ringN) / 32768.0, gain = v.gainN ? v.gainSum / v.gainN : 0;
            auto it2 = g_submixes.find(v.send0);
            float bus = 1.0f; if (it2 != g_submixes.end()) { typedef void(STDMETHODCALLTYPE* GetVol_t)(void*, float*); ((GetVol_t)(*(void***)v.send0)[13])(v.send0, &bus); }
            if (gain > 0.0005) Log("audio:  stream voice %d (%u ch %lu Hz, %u KB loop) -> submix %d: rms %.4f peak %.3f, gain %.3f, bus volume %.2f, output level %.4f", v.id, v.ch, v.rate, v.ringBytes / 1024, it2 != g_submixes.end() ? it2->second : 0, rms, v.ringPk / 32768.0, gain, bus, rms * gain * bus);
            v.ringSq = 0; v.ringN = 0; v.ringPk = 0; v.gainSum = 0; v.gainN = 0;
        }        if (!v.buffers) continue;
        double rms = v.samples ? sqrt(v.sumSq / v.samples) / 32768.0 : -1.0;
        auto it = g_submixes.find(v.send0);
        Log("audio:  voice %d (%u ch %lu Hz tag %u) -> submix %d: %d buffers %llu KB, rms %.4f, volume %.3f, matrix max %.3f%s, effective %.4f, total %llu KB", v.id, v.ch, v.rate, v.tag,
            it != g_submixes.end() ? it->second : 0, v.buffers, v.bytes / 1024, rms, v.volume, v.matrixMax, v.matrixSet ? "" : " (default)", rms > 0 ? rms * v.volume * v.matrixMax : -1.0, v.totalBytes / 1024);
        v.buffers = 0; v.bytes = 0; v.sumSq = 0; v.samples = 0;
    }
    LeaveCriticalSection(&g_acs2);
}

static HRESULT WINAPI hCoCreate(REFCLSID clsid, LPUNKNOWN outer, DWORD ctx, REFIID iid, LPVOID* out) {
    HRESULT hr = oCoCreate(clsid, outer, ctx, iid, out);
    static const GUID kIXAudio2 = {0x8bcf1f58, 0x9fe7, 0x4583, {0x8a, 0xc6, 0xe2, 0xad, 0xc4, 0x65, 0xc8, 0xbb}};
    if (SUCCEEDED(hr) && out && *out && IsEqualGUID(iid, kIXAudio2)) {
        void* o = HookVtbl(*out, 8, (void*)&hCreateSource); if (o) oCreateSource = (CreateSource_t)o;
        o = HookVtbl(*out, 9, (void*)&hCreateSubmix); if (o) oCreateSubmix = (CreateSubmix_t)o;
        o = HookVtbl(*out, 10, (void*)&hCreateMaster); if (o) oCreateMaster = (CreateMaster_t)o;
        Log("audio: XAudio2 engine hooked");
    }
    return hr;
}

void Audio_Install() {
    QueryPerformanceFrequency(&g_aq);
    InitializeCriticalSection(&g_acs2);
    char v[8]; g_alog = GetEnvironmentVariableA("FSFIX_AUDIOLOG", v, sizeof v) && v[0] == '1';
    g_vaultCut = 3120; { char e[16]; if (GetEnvironmentVariableA("FSFIX_VAULTCUT", e, sizeof e)) { g_vaultCut = (UINT32)atoi(e); if (g_vaultCut == 0) g_cfg.vaultFix = 0; if (g_vaultCut > 6000) g_vaultCut = 6000; } }
    if (GetEnvironmentVariableA("FSFIX_SOUNDDUMP", g_soundDump, MAX_PATH)) CreateDirectoryA(g_soundDump, nullptr); else g_soundDump[0] = 0;
    oCoCreate = *(CoCreate_t*)0xF0951C;
    void* p = (void*)&hCoCreate; WriteMem((void*)0xF0951C, &p, 4);
}





