@echo off
rem Step 37: runs build_ffmpeg.sh (Git Bash) inside the Visual Studio environment, so FFmpeg's small helper tools
rem can be compiled for Windows with LLVM clang while the libraries are compiled for Android with the NDK.
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || (echo vcvars64 failed & exit /b 1)
set TMPDIR=<project folder>/builds/tmp
set TEMP=<project folder>\builds\tmp
set TMP=<project folder>\builds\tmp
set HOSTCC=C:/PROGRA~1/LLVM/bin/clang.exe
"C:\Program Files\Git\bin\bash.exe" <project folder>/android/build_ffmpeg.sh
