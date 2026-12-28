// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Evgeny Chasovnikov (EvgC)
#include "window_effects.h"

#include <algorithm>

void apply_window_look(HWND window, const WindowLook& look, int opacity) {
    LONG_PTR style = GetWindowLongPtrW(window, GWL_EXSTYLE);
    if (look.on_top != ((style & WS_EX_TOPMOST) != 0))
        SetWindowPos(window, look.on_top ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    // While transparency may be needed, the window stays layered: switching this style can flicker.
    bool layered = look.on_top && look.inactive_opacity < 100;
    if (layered != ((style & WS_EX_LAYERED) != 0)) {
        // SetWindowPos may have changed the style, so it is read again.
        style = GetWindowLongPtrW(window, GWL_EXSTYLE);
        SetWindowLongPtrW(window, GWL_EXSTYLE, style ^ WS_EX_LAYERED);
        if (!layered) RedrawWindow(window, nullptr, nullptr, RDW_ERASE | RDW_INVALIDATE | RDW_FRAME | RDW_ALLCHILDREN);
    }
    if (!layered) return;
    BYTE wanted = static_cast<BYTE>(opacity * 255 / 100), current = 0;
    DWORD flags = 0;
    if (GetLayeredWindowAttributes(window, nullptr, &current, &flags) && (flags & LWA_ALPHA) && current == wanted) return;
    SetLayeredWindowAttributes(window, 0, wanted, LWA_ALPHA);
}

WindowPlace window_place(HWND window) {
    WindowPlace place;
    place.placement.length = sizeof(place.placement);
    GetWindowPlacement(window, &place.placement);
    GetWindowRect(window, &place.rect);
    return place;
}

void restore_window(HWND window, const WindowPlace& place) {
    bool maximized = place.placement.showCmd == SW_SHOWMAXIMIZED;
    // On the way to a monitor with another scale Windows changes the size, so it is set twice.
    for (int i = 0; i < 2; i++) {
        SetWindowPlacement(window, &place.placement);
        if (!maximized) move_window(window, place.rect);
    }
}

void fit_client_area(HWND window, const RECT& area) {
    if (IsZoomed(window)) ShowWindow(window, SW_SHOWNORMAL);
    RECT outer, client;
    GetWindowRect(window, &outer);
    GetClientRect(window, &client);
    MapWindowPoints(window, nullptr, reinterpret_cast<POINT*>(&client), 2);
    move_window(window, {area.left - (client.left - outer.left), area.top - (client.top - outer.top),
                         area.right + (outer.right - client.right), area.bottom + (outer.bottom - client.bottom)});
}

void move_window(HWND window, RECT rect) {
    MONITORINFO monitor = {};
    monitor.cbSize = sizeof(monitor);
    if (GetMonitorInfoW(MonitorFromRect(&rect, MONITOR_DEFAULTTONEAREST), &monitor)) {
        const RECT& work = monitor.rcWork;
        // The side borders are invisible and may be outside of the screen; the title must stay reachable.
        LONG margin = 100, x_shift = 0, y_shift = 0;
        if (rect.right < work.left + margin) x_shift = work.left + margin - rect.right;
        if (rect.left > work.right - margin) x_shift = work.right - margin - rect.left;
        if (rect.top > work.bottom - margin) y_shift = work.bottom - margin - rect.top;
        if (rect.top + y_shift < work.top) y_shift = work.top - rect.top;
        OffsetRect(&rect, x_shift, y_shift);
    }
    SetWindowPos(window, nullptr, rect.left, rect.top, std::max<LONG>(rect.right - rect.left, 1),
                 std::max<LONG>(rect.bottom - rect.top, 1), SWP_NOZORDER | SWP_NOACTIVATE);
}
