// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Evgeny Chasovnikov (EvgC)
#include "window_look.h"

#include <algorithm>

int WindowOpacity::update(const WindowLook& look, bool active, bool port_lost) {
    if (!look.on_top || !look.bright_on_loss) alert_ = false;
    else if (port_lost) alert_ = true;
    else if (active || look.fade_after_return) alert_ = false;
    return !look.on_top || active || alert_ ? 100 : look.inactive_opacity;
}

DragRect dragged(const DragRect& start, int edges, long x_shift, long y_shift, long min_width, long min_height) {
    DragRect rect = start;
    if (edges == kDragMove) return {start.left + x_shift, start.top + y_shift, start.right + x_shift, start.bottom + y_shift};
    if (edges & kDragLeft) rect.left = std::min(start.left + x_shift, start.right - min_width);
    if (edges & kDragRight) rect.right = std::max(start.right + x_shift, start.left + min_width);
    if (edges & kDragTop) rect.top = std::min(start.top + y_shift, start.bottom - min_height);
    if (edges & kDragBottom) rect.bottom = std::max(start.bottom + y_shift, start.top + min_height);
    return rect;
}
