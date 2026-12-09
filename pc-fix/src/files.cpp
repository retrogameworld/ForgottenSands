// Tidy folder layout: the game's files live in sorted folders next to the starter, and every file the game
// (or the Bink / Ubisoft-replacement DLLs) asks for under its own folder is sent to where it now lives.
//   <root>\System\  Prince of Persia.exe, its DLLs and small settings files (the game's own folder)
//   <root>\Data\    DataPC*.forge        <root>\Bin\    ek*.bin shader packs
//   <root>\DLC\     the DLC forge        <root>\Videos\ movies (+ HD\)
// With the old flat layout (everything next to the exe) nothing is redirected.
#include "common.h"
#include <string>
#include <vector>

void* HotPatch(const char* dll, const char* name, void* hook);
static std::wstring g_exeDir, g_root;   // lower-case exe folder, and the folder above it
static bool g_active, g_logAll;

static std::wstring Lower(std::wstring s) { for (auto& c : s) c = towlower(c); return s; }

// returns the redirected path, or empty if the path should be used as is
static std::wstring Map(const wchar_t* path) {
    if (!g_active || !path || !path[0]) return {};
    wchar_t full[MAX_PATH * 2];
    if (!GetFullPathNameW(path, MAX_PATH * 2, full, nullptr)) return {};
    std::wstring f = full, lf = Lower(f);
    if (lf.compare(0, g_exeDir.size(), g_exeDir) != 0 || lf.size() <= g_exeDir.size() || lf[g_exeDir.size()] != L'\\') return {};
    std::wstring rel = f.substr(g_exeDir.size() + 1), lrel = Lower(rel);
    const wchar_t* folder = nullptr;
    if (lrel.find(L'\\') == std::wstring::npos) {
        size_t n = lrel.size();
        if (n > 6 && lrel.compare(n - 6, 6, L".forge") == 0) folder = L"Data";
        else if (n > 4 && lrel.compare(n - 4, 4, L".bin") == 0) folder = L"Bin";
    } else if (lrel.compare(0, 7, L"videos\\") == 0) { folder = L"Videos"; rel = rel.substr(7); }
    else if (lrel.compare(0, 4, L"dlc\\") == 0) { folder = L"DLC"; rel = rel.substr(4); }
    if (!folder) return {};
    return g_root + L"\\" + folder + L"\\" + rel;
}
static std::wstring MapA(const char* p) {
    if (!p) return {};
    wchar_t w[MAX_PATH * 2];
    if (!MultiByteToWideChar(CP_ACP, 0, p, -1, w, MAX_PATH * 2)) return {};
    return Map(w);
}
static void Note(const char* fn, const wchar_t* from, const std::wstring& to) {
    static int n;
    if (!g_logAll || n >= 400) return;
    std::wstring lf = Lower(from);
    bool ours = lf.find(L":\\") == std::wstring::npos || lf.find(g_root.empty() ? L"#" : Lower(g_root)) != std::wstring::npos;
    if (ours && lf.compare(0, 4, L"\\\\?\\") != 0 && lf.compare(0, 4, L"\\\\.\\") != 0) { n++; Log("files: %s %ls%s%ls", fn, from, to.empty() ? L"" : L" -> ", to.c_str()); }
}

typedef HANDLE(WINAPI* CreateFileW_t)(LPCWSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
typedef HANDLE(WINAPI* CreateFileA_t)(LPCSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
typedef DWORD(WINAPI* GetAttrW_t)(LPCWSTR);
typedef DWORD(WINAPI* GetAttrA_t)(LPCSTR);
typedef BOOL(WINAPI* GetAttrExW_t)(LPCWSTR, GET_FILEEX_INFO_LEVELS, LPVOID);
typedef BOOL(WINAPI* GetAttrExA_t)(LPCSTR, GET_FILEEX_INFO_LEVELS, LPVOID);
typedef HANDLE(WINAPI* FindFirstW_t)(LPCWSTR, LPWIN32_FIND_DATAW);
typedef HANDLE(WINAPI* FindFirstA_t)(LPCSTR, LPWIN32_FIND_DATAA);
typedef HANDLE(WINAPI* FindFirstExA_t)(LPCSTR, FINDEX_INFO_LEVELS, LPVOID, FINDEX_SEARCH_OPS, LPVOID, DWORD);
static FindFirstExA_t oFFXA;
typedef HANDLE(WINAPI* FindFirstExW_t)(LPCWSTR, FINDEX_INFO_LEVELS, LPVOID, FINDEX_SEARCH_OPS, LPVOID, DWORD);
static CreateFileW_t oCFW; static CreateFileA_t oCFA; static GetAttrW_t oGAW; static GetAttrA_t oGAA;
static GetAttrExW_t oGAXW; static GetAttrExA_t oGAXA; static FindFirstW_t oFFW; static FindFirstA_t oFFA; static FindFirstExW_t oFFXW;

static HANDLE WINAPI hCFW(LPCWSTR p, DWORD a, DWORD s, LPSECURITY_ATTRIBUTES sa, DWORD c, DWORD f, HANDLE t) {
    auto m = Map(p); Note("open", p ? p : L"", m); return oCFW(m.empty() ? p : m.c_str(), a, s, sa, c, f, t);
}
static HANDLE WINAPI hCFA(LPCSTR p, DWORD a, DWORD s, LPSECURITY_ATTRIBUTES sa, DWORD c, DWORD f, HANDLE t) {
    auto m = MapA(p);
    if (g_logAll) { wchar_t w[MAX_PATH] = {}; if (p) MultiByteToWideChar(CP_ACP, 0, p, -1, w, MAX_PATH); Note("openA", w, m); }
    return m.empty() ? oCFA(p, a, s, sa, c, f, t) : oCFW(m.c_str(), a, s, sa, c, f, t);
}
static DWORD WINAPI hGAW(LPCWSTR p) { auto m = Map(p); return oGAW(m.empty() ? p : m.c_str()); }
static DWORD WINAPI hGAA(LPCSTR p) { auto m = MapA(p); return m.empty() ? oGAA(p) : oGAW(m.c_str()); }
static BOOL WINAPI hGAXW(LPCWSTR p, GET_FILEEX_INFO_LEVELS l, LPVOID d) { auto m = Map(p); return oGAXW(m.empty() ? p : m.c_str(), l, d); }
static BOOL WINAPI hGAXA(LPCSTR p, GET_FILEEX_INFO_LEVELS l, LPVOID d) { auto m = MapA(p); return m.empty() ? oGAXA(p, l, d) : oGAXW(m.c_str(), l, d); }
static HANDLE WINAPI hFFW(LPCWSTR p, LPWIN32_FIND_DATAW d) { auto m = Map(p); Note("find", p ? p : L"", m); return oFFW(m.empty() ? p : m.c_str(), d); }
static HANDLE WINAPI hFFXW(LPCWSTR p, FINDEX_INFO_LEVELS l, LPVOID d, FINDEX_SEARCH_OPS o, LPVOID f, DWORD fl) {
    auto m = Map(p); return oFFXW(m.empty() ? p : m.c_str(), l, d, o, f, fl);
}
static HANDLE WINAPI hFFA(LPCSTR p, LPWIN32_FIND_DATAA d) {
    auto m = MapA(p);
    if (g_logAll) { wchar_t w[MAX_PATH] = {}; if (p) MultiByteToWideChar(CP_ACP, 0, p, -1, w, MAX_PATH); Note("findA", w, m); }
    if (m.empty()) return oFFA(p, d);
    WIN32_FIND_DATAW w; HANDLE h = oFFW(m.c_str(), &w);
    if (h != INVALID_HANDLE_VALUE) {   // copy back as ANSI
        memcpy(d, &w, offsetof(WIN32_FIND_DATAW, cFileName));
        WideCharToMultiByte(CP_ACP, 0, w.cFileName, -1, d->cFileName, MAX_PATH, nullptr, nullptr);
        WideCharToMultiByte(CP_ACP, 0, w.cAlternateFileName, -1, d->cAlternateFileName, 14, nullptr, nullptr);
    }
    return h;
}

static HANDLE WINAPI hFFXA(LPCSTR p, FINDEX_INFO_LEVELS l, LPVOID d, FINDEX_SEARCH_OPS o, LPVOID f, DWORD fl) {
    auto m = MapA(p);
    if (g_logAll) { wchar_t w[MAX_PATH] = {}; if (p) MultiByteToWideChar(CP_ACP, 0, p, -1, w, MAX_PATH); Note("findExA", w, m); }
    if (m.empty() || l != FindExInfoStandard && l != FindExInfoBasic) return oFFXA(p, l, d, o, f, fl);
    WIN32_FIND_DATAW w; HANDLE h = oFFXW(m.c_str(), l, &w, o, f, fl);
    if (h != INVALID_HANDLE_VALUE) {
        auto a = (LPWIN32_FIND_DATAA)d;
        memcpy(a, &w, offsetof(WIN32_FIND_DATAW, cFileName));
        WideCharToMultiByte(CP_ACP, 0, w.cFileName, -1, a->cFileName, MAX_PATH, nullptr, nullptr);
        WideCharToMultiByte(CP_ACP, 0, w.cAlternateFileName, -1, a->cAlternateFileName, 14, nullptr, nullptr);
    }
    return h;
}

// folder where moved game files live (for the HD movies): <root>\Videos, or <exe dir>\Videos in the flat layout
std::string Files_VideosDir() {
    char b[MAX_PATH * 2];
    if (g_active) { WideCharToMultiByte(CP_ACP, 0, (g_root + L"\\Videos").c_str(), -1, b, sizeof b, nullptr, nullptr); return b; }
    return std::string(g_gameDir) + "\\Videos";
}

void Files_Install() {
    wchar_t exe[MAX_PATH]; GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring dir = exe; dir = dir.substr(0, dir.rfind(L'\\'));
    g_exeDir = Lower(dir);
    g_root = dir.substr(0, dir.rfind(L'\\'));
    char v[8]; g_logAll = GetEnvironmentVariableA("FSFIX_FILELOG", v, sizeof v) && v[0] == '1';
    // active when the forge files are not next to the exe but in <root>\Data
    std::wstring flat = dir + L"\\DataPC.forge", sorted = g_root + L"\\Data\\DataPC.forge";
    g_active = GetFileAttributesW(flat.c_str()) == INVALID_FILE_ATTRIBUTES && GetFileAttributesW(sorted.c_str()) != INVALID_FILE_ATTRIBUTES;
    if (!g_active && !g_logAll) { Log("files: flat layout, nothing redirected"); return; }
    oCFW = (CreateFileW_t)HotPatch("kernelbase.dll", "CreateFileW", (void*)&hCFW);
    oCFA = (CreateFileA_t)HotPatch("kernelbase.dll", "CreateFileA", (void*)&hCFA);
    oGAW = (GetAttrW_t)HotPatch("kernelbase.dll", "GetFileAttributesW", (void*)&hGAW);
    oGAA = (GetAttrA_t)HotPatch("kernelbase.dll", "GetFileAttributesA", (void*)&hGAA);
    oGAXW = (GetAttrExW_t)HotPatch("kernelbase.dll", "GetFileAttributesExW", (void*)&hGAXW);
    oGAXA = (GetAttrExA_t)HotPatch("kernelbase.dll", "GetFileAttributesExA", (void*)&hGAXA);
    oFFW = (FindFirstW_t)HotPatch("kernelbase.dll", "FindFirstFileW", (void*)&hFFW);
    oFFA = (FindFirstA_t)HotPatch("kernelbase.dll", "FindFirstFileA", (void*)&hFFA);
    oFFXW = (FindFirstExW_t)HotPatch("kernelbase.dll", "FindFirstFileExW", (void*)&hFFXW);
    oFFXA = (FindFirstExA_t)HotPatch("kernelbase.dll", "FindFirstFileExA", (void*)&hFFXA);
    bool ok = oFFXA && oCFW && oCFA && oGAW && oGAA && oGAXW && oGAXA && oFFW && oFFA && oFFXW;
    Log("files: sorted layout %s (root %ls)", ok ? "active" : "HOOKS FAILED", g_root.c_str());
}


