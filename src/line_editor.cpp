// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Evgeny Chasovnikov (EvgC)
#include "line_editor.h"

#include <algorithm>

#include "session.h"
#include "terminal_screen.h"

std::u32string utf8_to_code_points(const std::string& text) {
    std::u32string output;
    for (size_t i = 0; i < text.size();) {
        unsigned char lead = static_cast<unsigned char>(text[i]);
        size_t length = lead < 0x80 ? 1 : (lead >> 5) == 6 ? 2 : (lead >> 4) == 14 ? 3 : (lead >> 3) == 30 ? 4 : 0;
        if (!length || i + length > text.size()) {
            output += U'\xFFFD';
            i++;
            continue;
        }
        char32_t symbol = length == 1 ? lead : lead & (0x7F >> length);
        for (size_t k = 1; k < length; k++) symbol = (symbol << 6) | (static_cast<unsigned char>(text[i + k]) & 0x3F);
        output += symbol;
        i += length;
    }
    return output;
}

std::string code_points_to_utf8(const std::u32string& text) {
    std::string output;
    for (char32_t symbol : text) append_utf8(symbol, output);
    return output;
}

std::vector<std::u32string> split_lines(const std::u32string& text) {
    std::vector<std::u32string> lines(1);
    for (size_t i = 0; i < text.size(); i++) {
        char32_t symbol = text[i];
        if (symbol == U'\r' && i + 1 < text.size() && text[i + 1] == U'\n') continue;
        if (symbol == U'\r' || symbol == U'\n') lines.emplace_back();
        else if (symbol == U'\t') lines.back() += U' ';
        else if (symbol >= 0x20 && !(symbol >= 0x7F && symbol < 0xA0)) lines.back() += symbol;
    }
    while (!lines.empty() && lines.back().empty()) lines.pop_back();
    return lines;
}

void LineEditor::insert(char32_t symbol) { text_.insert(cursor_++, 1, symbol); }

void LineEditor::insert(const std::u32string& symbols) {
    text_.insert(cursor_, symbols);
    cursor_ += symbols.size();
}

void LineEditor::backspace() {
    if (cursor_ > 0) text_.erase(--cursor_, 1);
}

void LineEditor::erase() {
    if (cursor_ < text_.size()) text_.erase(cursor_, 1);
}

void LineEditor::clear() {
    text_.clear();
    draft_.clear();
    cursor_ = 0;
    position_ = history_.size();
}

void LineEditor::show(const std::u32string& text) {
    text_ = text;
    cursor_ = text_.size();
}

void LineEditor::previous() {
    if (position_ == 0) return;
    if (position_ == history_.size()) draft_ = text_;
    show(utf8_to_code_points(history_[--position_]));
}

void LineEditor::next() {
    if (position_ >= history_.size()) return;
    position_++;
    show(position_ == history_.size() ? draft_ : utf8_to_code_points(history_[position_]));
}

void LineEditor::set_history(std::vector<std::string> history) {
    history_ = std::move(history);
    clear();
}

std::string LineEditor::take() {
    std::string line = code_points_to_utf8(text_);
    add_command(history_, line);
    clear();
    return line;
}
