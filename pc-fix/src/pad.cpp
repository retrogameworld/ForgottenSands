// XInput replacement backed by SDL3: DualSense, DualShock 4, Xbox, Switch Pro and most other pads.
// All connected pads are merged into player 1 (single-player game), so any pad works without setup.
#include "common.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <stdlib.h>

struct XINPUT_GAMEPAD_ { WORD wButtons; BYTE bLeftTrigger, bRightTrigger; SHORT sThumbLX, sThumbLY, sThumbRX, sThumbRY; };
struct XINPUT_STATE_ { DWORD dwPacketNumber; XINPUT_GAMEPAD_ Gamepad; };
struct XINPUT_VIBRATION_ { WORD wLeftMotorSpeed, wRightMotorSpeed; };
struct XINPUT_CAPABILITIES_ { BYTE Type, SubType; WORD Flags; XINPUT_GAMEPAD_ Gamepad; XINPUT_VIBRATION_ Vibration; };
struct XINPUT_BATTERY_INFORMATION_ { BYTE BatteryType, BatteryLevel; };

enum : WORD {
    XB_UP = 0x1, XB_DOWN = 0x2, XB_LEFT = 0x4, XB_RIGHT = 0x8, XB_START = 0x10, XB_BACK = 0x20, XB_LS = 0x40,
    XB_RS = 0x80, XB_LB = 0x100, XB_RB = 0x200, XB_GUIDE = 0x400, XB_A = 0x1000, XB_B = 0x2000, XB_X = 0x4000,
    XB_Y = 0x8000
};

static CRITICAL_SECTION g_padCs;
static XINPUT_GAMEPAD_ g_state;
static bool g_connected;
static DWORD g_packet;
static int g_activeType;
static SDL_JoystickID g_activeId;
static volatile LONG g_rumbleL, g_rumbleR, g_rumbleDirty;
static thread_local bool t_inSdl;
static HMODULE g_realXinput;
static bool g_started;
volatile DWORD g_lastPadInput;   // GetTickCount of the last button/stick use (cursor hiding)

int Pad_ActiveType() { return g_activeType; }
bool Pad_Connected() { if (g_test) { TestPad tp; return Test_GetPad(&tp); } return g_connected; }
bool Pad_SkipPressed() {   // any face button or Start/Options
    if (g_test) { TestPad tp; return Test_GetPad(&tp) && (tp.buttons & (XB_A | XB_B | XB_X | XB_Y | XB_START)); }
    return g_connected && (g_state.wButtons & (XB_A | XB_B | XB_X | XB_Y | XB_START));
}

static int TypeOf(SDL_Gamepad* g) {
    switch (SDL_GetGamepadType(g)) {
    case SDL_GAMEPAD_TYPE_PS3: case SDL_GAMEPAD_TYPE_PS4: case SDL_GAMEPAD_TYPE_PS5: return 2;
    case SDL_GAMEPAD_TYPE_XBOX360: case SDL_GAMEPAD_TYPE_XBOXONE: return 1;
    case SDL_GAMEPAD_TYPE_STANDARD: return 1;
    default: return 3;
    }
}

static SHORT InvY(Sint16 v) { int r = -int(v) - 1; return (SHORT)(r < -32768 ? -32768 : r > 32767 ? 32767 : r); }
static BYTE Trig(Sint16 v) { return (BYTE)(v <= 0 ? 0 : (v * 255 + 16383) / 32767); }
static SHORT Pick(SHORT a, SHORT b) { return abs(b) > abs(a) ? b : a; }

static DWORD WINAPI PadThread(LPVOID) {
    t_inSdl = true;
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_PS5_PLAYER_LED, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_ENHANCED_REPORTS, "auto");
    if (!SDL_Init(SDL_INIT_GAMEPAD)) {
        Log("pad: SDL_Init failed: %s", SDL_GetError());
        return 0;
    }
    Log("pad: SDL %d.%d.%d ready", SDL_MAJOR_VERSION, SDL_MINOR_VERSION, SDL_MICRO_VERSION);
    const int MAXP = 16;
    SDL_Gamepad* pads[MAXP] = {};
    XINPUT_GAMEPAD_ last[MAXP] = {};
    WORD lastRumbleL = 0, lastRumbleR = 0;
    for (;;) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_EVENT_GAMEPAD_ADDED) {
                for (int i = 0; i < MAXP; i++) if (!pads[i]) {
                    pads[i] = SDL_OpenGamepad(e.gdevice.which);
                    if (pads[i]) {
                        Log("pad: connected '%s' type=%d (%s)", SDL_GetGamepadName(pads[i]), (int)SDL_GetGamepadType(pads[i]),
                            TypeOf(pads[i]) == 2 ? "PlayStation" : TypeOf(pads[i]) == 1 ? "Xbox" : "other");
                        SDL_SetGamepadPlayerIndex(pads[i], 0);
                        if (!g_activeType) { g_activeType = TypeOf(pads[i]); g_activeId = e.gdevice.which; Game_UpdateIcons(); }
                    }
                    break;
                }
            } else if (e.type == SDL_EVENT_GAMEPAD_REMOVED) {
                for (int i = 0; i < MAXP; i++) if (pads[i] && SDL_GetGamepadID(pads[i]) == e.gdevice.which) {
                    Log("pad: disconnected '%s'", SDL_GetGamepadName(pads[i]));
                    SDL_CloseGamepad(pads[i]); pads[i] = nullptr; last[i] = {};
                }
            }
        }
        XINPUT_GAMEPAD_ m = {};
        bool any = false;
        for (int i = 0; i < MAXP; i++) {
            SDL_Gamepad* g = pads[i];
            if (!g) continue;
            any = true;
            XINPUT_GAMEPAD_ s = {};
            auto B = [&](SDL_GamepadButton b, WORD x) { if (SDL_GetGamepadButton(g, b)) s.wButtons |= x; };
            // FaceButtonsByPosition=1 (handhelds whose buttons are printed the other way round: X top, A right,
            // B bottom, Y left): the game goes by where a button sits, as on an Xbox pad, not by its letter.
            static int byPos = -1;
            if (byPos < 0) { char ini[MAX_PATH]; sprintf_s(ini, "%s/fsfix.ini", g_gameDir); byPos = GetPrivateProfileIntA("FSFix", "FaceButtonsByPosition", 0, ini) ? 1 : 0; if (byPos) Log("pad: face buttons go by position"); }
            if (byPos) { B(SDL_GAMEPAD_BUTTON_SOUTH, XB_B); B(SDL_GAMEPAD_BUTTON_EAST, XB_A); B(SDL_GAMEPAD_BUTTON_WEST, XB_Y); B(SDL_GAMEPAD_BUTTON_NORTH, XB_X); }
            else { B(SDL_GAMEPAD_BUTTON_SOUTH, XB_A); B(SDL_GAMEPAD_BUTTON_EAST, XB_B); B(SDL_GAMEPAD_BUTTON_WEST, XB_X); B(SDL_GAMEPAD_BUTTON_NORTH, XB_Y); }
            B(SDL_GAMEPAD_BUTTON_BACK, XB_BACK); B(SDL_GAMEPAD_BUTTON_TOUCHPAD, XB_BACK);
            B(SDL_GAMEPAD_BUTTON_START, XB_START); B(SDL_GAMEPAD_BUTTON_GUIDE, XB_GUIDE);
            B(SDL_GAMEPAD_BUTTON_LEFT_STICK, XB_LS); B(SDL_GAMEPAD_BUTTON_RIGHT_STICK, XB_RS);
            B(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, XB_LB); B(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, XB_RB);
            B(SDL_GAMEPAD_BUTTON_DPAD_UP, XB_UP); B(SDL_GAMEPAD_BUTTON_DPAD_DOWN, XB_DOWN);
            B(SDL_GAMEPAD_BUTTON_DPAD_LEFT, XB_LEFT); B(SDL_GAMEPAD_BUTTON_DPAD_RIGHT, XB_RIGHT);
            s.bLeftTrigger = Trig(SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFT_TRIGGER));
            s.bRightTrigger = Trig(SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER));
            s.sThumbLX = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTX);
            s.sThumbLY = InvY(SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTY));
            s.sThumbRX = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_RIGHTX);
            s.sThumbRY = InvY(SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_RIGHTY));
            // the most recently used pad decides the button icons and gets the vibration
            bool changed = s.wButtons != last[i].wButtons || abs(s.bLeftTrigger - last[i].bLeftTrigger) > 40 ||
                           abs(s.bRightTrigger - last[i].bRightTrigger) > 40 || abs(s.sThumbLX) > 16000 || abs(s.sThumbLY) > 16000;
            if (changed && (s.wButtons || s.bLeftTrigger > 40 || s.bRightTrigger > 40 || abs(s.sThumbLX) > 16000 || abs(s.sThumbLY) > 16000)) {
                SDL_JoystickID id = SDL_GetGamepadID(g);
                if (id != g_activeId) {
                    if (g_activeId) {  // stop vibration on the previous pad
                        for (int j = 0; j < MAXP; j++) if (pads[j] && SDL_GetGamepadID(pads[j]) == g_activeId) SDL_RumbleGamepad(pads[j], 0, 0, 0);
                    }
                    g_activeId = id;
                    int t = TypeOf(g);
                    if (t != g_activeType) { g_activeType = t; Log("pad: active pad is now '%s'", SDL_GetGamepadName(g)); Game_UpdateIcons(); }
                    g_rumbleDirty = 1;
                }
            }
            if (changed) g_lastPadInput = GetTickCount();
            last[i] = s;
            m.wButtons |= s.wButtons;
            m.bLeftTrigger = std::max(m.bLeftTrigger, s.bLeftTrigger);
            m.bRightTrigger = std::max(m.bRightTrigger, s.bRightTrigger);
            m.sThumbLX = Pick(m.sThumbLX, s.sThumbLX); m.sThumbLY = Pick(m.sThumbLY, s.sThumbLY);
            m.sThumbRX = Pick(m.sThumbRX, s.sThumbRX); m.sThumbRY = Pick(m.sThumbRY, s.sThumbRY);
        }
        EnterCriticalSection(&g_padCs);
        if (memcmp(&m, &g_state, sizeof m) || any != g_connected) g_packet++;
        g_state = m;
        g_connected = any;
        LeaveCriticalSection(&g_padCs);
        // vibration
        WORD rl = (WORD)g_rumbleL, rr = (WORD)g_rumbleR;
        if (InterlockedExchange(&g_rumbleDirty, 0) || rl != lastRumbleL || rr != lastRumbleR) {
            lastRumbleL = rl; lastRumbleR = rr;
            for (int i = 0; i < MAXP; i++)
                if (pads[i] && SDL_GetGamepadID(pads[i]) == g_activeId) SDL_RumbleGamepad(pads[i], rl, rr, (rl || rr) ? 10000 : 0);
        }
        SDL_Delay(2);
    }
}

void Pad_Start() {
    if (g_started) return;
    g_started = true;
    InitializeCriticalSection(&g_padCs);
    if (g_test) { Log("pad: test run - physical controllers are never opened"); return; }
    CloseHandle(CreateThread(nullptr, 0, PadThread, nullptr, 0, nullptr));
}

// SDL itself may load "xinput1_3.dll" on old Windows: those calls go to the system DLL.
static FARPROC Real(const char* name) {
    if (!g_realXinput) {
        char p[MAX_PATH]; GetSystemDirectoryA(p, MAX_PATH); strcat_s(p, "\\xinput1_3.dll");
        g_realXinput = LoadLibraryA(p);
        if (!g_realXinput) { GetSystemDirectoryA(p, MAX_PATH); strcat_s(p, "\\xinput9_1_0.dll"); g_realXinput = LoadLibraryA(p); }
    }
    return g_realXinput ? GetProcAddress(g_realXinput, name) : nullptr;
}

static void FirstCall() {
    static bool once;
    if (once) return;
    once = true;
    Pad_Start();
}

extern "C" DWORD WINAPI FS_XInputGetState(DWORD user, XINPUT_STATE_* st) {
    if (t_inSdl) { auto f = (DWORD(WINAPI*)(DWORD, XINPUT_STATE_*))Real("XInputGetState"); return f ? f(user, st) : ERROR_DEVICE_NOT_CONNECTED; }
    FirstCall();
    if (!st || user > 3) return ERROR_BAD_ARGUMENTS;
    if (user != 0) return ERROR_DEVICE_NOT_CONNECTED;
    if (g_test) {
        TestPad tp;
        if (!Test_GetPad(&tp)) return ERROR_DEVICE_NOT_CONNECTED;
        static DWORD pk; static TestPad prev;
        if (memcmp(&tp, &prev, sizeof tp)) { g_lastPadInput = GetTickCount(); pk++; prev = tp; }
        st->dwPacketNumber = pk;
        st->Gamepad = { tp.buttons, tp.lt, tp.rt, tp.lx, tp.ly, tp.rx, tp.ry };
        return ERROR_SUCCESS;
    }
    EnterCriticalSection(&g_padCs);
    bool c = g_connected;
    st->dwPacketNumber = g_packet;
    st->Gamepad = g_state;
    LeaveCriticalSection(&g_padCs);
    return c ? ERROR_SUCCESS : ERROR_DEVICE_NOT_CONNECTED;
}

extern "C" DWORD WINAPI FS_XInputSetState(DWORD user, XINPUT_VIBRATION_* v) {
    if (t_inSdl) { auto f = (DWORD(WINAPI*)(DWORD, XINPUT_VIBRATION_*))Real("XInputSetState"); return f ? f(user, v) : ERROR_DEVICE_NOT_CONNECTED; }
    FirstCall();
    if (!v || user > 3) return ERROR_BAD_ARGUMENTS;
    if (user != 0) return ERROR_DEVICE_NOT_CONNECTED;
    if (g_cfg.rumble && !g_test) { g_rumbleL = v->wLeftMotorSpeed; g_rumbleR = v->wRightMotorSpeed; }
    return (g_connected || g_test) ? ERROR_SUCCESS : ERROR_DEVICE_NOT_CONNECTED;
}

extern "C" DWORD WINAPI FS_XInputGetCapabilities(DWORD user, DWORD flags, XINPUT_CAPABILITIES_* c) {
    if (t_inSdl) { auto f = (DWORD(WINAPI*)(DWORD, DWORD, XINPUT_CAPABILITIES_*))Real("XInputGetCapabilities"); return f ? f(user, flags, c) : ERROR_DEVICE_NOT_CONNECTED; }
    FirstCall();
    if (!c || user > 3) return ERROR_BAD_ARGUMENTS;
    TestPad tp;
    bool conn = user == 0 && (g_test ? Test_GetPad(&tp) : g_connected);
    if (!conn) return ERROR_DEVICE_NOT_CONNECTED;
    memset(c, 0, sizeof *c);
    c->Type = 1; c->SubType = 1;  // gamepad
    c->Gamepad.wButtons = 0xF3FF; c->Gamepad.bLeftTrigger = c->Gamepad.bRightTrigger = 0xFF;
    c->Gamepad.sThumbLX = c->Gamepad.sThumbLY = c->Gamepad.sThumbRX = c->Gamepad.sThumbRY = (SHORT)0xFFC0;
    c->Vibration.wLeftMotorSpeed = c->Vibration.wRightMotorSpeed = 0xFFFF;
    return ERROR_SUCCESS;
}

extern "C" void WINAPI FS_XInputEnable(BOOL) {}

extern "C" DWORD WINAPI FS_XInputGetDSoundAudioDeviceGuids(DWORD user, GUID* r, GUID* c) {
    if (r) *r = GUID{}; if (c) *c = GUID{};
    return user == 0 && g_connected ? ERROR_SUCCESS : ERROR_DEVICE_NOT_CONNECTED;
}

extern "C" DWORD WINAPI FS_XInputGetBatteryInformation(DWORD user, BYTE, XINPUT_BATTERY_INFORMATION_* b) {
    if (!b) return ERROR_BAD_ARGUMENTS;
    b->BatteryType = 1; b->BatteryLevel = 3;  // wired, full
    return user == 0 && g_connected ? ERROR_SUCCESS : ERROR_DEVICE_NOT_CONNECTED;
}

extern "C" DWORD WINAPI FS_XInputGetKeystroke(DWORD, DWORD, void*) { return ERROR_EMPTY; }





