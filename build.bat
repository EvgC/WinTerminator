@echo off
rem SPDX-License-Identifier: GPL-3.0-or-later
rem Copyright (C) 2026 Evgeny Chasovnikov (EvgC)
rem Build on Windows. Needs Python: pip install ziglang
cd /d "%~dp0"
set VTERM=third_party\libvterm
if not exist build mkdir build
python -m ziglang rc /fo build\app.res /i res res\app.rc || exit /b 1
for %%f in (%VTERM%\src\*.c) do python -m ziglang cc -target x86_64-windows-gnu -O2 -std=c99 -DNDEBUG -I%VTERM%\include -I%VTERM%\src -c %%f -o build\%%~nf.o || exit /b 1
setlocal enabledelayedexpansion
set OBJS=
for %%f in (build\*.o) do set OBJS=!OBJS! %%f
python -m ziglang c++ -target x86_64-windows-gnu -O2 -std=c++17 -DNDEBUG -DUNICODE -D_UNICODE -DNOMINMAX -I%VTERM%\include src\main.cpp src\window_look.cpp src\window_effects.cpp src\keys_dialog.cpp src\renderer.cpp src\conpty_session.cpp src\serial_session.cpp src\serial_dialog.cpp src\serial_config.cpp src\line_editor.cpp src\process_directory.cpp src\language.cpp src\settings.cpp src\session.cpp src\layout.cpp src\terminal_screen.cpp %OBJS% build\app.res -s -Wl,--subsystem,windows -lgdi32 -luser32 -lsetupapi -ladvapi32 -lshell32 -lole32 -o build\WinTerminator.exe || exit /b 1
if not exist build\lang mkdir build\lang
copy /y lang\*.lang build\lang >nul || exit /b 1
echo build\WinTerminator.exe
