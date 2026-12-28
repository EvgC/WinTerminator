// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Evgeny Chasovnikov (EvgC)
// Saved settings and translation files on disk.
#pragma once
#include <string>
#include <vector>

#include "serial_config.h"
#include "window_look.h"

// Loads lang\*.lang from the folder of the exe and selects the saved language.
void initialize_language();

// Saved choice: a language code, or an empty string for "same as Windows".
std::string saved_language();

// Selects the language and saves the choice. Returns false if it could not be saved.
bool change_language(const std::string& code);

// Saving and restoring of the session, on by default. Turning it off deletes the saved file.
bool session_enabled();
void enable_session(bool enabled);

// "Always on top" and transparency.
WindowLook load_window_look();
void save_window_look(const WindowLook& look);

// Where the user left the window shrunk to one pane. Returns false if it was never moved.
// An empty rectangle means that only the place was chosen and the size is that of the pane.
struct SavedRect { long left, top, right, bottom; };
// Every pane has its own: a COM port is known by its name, other panes by their number in the session.
bool load_mini_window(const std::string& port, int pane_id, SavedRect& rect);
void save_mini_window(const std::string& port, int pane_id, const SavedRect& rect);
void forget_mini_window(int pane_id);
void forget_mini_windows();  // of all panes without a port, when a new session begins

// How many of the last commands a new cmd gets: "commands" in settings.ini, 1000 by default.
// More commands make every new pane open slower.
int recall_limit();

// Text of the saved session, empty if there is none.
std::string load_session_text();
bool save_session_text(const std::string& text);

// Settings of every COM port are separate. A new port gets the default ones.
SerialConfig load_serial_config(const std::string& port);
void save_serial_config(const SerialConfig& config);
// The port opened last, empty if there was none.
std::string last_serial_port();

// Lines sent to the port. They are kept only while the session is saved; lines starting with a space are skipped.
std::vector<std::string> load_sent_lines(const std::string& port);
void save_sent_lines(const std::string& port, const std::vector<std::string>& lines);
