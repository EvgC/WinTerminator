// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Evgeny Chasovnikov (EvgC)
// Saved settings and translation files on disk.
#pragma once
#include <string>
#include <vector>

#include "serial_config.h"

// Loads lang\*.lang from the folder of the exe and selects the saved language.
void initialize_language();

// Saved choice: a language code, or an empty string for "same as Windows".
std::string saved_language();

// Selects the language and saves the choice. Returns false if it could not be saved.
bool change_language(const std::string& code);

// Saving and restoring of the session, on by default. Turning it off deletes the saved file.
bool session_enabled();
void enable_session(bool enabled);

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
