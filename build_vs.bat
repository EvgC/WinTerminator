@echo off
rem SPDX-License-Identifier: GPL-3.0-or-later
rem Copyright (C) 2026 Evgeny Chasovnikov (EvgC)
rem Build with Visual Studio 2019 or newer (Desktop development with C++).
cd /d "%~dp0"
rem A 32-bit developer prompt is not enough: only x64 is supported.
if /i "%VSCMD_ARG_TGT_ARCH%"=="x64" goto build
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" goto no_compiler
set "VSPATH="
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSPATH=%%i"
if not defined VSPATH goto no_compiler
call "%VSPATH%\VC\Auxiliary\Build\vcvars64.bat" >nul || goto no_compiler

:build
set VTERM=third_party\libvterm
set OUT=build\vs
if not exist %OUT% mkdir %OUT%
del /q %OUT%\*.obj 2>nul
rem The resource file holds the icon, the version and the manifest.
rc /nologo /i res /fo %OUT%\app.res res\app.rc || exit /b 1
cl /nologo /c /O2 /MT /utf-8 /DNDEBUG /D_CRT_SECURE_NO_WARNINGS /I%VTERM%\include /I%VTERM%\src /Fo%OUT%\ %VTERM%\src\*.c || exit /b 1
cl /nologo /c /O2 /MT /utf-8 /std:c++17 /EHsc /W3 /DNDEBUG /D_CRT_SECURE_NO_WARNINGS /DUNICODE /D_UNICODE /DNOMINMAX /I%VTERM%\include /Fo%OUT%\ src\*.cpp || exit /b 1
link /nologo /SUBSYSTEM:WINDOWS /MACHINE:X64 /MANIFEST:NO /OUT:build\WinTerminator.exe %OUT%\*.obj %OUT%\app.res gdi32.lib user32.lib setupapi.lib advapi32.lib shell32.lib ole32.lib || exit /b 1
if not exist build\lang mkdir build\lang
copy /y lang\*.lang build\lang >nul || exit /b 1
echo build\WinTerminator.exe
exit /b 0

:no_compiler
echo Visual Studio C++ tools were not found.
exit /b 1
