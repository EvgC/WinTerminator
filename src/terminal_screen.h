// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Evgeny Chasovnikov (EvgC)
// Screen of one pane: libvterm, scrollback, selection, input encoding. No Windows API.
#pragma once
#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <vector>

// The Windows SDK (rpcndr.h) defines "small" as char, and vterm.h has a field with this name.
#undef small
#include "vterm.h"

constexpr uint32_t kDefaultColor = 0xFF000000;  // "default color" marker, otherwise 0x00BBGGRR

enum CellFlags : uint8_t {
    kCellBold = 1, kCellItalic = 2, kCellUnderline = 4, kCellStrike = 8,
    kCellReverse = 16, kCellConceal = 32,
};

struct Cell {
    uint32_t chars[3] = {0, 0, 0};  // base character and up to two combining ones
    uint32_t foreground = kDefaultColor;
    uint32_t background = kDefaultColor;
    uint8_t width = 1;              // 0 = right half of a wide character
    uint8_t flags = 0;
};

struct TextPosition {
    int64_t line = 0;  // line number counted from the start of the session
    int column = 0;
    bool operator<(const TextPosition& other) const {
        return line != other.line ? line < other.line : column < other.column;
    }
    bool operator==(const TextPosition& other) const {
        return line == other.line && column == other.column;
    }
};

class TerminalScreen {
public:
    TerminalScreen(int rows, int columns, size_t max_scrollback);
    ~TerminalScreen();
    TerminalScreen(const TerminalScreen&) = delete;
    TerminalScreen& operator=(const TerminalScreen&) = delete;

    std::function<void(const char*, size_t)> on_send;  // bytes for the program in the pane
    std::function<void()> on_bell;

    void feed(const char* bytes, size_t length);
    void resize(int rows, int columns);
    // Keep long lines whole when the width changes. Only for text that nobody else redraws, like a COM port log.
    void set_reflow(bool enabled) { reflow_ = enabled; }
    // With reflow: wrap long lines, or keep them in one row with the end hidden behind the right edge.
    void set_wrap(bool wrap);
    int rows() const { return rows_; }
    int columns() const { return view_columns_; }

    // Scrolling. offset = how many lines the view is above the bottom.
    int scroll_offset() const { return scroll_offset_; }
    int scrollback_size() const { return static_cast<int>(scrollback_.size()); }
    void scroll_by(int lines_up);
    void scroll_to(int offset);

    int64_t first_line() const { return evicted_; }
    int64_t live_top() const { return evicted_ + static_cast<int64_t>(scrollback_.size()); }
    int64_t view_top() const { return live_top() - scroll_offset_; }
    // Always returns exactly columns() cells.
    void read_line(int64_t line, std::vector<Cell>& cells) const;

    // Selection: both ends are inclusive.
    void select(TextPosition anchor, TextPosition head);
    void select_word(TextPosition position);
    void select_line(int64_t line);
    void clear_selection() { has_selection_ = false; }
    bool has_selection() const { return has_selection_; }
    bool is_selected(TextPosition position) const;
    std::string selected_text() const;  // UTF-8, lines separated by \n

    // Text of the whole pane for saving, UTF-8. In the alternate screen only the scrollback is taken.
    std::string history_text() const;
    // Puts saved text into the scrollback and leaves the screen empty. Call before the program starts.
    void restore_history(const std::string& text);
    // While frozen, output changes the screen but not the scrollback.
    void freeze_scrollback(bool frozen) { scrollback_frozen_ = frozen; }

    // Lines like "c:\work>command" that the cursor has left since the last call, wrapped rows joined.
    std::vector<std::string> take_prompt_lines();
    // Forgets the lines above the cursor.
    void skip_prompt_lines() { prompt_scan_line_ = cursor_line_start(); }

    // Input.
    void send_key(VTermKey key, VTermModifier modifiers);
    void send_char(uint32_t code_point, bool alt);
    void send_raw(const char* bytes, size_t length);
    void paste(const std::u32string& text);
    void send_mouse(int row, int column, int button, bool pressed, VTermModifier modifiers);
    void send_mouse_move(int row, int column, VTermModifier modifiers);
    void focus_changed(bool focused);

    int mouse_mode() const { return mouse_mode_; }
    bool alternate_screen() const { return alternate_screen_; }
    bool cursor_visible() const { return cursor_visible_; }
    int cursor_shape() const { return cursor_shape_; }
    VTermPos cursor() const;
    const std::string& title() const { return title_; }

private:
    struct ScrollbackLine {
        std::vector<Cell> cells;
        bool continuation = false;
        int width = 0;  // columns of the pane when the line was stored
    };
    using Cells = std::vector<Cell>;
    int text_width(int view_columns) const;
    void read_row(int64_t line, int columns, Cells& cells) const;
    void rewrap(int rows, int columns);
    static void trim_blank_tail(Cells& cells);
    static std::string as_input(const Cells& cells);
    static Cell convert(const VTermScreenCell& source);
    static uint32_t convert_color(const VTermScreen* screen, VTermColor color);
    bool is_continuation(int64_t line) const;
    bool is_joined(int64_t line) const;
    int64_t cursor_line_start() const;
    uint32_t char_at(int64_t line, int column) const;
    void append_line_text(int64_t line, int from, int to, bool trim, std::string& output) const;

    static int handle_push_line(int columns, const VTermScreenCell* cells, bool continuation, void* user);
    static int handle_clear_scrollback(void* user);
    static int handle_property(VTermProp property, VTermValue* value, void* user);
    static int handle_bell(void* user);
    static void handle_output(const char* bytes, size_t length, void* user);

    VTerm* vterm_ = nullptr;
    VTermScreen* screen_ = nullptr;
    VTermState* state_ = nullptr;
    int rows_, columns_;  // columns_ is the width of the text, it can be greater than the visible one
    int view_columns_;
    size_t max_scrollback_;
    std::deque<ScrollbackLine> scrollback_;
    int64_t evicted_ = 0;
    int scroll_offset_ = 0;
    bool scrollback_frozen_ = false;
    bool reflow_ = false, wrap_ = false;
    int64_t prompt_scan_line_ = 0;
    bool has_selection_ = false;
    TextPosition selection_start_, selection_end_;
    std::string title_, title_buffer_;
    bool cursor_visible_ = true, alternate_screen_ = false;
    int cursor_shape_ = VTERM_PROP_CURSORSHAPE_BLOCK;
    int mouse_mode_ = VTERM_PROP_MOUSE_NONE;
};

void append_utf8(uint32_t code_point, std::string& output);
