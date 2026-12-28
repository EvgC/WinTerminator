// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Evgeny Chasovnikov (EvgC)
#include "settings.h"

#include <windows.h>

#include <algorithm>
#include <cwchar>

#include "language.h"
#include "session.h"

namespace {
constexpr wchar_t kSection[] = L"interface";
constexpr wchar_t kLanguageKey[] = L"language";
constexpr wchar_t kSessionKey[] = L"restore_session";
constexpr DWORD kMaxLanguageFile = 256 * 1024;
constexpr DWORD kMaxSessionFile = 256 * 1024 * 1024;
constexpr DWORD kMaxSentFile = 16 * 1024 * 1024;
constexpr wchar_t kLookSection[] = L"window";
constexpr wchar_t kMiniSection[] = L"mini_panes";
constexpr wchar_t kSerialSection[] = L"serial";
constexpr wchar_t kLastPortKey[] = L"last_port";

std::wstring environment_value(const wchar_t* name) {
    DWORD size = GetEnvironmentVariableW(name, nullptr, 0);
    if (!size) return {};
    std::wstring value(size, L'\0');
    value.resize(GetEnvironmentVariableW(name, value.data(), size));
    return value;
}

// %APPDATA%\WinTerminator\settings.ini
std::wstring settings_folder() {
    std::wstring folder = environment_value(L"APPDATA");
    return folder.empty() ? folder : folder + L"\\WinTerminator";
}

bool save_setting(const wchar_t* key, const std::wstring& value, const wchar_t* section = kSection) {
    std::wstring folder = settings_folder();
    if (folder.empty()) return false;
    CreateDirectoryW(folder.c_str(), nullptr);
    return WritePrivateProfileStringW(section, key, value.c_str(), (folder + L"\\settings.ini").c_str());
}

std::wstring mini_key(const std::string& port, int pane_id) {
    return port.empty() ? L"pane_" + std::to_wstring(pane_id) : L"mini_place";
}

std::wstring executable_folder() {
    std::wstring path(32768, L'\0');
    path.resize(GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size())));
    size_t separator = path.find_last_of(L"\\/");
    return separator == std::wstring::npos ? L"." : path.substr(0, separator);
}

// Language codes are ASCII; anything else becomes '?' and is rejected later.
std::string to_code(const std::wstring& text) {
    std::string code;
    for (wchar_t symbol : text) {
        if (symbol >= L'A' && symbol <= L'Z') symbol = static_cast<wchar_t>(symbol - L'A' + L'a');
        code += symbol < 0x80 ? static_cast<char>(symbol) : '?';
    }
    return code;
}

std::string read_file(const std::wstring& path, DWORD max_size) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return {};
    std::string text;
    DWORD size = GetFileSize(file, nullptr), received = 0;
    if (size != INVALID_FILE_SIZE && size <= max_size) {
        text.resize(size);
        if (!ReadFile(file, text.data(), size, &received, nullptr)) received = 0;
        text.resize(received);
    }
    CloseHandle(file);
    return text;
}

// Writes to a temporary file first: a crash must not damage the previous contents.
bool write_file(const std::wstring& path, const std::string& text) {
    std::wstring temporary = path + L".new";
    HANDLE file = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    bool saved = WriteFile(file, text.data(), static_cast<DWORD>(text.size()), &written, nullptr) &&
                 written == text.size();
    CloseHandle(file);
    if (saved) saved = MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
    if (!saved) DeleteFileW(temporary.c_str());
    return saved;
}

std::wstring sent_file(const std::string& port) {
    return settings_folder() + L"\\sent_" + std::wstring(port.begin(), port.end()) + L".txt";
}

void delete_sent_files() {
    std::wstring folder = settings_folder() + L"\\";
    WIN32_FIND_DATAW found;
    HANDLE search = FindFirstFileW((folder + L"sent_COM*.txt").c_str(), &found);
    if (search == INVALID_HANDLE_VALUE) return;
    do DeleteFileW((folder + found.cFileName).c_str());
    while (FindNextFileW(search, &found));
    FindClose(search);
}

void load_language_files() {
    std::wstring folder = executable_folder() + L"\\lang\\";
    WIN32_FIND_DATAW found;
    HANDLE search = FindFirstFileW((folder + L"*.lang").c_str(), &found);
    if (search == INVALID_HANDLE_VALUE) return;
    do {
        std::wstring name = found.cFileName;
        size_t dot = name.find_last_of(L'.');
        if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        add_language(to_code(name.substr(0, dot)), read_file(folder + name, kMaxLanguageFile));
    } while (FindNextFileW(search, &found));
    FindClose(search);
}

std::string windows_language() {
    wchar_t name[16] = {};
    LCID locale = MAKELCID(GetUserDefaultUILanguage(), SORT_DEFAULT);
    GetLocaleInfoW(locale, LOCALE_SISO639LANGNAME, name, 16);
    return to_code(name);
}

void apply_language(const std::string& code) {
    // A saved language whose file is gone behaves like "same as Windows".
    if (code.empty() || !select_language(code)) select_language(windows_language());
}
}  // namespace

std::string saved_language() {
    std::wstring folder = settings_folder();
    if (folder.empty()) return {};
    wchar_t value[32] = {};
    GetPrivateProfileStringW(kSection, kLanguageKey, L"", value, 32, (folder + L"\\settings.ini").c_str());
    return to_code(value);
}

void initialize_language() {
    load_language_files();
    apply_language(saved_language());
}

bool change_language(const std::string& code) {
    apply_language(code);
    return save_setting(kLanguageKey, std::wstring(code.begin(), code.end()));
}

bool session_enabled() {
    std::wstring folder = settings_folder();
    return !folder.empty() &&
           GetPrivateProfileIntW(kSection, kSessionKey, 1, (folder + L"\\settings.ini").c_str()) != 0;
}

void enable_session(bool enabled) {
    save_setting(kSessionKey, enabled ? L"1" : L"0");
    if (enabled) return;
    DeleteFileW((settings_folder() + L"\\session.txt").c_str());
    delete_sent_files();
}

WindowLook load_window_look() {
    WindowLook look;
    std::wstring folder = settings_folder();
    if (folder.empty()) return look;
    auto number = [&](const wchar_t* key, int standard) {
        return static_cast<int>(GetPrivateProfileIntW(kLookSection, key, standard, (folder + L"\\settings.ini").c_str()));
    };
    look.on_top = number(L"on_top", look.on_top) != 0;
    look.inactive_opacity = std::clamp(number(L"inactive_opacity", look.inactive_opacity), kMinOpacity, 100);
    look.bright_on_loss = number(L"bright_on_loss", look.bright_on_loss) != 0;
    look.fade_after_return = number(L"fade_after_return", look.fade_after_return) != 0;
    return look;
}

void save_window_look(const WindowLook& look) {
    save_setting(L"on_top", look.on_top ? L"1" : L"0", kLookSection);
    save_setting(L"inactive_opacity", std::to_wstring(look.inactive_opacity), kLookSection);
    save_setting(L"bright_on_loss", look.bright_on_loss ? L"1" : L"0", kLookSection);
    save_setting(L"fade_after_return", look.fade_after_return ? L"1" : L"0", kLookSection);
}

bool load_mini_window(const std::string& port, int pane_id, SavedRect& rect) {
    std::wstring folder = settings_folder();
    if (folder.empty()) return false;
    std::wstring section = port.empty() ? kMiniSection : std::wstring(port.begin(), port.end());
    wchar_t value[80] = {};
    GetPrivateProfileStringW(section.c_str(), mini_key(port, pane_id).c_str(), L"", value, 80,
                             (folder + L"\\settings.ini").c_str());
    return swscanf(value, L"%ld,%ld,%ld,%ld", &rect.left, &rect.top, &rect.right, &rect.bottom) == 4;
}

void save_mini_window(const std::string& port, int pane_id, const SavedRect& rect) {
    std::wstring section = port.empty() ? kMiniSection : std::wstring(port.begin(), port.end());
    save_setting(mini_key(port, pane_id).c_str(), std::to_wstring(rect.left) + L"," + std::to_wstring(rect.top) + L"," +
                                                      std::to_wstring(rect.right) + L"," + std::to_wstring(rect.bottom),
                 section.c_str());
}

void forget_mini_window(int pane_id) {
    std::wstring folder = settings_folder();
    if (!folder.empty())
        WritePrivateProfileStringW(kMiniSection, mini_key("", pane_id).c_str(), nullptr, (folder + L"\\settings.ini").c_str());
}

void forget_mini_windows() {
    std::wstring folder = settings_folder();
    if (!folder.empty()) WritePrivateProfileStringW(kMiniSection, nullptr, nullptr, (folder + L"\\settings.ini").c_str());
}

int recall_limit() {
    constexpr int kDefault = 1000, kSmallest = 50;
    std::wstring folder = settings_folder();
    if (folder.empty()) return kDefault;
    int saved = static_cast<int>(GetPrivateProfileIntW(kSection, L"commands", kDefault, (folder + L"\\settings.ini").c_str()));
    return std::clamp(saved, kSmallest, static_cast<int>(kMaxCommands));
}

std::string load_session_text() { return read_file(settings_folder() + L"\\session.txt", kMaxSessionFile); }

bool save_session_text(const std::string& text) {
    std::wstring folder = settings_folder();
    if (folder.empty() || text.size() > kMaxSessionFile) return false;
    CreateDirectoryW(folder.c_str(), nullptr);
    return write_file(folder + L"\\session.txt", text);
}

SerialConfig load_serial_config(const std::string& port) {
    SerialConfig config;
    config.port = port;
    std::wstring folder = settings_folder(), section(port.begin(), port.end());
    if (folder.empty()) return config;
    auto number = [&](const wchar_t* key, int standard) {
        return static_cast<int>(GetPrivateProfileIntW(section.c_str(), key, standard, (folder + L"\\settings.ini").c_str()));
    };
    config.baud = std::clamp(number(L"baud", config.baud), 50, 20000000);
    config.data_bits = number(L"data_bits", config.data_bits) == 7 ? 7 : 8;
    config.parity = "NEO"[std::clamp(number(L"parity", 0), 0, 2)];
    config.stop_bits = number(L"stop_bits", config.stop_bits) == 2 ? 2 : 1;
    config.flow = static_cast<SerialFlow>(std::clamp(number(L"flow", 0), 0, 2));
    config.line_end = static_cast<SerialLineEnd>(std::clamp(number(L"line_end", 0), 0, 3));
    config.show_time = number(L"show_time", 1) != 0;
    config.show_sent = number(L"show_sent", 1) != 0;
    config.write_log = number(L"write_log", 1) != 0;
    config.dtr = number(L"dtr", 1) != 0;
    config.rts = number(L"rts", 1) != 0;
    config.wrap_lines = number(L"wrap_lines", 0) != 0;
    config.clear_buffer = number(L"clear_buffer", 0) != 0;
    config.log_silence = number(L"log_silence", 0) != 0;
    std::wstring value(4096, L'\0');
    value.resize(GetPrivateProfileStringW(section.c_str(), L"log_folder", L"", value.data(),
                                          static_cast<DWORD>(value.size()), (folder + L"\\settings.ini").c_str()));
    std::string escaped;
    for (wchar_t symbol : value) escaped += symbol < 0x80 ? static_cast<char>(symbol) : '?';
    std::string log_folder = unescape_value(escaped);
    if (is_full_path(log_folder)) config.log_folder = log_folder;
    return config;
}

void save_serial_config(const SerialConfig& config) {
    std::wstring section(config.port.begin(), config.port.end());
    auto save = [&](const wchar_t* key, int value) { save_setting(key, std::to_wstring(value), section.c_str()); };
    save(L"baud", config.baud);
    save(L"data_bits", config.data_bits);
    save(L"parity", config.parity == 'E' ? 1 : config.parity == 'O' ? 2 : 0);
    save(L"stop_bits", config.stop_bits);
    save(L"flow", static_cast<int>(config.flow));
    save(L"line_end", static_cast<int>(config.line_end));
    save(L"show_time", config.show_time);
    save(L"show_sent", config.show_sent);
    save(L"write_log", config.write_log);
    save(L"dtr", config.dtr);
    save(L"rts", config.rts);
    save(L"wrap_lines", config.wrap_lines);
    save(L"clear_buffer", config.clear_buffer);
    save(L"log_silence", config.log_silence);
    std::string log_folder = escape_value(config.log_folder);
    save_setting(L"log_folder", std::wstring(log_folder.begin(), log_folder.end()), section.c_str());
    save_setting(kLastPortKey, section, kSerialSection);
}

std::string last_serial_port() {
    std::wstring folder = settings_folder();
    if (folder.empty()) return {};
    wchar_t value[32] = {};
    GetPrivateProfileStringW(kSerialSection, kLastPortKey, L"", value, 32, (folder + L"\\settings.ini").c_str());
    std::string port;
    for (const wchar_t* symbol = value; *symbol; symbol++) port += *symbol < 0x80 ? static_cast<char>(*symbol) : '?';
    return is_port_name(port) ? port : std::string();
}

std::vector<std::string> load_sent_lines(const std::string& port) {
    std::vector<std::string> lines;
    if (!is_port_name(port) || !session_enabled()) return lines;
    std::string text = read_file(sent_file(port), kMaxSentFile);
    for (size_t position = 0; position < text.size();) {
        size_t end = std::min(text.find('\n', position), text.size());
        add_command(lines, text.substr(position, end - position));
        position = end + 1;
    }
    return lines;
}

void save_sent_lines(const std::string& port, const std::vector<std::string>& lines) {
    std::wstring folder = settings_folder();
    if (folder.empty() || !is_port_name(port) || !session_enabled()) return;
    std::string text;
    for (const std::string& line : lines)
        if (line[0] != ' ') text += line + "\n";
    CreateDirectoryW(folder.c_str(), nullptr);
    write_file(sent_file(port), text);
}
