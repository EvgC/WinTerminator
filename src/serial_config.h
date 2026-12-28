// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Evgeny Chasovnikov (EvgC)
// Settings of a COM port and formatting of its text. No Windows API.
#pragma once
#include <string>

enum class SerialFlow { kNone, kHardware, kSoftware };
enum class SerialLineEnd { kCrLf, kCr, kLf, kNone };

struct SerialConfig {
    std::string port;  // "COM4"
    int baud = 115200;
    int data_bits = 8;     // 7 or 8
    char parity = 'N';     // N, E, O
    int stop_bits = 1;     // 1 or 2
    SerialFlow flow = SerialFlow::kNone;
    SerialLineEnd line_end = SerialLineEnd::kCrLf;  // added to every sent line
    bool show_time = true;
    bool show_sent = true;
    bool write_log = true;
    bool dtr = true, rts = true;  // the lines are on while the port is open
    bool wrap_lines = false;
    bool clear_buffer = false;  // drop what has come before the port was opened
    bool log_silence = false;  // note in the log if nothing comes after opening
    std::string log_folder;  // UTF-8; empty = Documents\WinTerminator
};

// Settings files are not Unicode: everything except plain ASCII is written as %XX.
std::string escape_value(const std::string& text);
std::string unescape_value(const std::string& text);

// "d:\\logs" or "\\\\server\\logs": does not depend on the current directory.
bool is_full_path(const std::string& path);

bool is_port_name(const std::string& name);

// "COM4 115200", with the frame format only if it is not 8N1.
std::string describe(const SerialConfig& config);
std::string line_end_bytes(SerialLineEnd line_end);

// Turns bytes from the port into text for the screen and for the log.
class SerialFormatter {
public:
    struct Text {
        std::string screen, log;
    };

    explicit SerialFormatter(bool show_time) : show_time_(show_time) {}

    // date is "2026-12-28", time is "00:41:16.123": the moment when the bytes were received.
    void add_bytes(const std::string& bytes, const std::string& date, const std::string& time, Text& output);
    // A line of the terminal itself: sent text, connection state.
    void add_log_note(const std::string& note, const std::string& date, const std::string& time, std::string& log);
    void add_note(const std::string& note, const std::string& date, const std::string& time, Text& output);

private:
    void add_to_log(char byte, const std::string& date, const std::string& time, std::string& log);

    enum class Escape { kNone, kStarted, kSequence };

    bool show_time_;
    bool screen_line_start_ = true;  // the next symbol gets the time
    bool screen_row_used_ = false;   // there is text in the current row
    bool screen_after_cr_ = false;
    bool log_line_start_ = true;
    bool log_after_cr_ = false;
    Escape escape_ = Escape::kNone;
};
