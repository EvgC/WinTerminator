#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Evgeny Chasovnikov (EvgC)
# Core tests on the current system. Requires gcc and g++.
set -e
cd "$(dirname "$0")"
vterm=third_party/libvterm
mkdir -p build/tests
for source in "$vterm"/src/*.c; do
    gcc -g -fsanitize=address,undefined -std=c99 -I$vterm/include -I$vterm/src -c "$source" -o "build/tests/$(basename "$source" .c).o"
done
g++ -g -std=c++17 -Wall -Wextra -fsanitize=address,undefined -I$vterm/include tests/test_core.cpp src/layout.cpp \
    src/terminal_screen.cpp src/language.cpp src/session.cpp src/line_editor.cpp src/serial_config.cpp src/window_look.cpp build/tests/*.o -o build/tests/test_core
./build/tests/test_core
