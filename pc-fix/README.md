# Forgotten Sands PC Fix (FSFix)

**Version 1.0.1** - see the [changelog](CHANGELOG.md).

A fix for the PC release of *Prince of Persia: The Forgotten Sands* (2010). It is a single `xinput1_3.dll` that goes
next to the game's exe; nothing in the game is patched on disk, and removing the DLL brings the game back as it was.

It is also the fix used inside [Forgotten Sands Winlator](../odin-winlator)
(the PC version on Android).

This is an unofficial fan project, not affiliated with or endorsed by Ubisoft. No game files are included.

## What it fixes

| | |
|---|---|
| Controllers | DualSense, DualShock 4, Xbox, Switch Pro and others through SDL 3; every pad controls player 1, DirectInput no longer sees the pads twice |
| Button pictures | PlayStation or Xbox button pictures to match the pad (or chosen) |
| Frame rate | uses the screen's highest refresh rate in full screen, with a precise frame cap (default 120) |
| Render resolution | render at 1080p / 1440p / 4K and scale to the screen |
| Smooth menus | the 24 fps Flash menus are blended to the full frame rate |
| Close-up camera | the kill close-up camera works above 30 fps |
| Sound | the high-vault hit sound fix, adjustable music level |
| Achievements | Xbox-style achievement pop-ups, saved next to the game |
| Quit | quitting is quick and clean (no 13 s freeze and crash) |
| Logos | the start-up logos can be skipped with Cross / A, Enter or Space |
| Uplay | the Uplay menu entry is hidden and the game runs offline |
| Wine / Proton | a file-read fix that stops a black screen at start under Wine (Linux, Steam Deck, Android) |

## Install

1. Download `FSFix-1.0.1.zip` from the newest **PC Fix** release on the [Releases](https://github.com/retrogameworld/ForgottenSands/releases) page.
2. Put `xinput1_3.dll` and `FSFix Settings.exe` into the game's folder, next to `Prince of Persia.exe`.
3. Start the game. On the first start the fix writes `fsfix.ini` next to the DLL with all options. To change them, open
   **FSFix Settings.exe** (it also has the game's own graphics, language and controls settings), or edit `fsfix.ini`.
   A log (`fsfix.log`) is written there too.

`extras\Prince of Persia - The Forgotten Sands.exe` is a starter for a tidied game folder where the game's files are in
a `System` subfolder: it starts `System\Prince of Persia.exe` (hold Shift to open the settings instead). With the
normal PC game folder you don't need it.

Under Wine / Proton, also set the DLL override `xinput1_3=n,b` (native first).

## Options (fsfix.ini)

| Key | Default | |
|---|---|---|
| ButtonIcons | 0 | 0 match the controller, 1 PlayStation, 2 Xbox |
| FrameRateCap | 120 | frame cap in game |
| MenuFrameRateCap | 0 | frame cap in the menus (0 = same as in game) |
| RenderHeight | 0 | 0 = screen size, or 1080 / 1440 / 2160 |
| SmoothMenus | 1 | blend the Flash menus to the frame rate |
| SharpMenus | 1 | use AI-upscaled menu pictures from a `Textures` folder, if you have one (not included) |
| HDMovies | 1 | play HD versions of the movies from `Videos\HD`, if you have them (not included) |
| SkipLogos | 1 | 1 = skip the logos with a button, 2 = skip them by themselves |
| CloseUpCameraFix | 1 | kill close-up camera fix |
| VaultSoundFix | 1 | high-vault hit sound fix |
| MusicLevel | 100 | music volume in percent |
| Vibration | 1 | controller rumble |
| FastQuit | 1 | quick, clean quit |
| HideDirectInputPads | 1 | hide the pads from the game's DirectInput (they come through SDL) |
| HideUplay | 1 | hide the Uplay menu entry |
| Offline | 1 | block the game's internet connections |
| ScreenLockedPacing | 0 | pace frames to the screen when the refresh rate is a multiple of the cap (experimental) |

The Android app also uses `DynamicTextures=1` (Direct3D 9Ex path) and `OdinButtons=1` (AYN Odin button pictures, made at
run time from the game's own icons).

## Building

See [BUILDING.md](BUILDING.md). Third-party code: [THIRD_PARTY.md](THIRD_PARTY.md).
