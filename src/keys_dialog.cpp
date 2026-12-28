// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Evgeny Chasovnikov (EvgC)
#include "keys_dialog.h"

#include <algorithm>
#include <string>

#include "language.h"
#include "renderer.h"

namespace {
struct Row {
    const wchar_t* keys;  // null: the text is in mouse
    Text mouse;
    Text action;
};

// Text::kCount means "not used".
const Row kRows[] = {
    {L"Ctrl+Shift+O", Text::kCount, Text::kMenuSplitTopBottom},
    {L"Ctrl+Shift+E", Text::kCount, Text::kMenuSplitLeftRight},
    {L"Ctrl+Shift+W", Text::kCount, Text::kKeysClose},
    {L"Ctrl+Shift+X", Text::kCount, Text::kMenuZoom},
    {L"Ctrl+Shift+M", Text::kCount, Text::kMenuMini},
    {L"Alt+\u2190 \u2191 \u2192 \u2193", Text::kCount, Text::kKeysNeighbour},
    {L"Ctrl+Shift+\u2190 \u2191 \u2192 \u2193", Text::kCount, Text::kKeysBorder},
    {L"Alt+A / Alt+O", Text::kCount, Text::kKeysBroadcast},
    {L"Ctrl+Shift+S", Text::kCount, Text::kKeysLastPort},
    {L"Ctrl+Shift+R", Text::kCount, Text::kSerialReconnect},
    {L"Ctrl+Shift+C", Text::kCount, Text::kMenuCopy},
    {L"Ctrl+Shift+V", Text::kCount, Text::kMenuPaste},
    {L"Shift+PageUp / PageDown", Text::kCount, Text::kKeysScroll},
    {L"Ctrl+Shift+Home / End", Text::kCount, Text::kKeysScrollEnds},
    {L"Ctrl++ / Ctrl+- / Ctrl+0", Text::kCount, Text::kKeysFont},
    {nullptr, Text::kKeysMenuClick, Text::kKeysMenu},
    {nullptr, Text::kKeysRightClick, Text::kMenuPaste},
    {nullptr, Text::kKeysMiddleClick, Text::kKeysPasteSelected},
};
constexpr int kRowHeight = 22, kMargin = 14, kGap = 24;

struct Dialog {
    HWND owner = nullptr;
    HFONT font = nullptr;
    int dpi = 96;

    int scaled(int value) const { return MulDiv(value, dpi, 96); }

    HWND add(HWND window, const wchar_t* type, const std::wstring& caption, DWORD style, int id, RECT area) {
        HWND control = CreateWindowExW(0, type, caption.c_str(), WS_CHILD | WS_VISIBLE | style, area.left, area.top,
                                       area.right - area.left, area.bottom - area.top, window,
                                       reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
        SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
        return control;
    }

    static std::wstring keys_of(const Row& row) {
        return row.mouse == Text::kCount ? row.keys : to_wide(translate(row.mouse));
    }

    // The width depends on the language, so it is measured.
    void create_controls(HWND window) {
        LOGFONTW description = {};
        description.lfHeight = -MulDiv(9, dpi, 72);
        description.lfCharSet = DEFAULT_CHARSET;
        description.lfQuality = CLEARTYPE_QUALITY;
        lstrcpynW(description.lfFaceName, L"Segoe UI", LF_FACESIZE);
        font = CreateFontIndirectW(&description);
        HDC context = GetDC(window);
        HGDIOBJ previous = SelectObject(context, font);
        auto width_of = [&](const std::wstring& text) {
            SIZE size = {};
            GetTextExtentPoint32W(context, text.c_str(), static_cast<int>(text.size()), &size);
            return static_cast<int>(size.cx) + scaled(4);
        };
        int keys_width = 0, action_width = 0;
        for (const Row& row : kRows) {
            keys_width = std::max(keys_width, width_of(keys_of(row)));
            action_width = std::max(action_width, width_of(to_wide(translate(row.action))));
        }
        SelectObject(context, previous);
        ReleaseDC(window, context);

        int left = scaled(kMargin), top = scaled(kMargin), height = scaled(kRowHeight);
        int action_left = left + keys_width + scaled(kGap), right = action_left + action_width;
        for (const Row& row : kRows) {
            add(window, L"STATIC", keys_of(row), SS_LEFT | SS_NOPREFIX, -1, {left, top, left + keys_width, top + height});
            add(window, L"STATIC", to_wide(translate(row.action)), SS_LEFT | SS_NOPREFIX, -1,
                {action_left, top, right, top + height});
            top += height;
        }
        top += scaled(8);
        HWND button = add(window, L"BUTTON", L"OK", BS_DEFPUSHBUTTON | WS_TABSTOP, IDOK,
                          {right - scaled(90), top, right, top + scaled(28)});
        SetFocus(button);

        RECT frame = {0, 0, right + scaled(kMargin), top + scaled(28 + kMargin)}, parent;
        AdjustWindowRectEx(&frame, static_cast<DWORD>(GetWindowLongW(window, GWL_STYLE)), FALSE,
                           static_cast<DWORD>(GetWindowLongW(window, GWL_EXSTYLE)));
        GetWindowRect(owner, &parent);
        int width = frame.right - frame.left, window_height = frame.bottom - frame.top;
        // The terminal can be small and stand in a corner: keep the whole list on the screen.
        MONITORINFO monitor = {};
        monitor.cbSize = sizeof(monitor);
        GetMonitorInfoW(MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST), &monitor);
        const RECT& work = monitor.rcWork;
        int x_pos = static_cast<int>(parent.left + parent.right - width) / 2;
        int y_pos = static_cast<int>(parent.top + parent.bottom - window_height) / 2;
        x_pos = std::max<int>(work.left, std::min<int>(x_pos, work.right - width));
        y_pos = std::max<int>(work.top, std::min<int>(y_pos, work.bottom - window_height));
        SetWindowPos(window, nullptr, x_pos, y_pos, width, window_height, SWP_NOZORDER | SWP_NOACTIVATE);
    }

    static INT_PTR CALLBACK procedure(HWND window, UINT message, WPARAM wide, LPARAM low) {
        if (message == WM_INITDIALOG) {
            SetWindowTextW(window, to_wide(translate(Text::kMenuKeys)).c_str());
            reinterpret_cast<Dialog*>(low)->create_controls(window);
            return FALSE;  // the focus is already set
        }
        if (message != WM_COMMAND || (LOWORD(wide) != IDOK && LOWORD(wide) != IDCANCEL)) return FALSE;
        EndDialog(window, IDOK);
        return TRUE;
    }
};
}  // namespace

void show_keys(HWND owner) {
    Dialog dialog;
    dialog.owner = owner;
    HDC context = GetDC(owner);
    dialog.dpi = GetDeviceCaps(context, LOGPIXELSY);
    ReleaseDC(owner, context);
    // An empty template: controls are created in WM_INITDIALOG. It is followed by an empty menu, class and title.
    struct {
        DLGTEMPLATE header;
        WORD menu, window_class, title;
    } layout = {};
    layout.header.style = WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME;
    DialogBoxIndirectParamW(GetModuleHandleW(nullptr), &layout.header, owner, Dialog::procedure,
                            reinterpret_cast<LPARAM>(&dialog));
    if (dialog.font) DeleteObject(dialog.font);
}
