#!/bin/sh
# Step 37 (Android port): a small static FFmpeg (LGPL) for Android ARM64 with only what the game needs:
# Bink video + Bink audio (movies, through the Bink demuxer) and XMA1/XMA2 (sound). Output: builds/android_ffmpeg
# (include/, lib/libav*.a). Run from Git Bash: sh android/build_ffmpeg.sh   Log: logs/android_ffmpeg_build.log
set -e
NDK=E:/AndroidTools/sdk/ndk/29.0.14206865
TC=$NDK/toolchains/llvm/prebuilt/windows-x86_64/bin
MAKE=$NDK/prebuilt/windows-x86_64/bin/make.exe
SRC=<project folder>/tools/ffmpeg-src
OUT=<project folder>/builds/android_ffmpeg
BUILD=<project folder>/builds/android_ffmpeg_build
LOG=<project folder>/logs/android_ffmpeg_build.log
mkdir -p "$BUILD" "$OUT"
cd "$BUILD"
{
"$SRC/configure" --prefix="$OUT" --target-os=android --arch=aarch64 --enable-cross-compile \
  --cc="$TC/aarch64-linux-android30-clang.cmd" --cxx="$TC/aarch64-linux-android30-clang++.cmd" \
  --ar="$TC/llvm-ar.exe" --ranlib="$TC/llvm-ranlib.exe" --strip="$TC/llvm-strip.exe" --nm="$TC/llvm-nm.exe" \
  --enable-static --disable-shared --enable-pic --disable-programs --disable-doc --disable-everything \
  --disable-avdevice --disable-avfilter --disable-swscale --disable-network --disable-autodetect \
  --enable-avcodec --enable-avformat --enable-avutil --enable-swresample \
  --enable-decoder=bink,binkaudio_rdft,binkaudio_dct,xma1,xma2,wmapro \
  --enable-demuxer=bink --enable-protocol=file --enable-neon --enable-asm \
  --host-cc="${HOSTCC:-clang}" --extra-cflags="-O2 -fPIC -ffile-prefix-map=<project folder>=."
# configure writes MSYS paths (/e/...); the NDK's make.exe is a native Windows program and needs E:/...
sed -i 's|<project folder>|<project folder>|g; s|/e/AndroidTools|E:/AndroidTools|g' Makefile ffbuild/config.mak
"$MAKE" -j16
"$MAKE" install
} > "$LOG" 2>&1
echo "FFmpeg for Android: $OUT"
