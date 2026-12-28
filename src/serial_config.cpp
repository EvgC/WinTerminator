// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Evgeny Chasovnikov (EvgC)
#include "serial_config.h"

#include <algorithm>

bool is_port_name(const std::string& name) {
    return name.size() >= 4 && name.size() <= 7 && name.compare(0, 3, "COM") == 0 && name[3] != '0' &&
           std::all_of(name.begin() + 3, name.end(), [](char symbol) { return symbol >= '0' && symbol <= '9'; });
}

std::string escape_value(const std::string& text) {
    static const char kDigits[] = "0123456789ABCDEF";
    std::string output;
    for (char symbol : text) {
        unsigned char byte = static_cast<unsigned char>(symbol);
        if (byte > 0x20 && byte < 0x7F && byte != '%' && byte != '"' && byte != '\'') {
            output += symbol;
        } else {
            output += '%';
            output += kDigits[byte >> 4];
            output += kDigits[byte & 15];
        }
    }
    return output;
}

std::string unescape_value(const std::string& text) {
    auto digit = [](char symbol) {
        if (symbol >= '0' && symbol <= '9') return symbol - '0';
        if (symbol >= 'A' && symbol <= 'F') return symbol - 'A' + 10;
        if (symbol >= 'a' && symbol <= 'f') return symbol - 'a' + 10;
        return -1;
    };
    std::string output;
    for (size_t i = 0; i < text.size(); i++) {
        int high = text[i] == '%' && i + 2 < text.size() ? digit(text[i + 1]) : -1;
        int low = high >= 0 ? digit(text[i + 2]) : -1;
        if (low < 0) {
            output += text[i];
            continue;
        }
        output += static_cast<char>(high * 16 + low);
        i += 2;
    }
    return output;
}

bool is_full_path(const std::string& path) {
    auto is_separator = [&](size_t i) { return path[i] == '\\' || path[i] == '/'; };
    if (path.size() < 3) return false;
    if (is_separator(0) && is_separator(1)) return true;
    bool is_letter = (path[0] >= 'a' && path[0] <= 'z') || (path[0] >= 'A' && path[0] <= 'Z');
    return is_letter && path[1] == ':' && is_separator(2);
}

std::string describe(const SerialConfig& config) {
    std::string text = config.port + " " + std::to_string(config.baud);
    if (config.data_bits != 8 || config.parity != 'N' || config.stop_bits != 1)
        text += " " + std::to_string(config.data_bits) + config.parity + std::to_string(config.stop_bits);
    return text;
}

std::string line_end_bytes(SerialLineEnd line_end) {
    switch (line_end) {
        case SerialLineEnd::kCrLf: return "\r\n";
        case SerialLineEnd::kCr: return "\r";
        case SerialLineEnd::kLf: return "\n";
        case SerialLineEnd::kNone: break;
    }
    return {};
}

void SerialFormatter::add_to_log(char byte, const std::string& date, const std::string& time, std::string& log) {
    // Colors and cursor movements are not needed in a file.
    if (escape_ == Escape::kStarted) {
        escape_ = byte == '[' ? Escape::kSequence : Escape::kNone;
        return;
    }
    if (escape_ == Escape::kSequence) {
        if (byte >= 0x40 && byte <= 0x7E) escape_ = Escape::kNone;
        return;
    }
    if (byte == '\x1b') {
        escape_ = Escape::kStarted;
    } else if (byte == '\r') {
        log_after_cr_ = true;
    } else if (byte == '\n') {
        log += "\r\n";
        log_line_start_ = true;
        log_after_cr_ = false;
    } else if (static_cast<unsigned char>(byte) >= 0x20 || byte == '\t') {
        if (log_after_cr_ && !log_line_start_) {  // a single CR: the device rewrites its line
            log += "\r\n";
            log_line_start_ = true;
        }
        log_after_cr_ = false;
        if (log_line_start_) log += date + " " + time + "  ";
        log_line_start_ = false;
        log += byte;
    }
}

void SerialFormatter::add_bytes(const std::string& bytes, const std::string& date, const std::string& time,
                                Text& output) {
    for (char byte : bytes) {
        add_to_log(byte, date, time, output.log);
        if (byte == '\n') {
            if (!screen_after_cr_) output.screen += '\r';
            output.screen += '\n';
            screen_line_start_ = true;
            screen_row_used_ = false;
        } else if (byte == '\r') {
            output.screen += '\r';
            screen_line_start_ = true;
        } else {
            if (screen_line_start_ && show_time_) output.screen += time + "  ";
            screen_line_start_ = false;
            screen_row_used_ = true;
            output.screen += byte;
        }
        screen_after_cr_ = byte == '\r';
    }
}

void SerialFormatter::add_note(const std::string& note, const std::string& date, const std::string& time,
                               Text& output) {
    if (screen_row_used_) output.screen += "\r\n";
    output.screen += (show_time_ ? time + "  " : std::string()) + note + "\r\n";
    screen_line_start_ = true;
    screen_row_used_ = false;
    screen_after_cr_ = false;
    add_log_note(note, date, time, output.log);
}

void SerialFormatter::add_log_note(const std::string& note, const std::string& date, const std::string& time,
                                   std::string& log) {
    if (!log_line_start_) log += "\r\n";
    log += date + " " + time + "  " + note + "\r\n";
    log_line_start_ = true;
    log_after_cr_ = false;
}
