// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Evgeny Chasovnikov (EvgC)
// Saved session: window, pane layout, directories and pane text. No Windows API.
#pragma once
#include <string>
#include <vector>

struct SavedPane {
    int id = 0;
    std::string directory;  // empty = unknown
    std::string history;    // plain text, lines separated by \n
    std::vector<std::string> commands;  // typed commands, the newest is last
    std::string serial_port;            // "COM4"; empty for a pane with a program
};

struct SavedSession {
    std::string command;
    int left = 0, top = 0, right = 0, bottom = 0;
    bool maximized = false;
    std::string layout;  // see Layout::serialize
    int active_id = 0;
    std::vector<SavedPane> panes;
};

// Commands kept on disk. How many of them cmd gets is a setting, see recall_limit().
constexpr size_t kMaxCommands = 10000;

// Command from a line like "c:\work>command"; empty string if this is not a cmd prompt
// or the command starts with a space: like in bash, such commands are not saved.
std::string command_from_prompt(const std::string& line);

// Removes commands that start with a space from the pane text, the prompts stay.
std::string without_hidden_commands(const std::string& text);

// Adds a command; the same older command is removed.
void add_command(std::vector<std::string>& commands, const std::string& command);

// Possible directories in a console title such as "e:\work - python log.py", longest first.
// The caller checks which one exists.
std::vector<std::string> directory_candidates(const std::string& title);

// All strings are UTF-8.
std::string serialize_session(const SavedSession& session);

// Returns false if the text is damaged or was written by another format version.
bool parse_session(const std::string& text, SavedSession& session);
