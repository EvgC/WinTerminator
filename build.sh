#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Evgeny Chasovnikov (EvgC)
# Builds WinTerminator.exe on Linux, macOS or Windows (Git Bash). Requires: pip install ziglang
set -e
cd "$(dirname "$0")"
python_command=$(command -v python3 || command -v python)
zig() { "$python_command" -m ziglang "$@"; }
vterm=third_party/libvterm
target="-target x86_64-windows-gnu"
mkdir -p build
zig rc /fo build/app.res /i res res/app.rc
for source in "$vterm"/src/*.c; do
    zig cc $target -O2 -std=c99 -DNDEBUG -I$vterm/include -I$vterm/src -c "$source" -o "build/$(basename "$source" .c).o"
done
zig c++ $target -O2 -std=c++17 -Wall -Wextra -DNDEBUG -DUNICODE -D_UNICODE -DNOMINMAX \
    -I$vterm/include src/*.cpp build/*.o build/app.res -s -Wl,--subsystem,windows -lgdi32 -luser32 -lsetupapi -ladvapi32 -lshell32 -lole32 \
    -o build/WinTerminator.exe
mkdir -p build/lang
cp lang/*.lang build/lang/
echo "build/WinTerminator.exe"
