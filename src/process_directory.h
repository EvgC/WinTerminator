// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 WinTerminator authors
// Current directory of another process.
#pragma once
#include <windows.h>

#include <string>

// Returns an empty string if the directory is unknown or no longer exists.
std::wstring process_directory(HANDLE process);
