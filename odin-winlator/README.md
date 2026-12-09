# Forgotten Sands Winlator

**Version 1.0.65** - see the [changelog](CHANGELOG.md).

Play the **PC version** of *Prince of Persia: The Forgotten Sands* on Android. The app is a ready-made
[Winlator](https://github.com/coffincolors/winlator) (Wine/Proton + box64 + DXVK) set up for this one game: no
containers to configure, it starts straight into the game, with controller, touch controls and a set of fixes for the
PC release built in.

**No game files are included.** You need your own copy of the PC game.

This is an unofficial fan project, not affiliated with or endorsed by Ubisoft.

## Tested devices

| Device | Result |
|---|---|
| AYN Odin 3 (Snapdragon 8 Elite, Adreno 830) | 120 fps, built-in controls, HD movies |
| Samsung Galaxy S26 (Exynos 2600, Xclipse 960) | 60 fps in play, touch controls; start-up and level loads are slower than on the Odin |

Other phones may work: Snapdragon phones use the bundled Turnip driver, other phones (Samsung Exynos, MediaTek, ...)
use their own Vulkan driver. A recent high-end phone is needed (64-bit, Android 8 or newer, Vulkan).

## Install

1. Install `ForgottenSands-Winlator-1.0.65.apk` from the newest **Odin Winlator** release on the [Releases](https://github.com/retrogameworld/ForgottenSands/releases) page.
2. Copy your PC game folder to the phone's internal storage, into a folder of its own inside **Download**, for
   example `Download/PoP` (over USB from a PC, or with any file manager). Copy the whole game folder - the one that
   contains `Prince of Persia.exe` (about 6 GB) - and keep the PC game's folder layout as it is.
   Don't use the Download folder itself or anything under `Android/data`: Android's folder picker doesn't allow those.
3. Start the app. The first start prepares Windows (a few minutes). When it asks for the game files, press
   **Choose game folder**, go to **Download**, open the folder you copied (`PoP`) and press **Use this folder**, then
   **Allow**. The game is copied into the app (enough free space for a second copy is needed while it copies);
   afterwards you can delete `Download/PoP`.
4. Press **Play**.

## Start screen

| Option | |
|---|---|
| Play | starts the game |
| Frame rate | 60 / 120 (only on 120 Hz handhelds such as the Odin 3) |
| Quality | Low / Medium / High |
| GPU driver | Auto (Turnip on Snapdragon, the phone's own driver elsewhere) / Turnip / Phone's own |

Long-press the app icon for: **Odin buttons**, **PlayStation buttons**, **Xbox buttons** (button pictures in the game)
and the **FPS counter**.

## Controls

- AYN Odin and other handhelds: the built-in controls.
- Bluetooth / USB controllers: Xbox, PlayStation and others.
- No controller connected: on-screen touch controls appear by themselves. Drag on the right side of the screen to turn
  the camera.

## Built-in fixes (FSFix)

The game runs with [FSFix](../pc-fix), a fix for the PC release (`xinput1_3.dll`): controller support through SDL, the game's own
button pictures for Odin / Xbox / PlayStation layouts, 60/120 fps frame cap, smooth and sharp menus, close-up camera fix,
skippable logos, a quick quit and more. The Uplay menu entry is hidden and the game runs offline.

## Known issues

- The first start after installing takes a few minutes; the very first game start can rarely stay black after the
  first logo - start it again.
- On the Galaxy S26 the few seconds after the logos and the level loads are slower than on the Odin.
- A torch light below the floor can show through a wall in the first areas (the PC version shows a faint glow there).

## Saves

Saves are kept inside the app. Uninstalling the app removes them together with the copied game.

## Building

See [BUILDING.md](BUILDING.md). Third-party components and licences: [THIRD_PARTY.md](THIRD_PARTY.md).

## Changelog

The full history is in [CHANGELOG.md](CHANGELOG.md). Latest version:

**1.0.65 (2026-11-30)** - the game's own app icon and start screen picture; FSFix 1.0.1 inside.

**1.0.64 (2026-11-30)** - first public release: import your own PC game folder, runs on Snapdragon and non-Snapdragon
phones, touch controls with a smooth swipe camera, Odin / Xbox / PlayStation button pictures.
