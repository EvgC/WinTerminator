// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 WinTerminator authors
#include "settings.h"

#include <windows.h>

#include <algorithm>

#include "language.h"
#include "session.h"

namespace {
constexpr wchar_t kSection[] = L"interface";
constexpr wchar_t kLanguageKey[] = L"language";
constexpr wchar_t kSessionKey[] = L"restore_session";
constexpr DWORD kMaxLanguageFile = 256 * 1024;
constexpr DWORD kMaxSessionFile = 256 * 1024 * 1024;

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

bool save_setting(const wchar_t* key, const std::wstring& value) {
    std::wstring folder = settings_folder();
    if (folder.empty()) return false;
    CreateDirectoryW(folder.c_str(), nullptr);
    return WritePrivateProfileStringW(kSection, key, value.c_str(), (folder + L"\\settings.ini").c_str());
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
    if (!enabled) DeleteFileW((settings_folder() + L"\\session.txt").c_str());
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
    // Write to a temporary file first: a crash must not damage the previous session.
    std::wstring path = folder + L"\\session.txt", temporary = path + L".new";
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
