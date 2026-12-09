# Third-party components

The app is built on Winlator; the APK contains the following components, unchanged unless noted. Their source code is
available from the projects below.

| Component | Licence | Source |
|---|---|---|
| Winlator CMOD (the app framework: X server, container setup, input controls) | MIT | https://github.com/coffincolors/winlator |
| Winlator (original project the CMOD is based on) | LGPL-2.1 | https://github.com/brunodev85/winlator |
| Wine / Proton 9.0 (x86_64 and arm64ec builds shipped with Winlator CMOD) | LGPL-2.1 | https://www.winehq.org, https://github.com/ValveSoftware/Proton |
| box64 (0.3.x / 0.4.x builds shipped with Winlator CMOD) | MIT | https://github.com/ptitSeb/box64 |
| DXVK (2.4.1 and other builds shipped with Winlator CMOD) | zlib | https://github.com/doitsujin/dxvk |
| Mesa Turnip Vulkan driver (T26 build by Mr_Purple_666, Mesa 26.1) | MIT | https://gitlab.freedesktop.org/mesa/mesa |
| FEX-Emu (FEXCore, shipped with Winlator CMOD) | MIT | https://github.com/FEX-Emu/FEX |
| SDL 3 (inside FSFix, xinput1_3.dll) | zlib | https://github.com/libsdl-org/SDL |

This project's own code (`android/src`, `android/build.sh`) is under the GPL-3.0 licence in [LICENSE](LICENSE).

*Prince of Persia: The Forgotten Sands* and its pictures and logos belong to Ubisoft. The app icon and start screen
picture (`android/res/drawable-nodpi`) come from the game. No game files are included; you need your own copy of the
PC game.
