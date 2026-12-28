// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Evgeny Chasovnikov (EvgC)
// One editable line with a list of previous lines. No Windows API.
#pragma once
#include <string>
#include <vector>

class LineEditor {
public:
    const std::u32string& text() const { return text_; }
    size_t cursor() const { return cursor_; }
    bool empty() const { return text_.empty(); }

    void insert(char32_t symbol);
    void insert(const std::u32string& symbols);
    void backspace();
    void erase();  // the symbol under the cursor
    void left() { if (cursor_ > 0) cursor_--; }
    void right() { if (cursor_ < text_.size()) cursor_++; }
    void home() { cursor_ = 0; }
    void end() { cursor_ = text_.size(); }
    void clear();

    // Previous lines, the newest is last. The unfinished line comes back after the newest one.
    void previous();
    void next();
    void set_history(std::vector<std::string> history);
    const std::vector<std::string>& history() const { return history_; }

    // Returns the line in UTF-8, remembers it and clears the field.
    std::string take();

private:
    void show(const std::u32string& text);

    std::u32string text_, draft_;
    size_t cursor_ = 0;
    std::vector<std::string> history_;
    size_t position_ = 0;  // history_.size() = the line being typed
};

std::u32string utf8_to_code_points(const std::string& text);
std::string code_points_to_utf8(const std::u32string& text);

// Splits pasted text into lines; empty lines at the end are dropped, control characters are removed.
std::vector<std::u32string> split_lines(const std::u32string& text);
