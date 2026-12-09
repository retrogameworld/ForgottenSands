#!/bin/sh
# Builds the app (package com.fsfix.popsand) from a decoded base APK plus this folder's code, pictures and assets.
#   sh android/build.sh <n>        -> out/ForgottenSands-Winlator-1.0.<n>.apk (versionCode 100+n)
# Needs (see BUILDING.md): JDK 17, Android SDK build-tools 35 + platform android-35, apktool 3.x,
# android/dec = a release APK decoded with `apktool d --no-src`, android/jar = the Winlator classes as jars,
# and your own signing key (an update only installs over an APK signed with the same key).
set -e
N=${1:?version number, e.g. 64}
HERE=$(cd "$(dirname "$0")" && pwd)
cd "$HERE"
: "${ANDROID_SDK:?set ANDROID_SDK to your Android SDK folder}"
: "${APKTOOL:?set APKTOOL to apktool.jar}"
: "${KEYSTORE:?set KEYSTORE to your keystore}" "${KEYSTORE_PASS:?set KEYSTORE_PASS}"
BT="$ANDROID_SDK/build-tools/35.0.0"
JAR="$ANDROID_SDK/platforms/android-35/android.jar"
OUT=${OUT_APK:-$HERE/../out/ForgottenSands-Winlator-1.0.$N.apk}
SEP=":"; case "$(uname -s)" in MINGW*|MSYS*|CYGWIN*) SEP=";";; esac

# this project's pictures and app assets over the base
cp res/drawable-nodpi/* dec/res/drawable-nodpi/
mkdir -p dec/assets/popfs && cp assets/popfs/* dec/assets/popfs/
rm -rf dec/assets/popfs/odin_icons
sed -i 's/android:debuggable="true"/android:debuggable="false"/' dec/AndroidManifest.xml
sed -i "s/versionCode: .*/versionCode: $((100 + N))/; s/versionName: .*/versionName: 1.0.$N/" dec/apktool.yml

# our code -> classes17.dex (the base's classes.dex .. classes16.dex are Winlator CMOD)
CP="$JAR"; for j in jar/*.jar; do CP="$CP$SEP$j"; done
rm -rf out_cls out_dex && mkdir -p out_cls out_dex
javac -source 8 -target 8 -nowarn -encoding UTF-8 -cp "$CP" -d out_cls src/com/fsfix/popfs/*.java
java -cp "$BT/lib/d8.jar" com.android.tools.r8.D8 --release --lib "$JAR" $(for j in jar/*.jar; do printf -- '--classpath %s ' "$j"; done) --min-api 26 --output out_dex $(find out_cls -name '*.class')
cp out_dex/classes.dex dec/classes17.dex

java -jar "$APKTOOL" b dec -o out_unsigned.apk
"$BT/zipalign" -f -p 4 out_unsigned.apk out_aligned.apk
mkdir -p "$(dirname "$OUT")"
java -jar "$BT/lib/apksigner.jar" sign --ks "$KEYSTORE" --ks-pass "pass:$KEYSTORE_PASS" --out "$OUT" out_aligned.apk
rm -f out_unsigned.apk out_aligned.apk "$OUT.idsig"
ls -la "$OUT"
