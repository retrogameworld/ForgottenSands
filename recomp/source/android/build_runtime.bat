@echo off
rem Step 37 (Android port): builds the runtime as libmain.so for Android ARM64 into builds\android_runtime.
rem Needs builds\android_ppc (build_ppc.bat). Log: logs\android_runtime_build.log
rem "build_runtime.bat k" keeps going after errors (to see them all).
setlocal
set NDK=E:\AndroidTools\sdk\ndk\29.0.14206865
set CMAKEBIN=E:\AndroidTools\sdk\cmake\3.31.6\bin
set OUT=<project folder>\builds\android_runtime
set LOG=<project folder>\logs\android_runtime_build.log
set KEEP=
if /i "%~1"=="k" set KEEP=-- -k 0
echo [android runtime] configuring... > "%LOG%"
"%CMAKEBIN%\cmake.exe" -S <project folder>\src -B "%OUT%" -G Ninja -DCMAKE_MAKE_PROGRAM="%CMAKEBIN%\ninja.exe" ^
  -DCMAKE_TOOLCHAIN_FILE="%NDK%\build\cmake\android.toolchain.cmake" -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-30 ^
  -DANDROID_STL=c++_shared -DCMAKE_BUILD_TYPE=RelWithDebInfo >> "%LOG%" 2>&1 || (echo Configure failed, see %LOG% & exit /b 1)
echo [android runtime] compiling... >> "%LOG%"
"%CMAKEBIN%\cmake.exe" --build "%OUT%" --target ForgottenSandsRecomp %KEEP% >> "%LOG%" 2>&1 || (echo Build FAILED, see %LOG% & exit /b 1)
echo Build OK: %OUT%\libmain.so
endlocal
