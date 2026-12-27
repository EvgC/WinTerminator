// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 WinTerminator authors
// Saved settings and translation files on disk.
#pragma once
#include <string>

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
