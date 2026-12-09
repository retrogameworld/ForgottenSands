@echo off
rem Step 37 (Android port): builds the recompiled game code (builds\ppc) as an Android ARM64 static library
rem into builds\android_ppc (libForgottenSandsPPC.a). Log: logs\android_ppc_build.log
setlocal
set NDK=E:\AndroidTools\sdk\ndk\29.0.14206865
set CMAKEBIN=E:\AndroidTools\sdk\cmake\3.31.6\bin
set OUT=<project folder>\builds\android_ppc
set LOG=<project folder>\logs\android_ppc_build.log
echo [android ppc] configuring... > "%LOG%"
"%CMAKEBIN%\cmake.exe" -S <project folder>\src\ppc_lib -B "%OUT%" -G Ninja -DCMAKE_MAKE_PROGRAM="%CMAKEBIN%\ninja.exe" ^
  -DCMAKE_TOOLCHAIN_FILE="%NDK%\build\cmake\android.toolchain.cmake" -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-30 ^
  -DCMAKE_BUILD_TYPE=Release >> "%LOG%" 2>&1 || (echo Configure failed, see %LOG% & exit /b 1)
echo [android ppc] compiling... >> "%LOG%"
"%CMAKEBIN%\cmake.exe" --build "%OUT%" >> "%LOG%" 2>&1 || (echo Build FAILED, see %LOG% & exit /b 1)
echo Build OK: %OUT%
endlocal
