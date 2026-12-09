# Changelog

All releases of Forgotten Sands Android Recomp. The newest version is at the top.

## 1.4.7 (2026-12-04)

- Fixed: every checkpoint left an old save behind (about 1 MB each), so the save folder kept growing. Old saves are
  now deleted again, like on the console, but only after the new save has been written completely, so a crash while
  saving can never lose your progress. Saves left over from earlier versions are cleared at your first save on this
  version; the save the game loads is always kept.
- Fixed: a system function the game uses to compare file paths always answered "equal". It now compares them
  properly.
- Tested: longer play sessions (15-20 minutes of continuous play) without crashes and without memory growth.

## 1.4.6 (2026-12-04)

- Fixed: bought upgrades, XP and level were lost after quitting and restarting the game (reported on GitHub). The
  game keeps them in the Xbox profile, not in the save file, and writes them there every time it saves. That data was
  thrown away, so every restart began again at level 0 with nothing bought. It is now kept in the app's `user` folder
  (`profile_settings.bin`) and given back to the game at the next start. Progress from before this version was never
  stored, so XP and upgrades are kept from your first save on 1.4.6 onwards.

## 1.4.5 (2026-12-03)

- Fixed: Upgrade Points did not add up (reported on GitHub). Levelling up showed the "new Upgrade Points" message, but
  the Upgrade Menu always said 0 points, so nothing could be bought. A piece of the game's code that tells which
  upgrades are already bought was translated wrongly, so 11 of the upgrades counted as bought and used up every point
  earned. Points earned before this version are not lost: they show up in the Upgrade Menu after updating.

## 1.4.4 (2026-11-30)

- Changed: the Adreno 730 GPU (Snapdragon 8 Gen 1 / 8+ Gen 1, for example the OnePlus 11R; reported on GitHub) lacks
  the same Vulkan feature as the Adreno 6xx GPUs (64-bit shader integers). The README said all Adreno 7xx GPUs have it;
  it now lists the Adreno 730 with the devices that can try a custom Turnip driver (Settings > GPU driver), and the
  message the game shows at start says so too. No other changes.

## 1.4.3 (2026-11-28)

- Fixed: stuttering sound (about a quarter of the sound missing, the same at 30 and 60 fps) on phones that give the
  game their normal sound output instead of the low-latency one, for example the iQOO Neo 10R (reported on GitHub, with
  logs - thank you). Such phones take the sound in 40 ms chunks and refill their buffer in one go, and the game did not
  keep enough sound ready for that. It now keeps that buffer's worth ready on those phones. Phones on the low-latency
  path (AYN Odin 3, Galaxy S26) are unchanged.

## 1.4.2 (2026-11-28)

- Fixed: stuttering sound on phones where the game runs below 60 fps (reported on GitHub). When the phone was busy,
  the game's own sound-mixing thread got no more time than any other part of the game and fell behind, and pieces of
  the sound were skipped to stay in sync. It now gets audio priority and stays off the phone's slow cores. In a test
  under heavy load, eight times less sound was skipped. Devices that already ran fine are unchanged.

## 1.4.1 (2026-11-27)

- Fixed: crackling sound on slower devices such as the Retroid Pocket 5 (reported on GitHub). The sound buffer was
  sized for fast devices; when the sound keeps running short, it now grows by itself (up to about a tenth of a second,
  still in sync), and on devices with much slower efficiency cores the sound no longer runs on those cores. Fast devices
  like the AYN Odin 3 and the Galaxy S26 are unchanged.

## 1.4 (2026-11-27)

- New: achievements. The game's 40 Xbox 360 achievements now unlock as you play. A notice with the achievement's icon,
  name and gamerscore appears at the top of the screen for a few seconds. Story achievements you passed before this
  version can unlock soon after you continue your save.
- New: **Achievements** on the start screen lists all of them: unlocked ones first with their date, the others with
  their description (story ones stay hidden until unlocked), and the totals.
- New: Settings > **Reset achievements** clears all achievements (after a confirmation). Your game saves are not
  touched.
- Removed: the "Uplay - Action completed" popup at the top right of the screen (left over from the game's Uplay
  rewards, which no longer exist).

## 1.3 (2026-11-27)

- Fixed: since 1.1 enemies did not attack and jars could not be broken (reported on GitHub). The memory change of 1.1
  placed the game's memory blocks directly one after another, which the game does not expect; there is a little room
  between them again. The memory fix of 1.1 (no more running out of memory) stays.

## 1.2 (2026-11-27)

- New, experimental: Settings > GPU driver. Devices whose own GPU driver lacks what the game needs (Adreno 6xx such as
  the Retroid Pocket 5 or Poco F3: no 64-bit shader integers) can load a custom Vulkan driver package (.zip), for
  example a Mesa Turnip build of the kind Android emulators use. The app does not include a driver. If the custom
  driver cannot be used, the game says so and uses the device's own driver. If the game freezes or closes before it
  has run for 2 minutes with the custom driver, the next start switches back to the device's own driver and says why.
- The frame rate counter shows the custom driver's name while one is in use.

## 1.1 (2026-11-26)

- Fixed: walls, floors and stairs of some rooms were invisible later in the game (you saw the desert backdrop
  through them; first seen in the courtyard after the gate). Reported on a Poco F5 (GitHub issue #2), reproduced
  and fixed on the AYN Odin 3.
- Fixed: the game's memory filled up as you played on, which could make level parts go missing or crash the game after
  a few minutes in some areas. It now uses about half as much of the console's memory.
- If your GPU or its driver lacks something the game needs, the game now says so on screen (and in
  `ForgottenSandsRecomp.log`) instead of staying on a black screen (GitHub issue #1, Retroid Pocket 5). A GPU that
  stops responding is reported the same way instead of freezing.
- If unpacking the disc image is interrupted (app closed, phone asleep), the half-unpacked files are no longer used;
  the app asks for the disc image again. The screen stays on while unpacking.

## 1.0 (2026-11-25)

First Android release.

- Native Android port (64-bit ARM, Vulkan) of Prince of Persia: The Forgotten Sands (Xbox 360), made by static
  recompilation - not an emulator.
- Runs from your own disc image: pick the `.iso` at the first start and it is unpacked once into the app's folder.
- 60 fps on the AYN Odin 3 and the Samsung Galaxy S26 (the only devices it was tested on).
- On-screen touch controls when no controller is used: floating move stick, face buttons, d-pad, shoulder buttons,
  START / SELECT, and swipe-to-look camera with adjustable speed (slow / normal / fast) and invert (up-down,
  left-right, both).
- Controllers: the Odin's built-in controls and any controller Android recognises; button pictures for Odin, Xbox and
  PlayStation layouts.
- Settings screen on the start screen: resolution, frame rate (30 / 60 / 120 / no limit), smooth edges, button
  pictures, touch controls, touch camera speed and invert, vibration, frame rate counter.
- Wide phone screens: the game's 16:9 picture is kept in shape and centred (no stretching).
- Shaders are built in the background and kept in a cache, so later starts and revisited areas load smoothly.
- Faster on phones: less work per frame on the game's main thread, the screen runs at 60 Hz for even frame pacing.
- Fixes found on the way: sunlight flicker on walls (Adreno GPUs), thin lines at the screen edges, a rare crash in the
  sound engine.
