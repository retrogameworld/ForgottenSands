# Changelog

All releases of Forgotten Sands Winlator. The newest version is at the top. Versions before 1.0.64 were private
builds for the AYN Odin 3.

## 1.0.65 (2026-11-30)

- Changed: the game's own app icon and start screen picture.
- Changed: FSFix 1.0.1 inside (the PC fix, https://github.com/retrogameworld/ForgottenSandsPCFix).

## 1.0.64 (2026-11-30) - first public release

- New: the game is imported from your own PC game folder (**Choose game folder**); no game files are shipped. Any copy
  of the PC release with `Prince of Persia.exe` in its main folder works. Importing a `PoPTFS.pak` still works too.
- New: runs on phones without a Snapdragon chip. The GPU driver is picked by itself (Turnip on Snapdragon, the phone's
  own driver elsewhere) and can be changed on the start screen (**GPU driver**). On Samsung's Xclipse GPU, DXVK's
  graphics pipeline libraries are turned off (the game would stop at start otherwise).
- New: on-screen touch controls when no controller is connected (Winlator's virtual gamepad), with a smooth swipe
  camera: drag on the right side of the screen.
- New: Odin / Xbox / PlayStation button pictures (long-press the app icon). The Odin pictures are made on the device
  from the game's own icons (A/B and X/Y swapped), so no game pictures are shipped.
- Fixed: the sharp menu pictures and the Odin button pictures were never used on Android (the fix only swapped textures
  in the managed pool, which the Android path moves).
- Changed: the HD movies are only used on 120 Hz handhelds (Odin 3); phones play the game's own movies (on the S26 the
  HD movies made the start crawl).
- Changed: DXVK strict float emulation with the Turnip driver.
- Changed: own app pictures (no game art), the app is no longer marked debuggable.
- The app's code was rebuilt from the last private build (1.0.52), whose build folder had been lost.

## Earlier private builds (AYN Odin 3)

- 1.0.52 (2026-11-24): last private build.
- 1.0.50: crackling sound fixed (a normal Android audio stream instead of AAudio MMAP).
- 1.0.44: post effects at medium.
- 1.0.36: box64 0.4.2 (fixed flickering).
