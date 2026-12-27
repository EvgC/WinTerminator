// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 WinTerminator authors
#include "process_directory.h"

#include <cstdint>

// There is no documented way: read the process parameters block (PEB).
// Offsets are valid for 64-bit processes. Any error returns an empty string.
std::wstring process_directory(HANDLE process) {
    struct BasicInformation {
        LONG_PTR exit_status;
        uintptr_t peb_address;
        ULONG_PTR reserved[4];
    };
    struct UnicodeText {
        USHORT length;  // in bytes
        USHORT capacity;
        uintptr_t address;
    };
    using QueryFn = LONG(WINAPI*)(HANDLE, int, void*, ULONG, ULONG*);
    static const auto query = reinterpret_cast<QueryFn>(reinterpret_cast<void*>(
        GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationProcess")));
    constexpr uintptr_t kParametersOffset = 0x20, kDirectoryOffset = 0x38;

    auto read = [process](uintptr_t address, void* target, size_t size) {
        SIZE_T received = 0;
        return ReadProcessMemory(process, reinterpret_cast<const void*>(address), target, size, &received) &&
               received == size;
    };
    BasicInformation information = {};
    uintptr_t parameters = 0;
    UnicodeText text = {};
    if (!process || !query || query(process, 0, &information, sizeof(information), nullptr) < 0) return {};
    if (!information.peb_address || !read(information.peb_address + kParametersOffset, &parameters, sizeof(parameters)) ||
        !parameters || !read(parameters + kDirectoryOffset, &text, sizeof(text)) || !text.length) return {};
    std::wstring directory(text.length / sizeof(wchar_t), L'\0');
    if (!read(text.address, directory.data(), directory.size() * sizeof(wchar_t))) return {};
    DWORD attributes = GetFileAttributesW(directory.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY)) return {};
    return directory;
}
