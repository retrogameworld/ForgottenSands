// "FSFix Settings.exe": the game's settings program, rebuilt in the look of the original Ubisoft one
// (its artwork, its options) with the fix's own options added. Everything is drawn by hand with GDI+.
//   original options -> registry  HKCU\Software\Ubisoft\Prince of Persia - The Forgotten Sands\1.0\{Engine,Launcher}
//   fix options      -> fsfix.ini next to the game exe
// Self-test:  --shot <tab 0..4> [--open <item>] [--scale <percent>] [--out file.png]   draws the window to a PNG
//             --regroot <subkey>   use another registry branch (tests must not touch the real one)
//             --selfsave [--pick item:sel ...]   load, change, save, quit (no window)
#define WIN32_LEAN_AND_MEAN
#define UNICODE
#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <dwmapi.h>
#include <dxgi.h>
#include <objidl.h>
#include <stdio.h>
#include <math.h>
#include <string>
#include <vector>
#include <algorithm>
namespace Gdiplus { using std::min; using std::max; }
#include <gdiplus.h>
#include "ach_table.h"
using namespace Gdiplus;

// ---------------------------------------------------------------- data
static wchar_t g_dir[MAX_PATH], g_ini[MAX_PATH];
static std::wstring g_regRoot = L"Software\\Ubisoft\\Prince of Persia - The Forgotten Sands\\1.0";
static HWND g_wnd;
static float g_s = 1.0f;                       // pixels per logical unit
static const int LW = 1010, LH = 660;          // logical window size
static const float ART_X = 6, ART_Y = 50, ART_W = 840, ART_H = 600;

enum { TAB_GRAPHICS, TAB_EXTRAS, TAB_LANGUAGE, TAB_HARDWARE, TAB_ACH, TAB_COUNT };
static const wchar_t* kTabs[TAB_COUNT] = {L"GRAPHICS", L"ENHANCEMENTS", L"LANGUAGE", L"HARDWARE", L"ACHIEVEMENTS"};
static const int kTabArt[TAB_COUNT] = {0, 2, 1, 2, 0};   // 0 palace, 1 prince, 2 city
enum { K_COMBO, K_CHECK, K_SLIDER };
enum { IT_RES, IT_RENDER, IT_FPS, IT_AA, IT_QUALITY, IT_WIDE, IT_VSYNC, IT_TEX,
       IT_ICONS, IT_MOVIES, IT_MENU, IT_MUSIC, IT_VIB, IT_SKIP, IT_SHARP, IT_LANG, IT_COUNT };
struct Item {
    int kind, tab; const wchar_t* label; const wchar_t* help; const wchar_t* iniKey;
    std::vector<std::wstring> names; std::vector<int> vals; int sel, def;
    float x, y, w, h; bool enabled;
};
static Item g_it[IT_COUNT];
struct Mode { int w, h; };
static std::vector<Mode> g_modes;
static int g_deskW = 1920, g_deskH = 1080, g_deskHz = 60;

static int g_tab = 0, g_hover = -1, g_focus = -1, g_open = -1, g_openHover = -1, g_openScroll = 0, g_drag = -1;
static int g_btnHover = -1, g_btnDown = -1, g_tabHover = -1;
static bool g_closeHover = false;
static float g_achScroll = 0;
enum { B_PLAY, B_SAVE, B_DEFAULT, B_CLOSE, B_COUNT };
static const wchar_t* kBtn[B_COUNT] = {L"PLAY", L"Save", L"Defaults", L"Close"};
struct RectFx { float x, y, w, h; bool has(float px, float py) const { return px >= x && px < x + w && py >= y && py < y + h; } };
static RectFx g_btn[B_COUNT], g_tabRc[TAB_COUNT], g_closeRc = {LW - 40.0f, 8, 30, 30};
static Bitmap* g_art[3]; static Bitmap* g_logo; static Bitmap* g_artScaled[3]; static float g_artScale;
static Bitmap* g_gameLogo; static Bitmap* g_gameLogoScaled;   // the full "Prince of Persia The Forgotten Sands" logo from the game's title screen
static const float GL_X = 18, GL_Y = 52, GL_W = 346;
static std::wstring g_status;                  // short message after Save

// ---------------------------------------------------------------- registry / ini
static bool RegGet(const wchar_t* sub, const wchar_t* name, DWORD& v) {
    std::wstring k = g_regRoot + L"\\" + sub; DWORD cb = 4, t = 0;
    return RegGetValueW(HKEY_CURRENT_USER, k.c_str(), name, RRF_RT_REG_DWORD, &t, &v, &cb) == ERROR_SUCCESS;
}
static void RegSet(const wchar_t* sub, const wchar_t* name, DWORD v) {
    std::wstring k = g_regRoot + L"\\" + sub;
    RegSetKeyValueW(HKEY_CURRENT_USER, k.c_str(), name, REG_DWORD, &v, 4);
}
static void RegSetIfMissing(const wchar_t* sub, const wchar_t* name, DWORD v) { DWORD cur; if (!RegGet(sub, name, cur)) RegSet(sub, name, v); }
static int SelOf(Item& it, int value, int fallback) { for (size_t i = 0; i < it.vals.size(); i++) if (it.vals[i] == value) return (int)i; return fallback; }

static void AddItem(int id, int kind, int tab, const wchar_t* label, const wchar_t* help, const wchar_t* iniKey,
                    std::initializer_list<const wchar_t*> names, std::initializer_list<int> vals, int defVal) {
    Item& it = g_it[id]; it.kind = kind; it.tab = tab; it.label = label; it.help = help; it.iniKey = iniKey;
    for (auto n : names) it.names.push_back(n);
    it.vals = vals; it.def = SelOf(it, defVal, 0); it.sel = it.def; it.enabled = true; it.x = it.y = it.w = it.h = 0;
}
static bool WideForced() { const Mode& m = g_modes[g_it[IT_RES].sel]; return m.w * 3 > m.h * 4 + 4; }   // wider than 4:3

static void BuildItems() {
    DEVMODEW dm = {}; dm.dmSize = sizeof dm;
    if (EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &dm)) { g_deskW = dm.dmPelsWidth; g_deskH = dm.dmPelsHeight; g_deskHz = dm.dmDisplayFrequency; }
    for (int i = 0; EnumDisplaySettingsW(nullptr, i, &dm); i++) {
        if (dm.dmBitsPerPel != 32 || dm.dmPelsWidth < 1024 || dm.dmPelsHeight < 720) continue;
        bool have = false; for (auto& m : g_modes) if (m.w == (int)dm.dmPelsWidth && m.h == (int)dm.dmPelsHeight) have = true;
        if (!have) g_modes.push_back({(int)dm.dmPelsWidth, (int)dm.dmPelsHeight});
    }
    DWORD rw = 0, rh = 0; RegGet(L"Engine", L"ScreenResolutionWidth", rw); RegGet(L"Engine", L"ScreenResolutionHeight", rh);
    auto ensure = [](int w, int h) { if (w < 320 || h < 200) return; for (auto& m : g_modes) if (m.w == w && m.h == h) return; g_modes.push_back({w, h}); };
    ensure(g_deskW, g_deskH); ensure((int)rw, (int)rh);
    std::sort(g_modes.begin(), g_modes.end(), [](const Mode& a, const Mode& b) { return a.w != b.w ? a.w < b.w : a.h < b.h; });

    Item& res = g_it[IT_RES]; res.kind = K_COMBO; res.tab = TAB_GRAPHICS; res.label = L"Screen Resolution"; res.iniKey = nullptr; res.enabled = true;
    res.help = L"Screen resolution that will be used in the game.";
    for (size_t i = 0; i < g_modes.size(); i++) { wchar_t t[40]; swprintf_s(t, L"%d x %d", g_modes[i].w, g_modes[i].h); res.names.push_back(t); res.vals.push_back((int)i);
        if (g_modes[i].w == g_deskW && g_modes[i].h == g_deskH) res.def = (int)i; }
    res.sel = res.def;
    AddItem(IT_RENDER, K_COMBO, TAB_GRAPHICS, L"Render Resolution", L"The game is drawn at this size and scaled to your screen. Lower is faster, higher than the screen is sharper.", L"RenderHeight",
            {L"Same as the screen", L"4K (2160p)", L"1440p", L"1080p"}, {0, 2160, 1440, 1080}, 0);
    AddItem(IT_FPS, K_COMBO, TAB_GRAPHICS, L"Frame Rate Limit", L"The game runs smoothly up to this frame rate. 120 fps suits a 120 or 240 Hz screen.", L"FrameRateCap",
            {L"60 fps", L"120 fps", L"144 fps", L"240 fps", L"No limit"}, {60, 120, 144, 240, 0}, 120);
    AddItem(IT_AA, K_COMBO, TAB_GRAPHICS, L"Antialiasing", L"Smooths jagged edges. Higher values look cleaner and cost some performance.", nullptr,
            {L"Off", L"2x", L"4x", L"8x"}, {0, 2, 4, 8}, 8);
    AddItem(IT_QUALITY, K_SLIDER, TAB_GRAPHICS, L"Graphics Quality", L"Set the overall graphics quality of the game: shadows, post effects, particles and physics detail.", nullptr,
            {L"Low", L"Medium", L"High"}, {0, 1, 2}, 2);
    AddItem(IT_WIDE, K_CHECK, TAB_GRAPHICS, L"Widescreen", L"Check this box if you have a widescreen monitor.", nullptr, {L"", L""}, {0, 1}, 1);
    AddItem(IT_VSYNC, K_CHECK, TAB_GRAPHICS, L"Vertical Sync", L"Prevents screen tearing during gameplay.", nullptr, {L"", L""}, {0, 1}, 1);
    AddItem(IT_TEX, K_CHECK, TAB_GRAPHICS, L"High resolution textures", L"Controls the resolution of textures in the game. Higher resolution textures need more video memory.", nullptr, {L"", L""}, {0, 1}, 1);

    AddItem(IT_ICONS, K_COMBO, TAB_EXTRAS, L"Button Icons", L"Which button pictures the game shows. \"Match the controller\" follows the pad you are holding.", L"ButtonIcons",
            {L"Match the controller", L"PlayStation", L"Xbox"}, {0, 1, 2}, 0);
    AddItem(IT_MOVIES, K_COMBO, TAB_EXTRAS, L"Movies", L"Play the intro and logo movies in 4K at 120 frames per second, or as they were made.", L"HDMovies",
            {L"4K 120 fps", L"Original"}, {1, 0}, 1);
    AddItem(IT_MENU, K_COMBO, TAB_EXTRAS, L"Menu Animation", L"The menus were animated at 24 frames per second. Smooth fills in every frame.", L"SmoothMenus",
            {L"Smooth (every frame)", L"Original (24 fps)"}, {1, 0}, 1);
    AddItem(IT_MUSIC, K_SLIDER, TAB_EXTRAS, L"Music Volume", L"How loud the music is next to the sound effects.", L"MusicLevel",
            {L"50%", L"75%", L"100%", L"125%", L"150%"}, {50, 75, 100, 125, 150}, 100);
    AddItem(IT_VIB, K_CHECK, TAB_EXTRAS, L"Controller vibration", L"Rumble on DualSense, DualShock and Xbox controllers.", L"Vibration", {L"", L""}, {0, 1}, 1);
    AddItem(IT_SKIP, K_CHECK, TAB_EXTRAS, L"Skip logos with Cross or Enter", L"Lets you skip the start-up logos with Cross / A, Enter or Space.", L"SkipLogos", {L"", L""}, {0, 1}, 1);

    AddItem(IT_SHARP, K_CHECK, TAB_EXTRAS, L"Sharp menu pictures", L"Draws the menus and on-screen icons with AI-upscaled pictures instead of the original 720p ones.", L"SharpMenus", {L"", L""}, {0, 1}, 1);
    AddItem(IT_LANG, K_COMBO, TAB_LANGUAGE, L"Language", L"The language of the game's menus and subtitles.", nullptr, {}, {}, 1);
    struct L { int id; const wchar_t* name; const wchar_t* file; };
    static const L langs[] = {{1, L"English", L"english"}, {2, L"French", L"french"}, {3, L"Spanish", L"spanish"}, {4, L"Polish", L"polish"}, {5, L"German", L"german"},
        {6, L"Chinese", L"chinese"}, {7, L"Hungarian", L"hungarian"}, {8, L"Italian", L"italian"}, {9, L"Japanese", L"japanese"}, {10, L"Czech", L"czech"},
        {11, L"Korean", L"korean"}, {12, L"Russian", L"russian"}, {13, L"Dutch", L"dutch"}};
    DWORD curLang = 1; RegGet(L"Engine", L"LNG_Language", curLang);
    for (auto& l : langs) {   // the ones this edition ships texts for (as the original list did), plus the current one
        wchar_t f[MAX_PATH]; swprintf_s(f, L"%s\\localization\\texts\\local_%s.ini", g_dir, l.file);
        if (l.id == 1 || l.id == (int)curLang || GetFileAttributesW(f) != INVALID_FILE_ATTRIBUTES) { g_it[IT_LANG].names.push_back(l.name); g_it[IT_LANG].vals.push_back(l.id); }
    }
    g_it[IT_LANG].def = g_it[IT_LANG].sel = SelOf(g_it[IT_LANG], 1, 0);
}

static void LoadValues() {
    DWORD v, w = 0, h = 0;
    if (RegGet(L"Engine", L"ScreenResolutionWidth", w) && RegGet(L"Engine", L"ScreenResolutionHeight", h))
        for (size_t i = 0; i < g_modes.size(); i++) if (g_modes[i].w == (int)w && g_modes[i].h == (int)h) g_it[IT_RES].sel = (int)i;
    if (RegGet(L"Engine", L"Antialiasing", v)) {
        Item& aa = g_it[IT_AA]; int s = SelOf(aa, (int)v, -1);
        if (s < 0) { wchar_t t[16]; swprintf_s(t, L"%lux", v); aa.names.push_back(t); aa.vals.push_back((int)v); s = (int)aa.vals.size() - 1; }
        aa.sel = s;
    }
    if (RegGet(L"Launcher", L"VisualQualityLvl", v)) g_it[IT_QUALITY].sel = v > 2 ? 2 : (int)v;
    if (RegGet(L"Launcher", L"AspectRatioOverrideCHKB", v)) g_it[IT_WIDE].sel = v ? 1 : 0;
    if (RegGet(L"Engine", L"VerticalSync", v)) g_it[IT_VSYNC].sel = v ? 1 : 0;
    if (RegGet(L"Engine", L"DegradedTextures", v)) g_it[IT_TEX].sel = v ? 0 : 1;
    if (RegGet(L"Engine", L"LNG_Language", v)) g_it[IT_LANG].sel = SelOf(g_it[IT_LANG], (int)v, g_it[IT_LANG].def);
    for (auto& it : g_it) if (it.iniKey) it.sel = SelOf(it, GetPrivateProfileIntW(L"FSFix", it.iniKey, it.vals[it.def], g_ini), it.def);
}

static void SaveValues() {
    const Mode& m = g_modes[g_it[IT_RES].sel];
    const int q = g_it[IT_QUALITY].sel, wide = WideForced() ? 1 : g_it[IT_WIDE].sel;
    // what the original program's quality levels set (read from its code)
    static const int particles[3] = {50, 75, 100}, iters[3] = {4, 4, 5}, clampv[3] = {4, 5, 8}, ragdoll[3] = {1, 0, 0};
    int aspect = m.w * 100 / m.h;
    if (!WideForced() && wide) aspect = g_deskW * 100 / g_deskH;      // 4:3 picture on a widescreen monitor
    aspect = std::max(100, std::min(178, aspect));
    RegSet(L"Engine", L"ScreenResolutionWidth", m.w); RegSet(L"Engine", L"ScreenResolutionHeight", m.h);
    RegSet(L"Engine", L"VerticalSync", g_it[IT_VSYNC].sel); RegSet(L"Engine", L"Antialiasing", g_it[IT_AA].vals[g_it[IT_AA].sel]);
    RegSet(L"Engine", L"ParticleEffectNumber", particles[q]); RegSet(L"Engine", L"DegradedTextures", g_it[IT_TEX].sel ? 0 : 1);
    RegSet(L"Engine", L"AspectRatioOverride", aspect); RegSet(L"Engine", L"Shadows", q); RegSet(L"Engine", L"PostEffects", q);
    RegSet(L"Engine", L"PhysicsSolverIters", iters[q]); RegSet(L"Engine", L"PhysicsSolverClamp", clampv[q]); RegSet(L"Engine", L"RagdollNoCollisions", ragdoll[q]);
    RegSet(L"Engine", L"LNG_Language", g_it[IT_LANG].vals[g_it[IT_LANG].sel]);
    RegSetIfMissing(L"Engine", L"AlternateVerticalSync", 1); RegSetIfMissing(L"Engine", L"AlternateVerticalSyncThreshold", 0); RegSetIfMissing(L"Engine", L"EyeFinity", 0);
    RegSet(L"Launcher", L"VerticalSync_lvl", g_it[IT_VSYNC].sel); RegSet(L"Launcher", L"Texture_lvl", g_it[IT_TEX].sel);
    RegSet(L"Launcher", L"VisualQualityLvl", q); RegSet(L"Launcher", L"AspectRatioOverrideCHKB", wide);
    RegSet(L"Launcher", L"DefaultSetting", 0); RegSetIfMissing(L"Launcher", L"LauncherVersion", 4);
    for (auto& it : g_it) if (it.iniKey) { wchar_t t[16]; swprintf_s(t, L"%d", it.vals[it.sel]); WritePrivateProfileStringW(L"FSFix", it.iniKey, t, g_ini); }
}
static void Defaults() { for (auto& it : g_it) it.sel = it.def; }

// ---------------------------------------------------------------- hardware page
struct HwRow { std::wstring name, value; bool ok; };
static std::vector<HwRow> g_hw;
static std::wstring RegStr(HKEY root, const wchar_t* key, const wchar_t* name) {
    wchar_t buf[256]; DWORD cb = sizeof buf;
    if (RegGetValueW(root, key, name, RRF_RT_REG_SZ, nullptr, buf, &cb) != ERROR_SUCCESS) return L"";
    std::wstring s = buf; while (!s.empty() && s.back() == L' ') s.pop_back(); size_t a = s.find_first_not_of(L' '); return a == std::wstring::npos ? L"" : s.substr(a);
}
static std::wstring ControllerName() {
    UINT n = 0; GetRawInputDeviceList(nullptr, &n, sizeof(RAWINPUTDEVICELIST));
    std::vector<RAWINPUTDEVICELIST> list(n); if (!n || GetRawInputDeviceList(list.data(), &n, sizeof(RAWINPUTDEVICELIST)) == (UINT)-1) return L"";
    HMODULE hid = LoadLibraryW(L"hid.dll");
    typedef BOOLEAN(__stdcall* GetProd)(HANDLE, PVOID, ULONG);
    GetProd getProd = hid ? (GetProd)GetProcAddress(hid, "HidD_GetProductString") : nullptr;
    std::wstring found;
    for (UINT i = 0; i < n && found.empty(); i++) {
        if (list[i].dwType != RIM_TYPEHID) continue;
        RID_DEVICE_INFO di = {}; di.cbSize = sizeof di; UINT cb = sizeof di;
        if (GetRawInputDeviceInfoW(list[i].hDevice, RIDI_DEVICEINFO, &di, &cb) == (UINT)-1) continue;
        if (di.hid.usUsagePage != 1 || (di.hid.usUsage != 4 && di.hid.usUsage != 5)) continue;
        wchar_t path[512]; UINT pc = 512; if (GetRawInputDeviceInfoW(list[i].hDevice, RIDI_DEVICENAME, path, &pc) == (UINT)-1) continue;
        if (di.hid.dwVendorId == 0x054C) found = di.hid.dwProductId == 0x0CE6 ? L"DualSense wireless controller" : di.hid.dwProductId == 0x0DF2 ? L"DualSense Edge wireless controller" : L"PlayStation controller";
        else if (wcsstr(path, L"IG_")) found = L"Xbox controller";
        else {
            wchar_t prod[128] = L"";
            HANDLE f = CreateFileW(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
            if (f != INVALID_HANDLE_VALUE) { if (getProd) getProd(f, prod, sizeof prod); CloseHandle(f); }
            found = prod[0] ? prod : L"Game controller";
        }
    }
    return found;
}
static void BuildHardware() {
    if (!g_hw.empty()) return;
    const wchar_t* cv = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
    std::wstring prod = RegStr(HKEY_LOCAL_MACHINE, cv, L"ProductName"), build = RegStr(HKEY_LOCAL_MACHINE, cv, L"CurrentBuildNumber");
    if (_wtoi(build.c_str()) >= 22000) { size_t p = prod.find(L"Windows 10"); if (p != std::wstring::npos) prod.replace(p, 10, L"Windows 11"); }
    g_hw.push_back({L"Operating System", prod + L" (build " + build + L")", true});
    SYSTEM_INFO si; GetSystemInfo(&si); DWORD cores = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    wchar_t t[256]; swprintf_s(t, L"%s (%lu threads)", RegStr(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"ProcessorNameString").c_str(), cores);
    g_hw.push_back({L"Processor", t, true});
    MEMORYSTATUSEX ms = {sizeof ms}; GlobalMemoryStatusEx(&ms);
    swprintf_s(t, L"%.0f GB", ceil(ms.ullTotalPhys / 1073741824.0)); g_hw.push_back({L"Memory", t, ms.ullTotalPhys >= (1ull << 30)});
    std::wstring gpu = L"Unknown"; unsigned long long vram = 0;
    IDXGIFactory1* fac = nullptr;
    if (SUCCEEDED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&fac))) {
        IDXGIAdapter1* ad = nullptr;
        for (UINT i = 0; fac->EnumAdapters1(i, &ad) != DXGI_ERROR_NOT_FOUND; i++) {
            DXGI_ADAPTER_DESC1 d; ad->GetDesc1(&d); ad->Release();
            if (d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue;
            if (d.DedicatedVideoMemory > vram) { vram = d.DedicatedVideoMemory; gpu = d.Description; }
        }
        fac->Release();
    }
    g_hw.push_back({L"Video Card", gpu, true});
    swprintf_s(t, L"%.0f GB", vram / 1073741824.0); g_hw.push_back({L"Video Memory", vram ? t : L"Unknown", vram >= (256ull << 20)});
    swprintf_s(t, L"%d x %d at %d Hz", g_deskW, g_deskH, g_deskHz); g_hw.push_back({L"Display", t, true});
    HMODULE d9 = LoadLibraryExW(L"d3d9.dll", nullptr, LOAD_LIBRARY_AS_DATAFILE);
    g_hw.push_back({L"DirectX 9", d9 ? L"Installed" : L"Not found", d9 != nullptr}); if (d9) FreeLibrary(d9);
    std::wstring pad = ControllerName();
    g_hw.push_back({L"Controller", pad.empty() ? L"None connected (keyboard and mouse)" : pad, true});
    wchar_t dll[MAX_PATH]; swprintf_s(dll, L"%s\\xinput1_3.dll", g_dir);
    g_hw.push_back({L"Game fix", GetFileAttributesW(dll) != INVALID_FILE_ATTRIBUTES ? L"Installed" : L"Not found next to the game", GetFileAttributesW(dll) != INVALID_FILE_ATTRIBUTES});
}

// ---------------------------------------------------------------- achievements page
struct AchRow { const AchDef* a; std::wstring when; };
static std::vector<AchRow> g_ach; static int g_achGot, g_achGs, g_achTotal;
static void BuildAch() {
    g_ach.clear(); g_achGot = g_achGs = g_achTotal = 0;
    wchar_t ach[MAX_PATH]; swprintf_s(ach, L"%s\\achievements.ini", g_dir);
    std::vector<AchRow> rest;
    for (auto& a : kAch) {
        wchar_t k[16], v[64]; swprintf_s(k, L"%d", a.id); g_achTotal += a.gs;
        if (GetPrivateProfileStringW(L"Unlocked", k, L"", v, 64, ach)) { g_ach.push_back({&a, v}); g_achGot++; g_achGs += a.gs; }
        else rest.push_back({&a, L""});
    }
    g_ach.insert(g_ach.end(), rest.begin(), rest.end());
}

// ---------------------------------------------------------------- layout
static const float COL_L = 286, COL_C = 500, COL_W = 300;
static void Layout() {
    auto put = [](int id, float x, float y, float w, float h) { g_it[id].x = x; g_it[id].y = y; g_it[id].w = w; g_it[id].h = h; };
    put(IT_RES, COL_C, 176, COL_W, 34); put(IT_RENDER, COL_C, 222, COL_W, 34); put(IT_FPS, COL_C, 268, COL_W, 34); put(IT_AA, COL_C, 314, COL_W, 34);
    put(IT_QUALITY, COL_C + 8, 384, COL_W - 16, 26);
    put(IT_WIDE, COL_C, 436, 140, 24); put(IT_VSYNC, COL_C + 150, 436, 150, 24); put(IT_TEX, COL_C, 470, 260, 24);
    put(IT_ICONS, COL_C, 176, COL_W, 34); put(IT_MOVIES, COL_C, 222, COL_W, 34); put(IT_MENU, COL_C, 268, COL_W, 34);
    put(IT_MUSIC, COL_C + 8, 338, COL_W - 16, 26);
    put(IT_VIB, COL_C, 392, 280, 24); put(IT_SKIP, COL_C, 426, 300, 24); put(IT_SHARP, COL_C, 460, 300, 24);
    put(IT_LANG, 330, 262, 250, 34);
    float bx = 862, bw = 132;
    g_btn[B_PLAY] = {bx, 66, bw, 46}; g_btn[B_SAVE] = {bx, 124, bw, 36}; g_btn[B_DEFAULT] = {bx, 168, bw, 36}; g_btn[B_CLOSE] = {bx, 212, bw, 36};
}
static RectFx OpenListRect() {
    const Item& it = g_it[g_open]; int n = (int)it.names.size(), vis = std::min(n, 9);
    float h = vis * 30.0f + 8, y = it.y + it.h + 4;
    if (y + h > LH - 8) y = it.y - 4 - h;
    return {it.x, y, it.w, h};
}

// ---------------------------------------------------------------- drawing
static Color C(int r, int g, int b, int a = 255) { return Color((BYTE)a, (BYTE)r, (BYTE)g, (BYTE)b); }
static const Color kInk = C(0x22, 0x3a, 0x58), kHead = C(0x30, 0x55, 0x86), kAccent = C(0x3c, 0x72, 0xb6), kSoft = C(0x6d, 0x86, 0xa8), kLine = C(0x9c, 0xb4, 0xd2);
static void RoundPath(GraphicsPath& p, float x, float y, float w, float h, float r) {
    float d = r * 2; p.AddArc(x, y, d, d, 180, 90); p.AddArc(x + w - d, y, d, d, 270, 90); p.AddArc(x + w - d, y + h - d, d, d, 0, 90); p.AddArc(x, y + h - d, d, d, 90, 90); p.CloseFigure();
}
static void FillRound(Graphics& g, float x, float y, float w, float h, float r, Color fill) { GraphicsPath p; RoundPath(p, x, y, w, h, r); SolidBrush b(fill); g.FillPath(&b, &p); }
static void StrokeRound(Graphics& g, float x, float y, float w, float h, float r, Color c, float width = 1.0f) { GraphicsPath p; RoundPath(p, x, y, w, h, r); Pen pen(c, width); g.DrawPath(&pen, &p); }
static void Shadow(Graphics& g, float x, float y, float w, float h, float r, int strength = 5) {
    for (int i = strength; i >= 1; i--) FillRound(g, x - i, y - i + 2, w + 2 * i, h + 2 * i, r + i, C(0x20, 0x40, 0x70, 6 + (strength - i) * 3));
}
enum { AL_LEFT, AL_CENTER, AL_RIGHT };
static void Text(Graphics& g, const std::wstring& s, const wchar_t* family, float size, int style, Color c, float x, float y, float w, float h, int align = AL_LEFT, bool glow = false, bool wrap = false) {
    FontFamily ff(family); FontFamily fb(L"Segoe UI");
    Font f(ff.IsAvailable() ? &ff : &fb, size, style, UnitPixel);
    StringFormat sf; sf.SetAlignment(align == AL_LEFT ? StringAlignmentNear : align == AL_CENTER ? StringAlignmentCenter : StringAlignmentFar);
    sf.SetLineAlignment(StringAlignmentCenter); if (!wrap) sf.SetFormatFlags(StringFormatFlagsNoWrap); sf.SetTrimming(StringTrimmingEllipsisCharacter);
    if (glow) { SolidBrush wb(C(255, 255, 255, 150)); for (int dx = -1; dx <= 1; dx++) for (int dy = -1; dy <= 1; dy++) if (dx || dy) g.DrawString(s.c_str(), -1, &f, RectF(x + dx, y + dy, w, h), &sf, &wb); }
    SolidBrush b(c); g.DrawString(s.c_str(), -1, &f, RectF(x, y, w, h), &sf, &b);
}
static const wchar_t* UI = L"Segoe UI"; static const wchar_t* UIB = L"Segoe UI Semibold";

static void DrawCombo(Graphics& g, int id) {
    const Item& it = g_it[id]; bool hot = g_hover == id || g_open == id, foc = g_focus == id;
    Shadow(g, it.x, it.y, it.w, it.h, 7, 3);
    FillRound(g, it.x, it.y, it.w, it.h, 7, C(255, 255, 255, hot ? 252 : 236));
    StrokeRound(g, it.x + 0.5f, it.y + 0.5f, it.w - 1, it.h - 1, 7, hot || foc ? kAccent : kLine, foc ? 1.6f : 1.0f);
    Text(g, it.names[it.sel], UI, 14.5f, FontStyleRegular, kInk, it.x + 13, it.y, it.w - 44, it.h);
    Pen p(hot ? kAccent : kSoft, 1.8f); p.SetStartCap(LineCapRound); p.SetEndCap(LineCapRound); p.SetLineJoin(LineJoinRound);
    float cx = it.x + it.w - 20, cy = it.y + it.h / 2 + (g_open == id ? 2 : -1), d = g_open == id ? -1.0f : 1.0f;
    PointF pts[3] = {{cx - 5, cy - 2.5f * d}, {cx, cy + 2.5f * d}, {cx + 5, cy - 2.5f * d}}; g.DrawLines(&p, pts, 3);
}
static void DrawCheck(Graphics& g, int id) {
    const Item& it = g_it[id]; bool on = it.sel != 0, hot = g_hover == id, foc = g_focus == id, en = it.enabled;
    if (id == IT_WIDE && WideForced()) on = true;
    float bx = it.x, by = it.y + 2, bs = 20;
    if (on) { FillRound(g, bx, by, bs, bs, 5, en ? kAccent : C(0xa9, 0xbb, 0xd3)); Pen p(C(255, 255, 255), 2.2f); p.SetStartCap(LineCapRound); p.SetEndCap(LineCapRound); p.SetLineJoin(LineJoinRound);
        PointF pts[3] = {{bx + 4.6f, by + 10.4f}, {bx + 8.6f, by + 14.2f}, {bx + 15.4f, by + 6.2f}}; g.DrawLines(&p, pts, 3); }
    else { FillRound(g, bx, by, bs, bs, 5, C(255, 255, 255, 240)); StrokeRound(g, bx + 0.5f, by + 0.5f, bs - 1, bs - 1, 5, hot ? kAccent : kLine, 1.2f); }
    if (foc) StrokeRound(g, bx - 3, by - 3, bs + 6, bs + 6, 7, C(0x3c, 0x72, 0xb6, 110), 1.5f);
    Text(g, it.label, UI, 14.5f, FontStyleRegular, en ? (hot ? kHead : kInk) : kSoft, bx + 29, it.y, it.w - 29, it.h, AL_LEFT, true);
}
static float SliderX(const Item& it, int i) { return it.x + it.w * i / (float)(it.names.size() - 1); }
static void DrawSlider(Graphics& g, int id) {
    const Item& it = g_it[id]; int n = (int)it.names.size(); bool hot = g_hover == id || g_drag == id, foc = g_focus == id;
    float ty = it.y + it.h / 2;
    for (int i = 0; i < n; i++) Text(g, it.names[i], i == it.sel ? UIB : UI, 13.5f, FontStyleRegular, i == it.sel ? kHead : C(0x55, 0x6f, 0x93), SliderX(it, i) - 50, it.y - 26, 100, 22, AL_CENTER, true);
    FillRound(g, it.x - 3, ty - 3, it.w + 6, 6, 3, C(255, 255, 255, 235)); StrokeRound(g, it.x - 3, ty - 3, it.w + 6, 6, 3, kLine);
    float kx = SliderX(it, it.sel);
    if (kx > it.x) FillRound(g, it.x - 3, ty - 3, kx - it.x + 6, 6, 3, kAccent);
    for (int i = 0; i < n; i++) { SolidBrush b(i <= it.sel ? C(255, 255, 255, 200) : kLine); g.FillEllipse(&b, SliderX(it, i) - 1.5f, ty - 1.5f, 3.0f, 3.0f); }
    float r = hot ? 10.0f : 9.0f;
    SolidBrush sh(C(0x20, 0x40, 0x70, 40)); g.FillEllipse(&sh, kx - r - 1, ty - r + 1, 2 * r + 2, 2 * r + 2);
    SolidBrush wb(C(255, 255, 255)); g.FillEllipse(&wb, kx - r, ty - r, 2 * r, 2 * r);
    Pen kp(kAccent, foc ? 3.0f : 2.2f); g.DrawEllipse(&kp, kx - r, ty - r, 2 * r, 2 * r);
}
static void DrawItems(Graphics& g) {
    for (int i = 0; i < IT_COUNT; i++) {
        Item& it = g_it[i]; if (it.tab != g_tab) continue;
        if (it.kind != K_CHECK) {
            float ly = it.kind == K_SLIDER ? it.y - 14 : it.y, lh = it.kind == K_SLIDER ? it.h + 14 : it.h;
            float lx = i == IT_LANG ? it.x : COL_L - 60, lw = i == IT_LANG ? it.w : COL_C - COL_L + 40;
            if (i == IT_LANG) { ly = it.y - 36; lh = 28; }
            Text(g, it.label, UIB, 15.5f, FontStyleRegular, kHead, lx, ly, lw, lh, i == IT_LANG ? AL_LEFT : AL_RIGHT, true);
        }
        if (it.kind == K_COMBO) DrawCombo(g, i); else if (it.kind == K_CHECK) DrawCheck(g, i); else DrawSlider(g, i);
    }
}
static void DrawDropdown(Graphics& g) {
    if (g_open < 0) return;
    const Item& it = g_it[g_open]; RectFx r = OpenListRect(); int n = (int)it.names.size(), vis = std::min(n, 9);
    Shadow(g, r.x, r.y, r.w, r.h, 8, 8);
    FillRound(g, r.x, r.y, r.w, r.h, 8, C(255, 255, 255, 254)); StrokeRound(g, r.x + 0.5f, r.y + 0.5f, r.w - 1, r.h - 1, 8, kLine);
    for (int k = 0; k < vis; k++) {
        int i = k + g_openScroll; float y = r.y + 4 + k * 30.0f;
        if (i == g_openHover) FillRound(g, r.x + 4, y, r.w - 8, 30, 5, C(0xe3, 0xed, 0xfa));
        bool sel = i == it.sel;
        Text(g, it.names[i], sel ? UIB : UI, 14.5f, FontStyleRegular, sel ? kAccent : kInk, r.x + 14, y, r.w - 44, 30);
        if (sel) { Pen p(kAccent, 2.0f); p.SetStartCap(LineCapRound); p.SetEndCap(LineCapRound); p.SetLineJoin(LineJoinRound);
            float cx = r.x + r.w - 24, cy = y + 15; PointF pts[3] = {{cx - 5, cy}, {cx - 1.5f, cy + 3.5f}, {cx + 5, cy - 4}}; g.DrawLines(&p, pts, 3); }
    }
    if (n > vis) { float th = r.h - 12, bh = th * vis / n, by = r.y + 6 + (th - bh) * g_openScroll / (float)(n - vis); FillRound(g, r.x + r.w - 7, by, 3, bh, 1.5f, C(0x9c, 0xb4, 0xd2, 200)); }
}
static void DrawPanel(Graphics& g, float x, float y, float w, float h) { Shadow(g, x, y, w, h, 12, 6); FillRound(g, x, y, w, h, 12, C(255, 255, 255, 226)); StrokeRound(g, x + 0.5f, y + 0.5f, w - 1, h - 1, 12, C(0xc4, 0xd3, 0xe6)); }
static void DrawTick(Graphics& g, float cx, float cy, float s, Color c) {
    Pen p(c, s * 0.22f); p.SetStartCap(LineCapRound); p.SetEndCap(LineCapRound); p.SetLineJoin(LineJoinRound);
    PointF pts[3] = {{cx - s * 0.42f, cy + s * 0.02f}, {cx - s * 0.10f, cy + s * 0.34f}, {cx + s * 0.46f, cy - s * 0.38f}}; g.DrawLines(&p, pts, 3);
}
static void DrawHardware(Graphics& g) {
    BuildHardware();
    bool all = true; for (auto& r : g_hw) all = all && r.ok;
    const Color green = C(0x2e, 0x9b, 0x4f);
    Text(g, all ? L"Your system meets every requirement to play Prince of Persia The Forgotten Sands™ perfectly." : L"Some requirements are not met. Look at the marked rows below.",
         UI, 14.5f, FontStyleRegular, kInk, 66, 158, 660, 40, AL_LEFT, true, true);
    if (all) DrawTick(g, 770, 178, 34, green);
    float x = 60, y = 206, w = 744, rowH = 38; DrawPanel(g, x, y, w, 34 + rowH * g_hw.size() + 6);
    { GraphicsPath p; RoundPath(p, x, y, w, 34, 12); SolidBrush b(C(0x5f, 0x7f, 0xa8, 235)); g.FillPath(&b, &p); SolidBrush b2(C(0x5f, 0x7f, 0xa8, 235)); g.FillRectangle(&b2, x, y + 20, w, 14.0f); }
    Text(g, L"Requirements", UIB, 14.5f, FontStyleRegular, C(255, 255, 255), x + 18, y, 300, 34);
    Text(g, L"Minimum", UIB, 14.5f, FontStyleRegular, C(255, 255, 255), x + w - 110, y, 96, 34, AL_CENTER);
    for (size_t i = 0; i < g_hw.size(); i++) {
        float ry = y + 34 + i * rowH;
        if (i) { Pen p(C(0xd3, 0xde, 0xec)); p.SetDashStyle(DashStyleDot); g.DrawLine(&p, x + 14, ry, x + w - 14, ry); }
        Text(g, g_hw[i].name, UIB, 14.0f, FontStyleRegular, kHead, x + 18, ry, 170, rowH);
        Text(g, g_hw[i].value, UI, 14.0f, FontStyleRegular, kInk, x + 196, ry, w - 196 - 120, rowH);
        if (g_hw[i].ok) DrawTick(g, x + w - 62, ry + rowH / 2, 18, green); else Text(g, L"✕", UIB, 16, FontStyleRegular, C(0xc0, 0x3a, 0x3a), x + w - 110, ry, 96, rowH, AL_CENTER);
    }
}
static const float ACH_X = 60, ACH_Y = 206, ACH_W = 744, ACH_H = 396, ACH_ROW = 44;
static float AchMaxScroll() { return std::max(0.0f, g_ach.size() * ACH_ROW - (ACH_H - 12)); }
static void DrawAch(Graphics& g) {
    wchar_t head[160]; swprintf_s(head, L"%d of %d achievements earned  ·  %d of %d gamerscore", g_achGot, (int)g_ach.size(), g_achGs, g_achTotal);
    Text(g, head, UIB, 16.5f, FontStyleRegular, kHead, 66, 160, 640, 36, AL_LEFT, true);
    DrawPanel(g, ACH_X, ACH_Y, ACH_W, ACH_H);
    GraphicsState st = g.Save(); g.SetClip(RectF(ACH_X + 2, ACH_Y + 6, ACH_W - 4, ACH_H - 12), CombineModeIntersect);
    const Color gold = C(0xd6, 0x9a, 0x1c);
    for (size_t i = 0; i < g_ach.size(); i++) {
        float ry = ACH_Y + 6 + i * ACH_ROW - g_achScroll; if (ry + ACH_ROW < ACH_Y || ry > ACH_Y + ACH_H) continue;
        const AchRow& r = g_ach[i]; bool got = !r.when.empty();
        if (i) { Pen p(C(0xdd, 0xe6, 0xf1)); g.DrawLine(&p, ACH_X + 14, ry, ACH_X + ACH_W - 22, ry); }
        float cx = ACH_X + 34, cy = ry + ACH_ROW / 2;
        if (got) { SolidBrush b(gold); g.FillEllipse(&b, cx - 12, cy - 12, 24.0f, 24.0f); DrawTick(g, cx, cy, 14, C(255, 255, 255)); }
        else { Pen p(C(0xb7, 0xc6, 0xda), 1.6f); g.DrawEllipse(&p, cx - 11, cy - 11, 22.0f, 22.0f); }
        Text(g, r.a->name, UIB, 14.5f, FontStyleRegular, got ? kInk : C(0x5b, 0x70, 0x8e), ACH_X + 60, ry + 3, 250, 22);
        Text(g, got ? L"Earned " + r.when : L"Not earned yet", UI, 12.0f, FontStyleRegular, got ? gold : kSoft, ACH_X + 60, ry + 22, 250, 18);
        Text(g, r.a->desc, UI, 13.5f, FontStyleRegular, got ? kInk : kSoft, ACH_X + 316, ry, 340, ACH_ROW, AL_LEFT, false, true);
        wchar_t gs[16]; swprintf_s(gs, L"%d G", r.a->gs); Text(g, gs, UIB, 14.0f, FontStyleRegular, got ? gold : kSoft, ACH_X + ACH_W - 82, ry, 56, ACH_ROW, AL_RIGHT);
    }
    g.Restore(st);
    float mx = AchMaxScroll(); if (mx > 0) { float th = ACH_H - 16, bh = th * (ACH_H - 12) / (g_ach.size() * ACH_ROW), by = ACH_Y + 8 + (th - bh) * g_achScroll / mx; FillRound(g, ACH_X + ACH_W - 9, by, 4, bh, 2, C(0x9c, 0xb4, 0xd2, 210)); }
}

static void Render(Graphics& g, int pw, int ph) {
    g.SetSmoothingMode(SmoothingModeAntiAlias); g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit); g.SetPixelOffsetMode(PixelOffsetModeHalf);
    g.ResetTransform(); g.Clear(C(255, 255, 255));
    int a = kTabArt[g_tab];
    if (g_art[a]) {   // the artwork, scaled once per size
        if (g_artScale != g_s) { for (auto& b : g_artScaled) { delete b; b = nullptr; } delete g_gameLogoScaled; g_gameLogoScaled = nullptr; g_artScale = g_s; }
        if (!g_artScaled[a]) {
            int w = (int)(ART_W * g_s + 0.5f), h = (int)(ART_H * g_s + 0.5f);
            g_artScaled[a] = new Bitmap(w, h, PixelFormat32bppPARGB); Graphics ag(g_artScaled[a]);
            ag.SetInterpolationMode(InterpolationModeHighQualityBicubic); ag.SetPixelOffsetMode(PixelOffsetModeHalf);
            ImageAttributes ia; ia.SetWrapMode(WrapModeTileFlipXY);
            ag.DrawImage(g_art[a], Rect(0, 0, w, h), 0, 0, g_art[a]->GetWidth(), g_art[a]->GetHeight(), UnitPixel, &ia);
        }
        g.DrawImage(g_artScaled[a], (INT)(ART_X * g_s + 0.5f), (INT)(ART_Y * g_s + 0.5f));
    }
    if (g_gameLogo) {
        if (!g_gameLogoScaled) {
            int w = (int)(GL_W * g_s + 0.5f), h = (int)(w * (float)g_gameLogo->GetHeight() / g_gameLogo->GetWidth() + 0.5f);
            g_gameLogoScaled = new Bitmap(w, h, PixelFormat32bppPARGB); Graphics lg(g_gameLogoScaled);
            lg.SetInterpolationMode(InterpolationModeHighQualityBicubic); lg.SetPixelOffsetMode(PixelOffsetModeHalf);
            ImageAttributes ia; ia.SetWrapMode(WrapModeTileFlipXY);
            lg.DrawImage(g_gameLogo, Rect(0, 0, w, h), 0, 0, g_gameLogo->GetWidth(), g_gameLogo->GetHeight(), UnitPixel, &ia);
        }
        g.DrawImage(g_gameLogoScaled, (INT)(GL_X * g_s + 0.5f), (INT)(GL_Y * g_s + 0.5f));
    }
    g.ScaleTransform(g_s, g_s);
    if (g_logo) { g.SetInterpolationMode(InterpolationModeHighQualityBicubic); float lw = 96, lh = lw * g_logo->GetHeight() / g_logo->GetWidth(); g.DrawImage(g_logo, RectF(LW - 30 - lw, LH - 24 - lh, lw, lh)); }
    // top bar: tabs, close
    { Pen p(C(0xdc, 0xe5, 0xf0)); g.DrawLine(&p, 0.0f, 46.5f, (float)LW, 46.5f); }
    float tx = 24;
    for (int i = 0; i < TAB_COUNT; i++) {
        FontFamily ff(UIB); Font f(&ff, 13.5f, FontStyleRegular, UnitPixel); RectF bb; g.MeasureString(kTabs[i], -1, &f, PointF(0, 0), &bb);
        float w = bb.Width + 22; g_tabRc[i] = {tx, 0, w, 46};
        bool act = i == g_tab, hot = i == g_tabHover;
        Text(g, kTabs[i], UIB, 13.5f, FontStyleRegular, act ? C(0x22, 0x48, 0x7c) : hot ? kAccent : kSoft, tx, 2, w, 44, AL_CENTER);
        if (act) FillRound(g, tx + 9, 42, w - 18, 3.5f, 1.75f, kAccent);
        tx += w + 6;
    }
    { if (g_closeHover) FillRound(g, g_closeRc.x, g_closeRc.y, g_closeRc.w, g_closeRc.h, 6, C(0xe0, 0x4b, 0x4b));
      Pen p(g_closeHover ? C(255, 255, 255) : kSoft, 1.6f); p.SetStartCap(LineCapRound); p.SetEndCap(LineCapRound);
      float cx = g_closeRc.x + 15, cy = g_closeRc.y + 15; g.DrawLine(&p, cx - 5, cy - 5, cx + 5, cy + 5); g.DrawLine(&p, cx + 5, cy - 5, cx - 5, cy + 5); }
    // buttons
    for (int i = 0; i < B_COUNT; i++) {
        const RectFx& r = g_btn[i]; bool hot = g_btnHover == i, down = g_btnDown == i && hot; float oy = down ? 1.0f : 0.0f;
        if (i == B_PLAY) {
            Shadow(g, r.x, r.y, r.w, r.h, 9, 6);
            GraphicsPath p; RoundPath(p, r.x, r.y + oy, r.w, r.h, 9);
            LinearGradientBrush b(PointF(0, r.y), PointF(0, r.y + r.h + 1), hot ? C(0x5d, 0x96, 0xd8) : C(0x4d, 0x86, 0xc8), hot ? C(0x34, 0x68, 0xac) : C(0x2b, 0x5a, 0x9a));
            g.FillPath(&b, &p);
            Text(g, kBtn[i], UIB, 17.0f, FontStyleRegular, C(255, 255, 255), r.x, r.y + oy, r.w, r.h, AL_CENTER);
        } else {
            Shadow(g, r.x, r.y, r.w, r.h, 8, 3);
            FillRound(g, r.x, r.y + oy, r.w, r.h, 8, hot ? C(0xee, 0xf4, 0xfc) : C(255, 255, 255, 245));
            StrokeRound(g, r.x + 0.5f, r.y + oy + 0.5f, r.w - 1, r.h - 1, 8, hot ? kAccent : kLine);
            Text(g, kBtn[i], UIB, 14.5f, FontStyleRegular, hot ? kAccent : kHead, r.x, r.y + oy, r.w, r.h, AL_CENTER);
        }
    }
    // page
    if (g_tab == TAB_HARDWARE) DrawHardware(g); else if (g_tab == TAB_ACH) DrawAch(g); else DrawItems(g);
    // help line
    if (g_tab <= TAB_LANGUAGE) {
        std::wstring help = !g_status.empty() ? g_status : g_hover >= 0 ? g_it[g_hover].help : g_focus >= 0 && g_it[g_focus].tab == g_tab ? g_it[g_focus].help : L"Changes apply the next time the game starts.";
        if (g_hover == IT_WIDE && WideForced()) help = L"Always on with a widescreen resolution.";
        Text(g, help, UI, 14.0f, FontStyleItalic, C(0x3d, 0x58, 0x7e), 90, 586, 690, 50, AL_CENTER, true, true);
    }
    DrawDropdown(g);
    Pen frame(C(0xb9, 0xc8, 0xdc)); g.ResetTransform(); g.DrawRectangle(&frame, 0, 0, pw - 1, ph - 1);
}

// ---------------------------------------------------------------- window
// the window never takes more than about 84% of the screen's height or 90% of its width
static float FitScale(float want, const RECT& work) {
    float fit = std::min(0.84f * (work.bottom - work.top) / LH, 0.90f * (work.right - work.left) / LW);
    return std::max(0.75f, std::min(want, fit));
}
static HDC g_mem; static HBITMAP g_dib; static int g_pw, g_ph;
static void Repaint() { if (g_wnd) InvalidateRect(g_wnd, nullptr, FALSE); }
static void Paint(HDC dc) {
    RECT rc; GetClientRect(g_wnd, &rc); int w = rc.right, h = rc.bottom; if (w <= 0 || h <= 0) return;
    if (!g_mem || w != g_pw || h != g_ph) {
        if (g_dib) DeleteObject(g_dib); if (!g_mem) g_mem = CreateCompatibleDC(dc);
        BITMAPINFO bi = {{sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB}}; void* bits; g_dib = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        SelectObject(g_mem, g_dib); g_pw = w; g_ph = h;
    }
    { Graphics g(g_mem); Render(g, w, h); }
    BitBlt(dc, 0, 0, w, h, g_mem, 0, 0, SRCCOPY);
}
static int ItemAt(float x, float y) {
    for (int i = 0; i < IT_COUNT; i++) {
        const Item& it = g_it[i]; if (it.tab != g_tab) continue;
        RectFx r = {it.x, it.y, it.w, it.h};
        if (it.kind == K_SLIDER) r = {it.x - 14, it.y - 28, it.w + 28, it.h + 34};
        if (r.has(x, y)) return i;
    }
    return -1;
}
static void SetSel(int id, int sel) {
    Item& it = g_it[id]; sel = std::max(0, std::min((int)it.names.size() - 1, sel));
    if (id == IT_WIDE && WideForced()) return;
    if (it.sel != sel) { it.sel = sel; g_status.clear(); Repaint(); }
}
static void SliderTo(int id, float x) { const Item& it = g_it[id]; int n = (int)it.names.size(); SetSel(id, (int)floorf((x - it.x) / it.w * (n - 1) + 0.5f)); }
static void Play() {
    wchar_t exe[MAX_PATH]; swprintf_s(exe, L"%s\\Prince of Persia.exe", g_dir);
    ShellExecuteW(nullptr, L"open", exe, nullptr, g_dir, SW_SHOWNORMAL);
}
static void Button(int b) {
    if (b == B_PLAY) { SaveValues(); Play(); DestroyWindow(g_wnd); }
    else if (b == B_SAVE) { SaveValues(); g_status = L"Saved. The game uses these settings the next time it starts."; Repaint(); }
    else if (b == B_DEFAULT) { Defaults(); g_status = L"Default settings are selected. Press Save or Play to keep them."; Repaint(); }
    else DestroyWindow(g_wnd);
}
static void FocusStep(int dir) {
    int cur = g_focus;
    for (int k = 0; k < IT_COUNT; k++) { cur = (cur + dir + IT_COUNT) % IT_COUNT; if (cur < 0) cur = 0; if (g_it[cur].tab == g_tab) { g_focus = cur; Repaint(); return; } }
}
static void SetTab(int t) { if (t == g_tab) return; g_tab = t; g_open = -1; g_focus = -1; g_hover = -1; g_status.clear(); if (t == TAB_ACH) BuildAch(); Repaint(); }

static LRESULT CALLBACK Wnd(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    auto LX = [&]() { return GET_X_LPARAM(lp) / g_s; }; auto LY = [&]() { return GET_Y_LPARAM(lp) / g_s; };
    switch (m) {
    case WM_NCCALCSIZE: if (wp) return 0; break;
    case WM_NCHITTEST: {
        POINT p = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)}; ScreenToClient(w, &p); float x = p.x / g_s, y = p.y / g_s;
        if (y < 46 && g_open < 0 && !g_closeRc.has(x, y)) { for (auto& t : g_tabRc) if (t.has(x, y)) return HTCLIENT; return HTCAPTION; }
        return HTCLIENT; }
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: { PAINTSTRUCT ps; HDC dc = BeginPaint(w, &ps); Paint(dc); EndPaint(w, &ps); return 0; }
    case WM_DPICHANGED: { RECT* r = (RECT*)lp; MONITORINFO mi = {sizeof mi}; GetMonitorInfoW(MonitorFromRect(r, MONITOR_DEFAULTTONEAREST), &mi); g_s = FitScale(HIWORD(wp) / 96.0f, mi.rcWork);
        SetWindowPos(w, nullptr, r->left, r->top, (int)(LW * g_s + 0.5f), (int)(LH * g_s + 0.5f), SWP_NOZORDER | SWP_NOACTIVATE); Repaint(); return 0; }
    case WM_MOUSEMOVE: {
        float x = LX(), y = LY(); TRACKMOUSEEVENT t = {sizeof t, TME_LEAVE, w, 0}; TrackMouseEvent(&t);
        if (g_drag >= 0) { SliderTo(g_drag, x); return 0; }
        int hover = -1, bh = -1, th = -1, oh = -1; bool ch = g_closeRc.has(x, y);
        if (g_open >= 0) { RectFx r = OpenListRect(); if (r.has(x, y)) { oh = (int)((y - r.y - 4) / 30) + g_openScroll; if (oh < 0 || oh >= (int)g_it[g_open].names.size()) oh = -1; } }
        else { hover = ItemAt(x, y); for (int i = 0; i < B_COUNT; i++) if (g_btn[i].has(x, y)) bh = i; for (int i = 0; i < TAB_COUNT; i++) if (g_tabRc[i].has(x, y)) th = i; }
        if (hover != g_hover || bh != g_btnHover || th != g_tabHover || ch != g_closeHover || oh != g_openHover) {
            if (hover != g_hover && hover >= 0) g_status.clear();
            g_hover = hover; g_btnHover = bh; g_tabHover = th; g_closeHover = ch; g_openHover = oh; Repaint(); }
        return 0; }
    case WM_MOUSELEAVE: g_hover = g_btnHover = g_tabHover = g_openHover = -1; g_closeHover = false; Repaint(); return 0;
    case WM_LBUTTONDOWN: {
        float x = LX(), y = LY(); SetFocus(w);
        if (g_open >= 0) {
            RectFx r = OpenListRect(); int id = g_open;
            if (r.has(x, y)) { int i = (int)((y - r.y - 4) / 30) + g_openScroll; g_open = -1; if (i >= 0 && i < (int)g_it[id].names.size()) SetSel(id, i); }
            else g_open = -1;
            g_hover = ItemAt(x, y); Repaint(); return 0;
        }
        if (g_closeRc.has(x, y)) { DestroyWindow(w); return 0; }
        for (int i = 0; i < TAB_COUNT; i++) if (g_tabRc[i].has(x, y)) { SetTab(i); return 0; }
        for (int i = 0; i < B_COUNT; i++) if (g_btn[i].has(x, y)) { g_btnDown = i; SetCapture(w); Repaint(); return 0; }
        int id = ItemAt(x, y);
        if (id >= 0) {
            Item& it = g_it[id]; g_focus = id;
            if (it.kind == K_COMBO) { g_open = id; g_openHover = it.sel; int n = (int)it.names.size(); g_openScroll = std::max(0, std::min(n - 9, it.sel - 4)); }
            else if (it.kind == K_CHECK) SetSel(id, !it.sel);
            else { g_drag = id; SetCapture(w); SliderTo(id, x); }
            Repaint();
        } else if (g_focus >= 0) { g_focus = -1; Repaint(); }
        return 0; }
    case WM_LBUTTONUP: {
        float x = LX(), y = LY();
        if (g_drag >= 0) { g_drag = -1; ReleaseCapture(); Repaint(); }
        if (g_btnDown >= 0) { int b = g_btnDown; g_btnDown = -1; ReleaseCapture(); Repaint(); if (g_btn[b].has(x, y)) Button(b); }
        return 0; }
    case WM_MOUSEWHEEL: {
        int d = GET_WHEEL_DELTA_WPARAM(wp);
        if (g_open >= 0) { int n = (int)g_it[g_open].names.size(); g_openScroll = std::max(0, std::min(std::max(0, n - 9), g_openScroll - (d > 0 ? 1 : -1))); Repaint(); }
        else if (g_tab == TAB_ACH) { g_achScroll = std::max(0.0f, std::min(AchMaxScroll(), g_achScroll - d / 120.0f * ACH_ROW * 2)); Repaint(); }
        return 0; }
    case WM_KEYDOWN: {
        bool ctrl = GetKeyState(VK_CONTROL) < 0, shift = GetKeyState(VK_SHIFT) < 0;
        if (g_open >= 0) {
            Item& it = g_it[g_open]; int n = (int)it.names.size();
            if (wp == VK_ESCAPE) g_open = -1;
            else if (wp == VK_RETURN || wp == VK_SPACE) { int id = g_open; g_open = -1; if (g_openHover >= 0) SetSel(id, g_openHover); }
            else if (wp == VK_UP || wp == VK_DOWN) { g_openHover = std::max(0, std::min(n - 1, (g_openHover < 0 ? it.sel : g_openHover) + (wp == VK_UP ? -1 : 1)));
                if (g_openHover < g_openScroll) g_openScroll = g_openHover; if (g_openHover >= g_openScroll + 9) g_openScroll = g_openHover - 8; }
            Repaint(); return 0;
        }
        if (wp == VK_ESCAPE) { DestroyWindow(w); return 0; }
        if (wp == VK_TAB && ctrl) { SetTab((g_tab + (shift ? TAB_COUNT - 1 : 1)) % TAB_COUNT); return 0; }
        if (wp == VK_TAB) { FocusStep(shift ? -1 : 1); return 0; }
        if (wp == VK_RETURN && g_focus < 0) { Button(B_PLAY); return 0; }
        if (g_tab == TAB_ACH) { if (wp == VK_DOWN || wp == VK_UP || wp == VK_NEXT || wp == VK_PRIOR) { float st = (wp == VK_DOWN ? 1 : wp == VK_UP ? -1 : wp == VK_NEXT ? 8 : -8) * ACH_ROW; g_achScroll = std::max(0.0f, std::min(AchMaxScroll(), g_achScroll + st)); Repaint(); } return 0; }
        if (g_focus >= 0 && g_it[g_focus].tab == g_tab) {
            Item& it = g_it[g_focus];
            if (it.kind == K_CHECK) { if (wp == VK_SPACE || wp == VK_RETURN) SetSel(g_focus, !it.sel); }
            else if (it.kind == K_COMBO && (wp == VK_SPACE || wp == VK_RETURN || wp == VK_F4)) { g_open = g_focus; g_openHover = it.sel; g_openScroll = std::max(0, std::min((int)it.names.size() - 9, it.sel - 4)); Repaint(); }
            else if (wp == VK_LEFT || wp == VK_UP) SetSel(g_focus, it.sel - 1);
            else if (wp == VK_RIGHT || wp == VK_DOWN) SetSel(g_focus, it.sel + 1);
        }
        return 0; }
    case WM_KILLFOCUS: if (g_open >= 0) { g_open = -1; Repaint(); } return 0;
    case WM_GETMINMAXINFO: { MINMAXINFO* mm = (MINMAXINFO*)lp; mm->ptMinTrackSize.x = mm->ptMaxTrackSize.x = (int)(LW * g_s + 0.5f); mm->ptMinTrackSize.y = mm->ptMaxTrackSize.y = (int)(LH * g_s + 0.5f); return 0; }
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(w, m, wp, lp);
}

static Bitmap* LoadRes(int id) {
    HRSRC r = FindResourceW(nullptr, MAKEINTRESOURCEW(id), RT_RCDATA); if (!r) return nullptr;
    HGLOBAL h = LoadResource(nullptr, r); DWORD n = SizeofResource(nullptr, r); if (!h || !n) return nullptr;
    IStream* s = SHCreateMemStream((const BYTE*)LockResource(h), n); if (!s) return nullptr;
    Bitmap* b = Bitmap::FromStream(s); s->Release();
    if (b && b->GetLastStatus() != Ok) { delete b; b = nullptr; }
    return b;
}
static bool SavePng(HBITMAP hb, const wchar_t* path) {
    UINT n = 0, size = 0; GetImageEncodersSize(&n, &size); std::vector<BYTE> buf(size); ImageCodecInfo* ci = (ImageCodecInfo*)buf.data(); GetImageEncoders(n, size, ci);
    for (UINT i = 0; i < n; i++) if (!wcscmp(ci[i].MimeType, L"image/png")) { Bitmap b(hb, nullptr); return b.Save(path, &ci[i].Clsid, nullptr) == Ok; }
    return false;
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, LPWSTR, int show) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    GdiplusStartupInput gsi; ULONG_PTR tok; GdiplusStartup(&tok, &gsi, nullptr);
    GetModuleFileNameW(nullptr, g_dir, MAX_PATH);
    if (wchar_t* p = wcsrchr(g_dir, L'\\')) *p = 0;
    {   // next to the starter in the main folder: the game exe and its settings are in the System subfolder
        wchar_t sub[MAX_PATH]; swprintf_s(sub, L"%s\\System\\Prince of Persia.exe", g_dir);
        if (GetFileAttributesW(sub) != INVALID_FILE_ATTRIBUTES) wcscat_s(g_dir, L"\\System");
    }
    swprintf_s(g_ini, L"%s\\fsfix.ini", g_dir);
    int argc = 0; LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    int shotTab = -1, shotOpen = -1, shotHover = -1; float shotScale = 0; std::wstring shotOut, autoTest; bool selfSave = false; std::vector<std::pair<int, int>> picks;
    for (int i = 1; i < argc; i++) {
        std::wstring a = argv[i]; auto next = [&]() { return i + 1 < argc ? std::wstring(argv[++i]) : std::wstring(); };
        if (a == L"--shot") shotTab = _wtoi(next().c_str()); else if (a == L"--open") shotOpen = _wtoi(next().c_str()); else if (a == L"--hover") shotHover = _wtoi(next().c_str());
        else if (a == L"--scale") shotScale = _wtoi(next().c_str()) / 100.0f; else if (a == L"--out") shotOut = next(); else if (a == L"--regroot") g_regRoot = next();
        else if (a == L"--ini") wcscpy_s(g_ini, next().c_str()); else if (a == L"--selfsave") selfSave = true;
        else if (a == L"--autotest") autoTest = next();
        else if (a == L"--pick") { std::wstring v = next(); size_t c = v.find(L':'); if (c != std::wstring::npos) picks.push_back({_wtoi(v.c_str()), _wtoi(v.c_str() + c + 1)}); }
    }
    BuildItems(); LoadValues(); Layout(); BuildAch();
    for (auto& p : picks) if (p.first >= 0 && p.first < IT_COUNT) g_it[p.first].sel = std::max(0, std::min((int)g_it[p.first].names.size() - 1, p.second));
    if (selfSave) { SaveValues(); return 0; }
    g_art[0] = LoadRes(101); g_art[1] = LoadRes(102); g_art[2] = LoadRes(103); g_logo = LoadRes(104); g_gameLogo = LoadRes(105);

    if (shotTab >= 0) {   // self-test picture: no window at all
        g_s = shotScale > 0 ? shotScale : 1.5f; g_tab = shotTab; g_open = shotOpen; g_hover = shotHover; if (g_open >= 0) { g_openHover = g_it[g_open].sel; g_openScroll = std::max(0, std::min((int)g_it[g_open].names.size() - 9, g_it[g_open].sel - 4)); }
        int w = (int)(LW * g_s + 0.5f), h = (int)(LH * g_s + 0.5f);
        HDC sdc = GetDC(nullptr); HDC mdc = CreateCompatibleDC(sdc);
        BITMAPINFO bi = {{sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB}}; void* bits; HBITMAP dib = CreateDIBSection(sdc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        SelectObject(mdc, dib); { Graphics g(mdc); Render(g, w, h); } GdiFlush();
        for (int i = 0; i < w * h; i++) ((DWORD*)bits)[i] |= 0xFF000000;
        wchar_t out[MAX_PATH]; if (shotOut.empty()) swprintf_s(out, L"%s\\settings_shot.png", g_dir); else wcscpy_s(out, shotOut.c_str());
        return SavePng(dib, out) ? 0 : 2;
    }

    WNDCLASSEXW wc = {sizeof wc}; wc.style = CS_HREDRAW | CS_VREDRAW; wc.lpfnWndProc = Wnd; wc.hInstance = inst; wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1)); wc.hIconSm = wc.hIcon; wc.lpszClassName = L"FSFixSettings2";
    RegisterClassExW(&wc);
    POINT cp; GetCursorPos(&cp); HMONITOR mon = MonitorFromPoint(cp, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi = {sizeof mi}; GetMonitorInfoW(mon, &mi);
    UINT dpi = 96; { HMODULE sh = LoadLibraryW(L"shcore.dll"); typedef HRESULT(WINAPI* GDFM)(HMONITOR, int, UINT*, UINT*); GDFM f = sh ? (GDFM)GetProcAddress(sh, "GetDpiForMonitor") : nullptr; UINT dy; if (!f || FAILED(f(mon, 0, &dpi, &dy))) dpi = GetDpiForSystem(); }
    g_s = FitScale(dpi / 96.0f, mi.rcWork);
    int W = (int)(LW * g_s + 0.5f), H = (int)(LH * g_s + 0.5f);
    int X = mi.rcWork.left + ((mi.rcWork.right - mi.rcWork.left) - W) / 2, Y = mi.rcWork.top + ((mi.rcWork.bottom - mi.rcWork.top) - H) / 2;
    g_wnd = CreateWindowExW(0, L"FSFixSettings2", L"Prince of Persia The Forgotten Sands - Settings", WS_POPUP | WS_CAPTION | WS_THICKFRAME | WS_SYSMENU | WS_MINIMIZEBOX,
                            X, Y, W, H, nullptr, nullptr, inst, nullptr);
    { int round = 2; DwmSetWindowAttribute(g_wnd, 33, &round, sizeof round); MARGINS mg = {0, 0, 0, 1}; DwmExtendFrameIntoClientArea(g_wnd, &mg); }
    SetWindowPos(g_wnd, nullptr, X, Y, W, H, SWP_NOZORDER | SWP_FRAMECHANGED);
    if (!autoTest.empty()) {   // self-test of the real window: synthetic clicks and keys, results to a text file, picture next to it
        ShowWindow(g_wnd, SW_SHOWNOACTIVATE); UpdateWindow(g_wnd);
        FILE* f; _wfopen_s(&f, (autoTest + L".txt").c_str(), L"w"); if (!f) return 3;
        auto click = [&](float x, float y) { LPARAM lp = MAKELPARAM((int)(x * g_s), (int)(y * g_s)); SendMessageW(g_wnd, WM_MOUSEMOVE, 0, lp); SendMessageW(g_wnd, WM_LBUTTONDOWN, MK_LBUTTON, lp); SendMessageW(g_wnd, WM_LBUTTONUP, 0, lp); };
        auto key = [&](WPARAM k) { SendMessageW(g_wnd, WM_KEYDOWN, k, 0); };
        auto mid = [&](int id, float& x, float& y) { x = g_it[id].x + g_it[id].w / 2; y = g_it[id].y + g_it[id].h / 2; };
        float x, y; int fails = 0;
        auto expect = [&](const char* what, int got, int want) { fprintf(f, "%s: %d (want %d) %s\n", what, got, want, got == want ? "ok" : "FAIL"); if (got != want) fails++; };
        mid(IT_FPS, x, y); click(x, y); expect("fps list opens", g_open, IT_FPS);
        { RectFx r = OpenListRect(); click(r.x + 30, r.y + 4 + 30 * 2 + 15); } expect("fps picked 3rd entry", g_it[IT_FPS].sel, 2); expect("list closed", g_open, -1);
        mid(IT_QUALITY, x, y); click(g_it[IT_QUALITY].x + 2, y); expect("quality slider to Low", g_it[IT_QUALITY].sel, 0);
        click(g_it[IT_VSYNC].x + 8, g_it[IT_VSYNC].y + 10); expect("vsync toggled off", g_it[IT_VSYNC].sel, 0);
        int wideBefore = g_it[IT_WIDE].sel; click(g_it[IT_WIDE].x + 8, g_it[IT_WIDE].y + 10); expect("widescreen locked at a wide resolution", g_it[IT_WIDE].sel, WideForced() ? wideBefore : !wideBefore);
        click(g_tabRc[TAB_EXTRAS].x + 20, 20); expect("tab click", g_tab, TAB_EXTRAS);
        click(SliderX(g_it[IT_MUSIC], 4), g_it[IT_MUSIC].y + 13); expect("music slider to 150%", g_it[IT_MUSIC].vals[g_it[IT_MUSIC].sel], 150);
        click(100, 400); key(VK_TAB); key(VK_TAB); expect("keyboard focus on 2nd item", g_focus, IT_MOVIES); key(VK_DOWN); expect("arrow key changes Movies", g_it[IT_MOVIES].sel, 1);
        key(VK_SPACE); expect("space opens the list", g_open, IT_MOVIES); key(VK_UP); key(VK_RETURN); expect("enter picks from the list", g_it[IT_MOVIES].sel, 0);
        click(g_btn[B_SAVE].x + 20, g_btn[B_SAVE].y + 10); expect("save shows a message", g_status.empty() ? 0 : 1, 1);
        click(g_btn[B_DEFAULT].x + 20, g_btn[B_DEFAULT].y + 10); expect("defaults reset music", g_it[IT_MUSIC].vals[g_it[IT_MUSIC].sel], 100);
        SendMessageW(g_wnd, WM_KEYDOWN, VK_TAB, 0);
        click(g_tabRc[TAB_ACH].x + 20, 20); SendMessageW(g_wnd, WM_MOUSEWHEEL, MAKEWPARAM(0, (WORD)(short)-360), 0); expect("achievement list scrolls", g_achScroll > 0 ? 1 : 0, 1);
        POINT pt = {(LONG)(800 * g_s), (LONG)(20 * g_s)}; ClientToScreen(g_wnd, &pt); expect("top bar drags the window", (int)SendMessageW(g_wnd, WM_NCHITTEST, 0, MAKELPARAM(pt.x, pt.y)), HTCAPTION);
        RECT cr, wr; GetClientRect(g_wnd, &cr); GetWindowRect(g_wnd, &wr); expect("client fills the whole window", (cr.right == wr.right - wr.left && cr.bottom == wr.bottom - wr.top) ? 1 : 0, 1);
        HDC dc = GetDC(g_wnd); Paint(dc); ReleaseDC(g_wnd, dc); GdiFlush();
        fprintf(f, "window %dx%d at scale %.2f, %d failures\n", g_pw, g_ph, g_s, fails); fclose(f);
        if (g_dib) { BITMAP bm; GetObject(g_dib, sizeof bm, &bm); for (int i = 0; i < bm.bmWidth * bm.bmHeight; i++) ((DWORD*)bm.bmBits)[i] |= 0xFF000000; SavePng(g_dib, (autoTest + L".png").c_str()); }
        return fails ? 4 : 0;
    }
    ShowWindow(g_wnd, show); UpdateWindow(g_wnd);
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    GdiplusShutdown(tok);
    return 0;
}
