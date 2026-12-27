// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 WinTerminator authors
#include "terminal_screen.h"

#include <algorithm>
#include <cstring>

namespace {
constexpr uint32_t kWideRightHalf = 0xFFFFFFFFu;  // libvterm marks the right half this way

const uint8_t kPalette[16][3] = {
    {12, 12, 12}, {197, 15, 31}, {19, 161, 14}, {193, 156, 0},
    {0, 85, 218}, {136, 23, 152}, {58, 150, 221}, {204, 204, 204},
    {118, 118, 118}, {231, 72, 86}, {22, 198, 12}, {249, 241, 165},
    {59, 120, 255}, {180, 0, 158}, {97, 214, 214}, {242, 242, 242},
};

bool is_word_char(uint32_t code_point) {
    if (code_point == 0 || code_point == ' ') return false;
    if (code_point >= 0x80) return code_point < 0x2500 || code_point > 0x259F;
    return !std::strchr("\"'`()[]{}<>|;,&*?!", static_cast<int>(code_point));
}
}  // namespace

void append_utf8(uint32_t code_point, std::string& output) {
    if (code_point < 0x80) {
        output += static_cast<char>(code_point);
    } else if (code_point < 0x800) {
        output += static_cast<char>(0xC0 | (code_point >> 6));
        output += static_cast<char>(0x80 | (code_point & 0x3F));
    } else if (code_point < 0x10000) {
        output += static_cast<char>(0xE0 | (code_point >> 12));
        output += static_cast<char>(0x80 | ((code_point >> 6) & 0x3F));
        output += static_cast<char>(0x80 | (code_point & 0x3F));
    } else {
        output += static_cast<char>(0xF0 | (code_point >> 18));
        output += static_cast<char>(0x80 | ((code_point >> 12) & 0x3F));
        output += static_cast<char>(0x80 | ((code_point >> 6) & 0x3F));
        output += static_cast<char>(0x80 | (code_point & 0x3F));
    }
}

TerminalScreen::TerminalScreen(int rows, int columns, size_t max_scrollback)
    : rows_(rows), columns_(columns), max_scrollback_(max_scrollback) {
    vterm_ = vterm_new(rows, columns);
    vterm_set_utf8(vterm_, 1);
    vterm_output_set_callback(vterm_, handle_output, this);
    state_ = vterm_obtain_state(vterm_);
    screen_ = vterm_obtain_screen(vterm_);

    static const VTermScreenCallbacks kCallbacks = [] {
        VTermScreenCallbacks callbacks = {};
        callbacks.settermprop = handle_property;
        callbacks.bell = handle_bell;
        callbacks.sb_clear = handle_clear_scrollback;
        callbacks.sb_pushline4 = handle_push_line;
        // sb_popline is left unset on purpose: ConPTY does not know about our scrollback, so
        // pulling lines back on screen when the window grows would desync the coordinates.
        return callbacks;
    }();
    vterm_screen_set_callbacks(screen_, &kCallbacks, this);
    vterm_screen_callbacks_has_pushline4(screen_);
    vterm_screen_enable_altscreen(screen_, 1);
    for (int i = 0; i < 16; i++) {
        VTermColor color;
        vterm_color_rgb(&color, kPalette[i][0], kPalette[i][1], kPalette[i][2]);
        vterm_state_set_palette_color(state_, i, &color);
    }
    vterm_screen_reset(screen_, 1);
}

TerminalScreen::~TerminalScreen() { vterm_free(vterm_); }

void TerminalScreen::feed(const char* bytes, size_t length) {
    vterm_input_write(vterm_, bytes, length);
    vterm_screen_flush_damage(screen_);
}

void TerminalScreen::resize(int rows, int columns) {
    rows = std::max(rows, 1);
    columns = std::max(columns, 2);
    if (rows == rows_ && columns == columns_) return;
    rows_ = rows;
    columns_ = columns;
    vterm_set_size(vterm_, rows, columns);
    vterm_screen_flush_damage(screen_);
    clear_selection();
}

void TerminalScreen::scroll_by(int lines_up) { scroll_to(scroll_offset_ + lines_up); }

void TerminalScreen::scroll_to(int offset) {
    scroll_offset_ = std::clamp(offset, 0, scrollback_size());
}

uint32_t TerminalScreen::convert_color(const VTermScreen* screen, VTermColor color) {
    if (VTERM_COLOR_IS_DEFAULT_FG(&color) || VTERM_COLOR_IS_DEFAULT_BG(&color)) return kDefaultColor;
    vterm_screen_convert_color_to_rgb(screen, &color);
    return color.rgb.red | (color.rgb.green << 8) | (color.rgb.blue << 16);
}

Cell TerminalScreen::convert(const VTermScreenCell& source) {
    Cell cell;
    if (source.chars[0] == kWideRightHalf) {
        cell.width = 0;
    } else {
        cell.width = static_cast<uint8_t>(source.width);
        for (int i = 0; i < 3 && source.chars[i]; i++) cell.chars[i] = source.chars[i];
    }
    if (source.attrs.bold) cell.flags |= kCellBold;
    if (source.attrs.italic) cell.flags |= kCellItalic;
    if (source.attrs.underline) cell.flags |= kCellUnderline;
    if (source.attrs.strike) cell.flags |= kCellStrike;
    if (source.attrs.reverse) cell.flags |= kCellReverse;
    if (source.attrs.conceal) cell.flags |= kCellConceal;
    return cell;
}

void TerminalScreen::read_line(int64_t line, std::vector<Cell>& cells) const {
    cells.assign(columns_, Cell{});
    if (line < first_line()) return;
    if (line < live_top()) {
        const std::vector<Cell>& stored = scrollback_[static_cast<size_t>(line - evicted_)].cells;
        std::copy_n(stored.begin(), std::min(stored.size(), cells.size()), cells.begin());
        return;
    }
    int row = static_cast<int>(line - live_top());
    if (row >= rows_) return;
    for (int column = 0; column < columns_; column++) {
        VTermScreenCell source;
        if (!vterm_screen_get_cell(screen_, VTermPos{row, column}, &source)) continue;
        cells[column] = convert(source);
        cells[column].foreground = convert_color(screen_, source.fg);
        cells[column].background = convert_color(screen_, source.bg);
    }
}

int TerminalScreen::handle_push_line(int columns, const VTermScreenCell* cells, bool continuation, void* user) {
    auto* self = static_cast<TerminalScreen*>(user);
    if (self->max_scrollback_ == 0 || self->scrollback_frozen_) return 1;
    ScrollbackLine line;
    line.continuation = continuation;
    line.cells.reserve(columns);
    for (int column = 0; column < columns; column++) {
        Cell cell = convert(cells[column]);
        cell.foreground = convert_color(self->screen_, cells[column].fg);
        cell.background = convert_color(self->screen_, cells[column].bg);
        line.cells.push_back(cell);
    }
    // Do not store the empty tail of a line: saves memory.
    while (!line.cells.empty()) {
        const Cell& last = line.cells.back();
        if (last.chars[0] || last.width != 1 || last.flags || last.background != kDefaultColor) break;
        line.cells.pop_back();
    }
    line.cells.shrink_to_fit();
    self->scrollback_.push_back(std::move(line));
    if (self->scroll_offset_ > 0) self->scroll_offset_++;  // the view stays in place
    if (self->scrollback_.size() > self->max_scrollback_) {
        self->scrollback_.pop_front();
        self->evicted_++;
    }
    self->scroll_offset_ = std::min(self->scroll_offset_, self->scrollback_size());
    return 1;
}

int TerminalScreen::handle_clear_scrollback(void* user) {
    auto* self = static_cast<TerminalScreen*>(user);
    if (self->scrollback_frozen_) return 1;
    self->evicted_ += static_cast<int64_t>(self->scrollback_.size());
    self->scrollback_.clear();
    self->scroll_offset_ = 0;
    self->clear_selection();
    return 1;
}

int TerminalScreen::handle_property(VTermProp property, VTermValue* value, void* user) {
    auto* self = static_cast<TerminalScreen*>(user);
    switch (property) {
        case VTERM_PROP_TITLE:
            if (value->string.initial) self->title_buffer_.clear();
            if (self->title_buffer_.size() < 1024) self->title_buffer_.append(value->string.str, value->string.len);
            if (value->string.final) self->title_ = self->title_buffer_;
            break;
        case VTERM_PROP_CURSORVISIBLE: self->cursor_visible_ = value->boolean != 0; break;
        case VTERM_PROP_CURSORSHAPE: self->cursor_shape_ = value->number; break;
        case VTERM_PROP_MOUSE: self->mouse_mode_ = value->number; break;
        case VTERM_PROP_ALTSCREEN:
            self->alternate_screen_ = value->boolean != 0;
            self->scroll_offset_ = 0;
            self->clear_selection();
            break;
        default: break;
    }
    return 1;
}

int TerminalScreen::handle_bell(void* user) {
    auto* self = static_cast<TerminalScreen*>(user);
    if (self->on_bell) self->on_bell();
    return 1;
}

void TerminalScreen::handle_output(const char* bytes, size_t length, void* user) {
    auto* self = static_cast<TerminalScreen*>(user);
    if (self->on_send) self->on_send(bytes, length);
}

VTermPos TerminalScreen::cursor() const {
    VTermPos position;
    vterm_state_get_cursorpos(state_, &position);
    return position;
}

void TerminalScreen::select(TextPosition anchor, TextPosition head) {
    selection_start_ = std::min(anchor, head);
    selection_end_ = std::max(anchor, head);
    has_selection_ = true;
}

void TerminalScreen::select_word(TextPosition position) {
    std::vector<Cell> cells;
    read_line(position.line, cells);
    int column = std::clamp(position.column, 0, columns_ - 1);
    auto in_word = [&](int index) {
        if (cells[index].width == 0 && index > 0) index--;
        return is_word_char(cells[index].chars[0]);
    };
    int from = column, to = column;
    if (in_word(column)) {
        while (from > 0 && in_word(from - 1)) from--;
        while (to + 1 < columns_ && in_word(to + 1)) to++;
    }
    select({position.line, from}, {position.line, to});
}

void TerminalScreen::select_line(int64_t line) { select({line, 0}, {line, columns_ - 1}); }

bool TerminalScreen::is_selected(TextPosition position) const {
    return has_selection_ && !(position < selection_start_) && !(selection_end_ < position);
}

bool TerminalScreen::is_continuation(int64_t line) const {
    if (line < first_line()) return false;
    if (line < live_top()) return scrollback_[static_cast<size_t>(line - evicted_)].continuation;
    int64_t row = line - live_top();
    if (row >= rows_) return false;
    return vterm_state_get_lineinfo(state_, static_cast<int>(row))->continuation;
}

void TerminalScreen::append_line_text(int64_t line, int from, int to, bool trim, std::string& output) const {
    std::vector<Cell> cells;
    read_line(line, cells);
    std::string text;
    size_t significant = 0;
    for (int column = from; column <= to && column < columns_; column++) {
        const Cell& cell = cells[column];
        if (cell.width == 0) continue;
        if (!cell.chars[0]) {
            text += ' ';
            continue;
        }
        for (uint32_t code_point : cell.chars)
            if (code_point) append_utf8(code_point, text);
        if (cell.chars[0] != ' ') significant = text.size();
    }
    if (trim) text.resize(significant);
    output += text;
}

std::string TerminalScreen::selected_text() const {
    std::string output;
    if (!has_selection_) return output;
    int64_t from_line = std::max(selection_start_.line, first_line());
    int64_t to_line = std::min(selection_end_.line, live_top() + rows_ - 1);
    for (int64_t line = from_line; line <= to_line; line++) {
        int from = line == selection_start_.line ? selection_start_.column : 0;
        int to = line == selection_end_.line ? selection_end_.column : columns_ - 1;
        // Join a line that was wrapped at the pane width.
        bool wrapped = line < to_line && is_continuation(line + 1);
        append_line_text(line, from, to, !wrapped, output);
        if (line < to_line && !wrapped) output += '\n';
    }
    return output;
}

uint32_t TerminalScreen::char_at(int64_t line, int column) const {
    if (line < first_line() || column < 0) return 0;
    if (line < live_top()) {
        const std::vector<Cell>& cells = scrollback_[static_cast<size_t>(line - evicted_)].cells;
        return static_cast<size_t>(column) < cells.size() ? cells[column].chars[0] : 0;
    }
    VTermScreenCell cell;
    int row = static_cast<int>(line - live_top());
    if (row >= rows_ || column >= columns_ || !vterm_screen_get_cell(screen_, VTermPos{row, column}, &cell)) return 0;
    return cell.chars[0];
}

// The line continues the previous one. ConPTY does not always mark this, so a full previous row counts too.
bool TerminalScreen::is_joined(int64_t line) const {
    if (line <= first_line()) return false;
    uint32_t last = char_at(line - 1, columns_ - 1);
    return is_continuation(line) || (last != 0 && last != ' ');
}

int64_t TerminalScreen::cursor_line_start() const {
    constexpr int kMaxJoinedRows = 100;
    int64_t line = live_top() + cursor().row;
    for (int i = 0; i < kMaxJoinedRows && is_joined(line); i++) line--;
    return line;
}

std::vector<std::string> TerminalScreen::take_prompt_lines() {
    std::vector<std::string> found;
    if (alternate_screen_) return found;
    int64_t end = cursor_line_start();
    // The cursor went up: the screen was cleared or redrawn, look at all of it.
    int64_t start = prompt_scan_line_ > end ? live_top() : prompt_scan_line_;
    for (int64_t line = std::max(start, first_line()); line < end; line++) {
        if (char_at(line, 1) != ':' || char_at(line, 2) != '\\' || is_joined(line)) continue;
        std::string text;
        int64_t last = line;
        while (last + 1 < end && is_joined(last + 1)) last++;
        for (int64_t part = line; part <= last; part++) append_line_text(part, 0, columns_ - 1, part == last, text);
        found.push_back(text);
        line = last;
    }
    prompt_scan_line_ = end;
    return found;
}

std::string TerminalScreen::history_text() const {
    int64_t last_line = live_top() - 1;
    if (!alternate_screen_) {
        for (int row = rows_ - 1; row >= 0 && last_line < live_top(); row--) {
            std::string text;
            append_line_text(live_top() + row, 0, columns_ - 1, true, text);
            if (!text.empty()) last_line = live_top() + row;
        }
    }
    std::string output;
    for (int64_t line = first_line(); line <= last_line; line++) {
        bool wrapped = line < last_line && is_continuation(line + 1);
        append_line_text(line, 0, columns_ - 1, !wrapped, output);
        if (line < last_line && !wrapped) output += '\n';
    }
    return output;
}

void TerminalScreen::restore_history(const std::string& text) {
    if (text.empty()) return;
    std::string bytes;
    for (char symbol : text) {
        if (symbol == '\n') bytes += "\r\n";
        else if (static_cast<unsigned char>(symbol) >= 0x20 && symbol != 0x7F) bytes += symbol;
    }
    bytes += "\r\n";
    feed(bytes.data(), bytes.size());
    // ConPTY clears the screen at start, so move the rest of the text into the scrollback.
    int remaining = cursor().row;
    std::string scroll = "\x1b[" + std::to_string(rows_) + ";1H" + std::string(remaining, '\n') + "\x1b[H\x1b[2J";
    feed(scroll.data(), scroll.size());
}

void TerminalScreen::send_raw(const char* bytes, size_t length) {
    if (on_send) on_send(bytes, length);
}

void TerminalScreen::send_key(VTermKey key, VTermModifier modifiers) {
    // With modifiers libvterm sends CSI u for these keys, which ConPTY does not understand.
    bool alt = modifiers & VTERM_MOD_ALT, control = modifiers & VTERM_MOD_CTRL;
    char simple = 0;
    if (key == VTERM_KEY_BACKSPACE) simple = control ? '\b' : '\x7f';
    if (key == VTERM_KEY_ENTER) simple = control ? '\n' : '\r';
    if (key == VTERM_KEY_ESCAPE) simple = '\x1b';
    if (simple) {
        char bytes[2] = {'\x1b', simple};
        send_raw(alt ? bytes : bytes + 1, alt ? 2 : 1);
        return;
    }
    if (key == VTERM_KEY_TAB) modifiers = static_cast<VTermModifier>(modifiers & VTERM_MOD_SHIFT);
    vterm_keyboard_key(vterm_, key, modifiers);
}

void TerminalScreen::send_char(uint32_t code_point, bool alt) {
    std::string bytes;
    if (alt) bytes += '\x1b';
    append_utf8(code_point, bytes);
    send_raw(bytes.data(), bytes.size());
}

void TerminalScreen::paste(const std::u32string& text) {
    std::string bytes;
    for (size_t i = 0; i < text.size(); i++) {
        char32_t code_point = text[i];
        if (code_point == '\n') {
            if (i == 0 || text[i - 1] != '\r') bytes += '\r';
        } else if (code_point == '\r' || code_point == '\t') {
            bytes += static_cast<char>(code_point);
        } else if (code_point >= 0x20 && !(code_point >= 0x7F && code_point < 0xA0)) {
            append_utf8(code_point, bytes);  // control characters from the clipboard are dropped
        }
    }
    vterm_keyboard_start_paste(vterm_);
    send_raw(bytes.data(), bytes.size());
    vterm_keyboard_end_paste(vterm_);
}

void TerminalScreen::send_mouse(int row, int column, int button, bool pressed, VTermModifier modifiers) {
    vterm_mouse_move(vterm_, row, column, modifiers);
    vterm_mouse_button(vterm_, button, pressed, modifiers);
}

void TerminalScreen::send_mouse_move(int row, int column, VTermModifier modifiers) {
    vterm_mouse_move(vterm_, row, column, modifiers);
}

void TerminalScreen::focus_changed(bool focused) {
    if (focused) vterm_state_focus_in(state_);
    else vterm_state_focus_out(state_);
}
