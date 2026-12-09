#!/bin/sh
# Step 37: builds builds/android_apk/ForgottenSands.apk without Gradle: SDL's Java classes + our activity (javac,
# d8), the manifest and icon (aapt2), the native libraries (stripped libmain.so, libdxcompiler.so, libc++_shared.so),
# zipalign, apksigner (debug key of this project: android/fsrecomp.keystore).
# Run from Git Bash after build_runtime.bat: sh android/build_apk.sh
set -e
A=<project folder>/android
BT=/e/AndroidTools/sdk/build-tools/35.0.0
JAR=/e/AndroidTools/sdk/platforms/android-35/android.jar
JDK=/e/AndroidTools/jdk17/bin
NDK=/e/AndroidTools/sdk/ndk/29.0.14206865
STRIP=$NDK/toolchains/llvm/prebuilt/windows-x86_64/bin/llvm-strip.exe
SDLJ=<project folder>/tools/UnleashedRecomp/thirdparty/SDL/android-project/app/src/main/java
OUT=<project folder>/builds/android_apk
mkdir -p "$OUT"
cd "$OUT"
rm -rf classes dex lib res_c gen && mkdir -p classes dex lib/arm64-v8a res_c gen
echo "[apk] resources"
# PERSONAL_RES=<folder>: a res folder used instead of app/res (the tester's own build with the game's icon taken from his
# disc - never for the public APK)
"$BT/aapt2.exe" compile --dir "${PERSONAL_RES:-$A/app/res}" -o res_c/res.zip
# APK_ASSETS=<folder>: files packed under assets/ (the public release puts the licences there)
"$BT/aapt2.exe" link -o base.apk -I "$JAR" --manifest "$A/app/AndroidManifest.xml" --java gen res_c/res.zip --min-sdk-version 30 --target-sdk-version 34 ${DEBUGGABLE:+--debug-mode}
echo "[apk] java"
"$JDK/javac.exe" -encoding UTF-8 -source 8 -target 8 -nowarn -cp "$JAR" -d classes $(find "$SDLJ" -name '*.java') $(find "$A/app/src" -name '*.java') 2>&1 | grep -v -i "warning\|^Note" || true
java_classes=$(find classes -name '*.class')
"$JDK/java.exe" -cp "$BT/lib/d8.jar" com.android.tools.r8.D8 --lib "$JAR" --min-api 30 --output dex $java_classes
echo "[apk] native libraries"
"$STRIP" --strip-unneeded -o lib/arm64-v8a/libmain.so <project folder>/builds/android_runtime/libmain.so
"$STRIP" --strip-unneeded -o lib/arm64-v8a/libdxcompiler.so <project folder>/builds/android_dxc/lib/libdxcompiler.so
cp "$NDK/toolchains/llvm/prebuilt/windows-x86_64/sysroot/usr/lib/aarch64-linux-android/libc++_shared.so" lib/arm64-v8a/
# Step 38d: libadrenotools' hook libraries (custom GPU drivers), when the runtime was built with it
EXTRA_LIBS=""
for h in $(find <project folder>/builds/android_runtime/adrenotools -name 'lib*hook*.so' 2>/dev/null); do
  "$STRIP" --strip-unneeded -o "lib/arm64-v8a/$(basename "$h")" "$h"
  EXTRA_LIBS="$EXTRA_LIBS lib/arm64-v8a/$(basename "$h")"
done
cp base.apk unsigned.apk
(cd dex && "$JDK/jar.exe" uf ../unsigned.apk classes.dex)
# APK_ASSETS: added with jar (aapt2 -A on Windows stored sub folders as "assets/licenses\x" - Step 37z)
if [ -n "${APK_ASSETS:-}" ]; then
  rm -rf assets_stage && mkdir -p assets_stage/assets && cp -r "$APK_ASSETS"/. assets_stage/assets/
  (cd assets_stage && "$JDK/jar.exe" uf ../unsigned.apk $(find assets -type f))
fi
# native libraries stored uncompressed (extractNativeLibs=false: loaded straight from the APK)
"$JDK/jar.exe" uf0 unsigned.apk lib/arm64-v8a/libmain.so lib/arm64-v8a/libdxcompiler.so lib/arm64-v8a/libc++_shared.so $EXTRA_LIBS
"$BT/zipalign.exe" -f -p 16384 unsigned.apk aligned.apk
if [ ! -f "$A/fsrecomp.keystore" ]; then
  "$JDK/keytool.exe" -genkeypair -keystore "$A/fsrecomp.keystore" -storepass fsrecomp -keypass fsrecomp -alias fsrecomp \
    -keyalg RSA -keysize 2048 -validity 10000 -dname "CN=Forgotten Sands Recompiled" >/dev/null 2>&1
fi
"$JDK/java.exe" -jar "$BT/lib/apksigner.jar" sign --ks "$A/fsrecomp.keystore" --ks-pass pass:fsrecomp --ks-key-alias fsrecomp --out ForgottenSands.apk aligned.apk
ls -la ForgottenSands.apk
