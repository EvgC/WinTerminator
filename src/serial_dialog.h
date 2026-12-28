// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Evgeny Chasovnikov (EvgC)
// Settings window of a COM port.
#pragma once
#include <windows.h>

#include "serial_config.h"

// Shows the window for the port of config, or for the first available one. Returns true for "Open".
bool edit_serial_config(HWND owner, SerialConfig& config);
