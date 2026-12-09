# Building

Needs Visual Studio 2022 (MSVC, x86) and SDL 3.4.20 built as a static library.

1. SDL 3 (once): get the SDL 3.4.20 source into `deps\SDL3-3.4.20` and build it as a 32-bit static library:
   ```
   cmake -S deps\SDL3-3.4.20 -B deps\sdl-build-cmake -A Win32 -DSDL_STATIC=ON -DSDL_SHARED=OFF -DSDL_STATIC_PIC=ON
   cmake --build deps\sdl-build-cmake --config Release
   ```
   and copy the resulting `SDL3-static.lib` to `deps\sdl-build\SDL3-static.lib`.
2. From an "x86 Native Tools Command Prompt for VS 2022", in this folder:
   ```
   mkdir build
   cl /nologo /O2 /MT /EHsc /std:c++17 /W3 /wd4996 /DNDEBUG /Ideps\SDL3-3.4.20\include /Fobuild\ /c src\main.cpp src\pad.cpp src\d3d.cpp src\dinput.cpp src\test.cpp src\game.cpp src\bink.cpp src\hdvideo.cpp src\achievements.cpp src\ach_icon.cpp src\files.cpp src\flash.cpp src\audio.cpp src\camera.cpp
   link /nologo /DLL /OUT:build\xinput1_3.dll /DEF:src\xinput1_3.def build\*.obj deps\sdl-build\SDL3-static.lib user32.lib gdi32.lib winmm.lib imm32.lib ole32.lib oleaut32.lib version.lib uuid.lib advapi32.lib setupapi.lib shell32.lib cfgmgr32.lib hid.lib dinput8.lib dxguid.lib d3d11.lib mfplat.lib mfreadwrite.lib mfuuid.lib propsys.lib psapi.lib ws2_32.lib gdiplus.lib shlwapi.lib
   ```
   The DLL is `build\xinput1_3.dll`.
3. The settings app (64-bit, from an "x64 Native Tools Command Prompt for VS 2022"):
   ```
   rc /nologo /fo build\settings.res src\settings.rc
   cl /nologo /O2 /MT /EHsc /std:c++17 /utf-8 /W3 /Fobuild\ src\settings.cpp build\settings.res /Fe:"build\FSFix Settings.exe" /link /SUBSYSTEM:WINDOWS user32.lib gdi32.lib shell32.lib shlwapi.lib gdiplus.lib dwmapi.lib dxgi.lib advapi32.lib ole32.lib
   ```
4. The starter for a tidied game folder (x86):
   ```
   rc /nologo /fo build\launcher.res src\launcher.rc
   cl /nologo /O2 /MT /Fobuild\ src\launcher.cpp build\launcher.res /Fe:"build\Prince of Persia - The Forgotten Sands.exe" /link /SUBSYSTEM:WINDOWS user32.lib shell32.lib
   ```

## Where things are

| File | |
|---|---|
| `main.cpp` | start-up, `fsfix.ini`, quick quit, the Wine file-read fix |
| `pad.cpp`, `dinput.cpp`, `game.cpp` | controllers through SDL 3, button pictures, Uplay entry, offline |
| `d3d.cpp` | frame cap and pacing, render resolution, Direct3D 9Ex path for Android, texture workarounds under Wine |
| `flash.cpp` | smooth menus, sharp menu pictures, Odin button pictures |
| `bink.cpp`, `hdvideo.cpp` | logo skipping, HD movies (Windows, and the overlay messages for the Android app) |
| `camera.cpp`, `audio.cpp` | close-up camera fix, vault sound fix, music level |
| `achievements.cpp`, `ach_table.h`, `ach_icon.cpp` | achievement pop-ups |
| `settings.cpp`, `settings.rc`, `art/res` | FSFix Settings.exe |
| `launcher.cpp`, `launcher.rc`, `game.ico` | the starter for a tidied game folder |
| `test.cpp` | silent scripted test runs (`FSFIX_TEST=1`, `FSFIX_SCRIPT=<file>`) |

The game's code addresses the fix hooks are for the 2010 retail `Prince of Persia.exe` (19,097,736 bytes).

## Releasing a new version

1. Add a `## <version> (<date>)` entry with the changes at the top of [CHANGELOG.md](CHANGELOG.md), and update the
   version line and the "Changelog" section of the README.
2. Put the new download into `release/pc-fix/FSFix-<version>.zip` (`xinput1_3.dll`, `FSFix Settings.exe`, `extras/`, `README.txt`) of the repository folder.
3. Upload with `upload.bat pcfix`. The release is tagged `pcfix-v<version>`, the changelog entry becomes the release
   notes, and the upload stops if that version was already released.
