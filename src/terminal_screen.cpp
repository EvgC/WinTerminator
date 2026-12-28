// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Evgeny Chasovnikov (EvgC)
#include "terminal_screen.h"

#include <algorithm>
#include <cstdint>
#include <cstring>

namespace {
constexpr int kMinWrapColumns = 20;  // in a narrower pane the text would take too many rows
constexpr int kUnwrappedColumns = 500;  // longer lines are wrapped even without wrapping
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
    : rows_(rows), columns_(columns), view_columns_(columns), max_scrollback_(max_scrollback) {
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
    if (rows == rows_ && columns == view_columns_) return;
    view_columns_ = columns;
    clear_selection();
    columns = text_width(columns);
    if (rows == rows_ && columns == columns_) return;
    if (reflow_ && columns != columns_ && !alternate_screen_) {
        rewrap(rows, columns);
        return;
    }
    rows_ = rows;
    columns_ = columns;
    vterm_set_size(vterm_, rows, columns);
    vterm_screen_flush_damage(screen_);
}

int TerminalScreen::text_width(int view_columns) const {
    return reflow_ ? std::max(view_columns, wrap_ ? kMinWrapColumns : kUnwrappedColumns) : view_columns;
}

void TerminalScreen::set_wrap(bool wrap) {
    wrap_ = wrap;
    int columns = text_width(view_columns_);
    if (columns != columns_ && !alternate_screen_) rewrap(rows_, columns);
}

void TerminalScreen::trim_blank_tail(Cells& cells) {
    while (!cells.empty()) {
        const Cell& last = cells.back();
        if (last.chars[0] || last.width != 1 || last.flags || last.background != kDefaultColor) break;
        cells.pop_back();
    }
}

// The same text and colors as bytes for the terminal.
std::string TerminalScreen::as_input(const Cells& cells) {
    std::string output;
    const Cell plain;
    const Cell* style = &plain;
    auto add_color = [&](const char* kind, uint32_t color) {
        if (color == kDefaultColor) return;
        output += std::string(";") + kind + ";2;" + std::to_string(color & 0xFF) + ";" +
                  std::to_string((color >> 8) & 0xFF) + ";" + std::to_string((color >> 16) & 0xFF);
    };
    for (const Cell& cell : cells) {
        if (cell.width == 0) continue;
        if (cell.flags != style->flags || cell.foreground != style->foreground || cell.background != style->background) {
            output += "\x1b[0";
            const char* const kCodes[] = {";1", ";3", ";4", ";9", ";7", ";8"};  // in the order of CellFlags
            for (int i = 0; i < 6; i++)
                if (cell.flags & (1 << i)) output += kCodes[i];
            add_color("38", cell.foreground);
            add_color("48", cell.background);
            output += "m";
            style = &cell;
        }
        append_utf8(cell.chars[0] ? cell.chars[0] : ' ', output);
        for (int i = 1; i < 3 && cell.chars[i]; i++) append_utf8(cell.chars[i], output);
    }
    if (style != &plain) output += "\x1b[0m";
    return output;
}

void TerminalScreen::rewrap(int rows, int columns) {
    // 1. Join the rows into whole lines. The rows below the cursor are taken only if there is text.
    int64_t end = live_top() + cursor().row + 1;
    Cells cells;
    for (int64_t line = live_top() + rows_ - 1; line >= end; line--) {
        read_row(line, columns_, cells);
        trim_blank_tail(cells);
        if (!cells.empty()) end = line + 1;
    }
    std::vector<Cells> lines;
    size_t view_line = 0;  // the line at the top of the view
    for (int64_t line = first_line(); line < end; line++) {
        size_t row_width = static_cast<size_t>(columns_);
        if (line < live_top()) {
            const ScrollbackLine& stored = scrollback_[static_cast<size_t>(line - evicted_)];
            cells = stored.cells;
            row_width = static_cast<size_t>(stored.width);
        } else {
            read_row(line, columns_, cells);
        }
        bool wrapped = line + 1 < end && is_continuation(line + 1);
        if (wrapped) cells.resize(std::max(cells.size(), row_width));
        bool joined = !lines.empty() && line > first_line() && is_continuation(line);
        // A wide character did not fit into the previous row and left an empty cell there.
        if (joined && !cells.empty() && cells[0].width == 2 && !lines.back().empty() && !lines.back().back().chars[0] &&
            lines.back().back().width == 1)
            lines.back().pop_back();
        if (joined)
            lines.back().insert(lines.back().end(), cells.begin(), cells.end());
        else
            lines.push_back(cells);
        if (!wrapped) trim_blank_tail(lines.back());
        if (line == view_top()) view_line = lines.size() - 1;
    }

    // 2. Start with an empty screen of the new size.
    size_t old_limit = max_scrollback_;
    max_scrollback_ = SIZE_MAX;  // more rows than usual are allowed: a narrow pane must not lose the text
    bool scrolled = scroll_offset_ > 0;
    scroll_offset_ = 0;
    bool was_frozen = scrollback_frozen_;
    scrollback_frozen_ = true;
    rows_ = rows;
    columns_ = columns;
    vterm_set_size(vterm_, rows, columns);
    const std::string kReset = "\x1b[0m\x1b[r\x1b[?7h\x1b[4l\x1b[2J\x1b[H";
    feed(kReset.data(), kReset.size());
    scrollback_frozen_ = was_frozen;
    scrollback_.clear();

    // 3. The last lines, enough to fill the screen, are printed again; the others go straight to the scrollback.
    size_t printed_from = lines.size(), printed_rows = 0;
    while (printed_from > 0 && printed_rows < static_cast<size_t>(rows)) {
        printed_from--;
        printed_rows += 1 + (lines[printed_from].empty() ? 0 : (lines[printed_from].size() - 1) / static_cast<size_t>(columns));
    }
    std::vector<int64_t> line_starts;  // for the lines that go straight to the scrollback
    for (size_t i = 0; i < printed_from; i++) {
        line_starts.push_back(live_top());
        const Cells& text = lines[i];
        size_t from = 0;
        do {
            size_t to = std::min(from + static_cast<size_t>(columns), text.size());
            if (to < text.size() && text[to].width == 0 && to > from + 1) to--;  // do not cut a wide character
            ScrollbackLine row;
            row.cells.assign(text.begin() + static_cast<std::ptrdiff_t>(from), text.begin() + static_cast<std::ptrdiff_t>(to));
            row.continuation = from > 0;
            row.width = static_cast<int>(to - from == static_cast<size_t>(columns) || to == text.size() ? columns : to - from);
            scrollback_.push_back(std::move(row));
            from = to;
        } while (from < text.size());
    }
    for (size_t i = printed_from; i < lines.size(); i++) {
        std::string text = as_input(lines[i]);
        if (i + 1 < lines.size()) text += "\r\n";
        feed(text.data(), text.size());
    }
    max_scrollback_ = old_limit;
    clear_selection();
    skip_prompt_lines();
    if (scrolled) scroll_to(static_cast<int>(live_top() - (view_line < line_starts.size() ? line_starts[view_line] : live_top())));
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
    read_row(line, view_columns_, cells);
    if (view_columns_ < columns_ && cells.back().width == 2) cells.back() = Cell{};  // half of it is hidden
}

// Always returns exactly the given number of cells.
void TerminalScreen::read_row(int64_t line, int columns, Cells& cells) const {
    cells.assign(static_cast<size_t>(columns), Cell{});
    if (line < first_line()) return;
    if (line < live_top()) {
        const std::vector<Cell>& stored = scrollback_[static_cast<size_t>(line - evicted_)].cells;
        std::copy_n(stored.begin(), std::min(stored.size(), cells.size()), cells.begin());
        return;
    }
    int row = static_cast<int>(line - live_top());
    if (row >= rows_) return;
    for (int column = 0; column < std::min(columns, columns_); column++) {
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
    line.width = columns;
    line.cells.reserve(columns);
    for (int column = 0; column < columns; column++) {
        Cell cell = convert(cells[column]);
        cell.foreground = convert_color(self->screen_, cells[column].fg);
        cell.background = convert_color(self->screen_, cells[column].bg);
        line.cells.push_back(cell);
    }
    // Do not store the empty tail of a line: saves memory.
    trim_blank_tail(line.cells);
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
    read_row(position.line, columns_, cells);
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
    read_row(line, columns_, cells);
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
    bool starts_line = true, is_prompt = false;
    for (int64_t line = first_line(); line <= last_line; line++) {
        if (starts_line) is_prompt = char_at(line, 1) == ':' && char_at(line, 2) == '\\';
        bool wrapped = line < last_line && (is_continuation(line + 1) || (is_prompt && is_joined(line + 1)));
        starts_line = !wrapped;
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
