// FSFix - fixes for Prince of Persia: The Forgotten Sands (PC, 2010 retail exe).
// Shipped as xinput1_3.dll in the game folder. No DRM/launcher code is touched.
#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unknwn.h>

// ---- log / config ----
void Log(const char* fmt, ...);
extern char g_gameDir[MAX_PATH];
extern bool g_test;          // automated test run (FSFIX_TEST=1): no physical pads, muted, scripted input
extern HMODULE g_self;

struct Config {
    int  icons;              // 0 = auto (by controller type), 1 = PlayStation, 2 = Xbox
    int  fpsCap;             // frame cap (0 = off)
    int  menuCap;            // frame cap while only menus are drawn (no 3D scene); 0 = same as fpsCap
    int  fastQuit;           // 1 = end the process right away once the game starts shutting down
    int  hideDInputPads;     // 1 = hide pads from the game's DirectInput (we provide them via XInput)
    int  rumble;             // 1 = vibration on
    int  renderHeight;       // 0 = native, else 1080/1440/2160
    int  offline;            // 1 = no internet traffic, no open network ports
    int  hdMenus;            // 1 = draw the menus with the AI-upscaled pictures from the textures folder
    int  closeUpFps;         // frame rate limit while a kill close-up plays (0 = no limit of its own)
    int  vaultFix;           // 1 = the high vault's hit sound is played without part of its silent stretch
    int  closeUpFix;         // 1 = the kill close-up camera's anchor follows the attacker until he has snapped into place
    int  smoothMenus;        // 1 = blend the 24 fps Flash menus up to the frame rate
    int  vsyncLock;          // 1 = let the screen pace the frames when its refresh rate is a multiple of the cap
    int  musicBoost;         // music volume in percent of the original (100 = unchanged)
    int  skipLogos;          // 1 = Cross / Enter / Space skips the logo movies, 2 = they are skipped by themselves
    int  hideUplay;          // 1 = no Uplay row in the main menu
    int  hdMovies;           // 1 = play Videos\HD\*.mp4 instead of the Bink pictures
};
extern Config g_cfg;
void LoadConfig();

// ---- patch helpers ----
bool WriteMem(void* addr, const void* data, size_t n);
template <class T> inline bool WriteVal(uintptr_t a, T v) { return WriteMem((void*)a, &v, sizeof(T)); }
void* HookVtbl(void* obj, int index, void* fn);   // returns original

// ---- pad (pad.cpp) ----
void Pad_Start();
int  Pad_ActiveType();       // 0 unknown, 1 xbox, 2 playstation, 3 nintendo/other

// ---- d3d (d3d.cpp) ----
void D3D_Install();
void* WINAPI Hook_Direct3DCreate9(UINT sdk);

// ---- dinput (dinput.cpp) ----
HRESULT WINAPI Hook_DirectInput8Create(HINSTANCE, DWORD, REFIID, LPVOID*, LPUNKNOWN);

// ---- test harness (test.cpp) ----
struct TestPad { uint16_t buttons; uint8_t lt, rt; int16_t lx, ly, rx, ry; };
void Test_Init();
void Test_OnFrame(void* device);  // called on every Present
bool Test_GetPad(TestPad* p);
void Test_MuteThread();

// ---- game patches (game.cpp) ----
void Game_Install();
void Bink_Install();
void Game_UpdateIcons();
extern HWND g_gameWnd;







