// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Evgeny Chasovnikov (EvgC)
// When the window on top of the others is transparent. No Windows API.
#pragma once

struct WindowLook {
    bool on_top = false;
    int inactive_opacity = 85;       // percent, used only on top
    bool bright_on_loss = true;      // opaque while a COM port is lost
    bool fade_after_return = true;   // false: stays opaque until the window is used
};

constexpr int kOpacities[] = {100, 85, 70, 50, 30, 10};  // offered in the menu
constexpr int kMinOpacity = 10;

class WindowOpacity {
public:
    // Returns the opacity in percent. Call it after every change of the arguments.
    int update(const WindowLook& look, bool active, bool port_lost);

private:
    bool alert_ = false;  // a port was lost and the user has not used the window since then
};

// Moving and resizing of a window by the terminal itself.
struct DragRect {
    long left, top, right, bottom;
};
enum DragEdge { kDragMove = 0, kDragLeft = 1, kDragRight = 2, kDragTop = 4, kDragBottom = 8 };  // edges can be combined
// The window after the mouse has moved by the given distance. A side never crosses the smallest size.
DragRect dragged(const DragRect& start, int edges, long x_shift, long y_shift, long min_width, long min_height);
