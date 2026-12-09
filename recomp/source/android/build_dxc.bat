@echo off
rem Step 37 (Android port): builds DirectXShaderCompiler (tools\dxc-src, v1.8.2505.1) as libdxcompiler.so for
rem Android ARM64. DXC is LLVM-based: its code generators (llvm-tblgen, clang-tblgen) are built for Windows first
rem (builds\dxc_host), then the library with the NDK (builds\android_dxc_build -> builds\android_dxc\lib).
rem Logs: logs\dxc_host_build.log, logs\dxc_android_build.log
setlocal
set NDK=E:\AndroidTools\sdk\ndk\29.0.14206865
set CMAKEBIN=E:\AndroidTools\sdk\cmake\3.31.6\bin
set SRC=<project folder>\tools\dxc-src
set HOST=<project folder>\builds\dxc_host
set OUT=<project folder>\builds\android_dxc_build
set LOGH=<project folder>\logs\dxc_host_build.log
set LOGA=<project folder>\logs\dxc_android_build.log

if exist "%HOST%\bin\clang-tblgen.exe" goto android
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || (echo vcvars64 failed & exit /b 1)
echo [dxc host] configuring... > "%LOGH%"
"%CMAKEBIN%\cmake.exe" -S "%SRC%" -B "%HOST%" -G Ninja -DCMAKE_MAKE_PROGRAM="%CMAKEBIN%\ninja.exe" -C "%SRC%\cmake\caches\PredefinedParams.cmake" ^
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=cl -DCMAKE_CXX_COMPILER=cl -DLLVM_INCLUDE_TESTS=OFF -DHLSL_INCLUDE_TESTS=OFF -DSPIRV_BUILD_TESTS=OFF >> "%LOGH%" 2>&1 || (echo Host configure failed, see %LOGH% & exit /b 1)
"%CMAKEBIN%\cmake.exe" --build "%HOST%" --target llvm-tblgen clang-tblgen >> "%LOGH%" 2>&1 || (echo Host build failed, see %LOGH% & exit /b 1)

:android
echo [dxc android] configuring... > "%LOGA%"
"%CMAKEBIN%\cmake.exe" -S "%SRC%" -B "%OUT%" -G Ninja -DCMAKE_MAKE_PROGRAM="%CMAKEBIN%\ninja.exe" -C "%SRC%\cmake\caches\PredefinedParams.cmake" ^
  -DCMAKE_TOOLCHAIN_FILE="%NDK%\build\cmake\android.toolchain.cmake" -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-30 -DANDROID_STL=c++_shared ^
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_FLAGS="-Wno-invalid-specialization -ffile-prefix-map=<project folder>=." -DCMAKE_C_FLAGS="-ffile-prefix-map=<project folder>=." -DLLVM_TABLEGEN="%HOST%\bin\llvm-tblgen.exe" -DCLANG_TABLEGEN="%HOST%\bin\clang-tblgen.exe" ^
  -DLLVM_INCLUDE_TESTS=OFF -DHLSL_INCLUDE_TESTS=OFF -DSPIRV_BUILD_TESTS=OFF -DLLVM_ENABLE_TERMINFO=OFF -DLLVM_ENABLE_ZLIB=OFF ^
  -DLLVM_INFERRED_HOST_TRIPLE=aarch64-linux-android -DLLVM_HOST_TRIPLE=aarch64-linux-android -DLLVM_DEFAULT_TARGET_TRIPLE=dxil-ms-dx >> "%LOGA%" 2>&1 || (echo Android configure failed, see %LOGA% & exit /b 1)
"%CMAKEBIN%\cmake.exe" --build "%OUT%" --target dxcompiler >> "%LOGA%" 2>&1 || (echo Android build failed, see %LOGA% & exit /b 1)
if not exist <project folder>\builds\android_dxc\lib mkdir <project folder>\builds\android_dxc\lib
copy /y "%OUT%\lib\libdxcompiler.so" <project folder>\builds\android_dxc\lib\ >nul
echo Build OK: <project folder>\builds\android_dxc\lib\libdxcompiler.so
endlocal
