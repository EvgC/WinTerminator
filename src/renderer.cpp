// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Evgeny Chasovnikov (EvgC)
#include "renderer.h"

#include <algorithm>

#include "language.h"

namespace {
constexpr COLORREF kForeground = RGB(204, 204, 204);
constexpr COLORREF kBackground = RGB(12, 12, 12);
constexpr COLORREF kSelection = RGB(38, 79, 120);
constexpr COLORREF kCursorColor = RGB(230, 230, 230);
constexpr COLORREF kTitleActive = RGB(176, 32, 40);
constexpr COLORREF kTitleReceiving = RGB(24, 98, 160);
constexpr COLORREF kTitleInactive = RGB(62, 66, 74);
constexpr COLORREF kButton = RGB(86, 92, 104);
constexpr COLORREF kInputBackground = RGB(30, 32, 38);
constexpr COLORREF kInputBorder = RGB(90, 94, 102);
constexpr COLORREF kPrompt = RGB(120, 190, 255);
constexpr COLORREF kScrollTrack = RGB(24, 24, 24);
constexpr COLORREF kScrollThumb = RGB(96, 96, 96);

int CALLBACK font_found(const LOGFONTW*, const TEXTMETRICW*, DWORD, LPARAM result) {
    *reinterpret_cast<bool*>(result) = true;
    return 0;
}

const wchar_t* choose_font(HDC context) {
    static const wchar_t* const kCandidates[] = {L"Consolas", L"Cascadia Mono", L"DejaVu Sans Mono"};
    for (const wchar_t* name : kCandidates) {
        LOGFONTW query = {};
        query.lfCharSet = DEFAULT_CHARSET;
        lstrcpynW(query.lfFaceName, name, LF_FACESIZE);
        bool found = false;
        EnumFontFamiliesExW(context, &query, font_found, reinterpret_cast<LPARAM>(&found), 0);
        if (found) return name;
    }
    return L"Courier New";
}

// Characters that GDI does not reorder and draws in exactly one cell.
bool is_simple(const Cell& cell) {
    uint32_t code_point = cell.chars[0];
    return cell.width == 1 && !cell.chars[1] && (code_point < 0x0590 || (code_point >= 0x2010 && code_point < 0x2600));
}

void append_utf16(uint32_t code_point, std::wstring& output) {
    if (code_point >= 0x10000) {
        code_point -= 0x10000;
        output += static_cast<wchar_t>(0xD800 + (code_point >> 10));
        output += static_cast<wchar_t>(0xDC00 + (code_point & 0x3FF));
    } else {
        output += static_cast<wchar_t>(code_point);
    }
}
}  // namespace

void fill_rect(HDC context, const PaneRect& rect, COLORREF color) {
    RECT native = {rect.left, rect.top, rect.right, rect.bottom};
    SetBkColor(context, color);
    ExtTextOutW(context, 0, 0, ETO_OPAQUE, &native, nullptr, 0, nullptr);
}

std::wstring to_wide(const std::string& utf8) {
    int length = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    std::wstring wide(length, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), wide.data(), length);
    return wide;
}

std::string to_utf8(const std::wstring& wide) {
    int source_length = static_cast<int>(wide.size());
    int length = WideCharToMultiByte(CP_UTF8, 0, wide.data(), source_length, nullptr, 0, nullptr, nullptr);
    std::string utf8(length, '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), source_length, utf8.data(), length, nullptr, nullptr);
    return utf8;
}

Renderer::~Renderer() { release_fonts(); }

void Renderer::release_fonts() {
    for (HFONT& font : fonts_) {
        if (font) DeleteObject(font);
        font = nullptr;
    }
    if (title_font_) DeleteObject(title_font_);
    title_font_ = nullptr;
}

void Renderer::set_scale(int dpi, int font_points) {
    release_fonts();
    dpi_ = dpi;
    HDC context = GetDC(nullptr);
    const wchar_t* face = choose_font(context);
    int height = -MulDiv(font_points, dpi, 72);
    for (int style = 0; style < 4; style++)
        fonts_[style] = CreateFontW(height, 0, 0, 0, (style & 1) ? FW_BOLD : FW_NORMAL, (style & 2) != 0, FALSE,
                                    FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                    CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, face);
    title_font_ = CreateFontW(-MulDiv(9, dpi, 72), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                              OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    HGDIOBJ previous = SelectObject(context, fonts_[0]);
    TEXTMETRICW metrics = {};
    GetTextMetricsW(context, &metrics);
    SIZE digit = {};
    GetTextExtentPoint32W(context, L"0", 1, &digit);
    cell_width_ = std::max(1L, digit.cx);
    cell_height_ = std::max(1L, metrics.tmHeight);
    SelectObject(context, title_font_);
    GetTextMetricsW(context, &metrics);
    title_height_ = metrics.tmHeight + scaled(4);
    SelectObject(context, previous);
    ReleaseDC(nullptr, context);
}

PaneRect Renderer::scrollbar_rect(const PaneRect& pane) const {
    PaneRect rect = pane;
    rect.top = std::min(pane.bottom, pane.top + title_height_);
    rect.left = std::max(pane.left, pane.right - scaled(10));
    return rect;
}

PaneRect Renderer::grid_rect(const PaneRect& pane) const {
    PaneRect rect = pane;
    rect.top = std::min(pane.bottom, pane.top + title_height_);
    rect.left = std::min(pane.right, pane.left + scaled(3));
    rect.right = std::max(rect.left, scrollbar_rect(pane).left);
    return rect;
}

PaneRect Renderer::scrollbar_thumb(const PaneRect& pane, const TerminalScreen& screen) const {
    PaneRect track = scrollbar_rect(pane);
    int64_t total = screen.scrollback_size() + screen.rows();
    int size = static_cast<int>(track.height() * static_cast<int64_t>(screen.rows()) / total);
    size = std::min(track.height(), std::max(size, scaled(20)));
    int travel = track.height() - size;
    int above = screen.scrollback_size() - screen.scroll_offset();
    int position = screen.scrollback_size() ? static_cast<int>(static_cast<int64_t>(travel) * above / screen.scrollback_size()) : 0;
    return {track.left + scaled(2), track.top + position, track.right - scaled(1), track.top + position + size};
}

void Renderer::draw_run(HDC context, const std::vector<Cell>& cells, int from, int to, int left, int top,
                        COLORREF foreground, COLORREF background) {
    std::wstring text;
    std::vector<int> advances;
    for (int column = from; column < to; column++) {
        const Cell& cell = cells[column];
        if (cell.width == 0 && column > from) continue;
        size_t before = text.size();
        if (!cell.chars[0] || (cell.flags & kCellConceal)) text += L' ';
        else
            for (uint32_t code_point : cell.chars)
                if (code_point) append_utf16(code_point, text);
        advances.push_back(cell_width_ * std::max<int>(1, cell.width));
        advances.resize(advances.size() + (text.size() - before - 1), 0);
    }
    uint8_t flags = cells[from].flags;
    SelectObject(context, fonts_[((flags & kCellBold) ? 1 : 0) | ((flags & kCellItalic) ? 2 : 0)]);
    SetTextColor(context, foreground);
    SetBkColor(context, background);
    RECT area = {left + from * cell_width_, top, left + to * cell_width_, top + cell_height_};
    ExtTextOutW(context, area.left, top, ETO_OPAQUE | ETO_CLIPPED, &area, text.data(),
                static_cast<UINT>(text.size()), advances.data());
    int thickness = std::max(1, scaled(1));
    if (flags & kCellUnderline)
        fill_rect(context, {static_cast<int>(area.left), top + cell_height_ - thickness - 1,
                            static_cast<int>(area.right), top + cell_height_ - 1}, foreground);
    if (flags & kCellStrike)
        fill_rect(context, {static_cast<int>(area.left), top + cell_height_ / 2,
                            static_cast<int>(area.right), top + cell_height_ / 2 + thickness}, foreground);
}

static void resolve_colors(const Cell& cell, bool selected, COLORREF& foreground, COLORREF& background) {
    foreground = cell.foreground == kDefaultColor ? kForeground : cell.foreground;
    background = cell.background == kDefaultColor ? kBackground : cell.background;
    if (cell.flags & kCellReverse) std::swap(foreground, background);
    if (selected) {
        if (cell.flags & kCellReverse) foreground = kForeground;
        background = kSelection;
    }
}

void Renderer::draw_row(HDC context, const TerminalScreen& screen, int row, int left, int top) {
    int64_t line = screen.view_top() + row;
    screen.read_line(line, cells_);
    int columns = static_cast<int>(cells_.size());
    int from = 0;
    while (from < columns) {
        const Cell& first = cells_[from];
        bool selected = screen.is_selected({line, from});
        COLORREF foreground, background;
        resolve_colors(first, selected, foreground, background);
        int to = from + 1;
        if (is_simple(first)) {
            while (to < columns && is_simple(cells_[to]) && cells_[to].flags == first.flags &&
                   cells_[to].foreground == first.foreground && cells_[to].background == first.background &&
                   screen.is_selected({line, to}) == selected) to++;
        } else {
            while (to < columns && cells_[to].width == 0) to++;
        }
        draw_run(context, cells_, from, to, left, top, foreground, background);
        from = to;
    }
}

void Renderer::draw_cursor(HDC context, const PaneView& view, const PaneRect& grid) {
    const TerminalScreen& screen = *view.screen;
    if (!screen.cursor_visible()) return;
    VTermPos position = screen.cursor();
    int row = position.row + screen.scroll_offset();
    if (row >= screen.rows()) return;
    int column = std::min(position.col, screen.columns() - 1);
    screen.read_line(screen.live_top() + position.row, cells_);
    if (cells_[column].width == 0 && column > 0) column--;
    int width = cell_width_ * std::max<int>(1, cells_[column].width);
    PaneRect cell = {grid.left + column * cell_width_, grid.top + row * cell_height_, 0, 0};
    cell.right = cell.left + width;
    cell.bottom = cell.top + cell_height_;
    int thickness = std::max(1, scaled(1));
    if (!view.active && !view.receiving) {
        fill_rect(context, {cell.left, cell.top, cell.right, cell.top + thickness}, kCursorColor);
        fill_rect(context, {cell.left, cell.bottom - thickness, cell.right, cell.bottom}, kCursorColor);
        fill_rect(context, {cell.left, cell.top, cell.left + thickness, cell.bottom}, kCursorColor);
        fill_rect(context, {cell.right - thickness, cell.top, cell.right, cell.bottom}, kCursorColor);
    } else if (screen.cursor_shape() == VTERM_PROP_CURSORSHAPE_UNDERLINE) {
        fill_rect(context, {cell.left, cell.bottom - 2 * thickness, cell.right, cell.bottom}, kCursorColor);
    } else if (screen.cursor_shape() == VTERM_PROP_CURSORSHAPE_BAR_LEFT) {
        fill_rect(context, {cell.left, cell.top, cell.left + 2 * thickness, cell.bottom}, kCursorColor);
    } else {
        int end = column + 1;
        while (end < screen.columns() && cells_[end].width == 0) end++;
        draw_run(context, cells_, column, end, grid.left, cell.top, kBackground, kCursorColor);
    }
}

PaneRect Renderer::button_rect(const PaneRect& pane, const std::wstring& caption) const {
    HDC context = GetDC(nullptr);
    HGDIOBJ previous = SelectObject(context, title_font_);
    SIZE size = {};
    GetTextExtentPoint32W(context, caption.data(), static_cast<int>(caption.size()), &size);
    SelectObject(context, previous);
    ReleaseDC(nullptr, context);
    int right = pane.right - scaled(2);
    return {std::max(pane.left, right - static_cast<int>(size.cx) - scaled(16)), pane.top + scaled(1), right,
            pane.top + title_height_ - scaled(1)};
}

// One line; long text scrolls so that the cursor stays visible.
void Renderer::draw_input(HDC context, const PaneView& view, const PaneRect& field) {
    int saved = SaveDC(context);
    fill_rect(context, field, kInputBackground);
    fill_rect(context, {field.left, field.top, field.right, field.top + scaled(1)}, kInputBorder);
    SelectObject(context, fonts_[0]);
    SetBkMode(context, TRANSPARENT);
    int top = field.top + scaled(5), left = field.left + scaled(4);
    auto width_of = [&](const std::wstring& text) {
        SIZE size = {};
        GetTextExtentPoint32W(context, text.data(), static_cast<int>(text.size()), &size);
        return static_cast<int>(size.cx);
    };
    SetTextColor(context, kPrompt);
    TextOutW(context, left, top, view.prompt.data(), static_cast<int>(view.prompt.size()));
    left += width_of(view.prompt);
    IntersectClipRect(context, left, field.top, field.right, field.bottom);

    const std::u32string& text = view.input->text();
    std::wstring wide = to_wide(code_points_to_utf8(text));
    int cursor = width_of(to_wide(code_points_to_utf8(text.substr(0, view.input->cursor()))));
    int shift = std::max(0, cursor + cell_width_ + scaled(4) - (field.right - left));
    SetTextColor(context, kForeground);
    ExtTextOutW(context, left - shift, top, 0, nullptr, wide.data(), static_cast<UINT>(wide.size()), nullptr);
    if (view.active) {
        int position = left - shift + cursor;
        fill_rect(context, {position, top, position + std::max(2, scaled(2)), top + cell_height_}, kCursorColor);
    }
    RestoreDC(context, saved);
}

void Renderer::draw_pane(HDC context, const PaneView& view) {
    const TerminalScreen& screen = *view.screen;
    PaneRect pane = view.rect;
    int saved = SaveDC(context);
    IntersectClipRect(context, pane.left, pane.top, pane.right, pane.bottom);
    SetTextAlign(context, TA_LEFT | TA_TOP);

    PaneRect title = pane;
    title.bottom = std::min(pane.bottom, pane.top + title_height_);
    COLORREF title_color = view.active ? kTitleActive : view.receiving ? kTitleReceiving : kTitleInactive;
    fill_rect(context, title, title_color);
    SelectObject(context, title_font_);
    SetBkMode(context, TRANSPARENT);
    SetTextColor(context, RGB(255, 255, 255));
    std::wstring caption = view.title + L"   " + std::to_wstring(screen.columns()) + L"x" + std::to_wstring(screen.rows());
    if (screen.scroll_offset())
        caption += L"   " + to_wide(translate(Text::kPaneScrolled, {std::to_string(screen.scroll_offset())}));
    RECT title_area = {title.left + scaled(6), title.top, title.right - scaled(4), title.bottom};
    if (!view.button.empty()) {
        PaneRect button = button_rect(pane, view.button);
        fill_rect(context, button, kButton);
        SetBkMode(context, TRANSPARENT);
        RECT button_area = {button.left, button.top, button.right, button.bottom};
        DrawTextW(context, view.button.data(), static_cast<int>(view.button.size()), &button_area,
                  DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX);
        title_area.right = button.left - scaled(4);
    }
    DrawTextW(context, caption.data(), static_cast<int>(caption.size()), &title_area,
              DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    SetBkMode(context, OPAQUE);

    if (view.input) {
        pane.bottom = std::max(pane.top, pane.bottom - input_height());
        draw_input(context, view, {pane.left, pane.bottom, pane.right, view.rect.bottom});
    }
    PaneRect grid = grid_rect(pane);
    for (int row = 0; row < screen.rows(); row++)
        draw_row(context, screen, row, grid.left, grid.top + row * cell_height_);
    int text_right = grid.left + screen.columns() * cell_width_;
    int text_bottom = grid.top + screen.rows() * cell_height_;
    fill_rect(context, {pane.left, grid.top, grid.left, pane.bottom}, kBackground);
    if (text_right < grid.right) fill_rect(context, {text_right, grid.top, grid.right, pane.bottom}, kBackground);
    if (text_bottom < pane.bottom) fill_rect(context, {grid.left, text_bottom, grid.right, pane.bottom}, kBackground);
    if (!view.input) draw_cursor(context, view, grid);

    fill_rect(context, scrollbar_rect(pane), kScrollTrack);
    if (screen.scrollback_size()) fill_rect(context, scrollbar_thumb(pane, screen), kScrollThumb);
    RestoreDC(context, saved);
}
