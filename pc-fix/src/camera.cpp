// Kill close-ups at high frame rates.
//
// In a finishing move the camera plays an imported camera animation ("ImportedAnimationModifier", play modes
// PM_SynchronizeWithActions / PM_SynchronizeWithCurrentAction) relative to a target tracker that holds the
// attacker's position and direction. When the move starts, the attacker is snapped into place next to his
// victim at a fixed speed (5400 degrees per second, about 48 units per second). At 30 frames per second, the
// rate the game was made for, that snap fits inside one frame, and the tracker is filled after it. The tracker is
// only filled once: from the next frame on the game no longer refreshes it, so it stays frozen for the close-up.
// At 60 fps and above the snap takes 2 or more frames, the tracker is frozen on the first of them, before the
// snap, and the whole camera animation plays from the old position and direction: the camera looks at the floor
// beside the fighters (logged: tracker facing 225 degrees while the attacker ended up at 90; the animation's own
// correction runs out over the 3 snap frames, 45 degrees per frame at 120 fps).
//
// Fix: in the first frames of such a camera animation we follow the attacker's own world matrix until it stops
// changing (the snap is over) and keep that as the anchor the camera should have had: the state the game reaches
// at 30 fps. The game refills its tracker with the stale values on every frame, so the tracker is left alone and
// the result of the camera animation is moved instead, from the stale anchor to the right one (a rigid move:
// the same rotation and shift for the whole close-up once the snap is over). At 30 fps both anchors are equal and
// nothing changes. CloseUpCameraFix=0 in fsfix.ini switches it off.
#include "common.h"
#include <math.h>

typedef void(__thiscall* ModUpdate_t)(void* self, void* out);
typedef void*(__thiscall* GetEnt_t)(void*);
static ModUpdate_t oModUpdate;
static volatile LONG g_syncCalls, g_otherCalls;   // updates this frame: synchronised with an action / other play modes
static bool g_installed, g_closeUp;
static volatile LONG g_frameNo;
static int g_holdFrames;

struct Follow { void* mod; LONG lastFrame; int frames; bool done; float pos[3], quat[4], startYaw; float trk0[7]; bool live; };
static Follow g_fol;

// the tracked entity's world position and rotation (quaternion x y z w, as the tracker stores it)
static bool EntityTransform(char* trk, float* pos, float* quat) {
    __try {
        void* getter = *(void**)(trk + 0x94);
        if (!getter) return false;
        char* ent = (char*)((GetEnt_t)(*(void***)getter)[0x54 / 4])(getter);
        if (!ent) return false;
        char* comp = *(char**)(ent + 0x54);
        const float* m = comp ? (const float*)(*(char**)(comp + 0x40) + 0x10) : (const float*)(ent + 0x10);   // rows: x axis, y axis, z axis, position
        pos[0] = m[12]; pos[1] = m[13]; pos[2] = m[14];
        // rotation matrix R with R[i][j] = m[j][i] (the engine keeps the axes in rows)
        const float r00 = m[0], r10 = m[1], r20 = m[2], r01 = m[4], r11 = m[5], r21 = m[6], r02 = m[8], r12 = m[9], r22 = m[10];
        const float tr = r00 + r11 + r22;
        if (tr > 0.0f) { const float s = sqrtf(tr + 1.0f) * 2.0f; quat[3] = 0.25f * s; quat[0] = (r21 - r12) / s; quat[1] = (r02 - r20) / s; quat[2] = (r10 - r01) / s; }
        else if (r00 > r11 && r00 > r22) { const float s = sqrtf(1.0f + r00 - r11 - r22) * 2.0f; quat[3] = (r21 - r12) / s; quat[0] = 0.25f * s; quat[1] = (r01 + r10) / s; quat[2] = (r02 + r20) / s; }
        else if (r11 > r22) { const float s = sqrtf(1.0f + r11 - r00 - r22) * 2.0f; quat[3] = (r02 - r20) / s; quat[0] = (r01 + r10) / s; quat[1] = 0.25f * s; quat[2] = (r12 + r21) / s; }
        else { const float s = sqrtf(1.0f + r22 - r00 - r11) * 2.0f; quat[3] = (r10 - r01) / s; quat[0] = (r02 + r20) / s; quat[1] = (r12 + r21) / s; quat[2] = 0.25f * s; }
        const float n = sqrtf(quat[0] * quat[0] + quat[1] * quat[1] + quat[2] * quat[2] + quat[3] * quat[3]);
        if (!(n > 0.9f && n < 1.1f)) return false;                 // not a plain rotation: leave the tracker alone
        for (int i = 0; i < 4; i++) quat[i] /= n;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static float Yaw(const float* q) { return 2.0f * atan2f(q[2], q[3]) * 57.29578f; }

// follows the attacker until the snap is over; g_fol.pos / g_fol.quat is the anchor the close-up should use
static void FollowAnchor(char* self) {
    char* trk = *(char**)(self + 0x18);
    if (!trk || !self[0x25]) { g_fol.mod = nullptr; return; }
    const LONG frame = g_frameNo;
    if (g_fol.mod != self || frame - g_fol.lastFrame > 2) { g_fol.mod = self; g_fol.frames = 0; g_fol.done = false; g_fol.live = false; memset(g_fol.trk0, 0, sizeof g_fol.trk0); }   // a new close-up
    g_fol.lastFrame = frame;
    if (g_fol.done) return;
    float pos[3], quat[4];
    if (!EntityTransform(trk, pos, quat)) { g_fol.done = true; if (g_fol.frames == 0) g_fol.mod = nullptr; return; }
    int maxFrames = g_cfg.fpsCap > 0 ? g_cfg.fpsCap / 8 : 30; if (maxFrames < 4) maxFrames = 4;       // about 0.12 s at most
    if (g_fol.frames > 0) {
        const float dp = fabsf(pos[0] - g_fol.pos[0]) + fabsf(pos[1] - g_fol.pos[1]) + fabsf(pos[2] - g_fol.pos[2]);
        const float dot = fabsf(quat[0] * g_fol.quat[0] + quat[1] * g_fol.quat[1] + quat[2] * g_fol.quat[2] + quat[3] * g_fol.quat[3]);
        if ((dp < 0.002f && dot > 0.999999f) || g_fol.frames >= maxFrames) {
            g_fol.done = true;
            if (g_fol.frames > 1) Log("camera: close-up anchor followed the snap for %d frames (turned %.0f degrees)", g_fol.frames - 1, Yaw(g_fol.quat) - g_fol.startYaw);
            return;
        }
    } else g_fol.startYaw = Yaw(quat);
    memcpy(g_fol.pos, pos, sizeof pos); memcpy(g_fol.quat, quat, sizeof quat);
    g_fol.frames++;
}
static void QMul(const float* a, const float* b, float* o) {   // Hamilton product a * b, components x y z w
    o[0] = a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1];
    o[1] = a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0];
    o[2] = a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3];
    o[3] = a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2];
}
// moves the camera animation's result from the game's (stale) anchor to the followed one
static void MoveResult(char* self, float* out) {
    char* trk = *(char**)(self + 0x18);
    if (!trk || g_fol.mod != self || g_fol.frames < 1 || g_fol.live) return;
    const float* tp = (const float*)(trk + 0x20); const float* tq = (const float*)(trk + 0x30);
    // Only the frozen case is corrected. In other close-ups (the aerial vault kill, for one) the game keeps the tracker
    // on the attacker by itself; as soon as the tracker differs from its first value, this close-up is left alone.
    if (g_fol.frames == 1 && !g_fol.done && g_fol.trk0[6] == 0.0f && g_fol.trk0[3] == 0.0f && g_fol.trk0[0] == 0.0f) { memcpy(g_fol.trk0, tp, 12); memcpy(g_fol.trk0 + 3, tq, 16); }
    const float tdp = fabsf(g_fol.trk0[0] - tp[0]) + fabsf(g_fol.trk0[1] - tp[1]) + fabsf(g_fol.trk0[2] - tp[2]);
    const float tdot = fabsf(g_fol.trk0[3] * tq[0] + g_fol.trk0[4] * tq[1] + g_fol.trk0[5] * tq[2] + g_fol.trk0[6] * tq[3]);
    if (g_test && (tdp != 0.0f || tdot != 1.0f)) { static int n; if (n++ < 12) Log("camera: tracker moved %.5f, rotation dot %.7f since the first update", tdp, tdot); }
    if (tdp > 0.05f || tdot < 0.9995f) { g_fol.live = true; if (g_test) Log("camera: the game moves this close-up's tracker itself, no correction"); return; }
    {   // once the clips are over the update returns the current camera (which already carries our correction):
        // correct only an output that is tracker position + tracker rotation x the modifier's cached local pose
        const float* lp = (const float*)(self + 0x60); const float l[4] = {lp[0], lp[1], lp[2], 0.0f}, tinv[4] = {-tq[0], -tq[1], -tq[2], tq[3]};
        float a[4], w[4]; QMul(tq, l, a); QMul(a, tinv, w);
        const float miss = fabsf(out[4] - (tp[0] + w[0])) + fabsf(out[5] - (tp[1] + w[1])) + fabsf(out[6] - (tp[2] + w[2]));
        if (g_test) { static float last = -1.0f; if ((miss > 0.02f) != (last > 0.02f)) Log("camera: frame %ld output is %s (off by %.3f)", g_frameNo, miss > 0.02f ? "NOT tracker x pose, left alone" : "tracker x pose", miss); last = miss; }
        if (miss > 0.02f) return;
    }
    const float inv[4] = {-tq[0], -tq[1], -tq[2], tq[3]};
    float d[4]; QMul(g_fol.quat, inv, d);                           // rotation from the stale anchor to the right one
    const float shift = fabsf(g_fol.pos[0] - tp[0]) + fabsf(g_fol.pos[1] - tp[1]) + fabsf(g_fol.pos[2] - tp[2]);
    if (fabsf(d[3]) > 0.9999999f && shift < 0.0005f) return;        // the same anchor (30 fps, or no snap needed)
    float* op = out + 4; float* oq = out + 8;
    const float v[4] = {op[0] - tp[0], op[1] - tp[1], op[2] - tp[2], 0.0f}, dinv[4] = {-d[0], -d[1], -d[2], d[3]};
    float t[4], r[4]; QMul(d, v, t); QMul(t, dinv, r);              // v rotated by d
    op[0] = g_fol.pos[0] + r[0]; op[1] = g_fol.pos[1] + r[1]; op[2] = g_fol.pos[2] + r[2];
    float q[4]; QMul(d, oq, q); oq[0] = q[0]; oq[1] = q[1]; oq[2] = q[2]; oq[3] = q[3];
}

typedef void(__thiscall* TrkUpdate_t)(void* self);
static TrkUpdate_t oTrkUpdate; static void* g_cuTracker; static volatile LONG g_cuRefresh;
static void __fastcall hTrkUpdate(void* self, void*) { if (self == g_cuTracker) InterlockedIncrement(&g_cuRefresh); oTrkUpdate(self); }
static void __fastcall hModUpdate(void* self, void* /*edx*/, void* out) {
    const unsigned clips = *(unsigned*)((char*)self + 0x10) & 0x3FFF;
    const int mode = *(int*)((char*)self + 0x14);
    const bool sync = clips >= 1 && (mode == 5 || mode == 6);
    if (clips >= 1) { if (sync) InterlockedIncrement(&g_syncCalls); else InterlockedIncrement(&g_otherCalls); }
    oModUpdate(self, out);
    if (sync && g_cfg.closeUpFix) { FollowAnchor((char*)self); MoveResult((char*)self, (float*)out); }
    if (g_test && sync) {   // test log: the camera animation's anchor and result in its first frames
        static void* lastSelf; static LONG lastFrame; static int n;
        if (self != lastSelf || g_frameNo - lastFrame > 2) { lastSelf = self; n = 0; }
        lastFrame = g_frameNo;
        { const char* trk = *(const char**)((const char*)self + 0x18); float ep[3] = {}, eq[4] = {};
          if (trk && EntityTransform((char*)trk, ep, eq)) Log("camz: frame %ld attacker height %.3f", g_frameNo, ep[2]); }
        { char* t = *(char**)((char*)self + 0x18); if (t != g_cuTracker) { g_cuTracker = t; g_cuRefresh = 0; }
          if (n == 60 && t) Log("camanim: tracker %p: +0x94 %p, +0x98 %p, refresh calls in the first 60 frames: %ld", t, *(void**)(t + 0x94), *(void**)(t + 0x98), g_cuRefresh); }
        if (n < 6 || n % 40 == 0) {
            const char* m = (const char*)self; const char* trk = *(const char**)(m + 0x18); const float* o = (const float*)out;
            float ep[3] = {}, eq[4] = {}; const bool have = trk && EntityTransform((char*)trk, ep, eq);
            Log("camanim: frame %ld anchor at %.2f %.2f %.2f facing %.1f | attacker at %.2f %.2f %.2f facing %.1f | camera at %.2f %.2f %.2f rot %.3f %.3f %.3f %.3f",
                g_frameNo, trk ? *(float*)(trk + 0x20) : 0, trk ? *(float*)(trk + 0x24) : 0, trk ? *(float*)(trk + 0x28) : 0, trk ? Yaw((const float*)(trk + 0x30)) : 0,
                ep[0], ep[1], ep[2], have ? Yaw(eq) : 0, o[4], o[5], o[6], o[8], o[9], o[10], o[11]);
        }
        n++;
    }
}

// once per presented frame (render thread); returns the frame rate limit to use now (0 = none from here)
int Camera_OnFrame() {
    if (!g_installed) return 0;
    const LONG sync = InterlockedExchange(&g_syncCalls, 0); InterlockedExchange(&g_otherCalls, 0);
    InterlockedIncrement(&g_frameNo);
    if (sync > 0) g_holdFrames = 2; else if (g_holdFrames > 0) g_holdFrames--;   // a frame without the update inside a close-up does not end it
    const bool now = g_holdFrames > 0;
    if (now != g_closeUp) { g_closeUp = now; if (g_test) Log("camera: close-up %s (frame %ld)", now ? "starts" : "ends", g_frameNo); }
    return g_closeUp ? g_cfg.closeUpFps : 0;
}
bool Camera_InCloseUp() { return g_closeUp; }
long Camera_FrameNo() { return g_frameNo; }

void Camera_Install() {
    static const uint8_t expect[] = {0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF0, 0x81, 0xEC, 0xC4, 0x00, 0x00, 0x00};
    void** slot = (void**)(0x1005DF0 + 0x5C);
    if (*slot != (void*)0xA97570 || memcmp((void*)0xA97570, expect, sizeof expect) != 0) { Log("camera: unexpected code, close-up fix off"); return; }
    oModUpdate = (ModUpdate_t)*slot;
    void* p = (void*)&hModUpdate; WriteMem(slot, &p, 4);
    if (g_test && *(void**)(0xFA5B48 + 0x54) == (void*)0x559EA0) { oTrkUpdate = (TrkUpdate_t)0x559EA0; void* t = (void*)&hTrkUpdate; WriteMem((void*)(0xFA5B48 + 0x54), &t, 4); }
    g_installed = true;
    Log("camera: close-up camera fix %s", g_cfg.closeUpFix ? "on" : "off");
}
