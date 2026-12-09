// The game's DirectInput keeps keyboard and mouse. Pads are hidden from it (they come through XInput
// instead), so a DualSense is not read twice and the game never shows generic "joystick" prompts.
#include "common.h"
#define DIRECTINPUT_VERSION 0x0800
#include <dinput.h>

typedef HRESULT(WINAPI* DI8Create_t)(HINSTANCE, DWORD, REFIID, LPVOID*, LPUNKNOWN);
typedef HRESULT(STDMETHODCALLTYPE* EnumDevices_t)(void*, DWORD, LPDIENUMDEVICESCALLBACKA, LPVOID, DWORD);
static EnumDevices_t oEnum;

struct EnumCtx { LPDIENUMDEVICESCALLBACKA cb; LPVOID ref; };

static BOOL CALLBACK FilterCb(LPCDIDEVICEINSTANCEA inst, LPVOID p) {
    auto c = (EnumCtx*)p;
    BYTE t = GET_DIDEVICE_TYPE(inst->dwDevType);
    bool pad = t >= DI8DEVTYPE_JOYSTICK;
    Log("dinput: device type 0x%02X %s", t, pad && g_cfg.hideDInputPads ? "(pad, hidden from the game)" : "");
    if (pad && g_cfg.hideDInputPads) return DIENUM_CONTINUE;
    return c->cb(inst, c->ref);
}

static HRESULT STDMETHODCALLTYPE hEnum(void* self, DWORD type, LPDIENUMDEVICESCALLBACKA cb, LPVOID ref, DWORD flags) {
    Log("dinput: EnumDevices(type=0x%X flags=0x%X)", type, flags);
    EnumCtx c{cb, ref};
    return oEnum(self, type, FilterCb, &c, flags);
}

HRESULT WINAPI Hook_DirectInput8Create(HINSTANCE h, DWORD ver, REFIID iid, LPVOID* out, LPUNKNOWN u) {
    static DI8Create_t real = (DI8Create_t)GetProcAddress(LoadLibraryA("dinput8.dll"), "DirectInput8Create");
    HRESULT hr = real(h, ver, iid, out, u);
    Log("DirectInput8Create -> 0x%08X", hr);
    if (SUCCEEDED(hr) && *out) { void* o = HookVtbl(*out, 4, (void*)&hEnum); if (o) oEnum = (EnumDevices_t)o; }
    return hr;
}
