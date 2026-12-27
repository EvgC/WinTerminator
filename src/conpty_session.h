// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 WinTerminator authors
// Program inside a pane: ConPTY pseudoconsole, process and I/O threads.
#pragma once
#include <windows.h>

#include <memory>
#include <string>

constexpr UINT kMessageOutput = WM_APP + 1;  // wParam = pane id, new output is available
constexpr UINT kMessageExit = WM_APP + 2;    // wParam = pane id, lParam = exit code

class ConPtySession {
public:
    ConPtySession();
    ~ConPtySession();  // does not block: the process is closed in the background

    static bool supported();
    // Empty directory = the directory of the terminal itself.
    bool start(const std::wstring& command, const std::wstring& directory, int rows, int columns, HWND window, int pane_id,
               std::wstring& error);
    void write(const char* bytes, size_t length);
    void resize(int rows, int columns);
    std::string take_output();
    // Current directory of the program in the pane; empty string if unknown.
    std::wstring current_directory() const;

    // Call before exiting: waits for panes to finish closing in the background.
    static void wait_for_cleanup(DWORD timeout_ms);

private:
    struct Shared;
    std::shared_ptr<Shared> shared_;
};
