// Top-level "Prince of Persia - The Forgotten Sands.exe": starts the game from the System subfolder.
// Hold Shift while starting it to open the fix's settings instead.
#define WIN32_LEAN_AND_MEAN
#define UNICODE
#include <windows.h>
#include <shellapi.h>
#include <stdio.h>

int WINAPI wWinMain(HINSTANCE, HINSTANCE, LPWSTR args, int) {
    wchar_t dir[MAX_PATH], gameDir[MAX_PATH], exe[MAX_PATH], cmd[2 * MAX_PATH];
    GetModuleFileNameW(nullptr, dir, MAX_PATH);
    if (wchar_t* p = wcsrchr(dir, L'\\')) *p = 0;
    swprintf_s(gameDir, L"%s\\System", dir);
    bool settings = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
    if (settings) swprintf_s(exe, L"%s\\FSFix Settings.exe", dir); else swprintf_s(exe, L"%s\\Prince of Persia.exe", gameDir);
    if (GetFileAttributesW(exe) == INVALID_FILE_ATTRIBUTES) {
        wchar_t msg[600]; swprintf_s(msg, L"Can't find\n%s", exe);
        MessageBoxW(nullptr, msg, L"Prince of Persia: The Forgotten Sands", MB_ICONERROR);
        return 1;
    }
    swprintf_s(cmd, L"\"%s\" %s", exe, args ? args : L"");
    STARTUPINFOW si = {sizeof si};
    si.dwFlags = STARTF_FORCEOFFFEEDBACK;   // no "busy" cursor while the game starts
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(exe, cmd, nullptr, nullptr, FALSE, 0, nullptr, gameDir, &si, &pi)) {
        // the game folder may require elevation on some setups: ask Windows to start it the normal way
        SHELLEXECUTEINFOW se = {sizeof se}; se.lpFile = exe; se.lpParameters = args; se.lpDirectory = gameDir; se.nShow = SW_SHOWNORMAL;
        return ShellExecuteExW(&se) ? 0 : 1;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 0;
}



