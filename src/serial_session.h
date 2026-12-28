// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Evgeny Chasovnikov (EvgC)
// COM port inside a pane: I/O thread with automatic reconnection, list of ports, log file.
#pragma once
#include <windows.h>

#include <memory>
#include <string>
#include <vector>

#include "serial_config.h"

enum class SerialState { kConnecting, kConnected, kReconnecting, kAbsent, kBusy, kFailed };

struct SerialEvent {
    enum class Kind { kState, kBytes, kNotSent, kSilence };  // kSilence: details in bytes, only for the log
    Kind kind;
    SerialState state;
    DWORD error;  // for kFailed
    std::string bytes;
    SYSTEMTIME time;  // local time when it happened
};

// The port is opened in a background thread. When it disappears, the thread waits for it to return.
// The window gets kMessageOutput with the pane id when there are new events.
class SerialSession {
public:
    SerialSession(const SerialConfig& config, HWND window, int pane_id);
    ~SerialSession();  // does not block: the port is closed in the background

    void write(const std::string& bytes);
    void reconnect();
    std::vector<SerialEvent> take_events();

private:
    struct Shared;
    std::shared_ptr<Shared> shared_;
};

struct SerialPort {
    std::string name;          // "COM4"
    std::wstring description;  // "USB-SERIAL CH340", may be empty
};
std::vector<SerialPort> available_serial_ports();

// Documents\WinTerminator.
std::wstring default_log_folder();
// The folder chosen for the port, or the default one.
std::wstring log_folder_of(const SerialConfig& config);

// Log of one pane: COM4_2026-12-28_00-41-16.log in the folder of the port, created with the first text.
class SerialLog {
public:
    ~SerialLog() { close(); }
    // Returns false once, when the file cannot be created or written.
    bool append(const SerialConfig& config, const std::string& text);
    void close();
    bool failed() const { return failed_; }
    bool is_open() const { return file_ != INVALID_HANDLE_VALUE; }

private:
    HANDLE file_ = INVALID_HANDLE_VALUE;
    bool failed_ = false;
};
