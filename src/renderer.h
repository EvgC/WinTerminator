// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 WinTerminator authors
// GDI drawing: fonts, character grid, pane titles.
#pragma once
#include <windows.h>

#include <string>
#include <vector>

#include "layout.h"
#include "terminal_screen.h"

struct PaneView {
    const TerminalScreen* screen;
    PaneRect rect;
    std::wstring title;
    bool active;     // the pane has input focus
    bool receiving;  // receives input in broadcast mode
};

class Renderer {
public:
    ~Renderer();
    void set_scale(int dpi, int font_points);
    int scaled(int value) const { return MulDiv(value, dpi_, 96); }
    int cell_width() const { return cell_width_; }
    int cell_height() const { return cell_height_; }
    int title_height() const { return title_height_; }

    // Rectangles of the pane parts.
    PaneRect grid_rect(const PaneRect& pane) const;
    PaneRect scrollbar_rect(const PaneRect& pane) const;
    PaneRect scrollbar_thumb(const PaneRect& pane, const TerminalScreen& screen) const;

    void draw_pane(HDC context, const PaneView& view);

private:
    void release_fonts();
    void draw_row(HDC context, const TerminalScreen& screen, int row, int left, int top);
    void draw_cursor(HDC context, const PaneView& view, const PaneRect& grid);
    void draw_run(HDC context, const std::vector<Cell>& cells, int from, int to, int left, int top,
                  COLORREF foreground, COLORREF background);

    int dpi_ = 96;
    int cell_width_ = 8, cell_height_ = 16, title_height_ = 20;
    HFONT fonts_[4] = {};  // bit 0 = bold, bit 1 = italic
    HFONT title_font_ = nullptr;
    std::vector<Cell> cells_;
};

void fill_rect(HDC context, const PaneRect& rect, COLORREF color);
std::wstring to_wide(const std::string& utf8);
std::string to_utf8(const std::wstring& wide);
