// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Evgeny Chasovnikov (EvgC)
// Look, size and place of a window.
#pragma once
#include <windows.h>

#include "window_look.h"

// Opacity is in percent. Changes only what differs, so it can be called often.
void apply_window_look(HWND window, const WindowLook& look, int opacity);

struct WindowPlace {
    WINDOWPLACEMENT placement = {};
    RECT rect = {};  // differs from the placement when Windows has snapped the window to an edge
};
WindowPlace window_place(HWND window);
void restore_window(HWND window, const WindowPlace& place);

// Makes the client area of the window equal to the area on the screen.
void fit_client_area(HWND window, const RECT& area);
// Moves the window; a place outside of all monitors is corrected.
void move_window(HWND window, RECT rect);
