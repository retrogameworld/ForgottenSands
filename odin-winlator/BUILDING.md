# Building

The app is a Winlator CMOD APK with this project's code added as one extra dex file (`classes17.dex`), plus its own
app pictures and assets. A build takes a decoded base APK and puts this folder's parts into it.

## You need

- JDK 17, Android SDK build-tools 35.0.0 and platform android-35
- [apktool](https://github.com/iBotPeaches/Apktool) 3.x
- [dex2jar](https://github.com/ThexXTURBOXx/dex2jar) (once, to get the Winlator classes for compiling)
- your own signing key (keytool)

## Steps

1. Download the release APK and decode it, keeping the dex files as they are:
   ```
   java -jar apktool.jar d --no-src -o android/dec ForgottenSands-Winlator-1.0.64.apk
   ```
2. Make the compile classpath from the Winlator dex files (`classes.dex` ... `classes16.dex`; `classes17.dex` is this
   project's code and gets replaced):
   ```
   mkdir android/jar
   d2j-dex2jar android/dec/classes.dex -o android/jar/classes.jar      (and the same for classes2 .. classes16)
   ```
3. Build:
   ```
   export ANDROID_SDK=/path/to/sdk APKTOOL=/path/to/apktool.jar KEYSTORE=/path/to/your.keystore KEYSTORE_PASS=...
   sh android/build.sh 64
   ```
   The APK is written to `out/ForgottenSands-Winlator-1.0.64.apk`.

An APK signed with your own key cannot be installed over the release APK (Android refuses a different signature);
uninstall the release first (this removes the copied game and the saves).

## What is where

| Path | |
|---|---|
| `android/src/com/fsfix/popfs` | the app's own code: start screen, game import (folder / pak), container setup, game session, GPU driver choice, touch camera, HD movie overlay, performance overlay |
| `android/assets/popfs` | Winlator container settings (`container.json`), the game's start-up registry settings, the desktop shortcut, FSFix (`xinput1_3.dll`, `fsfix.ini`, `fix_version.txt`) |
| `android/res/drawable-nodpi` | app icon and start screen picture |
| `android/build.sh` | the build |

## Releasing a new version

1. Add a `## <version> (<date>)` entry with the changes at the top of [CHANGELOG.md](CHANGELOG.md), and update the
   version line and the "Changelog" section of the README.
2. Put the new download into `release/odin-winlator/ForgottenSands-Winlator-<version>.apk` (the public build) of the repository folder.
3. Upload with `upload.bat odin`. The release is tagged `odin-v<version>`, the changelog entry becomes the release
   notes, and the upload stops if that version was already released.
