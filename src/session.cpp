// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Evgeny Chasovnikov (EvgC)
#include "session.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>

namespace {
constexpr char kHeader[] = "WinTerminator session 3";
constexpr char kHeader2[] = "WinTerminator session 2";  // has no COM ports
constexpr char kHeader1[] = "WinTerminator session 1";  // has no commands

std::string single_line(std::string text) {
    std::replace(text.begin(), text.end(), '\n', ' ');
    return text;
}

class LineReader {
public:
    explicit LineReader(const std::string& text) : text_(text) {}

    bool next(std::string& line) {
        if (position_ >= text_.size()) return false;
        size_t end = text_.find('\n', position_);
        if (end == std::string::npos) return false;  // every line ends with \n, so the file is cut
        line = text_.substr(position_, end - position_);
        position_ = end + 1;
        return true;
    }

    // Reads a "name value" line.
    bool field(const char* name, std::string& value) {
        std::string line, prefix = std::string(name) + " ";
        if (!next(line) || line.compare(0, prefix.size(), prefix) != 0) return false;
        value = line.substr(prefix.size());
        return true;
    }

    bool number(const char* name, int& value) {
        std::string text;
        if (!field(name, text)) return false;
        char* end = nullptr;
        value = static_cast<int>(std::strtol(text.c_str(), &end, 10));
        return !text.empty() && *end == '\0';
    }

private:
    const std::string& text_;
    size_t position_ = 0;
};
}  // namespace

// Position after ">" in a line like "c:\work>command", npos if this is not a cmd prompt.
static size_t prompt_end(const std::string& line) {
    bool has_drive = line.size() > 3 && line[1] == ':' && line[2] == '\\' &&
                     ((line[0] >= 'a' && line[0] <= 'z') || (line[0] >= 'A' && line[0] <= 'Z'));
    if (!has_drive) return std::string::npos;
    size_t end = line.find('>');
    if (end == std::string::npos || line.find_first_of("<|\"*?/") < end) return std::string::npos;
    return end + 1;
}

std::string command_from_prompt(const std::string& line) {
    constexpr size_t kMaxCommandLength = 1000;
    size_t from = prompt_end(line);
    if (from == std::string::npos || from >= line.size() || line[from] == ' ') return {};
    std::string command = line.substr(from, line.find_last_not_of(' ') - from + 1);
    for (unsigned char symbol : command)
        if (symbol < 0x20 || symbol == 0x7F) return {};
    return command.size() <= kMaxCommandLength ? command : std::string();
}

std::string without_hidden_commands(const std::string& text) {
    std::string output;
    for (size_t position = 0; position <= text.size();) {
        size_t end = std::min(text.find('\n', position), text.size());
        std::string line = text.substr(position, end - position);
        size_t command = prompt_end(line);
        if (command < line.size() && line[command] == ' ') line.resize(command);
        output += line;
        if (end < text.size()) output += '\n';
        position = end + 1;
    }
    return output;
}

void add_command(std::vector<std::string>& commands, const std::string& command) {
    if (command.empty()) return;
    commands.erase(std::remove(commands.begin(), commands.end(), command), commands.end());
    commands.push_back(command);
    if (commands.size() > kMaxCommands) commands.erase(commands.begin());
}

std::vector<std::string> directory_candidates(const std::string& title) {
    // Skip a prefix like "Administrator: ".
    size_t start = std::string::npos;
    for (size_t i = 0; i + 2 < title.size() && start == std::string::npos; i++) {
        char letter = title[i];
        bool is_letter = (letter >= 'a' && letter <= 'z') || (letter >= 'A' && letter <= 'Z');
        bool is_drive = is_letter && title[i + 1] == ':' && title[i + 2] == '\\';
        bool is_network = title[i] == '\\' && title[i + 1] == '\\';
        if (is_drive || is_network) start = i;
    }
    std::vector<std::string> candidates;
    if (start == std::string::npos) return candidates;
    std::string path = title.substr(start);
    // cmd adds " - command" while a command is running; a directory name may contain " - " too.
    for (;;) {
        candidates.push_back(path);
        size_t separator = path.rfind(" - ");
        if (separator == std::string::npos) return candidates;
        path.resize(separator);
    }
}

std::string serialize_session(const SavedSession& session) {
    std::string output = std::string(kHeader) + "\n";
    output += "command " + single_line(session.command) + "\n";
    output += "window " + std::to_string(session.left) + " " + std::to_string(session.top) + " " +
              std::to_string(session.right) + " " + std::to_string(session.bottom) + "\n";
    output += "maximized " + std::to_string(session.maximized ? 1 : 0) + "\n";
    output += "layout " + session.layout + "\n";
    output += "active " + std::to_string(session.active_id) + "\n";
    output += "panes " + std::to_string(session.panes.size()) + "\n";
    for (const SavedPane& pane : session.panes) {
        output += "pane " + std::to_string(pane.id) + "\n";
        output += "directory " + single_line(pane.directory) + "\n";
        size_t lines = pane.history.empty() ? 0 : std::count(pane.history.begin(), pane.history.end(), '\n') + 1;
        output += "lines " + std::to_string(lines) + "\n";
        if (lines) output += pane.history + "\n";
        output += "commands " + std::to_string(pane.commands.size()) + "\n";
        for (const std::string& command : pane.commands) output += single_line(command) + "\n";
        output += "serial " + single_line(pane.serial_port) + "\n";
    }
    return output;
}

bool parse_session(const std::string& text, SavedSession& session) {
    session = SavedSession();
    LineReader reader(text);
    std::string line;
    int maximized = 0, pane_count = 0;
    if (!reader.next(line) || (line != kHeader && line != kHeader2 && line != kHeader1)) return false;
    bool has_ports = line == kHeader, has_commands = line != kHeader1;
    if (!reader.field("command", session.command) || !reader.field("window", line)) return false;
    if (std::sscanf(line.c_str(), "%d %d %d %d", &session.left, &session.top, &session.right, &session.bottom) != 4)
        return false;
    if (!reader.number("maximized", maximized) || !reader.field("layout", session.layout) ||
        !reader.number("active", session.active_id) || !reader.number("panes", pane_count)) return false;
    session.maximized = maximized != 0;
    if (pane_count < 1 || pane_count > 1000) return false;
    for (int i = 0; i < pane_count; i++) {
        SavedPane pane;
        int lines = 0;
        if (!reader.number("pane", pane.id) || !reader.field("directory", pane.directory) ||
            !reader.number("lines", lines)) return false;
        for (int row = 0; row < lines; row++) {
            if (!reader.next(line)) return false;
            if (row) pane.history += '\n';
            pane.history += line;
            if (!has_commands) add_command(pane.commands, command_from_prompt(line));
        }
        int command_count = 0;
        if (has_commands && !reader.number("commands", command_count)) return false;
        for (int k = 0; k < command_count; k++) {
            if (!reader.next(line)) return false;
            add_command(pane.commands, line);
        }
        if (has_ports && !reader.field("serial", pane.serial_port)) return false;
        session.panes.push_back(std::move(pane));
    }
    return true;
}
